#pragma once
#include "AudioOutput.h"
#include "MidiRouter.h"
#include "PatchProfiler.h"
#include "PluginHost.h"
#include "Rigs.h"
#include "SoundLibrary.h"

// Everything the rig does, without a window. Message thread only.
class RigController
{
public:
    explicit RigController (juce::File folder) : dataFolder (std::move (folder)) { loadSettings(); }

    ~RigController()
    {
        juce::Logger::writeToLog ("Readout: " + audio.readout());
        saveSettings();
        // One failed load does not forget the last sound.
        if (soundsLoaded && (host.loaded() != nullptr || host.lastError().isEmpty()))
            if (! store.save ("last", currentRig())) juce::Logger::writeToLog ("The last sound could not be saved");
    }

    void openDevices()
    {
        midi.poll();
        audio.poll();
    }

    void loadSounds()
    {
        host.scan (pluginFolders);
        scanLibrary();
        for (int n = 1; n <= RigStore::numRigs; ++n) rigs[(size_t) n] = store.load (RigStore::fileName (n), false);
        // Whatever was playing last, edits included. First run: go straight to a real instrument.
        if (const auto last = store.load ("last", true))
        {
            const auto slot = last->instrument.isNotEmpty() && rigs[(size_t) last->slot] ? last->slot : 0;
            if (host.load (last->instrument, &last->state, slot)) usePatchSettings (*last);
            if (slot == 0) chosenName = last->name;
        }
        else host.load (settingsFound ? savedInstrument : host.firstId());
        soundsLoaded = true;
    }

    // Asks the player for a name; the window sets it.
    std::function<void (int)> askName;

    void panic (const char* how)
    {
        midi.panic();
        ++panics;
        juce::Logger::writeToLog (juce::String ("Panic (") + how + ")");
    }

    void changeVolume (float db)   { engine.masterDb = juce::jlimit (-60.0f, maxVolumeDb, engine.masterDb.load() + db); }
    void changeTrim (float db)     { engine.patchTrimDb = juce::jlimit (-24.0f, 12.0f, engine.patchTrimDb.load() + db); }
    void changePatchContrast (double by) { curve.setPatchOffset (curve.getPatchOffset() + by); }
    void nextCurve()               { curve.next(); logCurve(); }
    void chooseCurve (int preset)  { curve.set (preset); logCurve(); }

    void playInstrument (const juce::String& id)
    {
        keepRigSettings();
        if (! host.load (id)) return;
        usePatchSettings ({});
        setChosen (-1, {});
    }

    // Plays a sound from the library. One that is not prepared yet plays as soon as it is.
    void chooseSound (int i)
    {
        waitingSound = -1;
        if (! juce::isPositiveAndBelow (i, library.sounds.size())) return;
        const auto& s = library.sounds[(size_t) i];
        if (library.needsPreparing (s))
        {
            if (library.hasFailed (s) || ! startPreparing (i)) { say (s.name + " could not be prepared. Settings, Instruments can open its own window"); return; }
            waitingSound = i;
            return;
        }
        const auto state = library.state (s);
        if (! state) { say (s.name + " cannot be read"); return; }
        keepRigSettings();
        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (! host.play (s.instrument, *state)) return;
        usePatchSettings ({});
        setChosen (i, s.name);
        juce::Logger::writeToLog ("Sound: " + s.group + ", " + s.name + " in " + juce::String (juce::Time::getMillisecondCounterHiRes() - started, 1) + " ms");
    }

    // The library sound being played, or -1 if it is a rig or something else.
    int playingSound() const { return host.activeSlot() == 0 ? chosenSound : -1; }

    void rescan()
    {
        host.scan (pluginFolders);
        scanLibrary();
        say (juce::String (host.count()) + " instruments found");
    }

    void addFolder (const juce::File& folder)
    {
        pluginFolders.addIfNotAlreadyThere (folder.getFullPathName(), true);
        rescan();
    }

    void removeFolder (const juce::String& folder)
    {
        pluginFolders.removeString (folder, true);
        rescan();
    }

