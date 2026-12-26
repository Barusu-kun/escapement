#pragma once
#include <juce_core/juce_core.h>
#include <optional>

// One saved sound: readable JSON plus the plugin's own state in a file beside it.
struct Rig
{
    juce::String name, instrument, pianoVoice; // pianoVoice: "bank MSB/bank LSB/program", empty if not linked
    float trimDb = 0;
    double contrast = 1.0;
    int slot = 0;                              // only used by the "last" file: the rig it came from
    juce::MemoryBlock state;
};

class RigStore
{
public:
    static constexpr int numRigs = 9;

    explicit RigStore (juce::File f) : folder (std::move (f)) {}

    static juce::String fileName (int slot) { return "rig-" + juce::String (slot); }

    // Name, trim and links only; the sound itself is left alone.
    bool saveInfo (const juce::String& file, const Rig& r) const
    {
        auto* o = new juce::DynamicObject();
        const juce::var json (o);
        o->setProperty ("name", r.name);
        o->setProperty ("instrument", r.instrument);
        o->setProperty ("trimDb", r.trimDb);
        o->setProperty ("extraContrast", r.contrast);
        o->setProperty ("pianoVoice", r.pianoVoice);
        if (r.slot > 0) o->setProperty ("rig", r.slot);
        folder.createDirectory();
        return path (file, ".json").replaceWithText (juce::JSON::toString (json));
    }

    // What was there before stays in "<file>.previous.*".
    bool save (const juce::String& file, const Rig& r) const
    {
        for (auto* ext : { ".state", ".json" })
            if (path (file, ext).existsAsFile() && ! path (file, ext).copyFileTo (path (file + ".previous", ext))) return false;
        folder.createDirectory();
        return path (file, ".state").replaceWithData (r.state.getData(), r.state.getSize()) && saveInfo (file, r);
    }

    // The rig's files become its previous version, so it can come back.
    bool remove (const juce::String& file) const
    {
        return path (file, ".state").moveFileTo (path (file + ".previous", ".state"))
            && path (file, ".json").moveFileTo (path (file + ".previous", ".json"));
    }

    bool hasPrevious (const juce::String& file) const { return path (file + ".previous", ".json").existsAsFile() && path (file + ".previous", ".state").existsAsFile(); }

    // Exchanges a rig with its previous version. Refuses a previous version that cannot be read.
    bool swapWithPrevious (const juce::String& file) const
    {
        if (! load (file + ".previous", true)) return false;
        auto ok = true;
        for (auto* ext : { ".state", ".json" })
        {
            const auto now = path (file, ext), before = path (file + ".previous", ext), aside = path (file + ".swap", ext);
            const auto had = now.existsAsFile();
            if (had) ok &= now.moveFileTo (aside);
            ok &= before.moveFileTo (now);
            if (had) ok &= aside.moveFileTo (before);
        }
        return ok;
    }

    // Nothing if it does not exist or cannot be read. withState: also needs the sound file.
    std::optional<Rig> load (const juce::String& file, bool withState) const
    {
        if (! path (file, ".json").existsAsFile()) return {};
        const auto json = juce::JSON::parse (path (file, ".json"));
        Rig r;
        r.instrument = json["instrument"].toString();
        if (! json.isObject() || (withState && r.instrument.isNotEmpty() && ! path (file, ".state").loadFileAsData (r.state)))
        {
            juce::Logger::writeToLog ("Could not read " + path (file, ".json").getFullPathName() + " or its .state file");
            return {};
        }
        r.name = json["name"].toString();
        r.pianoVoice = json["pianoVoice"].toString();
        r.trimDb = juce::jlimit (-24.0f, 12.0f, (float) json.getProperty ("trimDb", 0.0));
        r.contrast = json.getProperty ("extraContrast", 1.0);
        r.slot = juce::jlimit (0, numRigs, (int) json.getProperty ("rig", 0));
        return r;
    }

private:
    juce::File path (const juce::String& file, const char* ext) const { return folder.getChildFile (file + ext); }
    juce::File folder;
};
