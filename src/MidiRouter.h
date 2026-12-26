#pragma once
#include "AudioEngine.h"
#include "PianoUsb.h"
#include "VelocityCurve.h"

// Owns the piano's MIDI ports. poll() and the send functions run on the message thread.
class MidiRouter final : private juce::MidiInputCallback,
                         private juce::ump::DisconnectionListener
{
public:
    struct Event { juce::int64 timeMs = 0; int size = 0; ShortMidi midi; juce::uint8 played = 0; };

    MidiRouter (AudioEngine& e, const VelocityCurve& c) : engine (e), curve (c) {}

    ~MidiRouter() override
    {
        panic();
        if (localOff) sendLocalControl (true);
        close();
    }

    // Opens the ports when they appear and drops them when they vanish.
    void poll()
    {
        const auto inputs = juce::MidiInput::getAvailableDevices();
        if (input != nullptr && (lost || ! contains (inputs, input->getIdentifier())))
        {
            juce::Logger::writeToLog ("MIDI disconnected");
            close();
            engine.panic();
        }

        if (input == nullptr)
        {
            if (const auto port = findPiano (inputs); port.identifier.isNotEmpty())
            {
                lost = false;
                input = juce::MidiInput::openDevice (port.identifier, this);
                if (input != nullptr)
                {
                    input->addDisconnectionListener (*this);
                    input->start();
                    matchedByUsb = PianoUsb::ownsInterface (port.identifier);
                    juce::Logger::writeToLog ("MIDI in: " + port.name + (matchedByUsb ? " (USB 0499:1718)" : " (matched by name)"));
                }
            }
        }

        if (input != nullptr && output == nullptr)
        {
            if (const auto port = findPiano (juce::MidiOutput::getAvailableDevices()); port.identifier.isNotEmpty())
                output = juce::MidiOutput::openDevice (port.identifier);
            if (output != nullptr)
            {
                juce::Logger::writeToLog ("MIDI out: " + output->getName());
                if (localOff) sendLocalControl (false);
            }
        }
    }

    void panic()
    {
        engine.panic();
        for (int channel = 1; channel <= 16 && output != nullptr; ++channel)
        {
            output->sendMessageNow (juce::MidiMessage::controllerEvent (channel, 64, 0));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (channel, 123, 0));
        }
    }

    void setLocalOff (bool off)
    {
        localOff = off;
        sendLocalControl (! off);
    }

    bool isLocalOff() const        { return localOff; }
    bool hasOutput() const         { return output != nullptr; }
    juce::String inputName() const { return input == nullptr ? juce::String() : input->getName(); }
    bool isMatchedByUsb() const    { return matchedByUsb; }

    // What the piano sends when a voice is chosen on it: bank, program, and that voice's reverb and chorus amounts.
    // These pick rigs and must not change the plugin's own sound.
    static bool isVoiceChange (ShortMidi m)
    {
        const auto cc = m.data1;
        return (m.status & 0xf0) == 0xc0 || ((m.status & 0xf0) == 0xb0 && (cc == 0 || cc == 32 || cc == 91 || cc == 93));
    }

    std::atomic<juce::uint32> lastEvent { 0 };
    SpscQueue<Event, 4096> received; // everything but clock and active sensing; written by the MIDI thread, read by the UI

private:
    static bool contains (const juce::Array<juce::MidiDeviceInfo>& list, const juce::String& id)
    {
        for (auto& d : list) if (d.identifier == id) return true;
        return false;
    }

    static juce::MidiDeviceInfo findPiano (const juce::Array<juce::MidiDeviceInfo>& list)
    {
        for (auto& d : list) if (PianoUsb::ownsInterface (d.identifier)) return d;
        for (auto& d : list) if (PianoUsb::nameLooksLikePiano (d.name)) return d;
        return {};
    }

    void sendLocalControl (bool on)
    {
        for (int channel = 1; channel <= 16 && output != nullptr; ++channel)
            output->sendMessageNow (juce::MidiMessage::controllerEvent (channel, 122, on ? 127 : 0));
        juce::Logger::writeToLog (juce::String ("CC 122 = ") + (on ? "127" : "0") + (output != nullptr ? " sent" : " NOT sent: no MIDI output"));
    }

    void close()
    {
        if (input != nullptr) input->removeDisconnectionListener (*this);
        input.reset();
        output.reset();
    }

    void disconnected() override { lost = true; }

    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message) override
    {
        const auto* d = message.getRawData();
        const auto size = message.getRawDataSize();
        if (size < 1 || d[0] >= 0xf8) return;

        ShortMidi m { d[0], size > 1 ? d[1] : (juce::uint8) 0, size > 2 ? d[2] : (juce::uint8) 0 };
        const auto raw = m;
        if ((m.status & 0xf0) == 0x90) m.data2 = curve.map (m.data2);
        received.push ({ juce::Time::currentTimeMillis(), size, raw, m.data2 });
        if (size < 2 || size > 3 || d[0] < 0x80 || d[0] >= 0xf0) return;

        if (! isVoiceChange (m)) engine.postMidi (m);
        lastEvent = (juce::uint32) ((raw.status << 16) | (raw.data1 << 8) | raw.data2);
    }

    AudioEngine& engine;
    const VelocityCurve& curve;
    std::unique_ptr<juce::MidiInput> input;
    std::unique_ptr<juce::MidiOutput> output;
    std::atomic<bool> lost { false };
    bool localOff = false, matchedByUsb = false;
};
