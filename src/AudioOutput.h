#pragma once
#include "AudioEngine.h"
#include "PianoUsb.h"
#include <vector>

// Chooses and opens the output device. Message thread only.
class AudioOutput final : private juce::AudioIODeviceType::Listener
{
public:
    explicit AudioOutput (AudioEngine& e) : engine (e)
    {
        using Type = juce::AudioIODeviceType;
        asio.reset      (Type::createAudioIODeviceType_ASIO());
        exclusive.reset (Type::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::exclusive));
        shared.reset    (Type::createAudioIODeviceType_WASAPI (juce::WASAPIDeviceMode::sharedLowLatency));
        exclusive->addListener (this);
    }

    ~AudioOutput() override
    {
        exclusive->removeListener (this);
        close();
    }

    // Call about once a second.
    void poll()
    {
        const auto connected = PianoUsb::isConnected();
        const auto changed = std::exchange (devicesChanged, false) || connected != pianoConnected;
        pianoConnected = connected;

        if (device != nullptr && (engine.failed || ! device->isPlaying()))
        {
            juce::Logger::writeToLog ("Audio device stopped: " + active.name);
            close();
        }

        // Some drivers (Intel Smart Sound with Realtek) deliver Exclusive mode in bursts tens of ms apart.
        // Judge only just after opening, so a later hiccup never switches outputs mid-song.
        if (device != nullptr && ++pollsSinceOpen == 3 && active.type == exclusive.get()
             && manualChoice.isEmpty() && (engine.longGaps >= 5 || engine.lateBuffers >= 5))
        {
            juce::Logger::writeToLog ("Exclusive mode is uneven (worst gap " + juce::String (engine.worstGapMs.load(), 1)
                                      + " ms), moving it to last choice: " + active.name);
            uneven.add (active.label());
            reopen();
        }

        // The driver restarts itself when its settings change in its own control panel.
        if (device != nullptr && describeFormat() != loggedFormat)
        {
            juce::Logger::writeToLog ("Before the change: " + loggedFormat + timing());
            engine.resetTiming();
            logFormat();
        }

        if (device == nullptr ? (changed || ++idlePolls >= 3) : (changed && ! active.piano && manualChoice.isEmpty()))
            reopen();
    }

    void reopen()
    {
        idlePolls = 0;
        auto options = candidates();
        known.clear();
        for (auto& c : options) known.add (c.label());
        errors.clear();

        // A manual choice goes first; the automatic order stays as the fallback.
        std::stable_partition (options.begin(), options.end(), [this] (auto& c) { return c.label() == manualChoice; });
        if (device != nullptr && ! options.empty() && options.front().label() == active.label() && device->isPlaying()
             && requestedBuffer == openedWithRequest)
            return;

        close();
        for (auto& c : options)
        {
            const auto error = open (c);
            if (error.isEmpty()) return;
            errors.add (c.label() + ": " + error);
            juce::Logger::writeToLog ("Audio open failed - " + errors[errors.size() - 1]);
        }
    }

    void nextOutput()
    {
        const auto options = candidates();
        juce::StringArray labels { juce::String() }; // empty = automatic
        for (auto& c : options) labels.add (c.label());
        manualChoice = labels[(labels.indexOf (manualChoice) + 1) % labels.size()];
        reopen();
    }

    // An empty label means automatic. If the chosen output is missing, the automatic order is used until it returns.
    void choose (const juce::String& output, int buffer)
    {
        restore (output, buffer);
        reopen();
    }

    // Before the first poll().
    void restore (const juce::String& output, int buffer)
    {
        manualChoice = output;
        requestedBuffer = juce::jlimit (32, 2048, buffer);
    }

    const juce::StringArray& outputs() const { return known; }
    juce::String getManualChoice() const     { return manualChoice; }

    void nextBufferSize()
    {
        requestedBuffer = requestedBuffer >= 256 ? 64 : requestedBuffer * 2;
        reopen();
    }

    bool hasDriverPanel() const { return device != nullptr && device->hasControlPanel(); }

    void openDriverPanel()
    {
        if (! hasDriverPanel() || ! device->showControlPanel()) return;
        close(); // the panel was modal, so pick up its new settings now
        reopen();
    }

    // One line with everything worth knowing about the running output.
    juce::String readout() const
    {
        if (device == nullptr) return "No audio output";
        return active.label() + ", " + juce::String (device->getCurrentSampleRate(), 0) + " Hz, "
             + juce::String (device->getCurrentBufferSizeSamples()) + " samples, " + juce::String (latencyMs(), 1)
             + " ms reported" + timing() + ", CPU " + juce::String (100.0f * engine.load.load(), 1) + " %";
    }

    juce::String timing() const
    {
        const auto hits = engine.limiterHits.load();
        return ", late buffers " + juce::String (engine.lateBuffers.load() + (device != nullptr ? juce::jmax (0, device->getXRunCount()) : 0))
             + ", worst gap " + juce::String (engine.worstGapMs.load(), 1) + " ms, limiter "
             + (hits == 0 ? juce::String ("never active")
                          : "active " + juce::String (hits) + " times, worst " + juce::String (juce::Decibels::gainToDecibels (engine.limiterWorst.load()), 1) + " dB");
    }

    juce::AudioIODevice* current() const  { return device.get(); }
    juce::String label() const            { return active.label(); }
    bool isManual() const                 { return manualChoice.isNotEmpty(); }
    bool isPiano() const                  { return device != nullptr && active.piano; }
    bool isShared() const                 { return device != nullptr && active.type == shared.get(); }
    bool isUnevenExclusiveSkipped() const { return isShared() && ! uneven.isEmpty(); }
    bool isPianoConnected() const         { return pianoConnected; }
    int  getRequestedBuffer() const       { return requestedBuffer; }
    juce::String lastError() const        { return errors.joinIntoString ("; "); }

    double latencyMs() const
    {
        return device == nullptr ? 0.0 : 1000.0 * device->getOutputLatencyInSamples() / device->getCurrentSampleRate();
    }

