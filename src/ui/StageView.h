#pragma once
#include "../RigController.h"
#include "Theme.h"

// A command as "key  label  value". Tab and Enter work too, but a click never takes the keys away from the rig.
inline juce::String minus() { return juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92")); }

class Command final : public juce::Button
{
public:
    static constexpr int inset = 8;

    Command (const juce::String& shortcut, const juce::String& label, bool outlined, std::function<void()> action)
        : Button (label), key (shortcut), boxed (outlined)
    {
        setMouseClickGrabsKeyboardFocus (false);
        onClick = std::move (action);
    }

    void show (const juce::String& newValue)
    {
        if (newValue == value) return;
        value = newValue;
        setTitle (getName() + " " + value);
        repaint();
    }

private:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto& t = theme();
        const auto frame = getLocalBounds().toFloat().reduced (t.lineWidth / 2);
        if (over || down)
        {
            g.setColour (down ? t.line : t.surface);
            g.fillRoundedRectangle (frame, t.rounding);
        }
        const auto focused = hasKeyboardFocus (false);
        if (boxed || focused)
        {
            g.setColour (focused ? t.text : t.line);
            g.drawRoundedRectangle (frame, t.rounding, t.lineWidth);
        }

        auto r = getLocalBounds().reduced (inset, 0);
        const auto label = [&] (juce::Rectangle<int> area, juce::Justification where)
        {
            g.setColour (t.text);
            g.setFont (t.getFont (t.bodySize, boxed));
            g.drawText (getName(), area, where);
        };
        if (boxed) label (r, juce::Justification::centred);
        g.setColour (t.textMuted);
        g.setFont (t.getFont (t.smallSize));
        g.drawText (key, boxed ? r : r.removeFromLeft (juce::roundToInt (t.smallSize * 1.8f)), boxed ? juce::Justification::centredRight : juce::Justification::centredLeft);
        if (boxed) return;
        label (r, juce::Justification::centredLeft);
        g.setColour (t.textMuted);
        g.drawText (value, r, juce::Justification::centredRight);
    }

    const juce::String key;
    juce::String value;
    const bool boxed;
};

// One line of the rig list. An empty rig is just its number.
class RigRow final : public juce::Button
{
public:
    explicit RigRow (int n) : Button (juce::String (n)), number (n) { setMouseClickGrabsKeyboardFocus (false); }

    struct State
    {
        juce::String name, note;
        bool used = false, active = false, choosing = false;
        bool operator== (const State&) const = default;
    };

    void show (const State& s)
    {
        if (s == state) return;
        state = s;
        setTitle ("Rig " + juce::String (number) + (s.used ? ", " + s.name : ", empty"));
        repaint();
    }

    void frame (float ms)
    {
        const auto target = state.active ? 1.0f : 0.0f;
        if (fill == target) return;
        const auto step = theme().fadeMs > 0 ? ms / theme().fadeMs : 1.0f;
        fill = target > fill ? juce::jmin (target, fill + step) : juce::jmax (target, fill - step);
        repaint();
    }

private:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto& t = theme();
        g.fillAll ((over || down ? t.surface : t.background).interpolatedWith (t.accent, fill));
        if (number < RigStore::numRigs)
        {
            g.setColour (t.line);
            g.fillRect (getLocalBounds().toFloat().removeFromBottom (t.lineWidth));
        }
        if (hasKeyboardFocus (false))
        {
            g.setColour (t.text.interpolatedWith (t.onAccent, fill));
            g.drawRect (getLocalBounds().toFloat().reduced (2), t.lineWidth);
        }

        auto r = getLocalBounds();
        r.removeFromLeft (juce::roundToInt (t.margin));
        r.removeFromRight (juce::roundToInt (t.margin * 0.75f));
        const auto size = t.rigSize * juce::jlimit (0.8f, 1.6f, (float) getHeight() / 64.0f); // readable from further away in a big window
        const auto primary = t.text.interpolatedWith (t.onAccent, fill), secondary = t.textMuted.interpolatedWith (t.onAccent, fill);

