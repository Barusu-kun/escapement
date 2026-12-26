#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "AudioEngine.h"
#include <string>
#include <string_view>

// Finds, loads and shows VST3 instruments. Message thread only.
class PluginHost
{
public:
    PluginHost (AudioEngine& e, juce::File dataFolder)
        : engine (e), cache (dataFolder.getChildFile ("plugins.xml")), pedal (dataFolder.getChildFile ("scan-in-progress.txt"))
    {
        juce::addDefaultFormatsToManager (formats);
        if (const auto xml = juce::parseXML (cache)) known.recreateFromXml (*xml);
    }

    ~PluginHost() { unload(); }

    // Only new or changed files are opened.
    // shortcut: scans inside this process, so a crashing plugin closes the app once and is then skipped; use a helper process if that happens
    void scan (const juce::StringArray& extraFolders)
    {
        cache.getParentDirectory().createDirectory();
        juce::FileSearchPath searched;
        failures.clear();
        for (auto* format : formats.getFormats())
        {
            auto folders = format->getDefaultLocationsToSearch();
            for (auto& f : extraFolders) folders.addIfNotAlreadyThere (juce::File (f));

            searched.addPath (folders);

            juce::PluginDirectoryScanner scanner (known, *format, folders, true, pedal);
            for (juce::String name; scanner.scanNextFile (true, name);) {}
            for (auto& f : scanner.getFailedFiles()) { failures.add (f); juce::Logger::writeToLog ("Plugin could not be scanned: " + f); }
        }

        if (const auto xml = known.createXml()) xml->writeTo (cache);

        instruments.clear();
        for (auto& d : known.getTypes())
            if (d.isInstrument && juce::File (d.fileOrIdentifier).exists() && searched.isFileInPath (d.fileOrIdentifier, true)) instruments.add (d);
        juce::Logger::writeToLog ("Instruments found: " + juce::String (instruments.size()));
    }

    // Loads a new copy and plays it. An empty id selects the test tone. Slot 0 is a sound that is in no rig.
    // If it fails, the current sound stays.
    bool load (const juce::String& id, const juce::MemoryBlock* state = nullptr, int slot = 0)
    {
        error.clear();
        Loaded next;
        if (id.isNotEmpty() && ! create (id, state, next)) return false;
        activate (slot, &next);
        return true;
    }

    // Loads a rig's sound without playing it, so choosing it later is instant.
    bool preload (int slot, const juce::String& id, const juce::MemoryBlock& state)
    {
        return slot != active && create (id, &state, slots[(size_t) slot]);
    }

    // Forgets a rig that is not being played.
    void drop (int slot) { if (slot != active) slots[(size_t) slot] = {}; }

    juce::StringArray instrumentNames() const { juce::StringArray n; for (auto& d : instruments) n.add (d.name); return n; }
    juce::String instrumentId (int i) const   { return instruments[i].createIdentifierString(); }
    juce::String instrumentFile (int i) const { return instruments[i].fileOrIdentifier; }

    // Files that crashed or would not open during a scan.
    juce::StringArray skippedFiles() const
    {
        auto files = known.getBlacklistedFiles();
        files.addArray (failures);
        files.removeDuplicates (true);
        return files;
    }

    void forgetSkipped() { known.clearBlacklistedFiles(); }

    bool isLoaded (int slot) const { return slots[(size_t) slot].plugin != nullptr; }
    int activeSlot() const         { return active; }

    // Plays a rig that is already loaded.
    void select (int slot) { error.clear(); if (slot != active) activate (slot, nullptr); }

    // The sound being played now belongs to this rig.
    void moveToSlot (int slot)
    {
        if (slot == active) return;
        std::swap (slots[(size_t) slot], slots[(size_t) active]);
        slots[(size_t) active] = {};
        active = slot;
    }

    juce::MemoryBlock getState() const
    {
        juce::MemoryBlock state;
        if (auto* p = loaded()) p->getStateInformation (state);
        return state;
    }

    // Plays a sound that is in no rig. The same instrument is reused, which is much faster than a new copy.
    bool play (const juce::String& id, const juce::MemoryBlock& state)
    {
        if (active != 0 || loaded() == nullptr || slots[0].id != id || state.isEmpty()) return load (id, state.isEmpty() ? nullptr : &state);
        error.clear();
        editor.reset();
        engine.setInstrument (nullptr); // the audio thread lets go while the sound changes
        loaded()->setStateInformation (state.getData(), (int) state.getSize());
        slots[0].strikeAsPressure = waitsForPressure (*loaded(), state);
        engine.setInstrument (loaded(), slots[0].strikeAsPressure);
        return true;
    }

    void toggleEditor()
    {
        if (editor != nullptr) { editor.reset(); return; }
        if (auto* p = loaded())
            if (auto* view = p->createEditorAndMakeActive())
                editor = std::make_unique<EditorWindow> (*this, *view);
    }

    // A second, independent instance with the same sound as the loaded one.
    std::unique_ptr<juce::AudioPluginInstance> createCopy()
    {
        if (loaded() == nullptr) return nullptr;
        juce::String problem;
        auto copy = formats.createPluginInstance (loaded()->getPluginDescription(), engine.getSampleRate(), 512, problem);
        if (copy == nullptr) { juce::Logger::writeToLog ("Could not copy the instrument: " + problem); return nullptr; }
        useMainOutputOnly (*copy);
        const auto state = getState();
        copy->setStateInformation (state.getData(), (int) state.getSize());
        return copy;
    }