private:
    struct Candidate
    {
        juce::AudioIODeviceType* type = nullptr;
        juce::String name;
        bool piano = false;
        juce::String label() const { return type == nullptr ? juce::String() : type->getTypeName() + " - " + name; }
    };

    static bool isRealtek (const Candidate& c) { return c.name.containsIgnoreCase ("Realtek"); }

    std::vector<Candidate> candidates()
    {
        std::vector<Candidate> list;
        for (auto* type : { asio.get(), exclusive.get(), shared.get() })
        {
            type->scanForDevices();
            for (auto& name : type->getDeviceNames (false))
            {
                const auto piano = PianoUsb::nameLooksLikePiano (name);
                // Other vendors' ASIO drivers (e.g. unplugged Focusrite) are never loaded.
                if (type == asio.get() && ! (piano && pianoConnected)) continue;
                list.push_back ({ type, name, piano });
            }
        }

        const auto rank = [this] (const Candidate& c)
        {
            if (uneven.contains (c.label())) return 5;
            // The same device in shared mode replaces its uneven Exclusive mode.
            if (c.type == shared.get())
                return uneven.contains (exclusive->getTypeName() + " - " + c.name) ? (c.piano ? 0 : 1) : c.piano ? 3 : 4;
            return c.piano ? 0 : isRealtek (c) ? 1 : 2;
        };
        std::stable_sort (list.begin(), list.end(), [&] (auto& a, auto& b) { return rank (a) < rank (b); });
        return list;
    }

    juce::String open (const Candidate& c)
    {
        std::unique_ptr<juce::AudioIODevice> d (c.type->createDevice (c.name, {}));
        if (d == nullptr) return "could not be created";

        const auto rates = d->getAvailableSampleRates();
        const auto rate = rates.contains (44100.0) ? 44100.0
                        : ! c.piano && rates.contains (48000.0) ? 48000.0 : 0.0;
        if (rate == 0.0) return "44.1 kHz is not available";

        auto buffer = 0;
        for (auto size : d->getAvailableBufferSizes()) // ascending
        {
            buffer = size;
            if (size >= requestedBuffer) break;
        }

        juce::BigInteger outputs;
        outputs.setRange (0, 2, true);
        if (const auto error = d->open ({}, outputs, rate, buffer); error.isNotEmpty()) return error;

        engine.failed = false;
        engine.resetTiming();
        pollsSinceOpen = 0;
        d->start (&engine);
        if (! d->isPlaying()) return "did not start";

        device = std::move (d);
        active = c;
        openedWithRequest = requestedBuffer;
        logFormat();
        return {};
    }

    void logFormat()
    {
        loggedFormat = describeFormat();
        juce::Logger::writeToLog ("Audio out: " + active.label() + ", " + loggedFormat);
    }

    juce::String describeFormat() const
    {
        return juce::String (device->getCurrentSampleRate(), 0) + " Hz, " + juce::String (device->getCurrentBufferSizeSamples())
             + " samples, " + juce::String (latencyMs(), 1) + " ms reported";
    }

    void close()
    {
        if (device != nullptr) { device->stop(); device->close(); }
        device.reset();
        active = {};
    }

    void audioDeviceListChanged() override { devicesChanged = true; }

    AudioEngine& engine;
    std::unique_ptr<juce::AudioIODeviceType> asio, exclusive, shared;
    std::unique_ptr<juce::AudioIODevice> device;
    Candidate active;
    juce::String manualChoice;
    juce::StringArray errors, uneven, known;
    int requestedBuffer = 128, openedWithRequest = 0, idlePolls = 0, pollsSinceOpen = 0;
    juce::String loggedFormat;
    bool devicesChanged = true, pianoConnected = false;
};