    // The sound keeps playing if it was this rig's.
    void removeRig (int n)
    {
        if (! rigs[(size_t) n]) return;
        if (! store.remove (RigStore::fileName (n))) { say ("Rig " + juce::String (n) + " could not be removed"); return; }
        if (n == host.activeSlot()) host.moveToSlot (0); else host.drop (n);
        juce::Logger::writeToLog ("Removed rig " + juce::String (n) + ": " + rigs[(size_t) n]->name);
        rigs[(size_t) n].reset();
        say ("Rig " + juce::String (n) + " removed. Settings, Rigs can bring it back");
    }

    bool hasPreviousRig (int n) const { return store.hasPrevious (RigStore::fileName (n)); }

    // Exchanges a rig with the version it had before the last save or removal.
    void restoreRig (int n)
    {
        const auto file = RigStore::fileName (n);
        auto full = store.swapWithPrevious (file) ? store.load (file, true) : std::nullopt;
        if (! full) { say ("The previous rig " + juce::String (n) + " cannot be read"); return; }

        for (auto& other : rigs) // one voice, one rig
            if (other && &other != &rigs[(size_t) n] && other->pianoVoice == full->pianoVoice) full->pianoVoice = {};
        const auto state = std::exchange (full->state, {});
        rigs[(size_t) n] = full;
        saveRigInfo (n);
        if (n == host.activeSlot()) { if (host.load (full->instrument, &state, n)) usePatchSettings (*full); }
        else { host.drop (n); preloadTried[(size_t) n] = false; }
        say ("Rig " + juce::String (n) + " is now " + full->name);
        juce::Logger::writeToLog (notice);
    }

    void unlinkVoice (int n)
    {
        if (! rigs[(size_t) n]) return;
        rigs[(size_t) n]->pianoVoice = {};
        saveRigInfo (n);
    }

    // Volume, touch contrast, output and buffer. Rigs, folders and the measured touch stay.
    void resetSettings()
    {
        engine.masterDb = -6.0f;
        curve.setExponent (1.0);
        curve.setContrast (1.0);
        chooseCurve (curve.hasTouch() ? VelocityCurve::myTouch : VelocityCurve::linear);
        audio.choose ({}, 128);
        say ("Audio and touch settings are back to their defaults");
    }

    void saveSettings() const
    {
        auto* o = new juce::DynamicObject();
        const juce::var json (o);
        o->setProperty ("output", audio.getManualChoice());
        o->setProperty ("buffer", audio.getRequestedBuffer());
        o->setProperty ("window", windowState);
        o->setProperty ("alwaysOnTop", alwaysOnTop);
        o->setProperty ("volumeDb", engine.masterDb.load());
        o->setProperty ("velocityCurve", VelocityCurve::name (curve.getPreset()));
        o->setProperty ("customExponent", curve.getExponent());
        o->setProperty ("touchSoft", curve.getTouch().quiet);
        o->setProperty ("touchMedium", curve.getTouch().medium);
        o->setProperty ("touchLoud", curve.getTouch().loud);
        o->setProperty ("touchContrast", curve.getContrast());
        o->setProperty ("pianoSoundOff", midi.isLocalOff());
        juce::Array<juce::var> folders;
        for (auto& f : pluginFolders) folders.add (f);
        o->setProperty ("pluginFolders", folders);
        dataFolder.createDirectory();
        if (! dataFolder.getChildFile ("settings.json").replaceWithText (juce::JSON::toString (json)))
            juce::Logger::writeToLog ("Settings could not be saved");
    }

    // The rig's name, or the instrument's if it is in no rig.
    juce::String soundName() const
    {
        const auto& r = rigs[(size_t) host.activeSlot()];
        return r ? r->name : chosenName.isNotEmpty() ? chosenName : host.nameWithPatch();
    }

    void changeContrast (double by)
    {
        if (curve.getPreset() == VelocityCurve::custom)       curve.setExponent (curve.getExponent() + by);
        else if (curve.getPreset() == VelocityCurve::myTouch) curve.setContrast (curve.getContrast() + by);
        else return;
        logCurve();
    }

    void logReadout()
    {
        juce::Logger::writeToLog ("Readout: " + audio.readout());
        engine.resetTiming();
    }