        g.setColour (state.choosing ? t.accent.interpolatedWith (t.onAccent, fill) : state.used ? primary : secondary);
        g.setFont (t.getFont (size, state.used || state.choosing, true));
        g.drawText (juce::String (number), r.removeFromLeft (juce::roundToInt (size * 1.8f)), juce::Justification::centredLeft);

        if (state.note.isNotEmpty())
        {
            const auto f = t.getFont (t.smallSize);
            g.setColour (secondary);
            g.setFont (f);
            g.drawText (state.note, r.removeFromRight (juce::roundToInt (juce::GlyphArrangement::getStringWidth (f, state.note)) + 2), juce::Justification::centredRight);
            r.removeFromRight (juce::roundToInt (t.gap));
        }
        g.setColour (primary);
        g.setFont (t.getFont (size, state.active));
        g.drawFittedText (state.name, r, juce::Justification::centredLeft, 1, 0.7f);
    }

    const int number;
    State state;
    float fill = 0;
};

// Output level; the accent means the limiter is working. Repaints only while it moves.
class LevelMeter final : public juce::Component
{
public:
    void frame (float peak, bool limiting, float ms)
    {
        constexpr auto floorDb = -60.0f;
        level = juce::jmax (juce::Decibels::gainToDecibels (peak, floorDb), level - theme().meterFallDbPerSecond * ms / 1000.0f, floorDb);
        const auto width = juce::roundToInt ((level - floorDb) / -floorDb * (float) getWidth());
        if (width == shown && limiting == limited) return;
        shown = width;
        limited = limiting;
        repaint();
    }

private:
    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.fillAll (t.line);
        g.setColour (limited ? t.accent : t.text);
        g.fillRect (getLocalBounds().withWidth (shown));
    }

    float level = -60.0f;
    int shown = 0;
    bool limited = false;
};

// What the player needs from the piano stool. Left: the rigs, in number-row order.
// Right: what is playing, its level, then the commands in the order they are used: find a sound, then keep it.
class StageView final : public juce::Component
{
public:
    std::function<void()> chooseSound; // opens the list of sounds

    explicit StageView (RigController& c) : rig (c)
    {
        for (int n = 1; n <= RigStore::numRigs; ++n)
        {
            auto* row = rows.add (new RigRow (n));
            row->onClick = [this, n] { rig.pressRig (n); refresh(); };
            addAndMakeVisible (row);
        }
        for (auto* c2 : { &choose, &pianoSound, &save, &name, &link, &quieter, &louder, &panic }) addAndMakeVisible (c2);
        addAndMakeVisible (meter);
        quieter.setTitle ("Volume down");
        louder.setTitle ("Volume up");

        nameEditor.onReturnKey = [this] { finishNaming (true, true); };
        nameEditor.onEscapeKey = [this] { finishNaming (false, true); };
        nameEditor.onFocusLost = [this] { finishNaming (true, false); };
        addChildComponent (nameEditor);
        refresh();
    }

    // Edits the big name in place.
    void editName (int n)
    {
        const auto& t = theme();
        naming = n;
        nameEditor.setFont (t.getFont (titleHeight(), true));
        nameEditor.setIndents (0, 0);
        nameEditor.setBorder ({});
        nameEditor.setJustification (juce::Justification::centredLeft);
        nameEditor.setColour (juce::TextEditor::backgroundColourId, t.background);
        nameEditor.setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        nameEditor.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        nameEditor.setColour (juce::TextEditor::highlightColourId, t.line);
        nameEditor.setColour (juce::TextEditor::highlightedTextColourId, t.text);
        nameEditor.setColour (juce::CaretComponent::caretColourId, t.accent);
        nameEditor.setColour (juce::TextEditor::textColourId, t.text);
        nameEditor.setInputRestrictions (60);
        nameEditor.setTitle ("Name of rig " + juce::String (n));
        nameEditor.setText (rig.rigs[(size_t) n]->name, false);
        nameEditor.applyColourToAllText (t.text);
        nameEditor.setBounds (titleArea());
        nameEditor.setVisible (true);
        nameEditor.selectAll();
        nameEditor.grabKeyboardFocus();
        refresh();
    }