    bool strikeAsPressure() const { return slots[(size_t) active].strikeAsPressure; }
    juce::AudioPluginInstance* loaded() const { return slots[(size_t) active].plugin.get(); }

    // Includes the patch name if the plugin tells hosts about it.
    juce::String nameWithPatch() const
    {
        const auto patch = loaded() == nullptr ? juce::String() : loaded()->getProgramName (loaded()->getCurrentProgram()).trim();
        // Kontakt only reports a placeholder here.
        return patch.isEmpty() || patch == name() || patch.startsWith ("MIDI channel ") ? name() : name() + " - " + patch;
    }

    juce::String name() const      { return loaded() == nullptr ? "Test tone" : loaded()->getName(); }
    juce::String id() const        { return slots[(size_t) active].id; }
    juce::String lastError() const { return error; }
    int count() const              { return instruments.size(); }
    juce::String firstId() const   { return instruments.isEmpty() ? juce::String() : instruments.getReference (0).createIdentifierString(); }

private:
    struct EditorWindow final : juce::DocumentWindow
    {
        EditorWindow (PluginHost& h, juce::AudioProcessorEditor& view)
            : DocumentWindow (h.name(), juce::Colours::black, closeButton | minimiseButton), host (h)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (&view, true);
            setResizable (view.isResizable(), false);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { juce::MessageManager::callAsync ([&h = host] { h.editor.reset(); }); }
        PluginHost& host;
    };

    // Samplers such as Kontakt offer dozens of extra outputs; the rig plays the main pair.
    static void useMainOutputOnly (juce::AudioPluginInstance& p)
    {
        p.releaseResources(); // layouts can only change while the plugin is inactive
        if (! p.disableNonMainBuses())
            juce::Logger::writeToLog (p.getName() + " keeps its extra outputs: " + juce::String (p.getTotalNumOutputChannels()) + " channels");
    }

    struct Loaded { std::unique_ptr<juce::AudioPluginInstance> plugin; juce::String id; bool strikeAsPressure = false; };

    // Surge sounds made for the LinnStrument that are silent without key pressure, found by playing them.
    // The name comes from the sound itself, so saved and renamed rigs are recognised too.
    // shortcut: only the MPE sounds were all measured; add a name here if another one turns out silent
    static bool waitsForPressure (const juce::AudioPluginInstance& p, const juce::MemoryBlock& state)
    {
        if (! p.getName().startsWith ("Surge XT")) return false;
        const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        juce::MemoryBlock inner;
        if (xml == nullptr || ! inner.fromBase64Encoding (xml->getChildElementAllSubText ("IComponent", {}))) return false;
        const std::string_view bytes (static_cast<const char*> (inner.getData()), inner.getSize());
        for (auto* name : { "Erhu", "Miles Trumpet", "Talking Synth (Adult)", "Talking Synth (Alien)", "Talking Synth (Child)", "Talking Synth (Young Adult)" })
            if (bytes.find ("<meta name=\"" + std::string (name) + "\" category=\"LinnStrument MPE") != std::string_view::npos) return true;
        return false;
    }

    bool create (const juce::String& id, const juce::MemoryBlock* state, Loaded& result)
    {
        for (auto& d : instruments)
        {
            if (d.createIdentifierString() != id) continue;

            const auto started = juce::Time::getMillisecondCounter();
            juce::String problem;
            auto next = formats.createPluginInstance (d, engine.getSampleRate(), engine.getBlockSize(), problem);
            if (next != nullptr) useMainOutputOnly (*next);
            if (next == nullptr || ! engine.canHost (*next))
            {
                if (problem.isEmpty()) problem = "it needs " + juce::String (next->getTotalNumOutputChannels()) + " output channels";
                error = "could not load " + d.name + ": " + problem;
                juce::Logger::writeToLog ("Instrument " + error);
                return false;
            }
            if (state != nullptr)
            {
                next->setStateInformation (state->getData(), (int) state->getSize());
                result.strikeAsPressure = waitsForPressure (*next, *state);
            }

            juce::Logger::writeToLog ("Instrument: " + d.name + " " + d.version + " (" + d.pluginFormatName + "), loaded in "
                                      + juce::String (juce::Time::getMillisecondCounter() - started) + " ms, "
                                      + juce::String (next->getLatencySamples()) + " samples latency");
            result.plugin = std::move (next);
            result.id = id;
            return true;
        }
        error = "instrument not found: " + id;
        juce::Logger::writeToLog ("Instrument problem: " + error);
        return false;
    }

    // replacement: becomes the slot's sound; without it, the slot's own sound is used.
    void activate (int slot, Loaded* replacement)
    {
        editor.reset();
        auto& target = slots[(size_t) slot];
        const auto& next = replacement != nullptr ? *replacement : target;
        engine.setInstrument (next.plugin.get(), next.strikeAsPressure); // returns once the audio thread has let go
        if (replacement != nullptr) std::swap (target, *replacement);
        active = slot;
        if (slot != 0) slots[0] = {};
    }

    void unload()
    {
        editor.reset();
        engine.setInstrument (nullptr);
        slots = {};
    }

    AudioEngine& engine;
    juce::File cache, pedal;
    juce::AudioPluginFormatManager formats;
    juce::KnownPluginList known;
    juce::Array<juce::PluginDescription> instruments;
    // shortcut: every rig stays in memory so switching is instant; load on demand if nine big pianos fill the RAM
    std::array<Loaded, 10> slots;
    int active = 0;
    std::unique_ptr<EditorWindow> editor;
    juce::String error;
    juce::StringArray failures;
};