    void beginSave()
    {
        savePending = host.loaded() != nullptr;
        if (! savePending) say ("Choose a sound first (I), then save it");
    }

    void beginLink()
    {
        learnPending = host.activeSlot() > 0;
        if (! learnPending) say ("Save this sound to a rig first (S)");
    }

    void rename()
    {
        if (host.activeSlot() == 0) say ("Save this sound to a rig first (S)");
        else if (askName) askName (host.activeSlot());
    }

    void setName (int n, const juce::String& text)
    {
        if (text.trim().isEmpty() || ! rigs[(size_t) n]) return;
        rigs[(size_t) n]->name = text.trim();
        saveRigInfo (n);
    }

    // True if something was waiting.
    bool cancelPending()
    {
        const auto save = std::exchange (savePending, false), learn = std::exchange (learnPending, false);
        return save || learn;
    }

    // Plays rig n, or saves to it after beginSave().
    void pressRig (int n)
    {
        const auto save = savePending;
        cancelPending();
        if (save) saveRig (n); else selectRig (n);
    }

    // What the player should read now, or nothing.
    juce::String prompt() const
    {
        return savePending  ? juce::String ("Save to which rig? Press 1 to 9. A used one is replaced. Esc cancels")
             : learnPending ? juce::String ("Now choose the voice on the piano that should call this rig. Esc cancels")
             : juce::Time::getMillisecondCounter() < noticeUntil ? notice : juce::String();
    }

    // Ten times a second.
    void tick()
    {
        const auto peak = engine.outputPeak.exchange (0.0f);
        const auto limited = engine.limiterSinceRead.exchange (1.0f);
        if (profiler.collect (newReport)) finishReport();
        shownPeak = juce::jmax (peak, shownPeak * 0.7f);

        // Logged at least 80 ms later so the level includes the sound those events made, even when ticks bunch up after a stall.
        const auto now = juce::Time::getMillisecondCounter();
        levelPeak = juce::jmax (levelPeak, peak);
        levelLimited = juce::jmin (levelLimited, limited);
        if (logLevel && now - levelSince >= 80)
        {
            logLevel = false;
            juce::Logger::writeToLog ("  sound sent: " + juce::String (juce::Decibels::gainToDecibels (levelPeak), 1) + " dB"
                                      + (levelLimited < 1.0f ? ", limiter " + juce::String (juce::Decibels::gainToDecibels (levelLimited), 1) + " dB" : "")
                                      + (std::exchange (noteWaiting, false) && levelPeak < 0.0001f ? "  << SILENT NOTE, " + host.name() + ", " + audio.readout() : ""));
        }

        for (MidiRouter::Event e; midi.received.pop (e);)
        {
            const auto [status, data1, data2] = e.midi;
            const auto type = status & 0xf0;
            if (type == 0x90 && data2 > 0)
            {
                ++notesReceived;
                noteWaiting = true;
                if (sweep.add (data2)) finishSweep();
            }
            if (type == 0xb0 && data1 == 64) { lastPedal = data2; seenPedal.setBit (data2); }
            if (type == 0xb0 && data1 == 0)  bankMsb = data2;
            if (type == 0xb0 && data1 == 32) bankLsb = data2;
            if (type == 0xc0) pianoVoiceChosen (juce::String (bankMsb) + "/" + juce::String (bankLsb) + "/" + juce::String (data1));
            if (! std::exchange (logLevel, true))
            {
                levelSince = now;
                levelPeak = 0.0f;
                levelLimited = 1.0f;
            }
            juce::Logger::writeToLog ("MIDI " + juce::Time (e.timeMs).formatted ("%H:%M:%S.")
                                      + juce::String (e.timeMs % 1000).paddedLeft ('0', 3) + "  "
                                      + juce::String::toHexString (e.midi.status) + " " + juce::String (data1) + " " + juce::String (data2)
                                      + (type == 0x90 && data2 > 0 ? " -> " + juce::String (e.played) : "")
                                      + (e.size > 3 ? "  (" + juce::String (e.size) + " bytes)" : ""));
        }
        if (notesReceived != std::exchange (notesSeen, notesReceived)) lastNoteAt = now;
        if (++ticks % 10 == 0) { midi.poll(); audio.poll(); }
        if (ticks > 10) preloadNextRig();
        prepareSounds();
    }