    // Copies what changed into the controls.
    void refresh()
    {
        const auto active = rig.host.activeSlot();
        for (int n = 1; n <= RigStore::numRigs; ++n)
        {
            const auto& r = rig.rigs[(size_t) n];
            rows[n - 1]->show ({ r ? r->name : juce::String(), ! r ? "" : ! rig.host.isLoaded (n) ? "loading" : r->pianoVoice.isNotEmpty() ? "piano voice" : "",
                                 r.has_value(), n == active, rig.savePending });
        }
        pianoSound.show (rig.midi.isLocalOff() ? "off" : "on");

        Text now;
        now.name = rig.soundName();
        const auto trim = juce::roundToInt (rig.engine.patchTrimDb.load());
        now.detail = (active > 0 ? rig.host.name() : rig.host.loaded() != nullptr ? rig.host.name() + ", not saved" : juce::String ("No instrument"))
                       + ", " + VelocityCurve::name (rig.curve.getPreset()) + (trim != 0 ? ", trim " + decibels (trim) : juce::String());
        now.volume = decibels (juce::roundToInt (rig.engine.masterDb.load()));
        now.prompt = naming > 0 ? juce::String ("Enter saves the name. Esc cancels")
                   : rig.prompt().isNotEmpty() ? rig.prompt()
                   : rig.host.lastError().isNotEmpty() ? rig.host.lastError() : themeProblem;
        if (now == text) return;
        text = now;
        setTitle ("Stage, " + text.name);
        repaint();
    }

    // Once per screen refresh.
    void frame (float ms)
    {
        const auto now = juce::Time::getMillisecondCounter();
        if (const auto hits = rig.engine.limiterHits.load(); std::exchange (seenHits, hits) < hits) limitedUntil = now + 400;
        meter.frame (rig.engine.meterPeak.exchange (0.0f), now < limitedUntil, ms);
        for (auto* row : rows) row->frame (ms);
    }

    void themeChanged (const juce::String& problem)
    {
        themeProblem = problem;
        resized();
        refresh();
        repaint();
    }

