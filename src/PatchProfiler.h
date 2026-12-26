#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cmath>
#include <numeric>
#include <vector>

// How a patch answers to velocity. Report only: nothing here changes the playing setup.
struct VelocityReport
{
    static constexpr std::array<int, 8> velocities { 16, 32, 48, 64, 80, 96, 112, 127 };
    static constexpr float silentDb = -90.0f;

    struct Step { float peakDb = silentDb, rmsDb = silentDb, centroidHz = 0; };

    juce::String name;
    std::array<Step, 8> steps;               // averaged over the test pitches
    std::array<float, 3> pitchSpan {};       // RMS range of A2, C4 and C6
    float peakSpan = 0, rmsSpan = 0;         // softest sounding step to the loudest
    float brightness = 0;                    // spectral centroid change over the same range, in percent
    float loudestPeakDb = silentDb;          // of any single note, before volume and limiter
    juce::StringArray findings;
    bool overlapping = false;                // notes would not stop between steps
    juce::String error;

    static bool sounds (const Step& s) { return s.rmsDb > silentDb + 1.0f; }

    void analyse()
    {
        findings.clear();
        size_t first = 0;
        while (first < steps.size() && ! sounds (steps[first])) ++first;
        if (first == steps.size()) { error = "no sound at any velocity"; return; }

        const auto last = steps.size() - 1;
        peakSpan = steps[last].peakDb - steps[first].peakDb;
        rmsSpan  = steps[last].rmsDb - steps[first].rmsDb;
        for (auto* span : { &peakSpan, &rmsSpan }) if (std::abs (*span) < 0.05f) *span = 0.0f;
        brightness = steps[first].centroidHz > 0 ? 100.0f * (steps[last].centroidHz / steps[first].centroidHz - 1.0f) : 0.0f;

        const auto spread = [this] (size_t from, size_t to)
        {
            const auto [lo, hi] = std::minmax_element (steps.begin() + (int) from, steps.begin() + (int) to + 1,
                                                       [] (auto& a, auto& b) { return a.rmsDb < b.rmsDb; });
            return hi->rmsDb - lo->rmsDb;
        };
        const auto vel = [] (size_t i) { return juce::String (velocities[i]); };

        if (first > 0) findings.add ("Silent up to velocity " + vel (first - 1));

        if (spread (first, last) < 3.0f)
        {
            findings.add ("Volume barely follows touch (normal for organs and many pads)");
        }
        else
        {
            // At least three steps within 1 dB count as flat.
            auto top = last, bottom = first;
            while (top > first && spread (top - 1, last) <= 1.0f) --top;
            while (bottom < last && spread (first, bottom + 1) <= 1.0f) ++bottom;
            if (last - top >= 2) findings.add ("Ceiling: flat from velocity " + vel (top) + " up");
            else top = last;
            if (bottom - first >= 2) findings.add ("Floor: flat up to velocity " + vel (bottom));
            else bottom = first;
            for (auto i = bottom; i < top; ++i)
                if (spread (i, i + 1) < 0.5f) findings.add ("Dead zone: no change from " + vel (i) + " to " + vel (i + 1));
        }

        findings.add (brightness > 10.0f  ? "Tone gets brighter when played harder"
                    : brightness < -10.0f ? "Tone gets darker when played harder"
                                          : "Tone stays the same: touch changes volume only, if anything");
    }

    juce::String summary() const
    {
        if (error.isNotEmpty()) return name + ": " + error;
        return name + ": range " + juce::String (rmsSpan, 1) + " dB RMS, " + juce::String (peakSpan, 1) + " dB peak, brightness "
             + (brightness >= 0 ? "+" : "") + juce::String (juce::roundToInt (brightness)) + " %";
    }

    juce::String table() const
    {
        juce::String t;
        for (size_t i = 0; i < steps.size(); ++i)
            t << "  velocity " << juce::String (velocities[i]).paddedLeft (' ', 3) << ": peak " << juce::String (steps[i].peakDb, 1)
              << " dB, RMS " << juce::String (steps[i].rmsDb, 1) << " dB, brightness " << juce::roundToInt (steps[i].centroidHz) << " Hz\n";
        return t << "  RMS range by pitch: A2 " << juce::String (pitchSpan[0], 1) << ", C4 " << juce::String (pitchSpan[1], 1)
                 << ", C6 " << juce::String (pitchSpan[2], 1) << " dB";
    }
};

// Plays a private copy of the instrument offline on a low-priority thread, so live playing carries on.
class PatchProfiler final : private juce::Thread
{
public:
    PatchProfiler() : Thread ("Patch profiler") {}
    ~PatchProfiler() override { stopThread (20000); }

    bool isBusy() const        { return copy != nullptr; }
    int getPercent() const     { return percent; }

    // Message thread. Takes a separate instance that nothing else uses.
    void start (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& name, double sampleRate, bool strikeAsPressure = false)
    {
        if (isBusy()) return;
        pressure = strikeAsPressure; // as in live playing
        copy = std::move (instance);
        rate = sampleRate;
        report = {};
        report.name = name;
        percent = 0;
        done = false;
        copy->setNonRealtime (true); // lets samplers wait for their disk instead of dropping notes
        copy->prepareToPlay (rate, blockSize);
        startThread (Priority::low);
    }

    // Message thread. True once per finished run.
    bool collect (VelocityReport& result)
    {
        if (! done.exchange (false)) return false;
        stopThread (1000);
        copy->releaseResources();
        copy.reset();
        result = report;
        return true;
    }

private:
    static constexpr int blockSize = 512, fftOrder = 12;
    bool pressure = false;

