#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>

struct ShortMidi { juce::uint8 status = 0, data1 = 0, data2 = 0; };

// Lock-free, one writer thread and one reader thread.
template <typename T, int Size>
class SpscQueue
{
public:
    bool push (const T& item) noexcept
    {
        const auto scope = fifo.write (1);
        if (scope.blockSize1 + scope.blockSize2 == 0) return false;
        items[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)] = item;
        return true;
    }

    bool pop (T& item) noexcept
    {
        const auto scope = fifo.read (1);
        if (scope.blockSize1 + scope.blockSize2 == 0) return false;
        item = items[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)];
        return true;
    }

private:
    juce::AbstractFifo fifo { Size };
    std::array<T, (size_t) Size> items {};
};

// Sound check, and the fallback when no instrument is loaded.
class TestTone
{
public:
    void prepare (double rate) noexcept
    {
        sampleRate = rate;
        voices = {};
        pedal = {};
    }

    void allOff() noexcept
    {
        pedal = {};
        for (auto& v : voices) v.held = v.sustained = false;
    }

    void handle (ShortMidi m) noexcept
    {
        const auto type = m.status & 0xf0;
        auto& v = voices[m.data1 & 127];

        if (type == 0x90 && m.data2 > 0)
        {
            v.target = 0.4f * (float) m.data2 / 127.0f;
            v.step = juce::MathConstants<double>::twoPi
                       * 440.0 * std::pow (2.0, (m.data1 - 69) / 12.0) / sampleRate;
            v.held = true;
            v.sustained = false;
        }
        else if (type == 0x80 || type == 0x90)
        {
            v.sustained = v.held && pedal;
            v.held = false;
        }
        else if (type == 0xb0 && m.data1 == 64)
        {
            pedal = m.data2 >= 64;
            if (! pedal) for (auto& each : voices) each.sustained = false;
        }
        else if (type == 0xb0 && (m.data1 == 120 || m.data1 == 123))
        {
            allOff();
        }
    }

    void render (float* out, int numSamples) noexcept
    {
        const auto attack  = 1.0f - std::exp (-1.0f / (0.002f * (float) sampleRate));
        const auto decay   = std::exp (-1.0f / (2.0f  * (float) sampleRate));
        const auto release = std::exp (-1.0f / (0.05f * (float) sampleRate));

        for (auto& v : voices)
        {
            if (v.target < 1.0e-5f && v.level < 1.0e-5f) continue;
            const auto fall = v.held || v.sustained ? decay : release;

            for (int i = 0; i < numSamples; ++i)
            {
                v.target *= fall;
                v.level += (v.target - v.level) * attack;
                // Harmonics keep low notes audible on small laptop speakers.
                out[i] += v.level * (float) (std::sin (v.phase) + 0.5 * std::sin (2.0 * v.phase) + 0.25 * std::sin (3.0 * v.phase));
                v.phase += v.step;
                if (v.phase > juce::MathConstants<double>::twoPi) v.phase -= juce::MathConstants<double>::twoPi;
            }
        }
    }

private:
    struct Voice { double phase = 0, step = 0; float target = 0, level = 0; bool held = false, sustained = false; };
    std::array<Voice, 128> voices {};
    double sampleRate = 44100.0;
    bool pedal = false;
};

// Instant attack and smooth release: never exceeds the ceiling, never adds gain or latency.
class SafetyLimiter
{
public:
    static constexpr float ceiling = 0.89f; // -1 dBFS

    void prepare (double rate) noexcept
    {
        release = std::exp (-1.0f / (0.1f * (float) rate));
        envelope = 0;
    }

    // Returns the lowest gain applied in this block.
    float process (float* const* channels, int numChannels, int numSamples) noexcept
    {
        float lowest = 1.0f;

        for (int i = 0; i < numSamples; ++i)
        {
            float peak = 0;
            for (int c = 0; c < numChannels; ++c)
            {
                if (! std::isfinite (channels[c][i])) channels[c][i] = 0;
                peak = juce::jmax (peak, std::abs (channels[c][i]));
            }

            envelope = juce::jmax (peak, envelope * release);
            if (envelope <= ceiling) continue;

            const auto gain = ceiling / envelope;
            lowest = juce::jmin (lowest, gain);
            for (int c = 0; c < numChannels; ++c)
                channels[c][i] = juce::jlimit (-ceiling, ceiling, channels[c][i] * gain);
        }
        return lowest;
    }

private:
    float envelope = 0, release = 0;
};

class AudioEngine final : public juce::AudioIODeviceCallback
{
public:
    // MIDI thread only.
    void postMidi (ShortMidi m) noexcept { if (! midi.push (m)) panic(); } // a lost note-off would stick

    // Any thread.
    void panic() noexcept { panicRequested = true; }
    void playSoundCheck() noexcept { soundCheckRequested = true; }

    static constexpr int maxChannels = 32;