    // Measures a private copy of the current sound; the result arrives in report.
    void measure()
    {
        if (profiler.isBusy()) return;
        if (host.loaded() == nullptr) { say ("Choose a sound first (I)"); return; }
        if (auto copy = host.createCopy())
        {
            juce::Logger::writeToLog ("Measuring dynamics: " + soundName());
            profiler.start (std::move (copy), soundName(), engine.getSampleRate(), host.strikeAsPressure());
        }
    }

    juce::String curveText() const
    {
        const auto touch = curve.getTouch();
        return juce::String (VelocityCurve::name (curve.getPreset()))
             + (curve.getPreset() == VelocityCurve::custom ? "  (exponent " + juce::String (curve.getExponent(), 1) + ": Left = louder, Right = quieter)" : "")
             + (curve.getPreset() == VelocityCurve::myTouch ? "  (soft " + juce::String (touch.quiet) + ", medium " + juce::String (touch.medium) + ", loud " + juce::String (touch.loud) + ")  contrast " + juce::String (curve.getContrast(), 1) : "")
             + (curve.hasTouch() ? "" : "  - press V to measure your touch") + sweepNote;
    }

    bool hasHalfPedal() const
    {
        for (int v = 1; v < 127; ++v) if (seenPedal[v]) return true;
        return false;
    }

    void pianoVoiceChosen (const juce::String& voice)
    {
        if (std::exchange (learnPending, false))
        {
            const auto target = host.activeSlot();
            juce::String movedFrom;
            for (int n = 1; n <= RigStore::numRigs; ++n)
                if (auto& r = rigs[(size_t) n]; r && (n == target || r->pianoVoice == voice))
                {
                    if (n != target) movedFrom = ", no longer rig " + juce::String (n);
                    r->pianoVoice = n == target ? voice : juce::String(); // one voice, one rig
                    saveRigInfo (n);
                }
            say ("Piano voice " + voice + " now calls rig " + juce::String (target) + movedFrom);
            juce::Logger::writeToLog (notice);
            return;
        }
        for (int n = 1; n <= RigStore::numRigs; ++n)
            if (rigs[(size_t) n] && rigs[(size_t) n]->pianoVoice == voice) { selectRig (n); return; }
        say ("Piano voice " + voice + " is not linked to a rig (M links it)");
    }

    // Destroyed bottom-up: the plugin first, then MIDI cleanup, the device and the engine.
    const juce::File dataFolder;
    AudioEngine engine;
    VelocityCurve curve;
    AudioOutput audio { engine };
    MidiRouter midi { engine, curve };
    PluginHost host { engine, dataFolder };
    SoundLibrary library { dataFolder.getChildFile ("sounds") };
    juce::File helperProgram;    // this program; without it, sounds that need preparing cannot be played
    std::vector<int> toPrepare;  // sounds the player is looking at
    int libraryVersion = 0, waitingSound = -1, preparingSound = -1, preparedCount = 0;
    std::array<std::optional<Rig>, RigStore::numRigs + 1> rigs; // without their sound; [0] stays empty
    PatchProfiler profiler;
    VelocitySweep sweep;
    VelocityReport report;
    juce::String previousSummary;
    juce::StringArray pluginFolders;
    juce::String windowState; // size and place, kept for the window
    bool alwaysOnTop = false;
    bool savePending = false, learnPending = false;
    juce::BigInteger seenPedal;
    int lastPedal = -1, notesReceived = 0, panics = 0;
    float shownPeak = 0;

private:
    void say (const juce::String& text) { notice = text; noticeUntil = juce::Time::getMillisecondCounter() + 5000; }

    void scanLibrary()
    {
        helper.stop();
        waitingSound = preparingSound = -1;
        toPrepare.clear();
        library.scan (host);
        setChosen (-1, chosenName);
        ++libraryVersion;
    }

    void setChosen (int i, const juce::String& name) { chosenSound = i; chosenName = name; }

