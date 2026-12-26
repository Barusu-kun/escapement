#pragma once
#include "Rows.h"

// "Start with Windows" for the current user.
struct Autostart
{
    static juce::String key (const juce::String& name) { return "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run\\" + name; }
    static juce::String command() { return juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName().quoted(); }
    static bool isOn (const juce::String& name = "Escapement") { return juce::WindowsRegistry::getValue (key (name)) == command(); }
    static bool set (bool on, const juce::String& name = "Escapement")
    {
        if (on) return juce::WindowsRegistry::setValue (key (name), command());
        juce::WindowsRegistry::deleteValue (key (name));
        return ! juce::WindowsRegistry::valueExists (key (name));
    }
};

// Every setting and reading, by subject.
class SettingsView final : public juce::Component
{
public:
    struct Section
    {
        juce::String name;
        std::function<std::vector<Row>()> rows;
        std::function<juce::String()> shape; // when this changes, the rows are made again
    };

    std::function<void()> lookChanged, windowChanged;

    SettingsView (RigController& c, ThemeFile& f) : rig (c), themeFile (f)
    {
        sections = { { "Audio", [this] { return audioRows(); }, {} },
                     { "Piano", [this] { return pianoRows(); }, {} },
                     { "Instruments", [this] { return instrumentRows(); }, [this] { return rig.pluginFolders.joinIntoString ("|") + "#" + juce::String (rig.host.skippedFiles().size()); } },
                     { "Rigs", [this] { return rigRows(); }, [this] { return rigShape(); } },
                     { "Appearance", [this] { return lookRows(); }, {} },
                     { "General", [this] { return generalRows(); }, {} },
                     { "Shortcuts", [] { return shortcutRows(); }, {} },
                     { "About", [] { return aboutRows(); }, {} } };
        for (int i = 0; i < (int) sections.size(); ++i)
        {
            auto* b = names.add (new SectionButton (sections[(size_t) i].name));
            b->onClick = [this, i] { open (i); };
            addAndMakeVisible (b);
        }
        page.onChange = [this] { rig.saveSettings(); refresh(); };
        scroller.setViewedComponent (&page, false);
        scroller.setScrollBarsShown (true, false);
        scroller.setScrollBarThickness (8);
        scroller.setWantsKeyboardFocus (false);
        addAndMakeVisible (scroller);
        open (0);
    }

    const std::vector<Section>& getSections() const { return sections; }

    void open (int i)
    {
        current = i;
        for (int n = 0; n < names.size(); ++n) names[n]->setToggleState (n == i, juce::dontSendNotification);
        shape = "\n"; // never a real shape
        scroller.setViewPosition (0, 0);
        refresh();
        repaint();
    }

    void refresh()
    {
        const auto& s = sections[(size_t) current];
        if (const auto now = s.shape ? s.shape() : juce::String(); now != shape)
        {
            shape = now;
            page.setRows (s.rows());
            resized();
        }
        page.refresh();
        if (const auto now = rig.prompt(); now != prompt) { prompt = now; repaint(); }
    }

    void resized() override
    {
        const auto& t = theme();
        const auto margin = juce::roundToInt (t.margin), row = juce::roundToInt (t.rowHeight + t.gap);
        scroller.getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, t.line);
        auto area = getLocalBounds();
        auto list = area.removeFromLeft (juce::jmin (juce::roundToInt (t.rigListWidth * 0.6f), area.getWidth() / 3));
        divider = list.getRight();
        for (auto* n : names) n->setBounds (list.removeFromTop (row));
        area = area.reduced (margin);
        titleArea = area.removeFromTop (juce::roundToInt (t.rigSize * 1.4f));
        area.removeFromTop (juce::roundToInt (t.gap));
        scroller.setBounds (area.withRight (getWidth() - 4));
        const auto width = juce::jmin (area.getWidth() - margin / 2, juce::roundToInt (t.bodySize * 52));
        page.setSize (width, page.arrange (width));
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.setColour (t.line);
        g.fillRect ((float) divider, 0.0f, t.lineWidth, (float) getHeight());
        auto r = titleArea;
        g.setColour (t.text);
        g.setFont (t.getFont (t.rigSize, true));
        g.drawText (sections[(size_t) current].name, r.removeFromLeft (juce::roundToInt (t.bodySize * 10)), juce::Justification::centredLeft);
        g.setColour (t.accent);
        g.setFont (t.getFont (t.bodySize, true));
        g.drawFittedText (prompt, r, juce::Justification::centredLeft, 1, 0.7f);
    }