    bool canHost (const juce::AudioProcessor& p) const
    {
        return p.getTotalNumOutputChannels() > 0
            && juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()) <= maxChannels;
    }

    // Message thread. The caller keeps ownership; on return the audio thread no longer uses the old one.
    // strikeAsPressure: the sound waits for key pressure, which the piano cannot send, so each strike sends it.
    void setInstrument (juce::AudioPluginInstance* next, bool strikeAsPressure = false)
    {
        pressurePlugin = strikeAsPressure ? next : nullptr;
        if (next != nullptr && blockSize > 0) next->prepareToPlay (sampleRate, blockSize);
        auto* old = instrument.exchange (next);
        while (old != nullptr && inUse == old) juce::Thread::sleep (1);
        if (old != nullptr && old != next)
        {
            if (blockSize > 0) letRingOut (*old);
            old->releaseResources();
        }
    }

    double getSampleRate() const { return sampleRate; }
    int getBlockSize() const     { return blockSize > 0 ? blockSize : 512; }

    std::atomic<float> masterDb { -6.0f }, load { 0 }, worstGapMs { 0 };
    std::atomic<float> patchTrimDb { 0 };     // extra gain for the loaded instrument
    std::atomic<float> limiterSinceRead { 1.0f }, limiterWorst { 1.0f }; // lowest gain; the UI resets the first
    std::atomic<int> limiterHits { 0 };       // separate times it started working
    std::atomic<float> outputPeak { 0 }, meterPeak { 0 }; // the log and the meter each read and clear their own
    std::atomic<int> lateBuffers { 0 }, longGaps { 0 };

    void resetTiming() noexcept { worstGapMs = 0; lateBuffers = 0; longGaps = 0; limiterWorst = 1.0f; limiterHits = 0; }
    std::atomic<bool> failed { false };

    void audioDeviceAboutToStart (juce::AudioIODevice* device) override
    {
        const auto rate = device->getCurrentSampleRate();
        sampleRate = rate;
        blockSize = device->getCurrentBufferSizeSamples();
        scratch.setSize (maxChannels, blockSize);
        toneBuffer.resize ((size_t) blockSize);
        midiBlock.ensureSize (midiBytes);
        if (auto* p = instrument.load())
        {
            p->releaseResources();
            p->prepareToPlay (rate, blockSize);
        }
        tone.prepare (rate);
        limiter.prepare (rate);
        gain.reset (rate, 0.02);
        gain.setCurrentAndTargetValue (totalGain());
        secondsPerSample = 1.0 / rate;
        lastStart = samplesSinceStart = 0;
        load = 0;
    }

    void audioDeviceStopped() override {}
    void audioDeviceError (const juce::String&) override { failed = true; }

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        const auto start = juce::Time::getHighResolutionTicks();
        render (out, numOut, numSamples);

        const auto period = numSamples * secondsPerSample;
        const auto spent  = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start);
        // The first half second is the driver starting up, not live playing.
        const auto settled = (samplesSinceStart += numSamples) * secondsPerSample > 0.5;
        const auto gap    = ! settled ? 0.0 : juce::Time::highResolutionTicksToSeconds (start - lastStart);
        lastStart = start;

        // JUCE reports no xruns for output-only WASAPI, so watch the callback timing instead.
        if (gap > 2.0 * period || spent > period) ++lateBuffers;
        if (gap > juce::jmax (0.012, 2.0 * period)) ++longGaps; // worse than shared mode's steady 10 ms
        worstGapMs = juce::jmax (worstGapMs.load(), (float) (gap * 1000.0));
        load = load.load() * 0.95f + 0.05f * (float) (spent / period);
    }

    void render (float* const* out, int numOut, int numSamples) noexcept
    {
        const juce::ScopedNoDenormals noDenormals;
        for (int c = 0; c < numOut; ++c) juce::FloatVectorOperations::clear (out[c], numSamples);
        if (numOut == 0 || numSamples > blockSize) return;

        // Publish which instrument this block uses, so setInstrument() can wait for us to finish with it.
        juce::AudioPluginInstance* plugin;
        do { plugin = instrument; inUse = plugin; } while (plugin != instrument);

        midiBlock.clear();
        // A sound that was away may have missed the pedal going down or up.
        if (plugin != lastPlugin && plugin != nullptr) addToBlock ({ 0xb0, 64, pedal });
        lastPlugin = plugin;
        // shortcut: events land on the block start (up to one buffer of jitter), add offsets if the buffer has to stay above 256
        for (ShortMidi m; midi.pop (m);)
        {
            track (m);
            if (plugin == nullptr) { tone.handle (m); continue; }
            if (plugin == pressurePlugin && (m.status & 0xf0) == 0x90 && m.data2 > 0) addToBlock ({ (juce::uint8) (0xd0 | (m.status & 15)), m.data2, 0 });
            addToBlock (m);
        }
        if (soundCheckRequested.exchange (false))
        {
            tone.handle ({ 0x90, 69, 100 });
            soundCheckSamples = (int) (0.5 / secondsPerSample);
        }
        else if (soundCheckSamples > 0 && (soundCheckSamples -= numSamples) <= 0)
        {
            tone.handle ({ 0x80, 69, 0 });
        }
        if (panicRequested.exchange (false))
        {
            tone.allOff();
            releaseEverything();
        }

        const auto used = juce::jmin (numOut, 2);
        if (plugin != nullptr && ! plugin->isSuspended())
        {
            const auto outputs  = plugin->getTotalNumOutputChannels();
            const auto channels = juce::jmax (plugin->getTotalNumInputChannels(), outputs);
            juce::AudioBuffer<float> block (scratch.getArrayOfWritePointers(), channels, numSamples);
            block.clear();
            plugin->processBlock (block, midiBlock);
            for (int c = 0; c < used; ++c)
                juce::FloatVectorOperations::copy (out[c], block.getReadPointer (juce::jmin (c, outputs - 1)), numSamples);
        }
        inUse = nullptr;

        std::fill_n (toneBuffer.begin(), numSamples, 0.0f);
        tone.render (toneBuffer.data(), numSamples);
        gain.setTargetValue (totalGain());
        for (int i = 0; i < numSamples; ++i)
        {
            const auto g = gain.getNextValue();
            for (int c = 0; c < used; ++c) out[c][i] = (out[c][i] + toneBuffer[(size_t) i]) * g;
        }

        const auto limited = limiter.process (out, used, numSamples);
        limiterSinceRead = juce::jmin (limiterSinceRead.load(), limited);
        limiterWorst = juce::jmin (limiterWorst.load(), limited);
        if (limited < 1.0f && ! limiting) ++limiterHits;
        limiting = limited < 1.0f;

        for (int c = 0; c < used; ++c)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (out[c], numSamples);
            outputPeak = juce::jmax (outputPeak.load(), -range.getStart(), range.getEnd());
            meterPeak = juce::jmax (meterPeak.load(), -range.getStart(), range.getEnd());
        }
    }