    bool startPreparing (int i)
    {
        if (i == preparingSound) return true;
        const auto& s = library.sounds[(size_t) i];
        preparingSound = -1;
        if (helperProgram == juce::File() || ! helper.start (helperProgram, s.plugin, s.file, library.prepared (s))) return false;
        preparingSound = i;
        prepareStarted = juce::Time::getMillisecondCounter();
        return true;
    }

    // One at a time. Nothing new starts while the player is playing, unless they are waiting for it.
    void prepareSounds()
    {
        if (preparingSound >= 0)
        {
            if (helper.isRunning()) return;
            const auto i = std::exchange (preparingSound, -1);
            const auto& s = library.sounds[(size_t) i];
            const auto ok = ! library.needsPreparing (s);
            if (! ok) library.setFailed (s);
            ++preparedCount;
            juce::Logger::writeToLog ((ok ? "Prepared " : "Could not prepare ") + s.group + ", " + s.name + " in " + juce::String (juce::Time::getMillisecondCounter() - prepareStarted) + " ms");
            if (i == waitingSound) chooseSound (i);
        }
        if (helperProgram == juce::File() || (notesReceived > 0 && juce::Time::getMillisecondCounter() - lastNoteAt < 5000)) return;
        for (auto i : toPrepare)
            if (juce::isPositiveAndBelow (i, library.sounds.size()) && library.needsPreparing (library.sounds[(size_t) i]) && ! library.hasFailed (library.sounds[(size_t) i]))
            {
                if (! startPreparing (i)) library.setFailed (library.sounds[(size_t) i]);
                return;
            }
    }

    void usePatchSettings (const Rig& r)
    {
        engine.patchTrimDb = r.trimDb;
        curve.setPatchOffset (r.contrast);
    }

    // Trim and contrast changes stay with a rig while the program runs, like changes inside the instrument.
    void keepRigSettings()
    {
        if (auto& r = rigs[(size_t) host.activeSlot()])
        {
            r->trimDb = engine.patchTrimDb;
            r->contrast = curve.getPatchOffset();
        }
    }

    Rig currentRig() const
    {
        Rig r;
        r.slot = host.activeSlot();
        r.name = soundName();
        r.instrument = host.id();
        r.trimDb = engine.patchTrimDb;
        r.contrast = curve.getPatchOffset();
        r.state = host.getState();
        return r;
    }

    void selectRig (int n)
    {
        auto& r = rigs[(size_t) n];
        if (! r) { say ("Rig " + juce::String (n) + " is empty. S then " + juce::String (n) + " saves the current sound there"); return; }
        if (n == host.activeSlot()) return;

        waitingSound = -1;
        keepRigSettings();
        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (host.isLoaded (n)) host.select (n);
        else
        {
            const auto full = store.load (RigStore::fileName (n), true);
            if (! full) { say ("The sound file of rig " + juce::String (n) + " cannot be read"); return; }
            if (! host.load (full->instrument, &full->state, n)) return; // the error is on the Instrument line
        }
        usePatchSettings (*r);
        juce::Logger::writeToLog ("Rig " + juce::String (n) + " (" + r->name + ") in " + juce::String (juce::Time::getMillisecondCounterHiRes() - started, 1) + " ms");
    }

    void saveRig (int n)
    {
        auto rig = currentRig();
        const auto from = std::exchange (rig.slot, 0);
        const auto isNew = ! rigs[(size_t) n];
        rig.pianoVoice = isNew ? juce::String() : rigs[(size_t) n]->pianoVoice;
        if (rig.state.isEmpty() || ! store.save (RigStore::fileName (n), rig)) { say ("NOT saved: rig " + juce::String (n) + " could not be written"); juce::Logger::writeToLog (notice); return; }

        // From another rig: that one keeps its own sound, so this one gets a second copy.
        if (from == 0 || from == n) host.moveToSlot (n);
        else if (! host.load (rig.instrument, &rig.state, n)) return;
        rig.state.reset();
        rigs[(size_t) n] = rig;
        say ("Saved as rig " + juce::String (n));
        juce::Logger::writeToLog ("Saved rig " + juce::String (n) + ": " + rig.name);
        if ((isNew || from != n) && askName) askName (n);
    }