    void resized() override
    {
        const auto& t = theme();
        const auto margin = juce::roundToInt (t.margin), gap = juce::roundToInt (t.gap), row = juce::roundToInt (t.rowHeight);
        auto area = getLocalBounds();

        listArea = area.removeFromLeft (juce::jmin (juce::jmax (juce::roundToInt (t.rigListWidth), area.getWidth() / 3), area.getWidth() * 2 / 5));
        for (int i = 0; i < rows.size(); ++i)
        {
            const auto top = listArea.getY() + i * listArea.getHeight() / rows.size(), bottom = listArea.getY() + (i + 1) * listArea.getHeight() / rows.size();
            rows[i]->setBounds (listArea.getX(), top, listArea.getWidth(), bottom - top);
        }

        area = area.reduced (margin);
        panic.setBounds (area.removeFromBottom (row + gap));
        area.removeFromBottom (margin - gap);

        // The labels line up with the title, so the hover area starts a little further left.
        auto commands = area.removeFromBottom (3 * row).withTrimmedLeft (-Command::inset);
        commands.setWidth (juce::jmin (commands.getWidth(), juce::roundToInt (2 * t.rigListWidth) + margin)); // values stay near their labels
        auto left = commands.removeFromLeft ((commands.getWidth() - margin) / 2);
        commands.removeFromLeft (margin);
        for (auto* c : { &choose, &pianoSound }) c->setBounds (left.removeFromTop (row));
        for (auto* c : { &save, &name, &link }) c->setBounds (commands.removeFromTop (row));
        area.removeFromBottom (margin - gap);

        volumeArea = area.removeFromBottom (row);
        const auto column = juce::roundToInt (t.bodySize * 5);
        quieter.setBounds (volumeArea.getX() + 2 * column, volumeArea.getY(), row, row);
        louder.setBounds (quieter.getBounds().translated (row + gap, 0));
        volumeArea.setWidth (2 * column);
        area.removeFromBottom (gap);
        meter.setBounds (area.removeFromBottom (juce::jmax (1, juce::roundToInt (t.meterHeight))));
        area.removeFromBottom (gap);
        heroArea = area;
        if (naming > 0) nameEditor.setBounds (titleArea());
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.setColour (t.line);
        g.fillRect (listArea.toFloat().withX ((float) listArea.getRight()).withWidth (t.lineWidth));

        auto r = heroArea;
        r.removeFromTop (titleArea().getHeight() + juce::roundToInt (t.gap / 2));
        if (naming == 0)
        {
            g.setColour (t.text);
            g.setFont (t.getFont (titleHeight(), true));
            g.drawFittedText (text.name, titleArea(), juce::Justification::centredLeft, 1, 0.5f);
        }
        g.setColour (t.textMuted);
        g.setFont (t.getFont (t.bodySize, false, true));
        g.drawFittedText (text.detail, r.removeFromTop (juce::roundToInt (t.bodySize * 1.6f)), juce::Justification::centredLeft, 1, 0.8f);
        r.removeFromTop (juce::roundToInt (t.gap));
        g.setColour (t.accent);
        g.setFont (t.getFont (t.bodySize, true));
        g.drawFittedText (text.prompt, r, juce::Justification::topLeft, 2, 0.8f);

        auto v = volumeArea;
        g.setColour (t.textMuted);
        g.setFont (t.getFont (t.bodySize));
        g.drawText ("Volume", v.removeFromLeft (juce::roundToInt (t.bodySize * 5)), juce::Justification::centredLeft);
        g.setColour (t.text);
        g.setFont (t.getFont (t.bodySize, true, true));
        g.drawText (text.volume, v, juce::Justification::centredLeft);
    }

private:
    struct Text
    {
        juce::String name, detail, volume, prompt;
        bool operator== (const Text&) const = default;
    };

    static juce::String decibels (int db) { return (db < 0 ? minus() : juce::String (db > 0 ? "+" : "")) + juce::String (std::abs (db)) + " dB"; }

    float titleHeight() const { return juce::jmin (theme().titleSize * juce::jlimit (1.0f, 2.0f, (float) getHeight() / 650.0f), (float) heroArea.getHeight() * 0.45f); }
    juce::Rectangle<int> titleArea() const { return heroArea.withHeight (juce::roundToInt (titleHeight() * 1.2f)); }

    void finishNaming (bool keep, bool returnKeys)
    {
        const auto n = std::exchange (naming, 0);
        if (n == 0) return;
        if (keep) rig.setName (n, nameEditor.getText());
        nameEditor.setVisible (false);
        refresh();
        if (auto* parent = getParentComponent(); parent != nullptr && returnKeys) parent->grabKeyboardFocus();
    }

    RigController& rig;
    Text text;
    juce::String themeProblem;
    juce::OwnedArray<RigRow> rows;
    LevelMeter meter;
    juce::TextEditor nameEditor;
    int naming = 0;
    Command choose     { "I", "Choose a sound", false, [this] { if (chooseSound) chooseSound(); } },
            pianoSound { "L", "Piano's own sound", false, [this] { rig.midi.setLocalOff (! rig.midi.isLocalOff()); refresh(); } },
            save       { "S", "Save to a rig", false, [this] { rig.beginSave(); refresh(); } },
            name       { "N", "Rename", false, [this] { rig.rename(); refresh(); } },
            link       { "M", "Link a piano voice", false, [this] { rig.beginLink(); refresh(); } },
            quieter    { "", minus(), true, [this] { rig.changeVolume (-1.0f); refresh(); } },
            louder     { "", "+", true, [this] { rig.changeVolume (1.0f); refresh(); } },
            panic      { "Space", "Panic", true, [this] { rig.panic ("button"); } };
    juce::Rectangle<int> listArea, heroArea, volumeArea;
    int seenHits = 0;
    juce::uint32 limitedUntil = 0;
};