private:
    static constexpr size_t midiBytes = 65536; // a full queue plus the largest possible panic, so it never grows

    // Unheard: releases every note and runs the tail out, so nothing is still sounding when this plugin plays again.
    void letRingOut (juce::AudioPluginInstance& p) const
    {
        juce::MidiBuffer off;
        for (int channel = 1; channel <= 16; ++channel)
        {
            off.addEvent (juce::MidiMessage::controllerEvent (channel, 64, 0), 0);
            for (int note = 0; note < 128; ++note) off.addEvent (juce::MidiMessage::noteOff (channel, note), 0);
        }
        juce::AudioBuffer<float> block (juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), blockSize);
        const auto started = juce::Time::getMillisecondCounter();
        for (double seconds = 0; seconds < 5.0 && juce::Time::getMillisecondCounter() - started < 300; seconds += blockSize / sampleRate)
        {
            block.clear();
            p.processBlock (block, off);
            off.clear();
            if (seconds > 0.1 && block.getMagnitude (0, blockSize) < 0.0001f) break;
        }
    }

    float totalGain() const noexcept { return juce::Decibels::decibelsToGain (masterDb.load() + patchTrimDb.load()); }

    void addToBlock (ShortMidi m) noexcept
    {
        const auto type = m.status & 0xf0;
        const juce::uint8 bytes[] { m.status, m.data1, m.data2 };
        midiBlock.addEvent (bytes, type == 0xc0 || type == 0xd0 ? 2 : 3, 0);
    }

    void track (ShortMidi m) noexcept
    {
        const auto type = m.status & 0xf0;
        if (type == 0x90 || type == 0x80)
            held[(size_t) (m.status & 15)][(size_t) (m.data1 & 127)] = type == 0x90 && m.data2 > 0;
        if (m.status == 0xb0 && m.data1 == 64) pedal = m.data2;
    }

    void releaseEverything() noexcept
    {
        for (size_t channel = 0; channel < held.size(); ++channel)
        {
            // JUCE drops controllers a VST3 has not mapped, so held notes also get real note-offs.
            for (size_t note = 0; note < 128; ++note)
                if (held[channel][note]) addToBlock ({ (juce::uint8) (0x80 | channel), (juce::uint8) note, 0 });
            held[channel].reset();
            for (const auto controller : { (juce::uint8) 64, (juce::uint8) 123, (juce::uint8) 120 })
                addToBlock ({ (juce::uint8) (0xb0 | channel), controller, 0 });
        }
    }

    std::atomic<juce::AudioPluginInstance*> instrument { nullptr }, inUse { nullptr }, pressurePlugin { nullptr };
    juce::AudioBuffer<float> scratch;
    std::vector<float> toneBuffer;
    juce::MidiBuffer midiBlock;
    std::array<std::bitset<128>, 16> held;
    juce::AudioPluginInstance* lastPlugin = nullptr; // compared only, never used
    juce::uint8 pedal = 0;
    double sampleRate = 44100.0;
    int blockSize = 0;
    SpscQueue<ShortMidi, 1024> midi;
    std::atomic<bool> panicRequested { false }, soundCheckRequested { false };
    int soundCheckSamples = 0;
    TestTone tone;
    SafetyLimiter limiter;
    bool limiting = false;
    juce::SmoothedValue<float> gain;
    double secondsPerSample = 1.0 / 44100.0;
    juce::int64 lastStart = 0, samplesSinceStart = 0;
};