    // Writes the name and the link; trim and contrast stay as last saved with S.
    void saveRigInfo (int n)
    {
        auto onDisk = store.load (RigStore::fileName (n), false);
        if (onDisk)
        {
            onDisk->name = rigs[(size_t) n]->name;
            onDisk->pianoVoice = rigs[(size_t) n]->pianoVoice;
        }
        if (! onDisk || ! store.saveInfo (RigStore::fileName (n), *onDisk)) say ("Rig " + juce::String (n) + " could not be updated");
    }

    // One per tick, so the window stays usable. The sound being played is never touched.
    void preloadNextRig()
    {
        for (int n = 1; n <= RigStore::numRigs; ++n)
        {
            if (! rigs[(size_t) n] || host.isLoaded (n) || preloadTried[(size_t) n]) continue;
            preloadTried[(size_t) n] = true;
            if (const auto full = store.load (RigStore::fileName (n), true)) host.preload (n, full->instrument, full->state);
            return;
        }
    }

    void logCurve()
    {
        sweepNote.clear();
        juce::Logger::writeToLog ("Velocity curve: " + curveText());
    }

    void finishReport()
    {
        previousSummary = report.name.isEmpty() ? juce::String() : report.summary();
        report = newReport;
        juce::Logger::writeToLog ("Dynamics of " + report.summary() + "\n" + report.table() + "\n  " + report.findings.joinIntoString ("; ")
                                  + (report.overlapping ? "; notes overlapped, treat as approximate" : ""));
    }

    void finishSweep()
    {
        juce::Logger::writeToLog ("Velocity test: " + sweep.describe());
        if (curve.setTouch (sweep.result()))
        {
            curve.set (VelocityCurve::myTouch);
            logCurve();
            sweepNote = "  - C tries the others";
            saveSettings();
        }
        else
        {
            sweepNote = "  - test unclear: the three levels were too close, press V to retry";
        }
    }

    void loadSettings()
    {
        const auto file = dataFolder.getChildFile ("settings.json");
        const auto json = juce::JSON::parse (file);
        settingsFound = json.isObject();
        if (! settingsFound)
        {
            if (file.existsAsFile()) file.copyFileTo (file.withFileExtension ("broken.json")); // never overwrite a hand edit
            return;
        }
        savedInstrument = json["instrument"].toString();
        audio.restore (json["output"].toString(), json.getProperty ("buffer", 128));
        windowState = json["window"].toString();
        alwaysOnTop = json["alwaysOnTop"];
        engine.masterDb = juce::jlimit (-60.0f, maxVolumeDb, (float) json.getProperty ("volumeDb", -6.0));
        curve.setExponent (json.getProperty ("customExponent", 1.0));
        curve.setContrast (json.getProperty ("touchContrast", 1.0));
        curve.setTouch ({ json["touchSoft"], json["touchMedium"], json["touchLoud"] });
        for (int p = 0; p < VelocityCurve::numPresets; ++p)
            if (json["velocityCurve"].toString() == VelocityCurve::name (p)) curve.set (p);
        if (const auto* folders = json["pluginFolders"].getArray())
            for (auto& f : *folders)
                if (juce::File::isAbsolutePath (f.toString())) pluginFolders.add (f.toString());
        if (json["pianoSoundOff"]) midi.setLocalOff (true);
    }


    static constexpr float maxVolumeDb = 12.0f; // the limiter still caps the output at -1 dBFS
    RigStore store { dataFolder.getChildFile ("rigs") };
    VelocityReport newReport;
    std::array<bool, RigStore::numRigs + 1> preloadTried {};
    juce::String savedInstrument, sweepNote, notice;
    SoundHelper helper;
    int chosenSound = -1, notesSeen = 0;
    juce::String chosenName; // of the sound that is in no rig
    juce::uint32 lastNoteAt = 0, prepareStarted = 0;
    juce::uint32 noticeUntil = 0, levelSince = 0;
    bool settingsFound = false, soundsLoaded = false, logLevel = false, noteWaiting = false;
    int bankMsb = 0, bankLsb = 0, ticks = 0;
    float levelPeak = 0, levelLimited = 1.0f;
};
