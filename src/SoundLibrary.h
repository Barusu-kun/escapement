#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginHost.h"
#include "SoundHelper.h"
#include <algorithm>
#include <optional>
#include <set>

// One sound the player can choose without opening the instrument's own window.
struct Sound
{
    enum class Kind { plain, surge, kontakt };
    juce::String name, group, author, instrument, plugin; // instrument: its id. plugin: its file
    juce::File file;
    Kind kind = Kind::plain;
};

// Every sound of every installed instrument, sorted by group. Message thread only.
class SoundLibrary
{
public:
    explicit SoundLibrary (juce::File cacheFolder) : cache (std::move (cacheFolder)) {}

    void scan (const PluginHost& host)
    {
        sounds.clear();
        failed.clear();
        std::vector<Sound> surge, plain;
        for (int i = 0; i < host.count(); ++i)
        {
            Sound s;
            s.instrument = host.instrumentId (i);
            s.plugin = host.instrumentFile (i);
            const auto name = host.instrumentNames()[i];
            const auto before = sounds.size() + surge.size();
            if (name.startsWith ("Kontakt"))       addKontakt (s);
            else if (name.startsWith ("Surge XT")) addSurge (s, surge);
            if (sounds.size() + surge.size() > before) continue;
            s.name = name;
            s.group = "Other instruments";
            plain.push_back (s);
        }
        const auto inOrder = [] (const Sound& a, const Sound& b)
        {
            const auto g = a.group.compareNatural (b.group);
            return g != 0 ? g < 0 : a.name.compareNatural (b.name) < 0;
        };
        for (auto* list : { &sounds, &surge, &plain }) std::sort (list->begin(), list->end(), inOrder);
        for (auto* list : { &surge, &plain }) sounds.insert (sounds.end(), list->begin(), list->end());
        juce::Logger::writeToLog ("Sounds found: " + juce::String ((int) sounds.size()));
    }

    // What the instrument needs to play it, or nothing if it is not ready. A plain instrument needs nothing: an empty block.
    std::optional<juce::MemoryBlock> state (const Sound& s) const
    {
        juce::MemoryBlock data;
        if (s.kind == Sound::Kind::plain) return data;
        if (s.kind == Sound::Kind::surge) return surgeState (s.file);
        if (! prepared (s).loadFileAsData (data) || data.isEmpty()) return {};
        return data;
    }

    // Kontakt sounds are prepared once; a changed sound file is prepared again.
    juce::File prepared (const Sound& s) const
    {
        const auto key = s.file.getFullPathName() + "|" + juce::String (s.file.getLastModificationTime().toMilliseconds());
        return cache.getChildFile (juce::String::toHexString (key.hashCode64()) + ".state");
    }

    bool needsPreparing (const Sound& s) const { return s.kind == Sound::Kind::kontakt && ! prepared (s).existsAsFile(); }
    bool hasFailed (const Sound& s) const      { return failed.count (s.file.getFullPathName()) > 0; }
    void setFailed (const Sound& s)            { failed.insert (s.file.getFullPathName()); }

    std::vector<Sound> sounds;

private:
    void addKontakt (Sound s)
    {
        s.kind = Sound::Kind::kontakt;
        for (auto& [name, folder] : installedLibraries())
        {
            // Kontakt's own folder holds several libraries, beside templates and tools that are not sounds.
            const auto own = name.startsWith ("Kontakt");
            const auto root = own ? juce::File (folder).getChildFile ("Content/Presets") : juce::File (folder);
            if (! root.isDirectory()) continue;
            for (auto& entry : juce::RangedDirectoryIterator (root, true, "*.nki;*.nkm"))
            {
                s.file = entry.getFile();
                const auto inside = s.file.getRelativePathFrom (root);
                s.name = s.file.getFileNameWithoutExtension();
                s.group = own ? inside.upToFirstOccurrenceOf ("\\", false, false) : name;
                // Multis are ready-made chords and phrases, kept apart from the plain instruments.
                if (s.file.hasFileExtension ("nkm")) s.group << ", " << s.file.getParentDirectory().getFileName().toLowerCase();
                sounds.push_back (s);
            }
        }
    }

    static void addSurge (Sound s, std::vector<Sound>& list)
    {
        s.kind = Sound::Kind::surge;
        const auto add = [&] (const juce::File& root, bool byAuthor)
        {
            if (! root.isDirectory()) return;
            for (auto& entry : juce::RangedDirectoryIterator (root, true, "*.fxp"))
            {
                s.file = entry.getFile();
                auto parts = juce::StringArray::fromTokens (s.file.getRelativePathFrom (root), "\\", {});
                parts.remove (parts.size() - 1);
                s.author = byAuthor && ! parts.isEmpty() ? parts[0] : juce::String();
                if (byAuthor) parts.remove (0);
                s.name = s.file.getFileNameWithoutExtension();
                auto type = parts.isEmpty() ? juce::String ("other") : parts[0].toLowerCase();
                if (type == "vocoder" || type == "audio in") continue; // silent without a microphone
                if (type == "bass") type = "basses";
                if (type == "voices") type = "vox";
                s.group = "Surge " + type;
                list.push_back (s);
            }
        };
        const auto shared = juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory).getChildFile ("Surge XT");
        add (shared.getChildFile ("patches_factory"), false);
        add (shared.getChildFile ("patches_3rdparty"), true);
        add (juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Surge XT/Patches"), false);
    }

    // A Surge sound file is a standard 60-byte preset header, then exactly what the plugin saves as its state.
    static std::optional<juce::MemoryBlock> surgeState (const juce::File& file)
    {
        juce::MemoryBlock data;
        if (! file.loadFileAsData (data) || data.getSize() <= 64) return {};
        const auto* d = static_cast<const char*> (data.getData());
        const auto size = (size_t) juce::ByteOrder::bigEndianInt (d + 56);
        if (std::memcmp (d, "CcnK", 4) != 0 || std::memcmp (d + 8, "FPCh", 4) != 0 || std::memcmp (d + 60, "sub3", 4) != 0 || size > data.getSize() - 60) return {};
        juce::XmlElement xml ("VST3PluginState");
        xml.createNewChildElement ("IComponent")->addTextElement (juce::MemoryBlock (d + 60, size).toBase64Encoding());
        juce::MemoryBlock result;
        juce::AudioProcessor::copyXmlToBinary (xml, result);
        return result;
    }

    juce::File cache;
    std::set<juce::String> failed; // until the next scan
};