    void run() override
    {
        channels = juce::jmax (copy->getTotalNumInputChannels(), copy->getTotalNumOutputChannels());
        outputs = juce::jmin (2, copy->getTotalNumOutputChannels());
        block.setSize (channels, blockSize);

        // Samplers load in the background, so wait until a loud note is heard.
        const auto started = juce::Time::getMillisecondCounter();
        auto heard = false;
        while (! heard && ! threadShouldExit() && juce::Time::getMillisecondCounter() - started < 30000)
        {
            heard = play (60, 127).peakDb > VelocityReport::silentDb;
            silence();
            if (! heard) wait (250);
        }

        constexpr std::array<int, 3> pitches { 45, 60, 84 };
        std::array<std::array<VelocityReport::Step, 8>, 3> all;
        for (size_t p = 0; p < pitches.size() && heard; ++p)
            for (size_t v = 0; v < 8 && ! threadShouldExit(); ++v)
            {
                all[p][v] = play (pitches[p], VelocityReport::velocities[v]);
                silence();
                percent = (int) (100 * (p * 8 + v + 1) / 24);
            }

        for (size_t v = 0; v < 8; ++v)
        {
            auto& s = report.steps[v];
            s = { 0, 0, 0 };
            for (auto& pitch : all)
            {
                s.peakDb += pitch[v].peakDb / 3.0f;
                s.rmsDb += pitch[v].rmsDb / 3.0f;
                s.centroidHz += pitch[v].centroidHz / 3.0f;
                report.loudestPeakDb = juce::jmax (report.loudestPeakDb, pitch[v].peakDb);
            }
        }
        for (size_t p = 0; p < 3; ++p) report.pitchSpan[p] = all[p].back().rmsDb - all[p].front().rmsDb;
        report.analyse();
        done = true;
    }

    float process()
    {
        block.clear();
        copy->processBlock (block, midi);
        midi.clear();
        float peak = 0;
        for (int c = 0; c < outputs; ++c) peak = juce::jmax (peak, block.getMagnitude (c, 0, blockSize));
        return peak;
    }

    VelocityReport::Step play (int note, int velocity)
    {
        const auto blocks = (int) std::ceil (1.2 * rate / blockSize);
        std::array<std::vector<float>, 2> audio;
        if (pressure) midi.addEvent (juce::MidiMessage::channelPressureChange (1, velocity), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) velocity), 0);

        float peak = 0;
        double energy = 0;
        for (int b = 0; b < blocks && ! threadShouldExit(); ++b)
        {
            peak = juce::jmax (peak, process());
            for (int c = 0; c < outputs; ++c)
            {
                const auto* d = block.getReadPointer (c);
                audio[(size_t) c].insert (audio[(size_t) c].end(), d, d + blockSize);
                energy = std::inner_product (d, d + blockSize, d, energy);
            }
        }
        midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);

        const auto rms = (float) std::sqrt (energy / (blocks * blockSize * juce::jmax (1, outputs)));
        return { juce::Decibels::gainToDecibels (peak, VelocityReport::silentDb),
                 juce::Decibels::gainToDecibels (rms, VelocityReport::silentDb), peak > 0.0f ? centroid (audio) : 0.0f };
    }

    // Lets the note finish; long tails are cut with All Sound Off.
    void silence()
    {
        const auto quietWithin = [this] (double seconds)
        {
            for (int b = 0; b < (int) (seconds * rate / blockSize) && ! threadShouldExit(); ++b)
                if (process() < 0.0001f) return true;
            return false;
        };
        if (quietWithin (3.0)) return;
        midi.addEvent (juce::MidiMessage::allSoundOff (1), 0);
        midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        if (! quietWithin (2.0)) report.overlapping = true;
    }

    float centroid (const std::array<std::vector<float>, 2>& audio)
    {
        constexpr int size = 1 << fftOrder;
        std::vector<float> sum ((size_t) size / 2, 0.0f), work ((size_t) size * 2);
        for (auto& channel : audio)
            for (size_t start = 0; start + (size_t) size <= channel.size(); start += (size_t) size / 2)
            {
                std::fill (work.begin(), work.end(), 0.0f);
                std::copy_n (channel.begin() + (std::ptrdiff_t) start, size, work.begin());
                window.multiplyWithWindowingTable (work.data(), (size_t) size);
                fft.performFrequencyOnlyForwardTransform (work.data(), true);
                for (size_t i = 0; i < sum.size(); ++i) sum[i] += work[i];
            }

        // Ignore bins 60 dB below the strongest, so recording noise does not count as brightness.
        const auto floor = 0.001f * *std::max_element (sum.begin(), sum.end());
        double weighted = 0, total = 0;
        for (size_t i = 1; i < sum.size(); ++i)
            if (sum[i] > floor) { weighted += (double) i * sum[i]; total += sum[i]; }
        return total > 0 ? (float) (weighted / total * rate / size) : 0.0f;
    }

    std::unique_ptr<juce::AudioPluginInstance> copy;
    VelocityReport report;
    juce::AudioBuffer<float> block;
    juce::MidiBuffer midi;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) 1 << fftOrder, juce::dsp::WindowingFunction<float>::hann };
    double rate = 44100.0;
    int channels = 2, outputs = 2;
    std::atomic<int> percent { 0 };
    std::atomic<bool> done { false };
};