private:
    struct SectionButton final : juce::Button
    {
        explicit SectionButton (const juce::String& label) : Button (label) { setMouseClickGrabsKeyboardFocus (false); }

        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            const auto& t = theme();
            const auto on = getToggleState(), focused = hasKeyboardFocus (false);
            if (on || over) g.fillAll (t.surface);
            g.setColour (on || over || focused ? t.text : t.textMuted);
            g.setFont (t.getFont (t.bodySize, on));
            g.drawText (getName(), getLocalBounds().withTrimmedLeft (juce::roundToInt (t.margin)), juce::Justification::centredLeft);
            if (focused) g.drawRect (getLocalBounds().reduced (2), 1);
        }
    };

    static juce::StringArray onOff() { return { "On", "Off" }; }

    std::vector<Row> audioRows()
    {
        const auto device = [this] { return rig.audio.current(); };
        return {
            { .label = "Output",
              .options = [this] { juce::StringArray list { "Automatic, piano first" }; list.addArray (rig.audio.outputs()); return list; },
              .chosen = [this] { return rig.audio.isManual() ? rig.audio.outputs().indexOf (rig.audio.getManualChoice()) + (rig.audio.outputs().contains (rig.audio.getManualChoice()) ? 1 : 0) : 0; },
              .choose = [this] (int i) { rig.audio.choose (i == 0 ? juce::String() : rig.audio.outputs()[i - 1], rig.audio.getRequestedBuffer()); },
              .stacked = true },
            { .label = "In use",
              .text = [this, device]
              {
                  return device() == nullptr ? "None. " + rig.audio.lastError()
                       : rig.audio.isUnevenExclusiveSkipped() ? rig.audio.label() + ". Exclusive mode came in bursts, so this is shared"
                       : rig.audio.isShared() ? rig.audio.label() + ". Shared mode, higher latency" : rig.audio.label();
              },
              .problem = [this] { return ! rig.audio.isPiano() || rig.audio.isShared(); } },
            { .label = "Format", .text = [device] { auto* d = device(); return d == nullptr ? juce::String ("-") : juce::String (d->getCurrentSampleRate() / 1000.0, 1) + " kHz, " + juce::String (d->getCurrentBitDepth()) + " bit, " + juce::String (d->getCurrentBufferSizeSamples()) + " samples"; } },
            { .label = "Latency", .text = [this] { return juce::String (rig.audio.latencyMs(), 1) + " ms, as reported by the driver"; } },
            { .label = "Buffer",
              .text = [this] { return bufferSizes().isEmpty() ? juce::String ("Set in the piano's driver. 128 samples in Low Latency mode is a good start") : juce::String(); },
              .options = [this] { return bufferSizes(); },
              .chosen = [this] { return bufferSizes().indexOf (juce::String (rig.audio.getRequestedBuffer())); },
              .choose = [this] (int i) { rig.audio.choose (rig.audio.getManualChoice(), bufferSizes()[i].getIntValue()); },
              .actions = { { "Driver settings", "P", [this] { rig.audio.openDriverPanel(); } } } },
            { .label = "Performance",
              .text = [this, device]
              {
                  const auto late = rig.engine.lateBuffers.load() + (device() != nullptr ? juce::jmax (0, device()->getXRunCount()) : 0);
                  return "CPU " + juce::String (100.0f * rig.engine.load.load(), 1) + " %, late buffers " + juce::String (late) + ", worst gap " + juce::String (rig.engine.worstGapMs.load(), 1) + " ms";
              },
              .problem = [this] { return rig.engine.lateBuffers > 0; } },
            { .label = "Limiter",
              .text = [this]
              {
                  const auto hits = rig.engine.limiterHits.load();
                  return hits == 0 ? juce::String ("Not needed so far") : "Worked " + juce::String (hits) + " times, by up to " + juce::String (juce::Decibels::gainToDecibels (rig.engine.limiterWorst.load()), 1) + " dB";
              },
              .problem = [this] { return rig.engine.limiterHits > 0; },
              .actions = { { "Reset counters", "R", [this] { rig.logReadout(); } }, { "Test tone", "T", [this] { rig.engine.playSoundCheck(); } } } } };
    }

    // Empty when the driver decides.
    juce::StringArray bufferSizes() const
    {
        juce::StringArray sizes;
        if (auto* d = rig.audio.current(); d != nullptr && d->getAvailableBufferSizes().size() > 1)
            for (auto n : { 64, 128, 256, 512 }) sizes.add (juce::String (n));
        return sizes;
    }

    std::vector<Row> pianoRows()
    {
        return {
            { .label = "Connection",
              .text = [this]
              {
                  const auto name = rig.midi.inputName();
                  return name.isEmpty() ? juce::String ("Waiting for the piano") : name + (rig.midi.isMatchedByUsb() ? ", found by USB ID" : ", found by name") + (rig.midi.hasOutput() ? "" : ", no MIDI output");
              },
              .problem = [this] { return rig.midi.inputName().isEmpty() || ! rig.midi.hasOutput(); } },
            { .label = "Its own sound", .options = [] { return onOff(); }, .chosen = [this] { return rig.midi.isLocalOff() ? 1 : 0; }, .choose = [this] (int i) { rig.midi.setLocalOff (i == 1); } },
            { .label = "Last message",
              .text = [this]
              {
                  const auto e = rig.midi.lastEvent.load();
                  return e == 0 ? juce::String ("None yet") : juce::MidiMessage ((int) (e >> 16), (int) ((e >> 8) & 127), (int) (e & 127)).getDescription()
                                                                + (((e >> 20) & 15) == 9 && (e & 127) > 0 ? ", played at " + juce::String (rig.curve.map ((int) (e & 127))) : "");
              } },
            { .label = "Keys received", .text = [this] { return juce::String (rig.notesReceived); } },
            { .label = "Pedal",
              .text = [this] { return rig.lastPedal < 0 ? juce::String ("Not pressed yet") : (rig.lastPedal >= 64 ? "Down" : "Up") + juce::String (rig.hasHalfPedal() ? ", sends half-pedal" : ", on and off only"); } },
            { .label = "Sound sent", .text = [this] { return rig.shownPeak < 0.0001f ? juce::String ("Silent") : juce::String (juce::Decibels::gainToDecibels (rig.shownPeak), 0) + " dB"; } } };
    }

    std::vector<Row> instrumentRows()
    {
        std::vector<Row> rows {
            { .label = "Instrument",
              .options = [this] { auto n = rig.host.instrumentNames(); if (n.isEmpty()) n.add ("No VST3 instruments found"); return n; },
              .chosen = [this] { for (int i = 0; i < rig.host.count(); ++i) if (rig.host.instrumentId (i) == rig.host.id()) return i; return -1; },
              .choose = [this] (int i) { if (i < rig.host.count()) rig.playInstrument (rig.host.instrumentId (i)); },
              .actions = { { "Open its own window", "", [this] { rig.host.toggleEditor(); } } },
              .stacked = true },
            { .label = "Folders", .text = [] { return juce::String ("The standard VST3 folders are always searched"); } } };
        for (auto& folder : rig.pluginFolders)
            rows.push_back ({ .text = [folder] { return folder; }, .problem = [folder] { return ! juce::File (folder).isDirectory(); }, .textEms = 32,
                              .actions = { { "Remove", "", [this, folder] { rig.removeFolder (folder); } } } });
        rows.push_back ({ .label = " ", .actions = { { "Add a folder", "", [this] { chooseFolder(); } }, { "Scan again", "", [this] { rig.rescan(); } } } });
        if (const auto skipped = rig.host.skippedFiles(); ! skipped.isEmpty())
            rows.push_back ({ .label = "Skipped", .text = [skipped] { juce::StringArray n; for (auto& f : skipped) n.add (juce::File (f).getFileName()); return n.joinIntoString (", ") + " did not open"; }, .problem = [] { return true; },
                              .actions = { { "Try again", "", [this] { rig.host.forgetSkipped(); rig.rescan(); } } } });
        return rows;
    }

    juce::String rigShape() const
    {
        juce::String s;
        for (int n = 1; n <= RigStore::numRigs; ++n)
            s << (rig.rigs[(size_t) n] ? (rig.rigs[(size_t) n]->pianoVoice.isNotEmpty() ? "v" : "r") : "-") << (rig.hasPreviousRig (n) ? "p" : "-");
        return s;
    }

    std::vector<Row> rigRows()
    {
        std::vector<Row> rows;
        for (int n = 1; n <= RigStore::numRigs; ++n)
        {
            const auto used = rig.rigs[(size_t) n].has_value();
            if (! used && ! rig.hasPreviousRig (n)) continue;
            Row row { .label = "Rig " + juce::String (n),
                      .text = [this, n]
                      {
                          const auto& r = rig.rigs[(size_t) n];
                          return ! r ? juce::String ("Removed") : r->name + (r->pianoVoice.isEmpty() ? juce::String() : ", piano voice " + r->pianoVoice);
                      } };
            if (used) row.actions.push_back ({ "Remove", "", [this, n] { rig.removeRig (n); }, true });
            if (used && rig.rigs[(size_t) n]->pianoVoice.isNotEmpty()) row.actions.push_back ({ "Unlink voice", "", [this, n] { rig.unlinkVoice (n); } });
            if (rig.hasPreviousRig (n)) row.actions.push_back ({ used ? "Previous version" : "Bring back", "", [this, n] { rig.restoreRig (n); }, used });
            rows.push_back (std::move (row));
        }
        if (rows.empty()) rows.push_back ({ .text = [] { return juce::String ("No rigs yet. On Stage, S saves the current sound"); } });
        rows.push_back ({ .label = "Files", .actions = { { "Open the rigs folder", "", [this] { reveal (rig.dataFolder.getChildFile ("rigs")); } } } });
        return rows;
    }

    std::vector<Row> lookRows()
    {
        struct Accent { const char* name; juce::uint32 colour; };
        static constexpr Accent accents[] { { "Amber", 0xffffb000 }, { "Green", 0xff5fd38d }, { "Blue", 0xff6fb1ff }, { "Red", 0xffff6b5e }, { "White", 0xfff4f4f4 } };
        static constexpr float sizes[] { 1.0f, 1.25f, 1.5f };
        const auto apply = [this] { themeFile.save(); if (lookChanged) lookChanged(); };
        return {
            { .label = "Accent",
              .options = [] { juce::StringArray n; for (auto& a : accents) n.add (a.name); return n; },
              .chosen = [] { for (int i = 0; i < (int) std::size (accents); ++i) if (theme().accent == juce::Colour (accents[i].colour)) return i; return -1; },
              .choose = [apply] (int i) { theme().accent = juce::Colour (accents[i].colour); apply(); } },
            { .label = "Size",
              .options = [] { return juce::StringArray { "Normal", "Large", "Extra large" }; },
              .chosen = [] { for (int i = 0; i < 3; ++i) if (std::abs (theme().scale - sizes[i]) < 0.01f) return i; return -1; },
              .choose = [apply] (int i) { theme().scale = sizes[i]; apply(); } },
            { .label = "Animation",
              .options = [] { return onOff(); }, .chosen = [] { return theme().fadeMs > 0 ? 0 : 1; },
              .choose = [apply] (int i) { theme().fadeMs = i == 0 ? Theme().fadeMs : 0.0f; apply(); } },
            { .label = "Theme file",
              .text = [this] { return themeFile.problem.isNotEmpty() ? themeFile.problem : juce::String ("Every colour, font and spacing. Changes show when you save it"); },
              .problem = [this] { return themeFile.problem.isNotEmpty(); },
              .actions = { { "Show the file", "", [this] { reveal (themeFile.file); } },
                           { "Default look", "", [apply] { theme() = Theme(); apply(); }, true } } } };
    }

    std::vector<Row> generalRows()
    {
        return {
            { .label = "Start with Windows", .options = [] { return onOff(); }, .chosen = [] { return Autostart::isOn() ? 0 : 1; }, .choose = [] (int i) { Autostart::set (i == 0); } },
            { .label = "Always on top", .options = [] { return onOff(); }, .chosen = [this] { return rig.alwaysOnTop ? 0 : 1; }, .choose = [this] (int i) { rig.alwaysOnTop = i == 0; if (windowChanged) windowChanged(); } },
            { .label = "At start", .text = [] { return juce::String ("Opens with the last sound, window size and place"); } },
            { .label = "Files", .text = [this] { return rig.dataFolder.getFullPathName(); },
              .actions = { { "Open settings folder", "", [this] { reveal (rig.dataFolder); } },
                           { "Open log folder", "", [] { reveal (juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("logs")); } } } },
            { .label = "Reset", .text = [] { return juce::String ("Volume, contrast, output and buffer. Rigs and your touch are kept"); },
              .actions = { { "Reset settings", "", [this] { rig.resetSettings(); }, true } } } };
    }

    static std::vector<Row> shortcutRows()
    {
        std::vector<Row> rows;
        for (const auto& [key, what] : std::initializer_list<std::pair<const char*, const char*>> {
                 { "1 to 9", "Play a rig" }, { "S, then 1 to 9", "Save the sound to a rig" }, { "N", "Rename the rig" }, { "M", "Link the rig to a piano voice" },
                 { "I", "Choose a sound" }, { "F", "Search all sounds" }, { "L", "Piano's own sound on or off" },
                 { "Space or Esc", "Panic: stop every note" }, { "Up / Down", "Volume, or the next sound in the Sounds view" }, { "PgUp / PgDn", "Volume trim of this sound" }, { "Home / End", "Extra contrast of this sound" },
                 { "C", "Next touch curve" }, { "Left / Right", "Touch contrast, or the next group in the Sounds view" }, { "V", "Measure my touch" }, { "D", "Measure this sound" },
                 { "O", "Next output" }, { "B", "Next buffer size" }, { "P", "Driver settings" }, { "T", "Test tone" }, { "R", "Reset counters" },
                 { "W", "Next view" }, { "Tab, then Enter", "Move between controls and press them" } })
            rows.push_back ({ .label = key, .text = [what] { return juce::String (what); } });
        return rows;
    }

    static std::vector<Row> aboutRows()
    {
        const auto say = [] (const juce::String& s) { return [s] { return s; }; };
        return {
            { .label = "Escapement", .text = say ("Version " + (juce::JUCEApplicationBase::getInstance() != nullptr ? juce::JUCEApplicationBase::getInstance()->getApplicationVersion() : juce::String ("-"))) },
            { .label = "Licence", .text = say ("Free software: AGPLv3 as a program, its own code also MIT. No warranty") },
            { .label = "Source", .text = say ("github.com/Barusu-kun/escapement") },
            { .label = "Built with", .text = say (juce::SystemStats::getJUCEVersion() + ". Based in part on the work of the Independent JPEG Group") },
            { .label = "Font", .text = say ("Inter, SIL Open Font License 1.1") },
            { .label = "Trademarks", .text = say ("VST and ASIO are trademarks of Steinberg Media Technologies GmbH") },
            { .label = "Privacy", .text = say ("The rig itself sends nothing over the internet") } };
    }

    static void reveal (const juce::File& f) { f.isDirectory() ? (void) f.startAsProcess() : f.revealToUser(); }

    void chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser> ("Folder with VST3 instruments");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [safe = SafePointer<SettingsView> (this)] (const juce::FileChooser& c)
                              {
                                  if (safe == nullptr || ! c.getResult().isDirectory()) return;
                                  safe->rig.addFolder (c.getResult());
                                  safe->rig.saveSettings();
                              });
    }

    RigController& rig;
    ThemeFile& themeFile;
    std::vector<Section> sections;
    juce::OwnedArray<SectionButton> names;
    RowList page;
    juce::Viewport scroller;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> titleArea;
    juce::String shape, prompt;
    int current = 0, divider = 0;
};
