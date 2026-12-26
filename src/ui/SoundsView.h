#pragma once
#include "StageView.h"

// Every sound of every instrument in one list. Left: groups. Right: the group's sounds, or what the search found.
class SoundsView final : public juce::Component
{
public:
    std::function<void()> done; // the player has chosen

    explicit SoundsView (RigController& c) : rig (c)
    {
        for (auto* list : { &groupList, &soundList })
        {
            list->setWantsKeyboardFocus (false); // the window passes the keys on
            list->setMouseClickGrabsKeyboardFocus (false);
            list->getViewport()->setWantsKeyboardFocus (false);
            list->getViewport()->setScrollBarThickness (8);
            addAndMakeVisible (list);
        }
        groupList.setTitle ("Groups");
        soundList.setTitle ("Sounds");
        search.setTitle ("Search all sounds");
        search.onTextChange = [this] { fillSounds(); };
        search.onReturnKey = [this] { leaveSearch(); if (! shown.empty()) { select (0); } };
        search.onEscapeKey = [this] { search.setText ({}, true); leaveSearch(); };
        addAndMakeVisible (search);
        addAndMakeVisible (save);
    }

    void startSearch() { search.grabKeyboardFocus(); search.selectAll(); }

    // Arrows move and play, so a sound is heard as soon as you rest on it.
    bool handleKey (const juce::KeyPress& key)
    {
        if (key == juce::KeyPress::upKey)         select (soundList.getSelectedRow() - 1);
        else if (key == juce::KeyPress::downKey)  select (soundList.getSelectedRow() + 1);
        else if (key == juce::KeyPress::leftKey)  openGroup (group - 1);
        else if (key == juce::KeyPress::rightKey) openGroup (group + 1);
        else if (key == juce::KeyPress::returnKey)
        {
            if (playAt != 0) playSelected();
            if (done) done();
        }
        else return false;
        return true;
    }

    void refresh()
    {
        if (rig.libraryVersion != seenLibrary)
        {
            seenLibrary = rig.libraryVersion;
            const auto open = juce::isPositiveAndBelow (group, groups.size()) ? groups[group].name : juce::String();
            groups.clear();
            for (auto& s : rig.library.sounds)
                if (groups.isEmpty() || groups.getReference (groups.size() - 1).name != s.group) groups.add ({ s.group, 1 });
                else ++groups.getReference (groups.size() - 1).count;
            groupList.updateContent();
            auto start = 0;
            for (int i = 0; i < groups.size(); ++i) if (groups[i].name == open) start = i;
            openGroup (start);
        }
        if (playAt != 0 && juce::Time::getMillisecondCounter() >= playAt) playSelected();

        // Kontakt sounds in view get ready ahead of time. A long search result would keep the PC busy for nothing.
        rig.toPrepare = shown.size() <= 60 ? shown : std::vector<int>();

        juce::String now = rig.prompt() + rig.host.lastError();
        now << "|" << rig.playingSound() << "|" << rig.waitingSound << "|" << rig.preparingSound << "|" << rig.preparedCount;
        if (now == drawn) return;
        drawn = now;
        soundList.repaint();
        repaint();
    }

    void resized() override
    {
        const auto& t = theme();
        const auto margin = juce::roundToInt (t.margin), gap = juce::roundToInt (t.gap), row = juce::roundToInt (t.rowHeight);
        for (auto* list : { &groupList, &soundList })
        {
            list->setRowHeight (row);
            list->setColour (juce::ListBox::backgroundColourId, t.background);
            list->getVerticalScrollBar().setColour (juce::ScrollBar::thumbColourId, t.line);
        }
        search.setFont (t.getFont (t.bodySize));
        search.setIndents (gap, 0);
        search.setJustification (juce::Justification::centredLeft);
        search.setColour (juce::TextEditor::backgroundColourId, t.background);
        search.setColour (juce::TextEditor::outlineColourId, t.line);
        search.setColour (juce::TextEditor::focusedOutlineColourId, t.text);
        search.setColour (juce::TextEditor::highlightColourId, t.line);
        search.setColour (juce::TextEditor::highlightedTextColourId, t.text);
        search.setColour (juce::TextEditor::textColourId, t.text);
        search.setColour (juce::CaretComponent::caretColourId, t.accent);
        search.applyColourToAllText (t.text);
        search.setTextToShowWhenEmpty ("Search all sounds (F)", t.textMuted);

        auto area = getLocalBounds();
        groupList.setBounds (area.removeFromLeft (juce::jmin (juce::roundToInt (t.rigListWidth * 0.8f), area.getWidth() / 3)));
        divider = groupList.getRight();
        area.removeFromLeft (1);
        auto top = area.removeFromTop (row + 2 * gap).reduced (margin, gap);
        search.setBounds (top);
        auto bottom = area.removeFromBottom (row + 2 * gap).reduced (margin, gap);
        save.setBounds (bottom.removeFromRight (juce::roundToInt (t.bodySize * 11)));
        promptArea = bottom;
        soundList.setBounds (area);
        groupList.updateContent();
        soundList.updateContent();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.setColour (t.line);
        g.fillRect ((float) divider, 0.0f, t.lineWidth, (float) getHeight());
        g.fillRect ((float) divider, (float) soundList.getBottom(), (float) (getWidth() - divider), t.lineWidth);
        const auto alert = rig.prompt().isNotEmpty() ? rig.prompt()
                         : rig.waitingSound >= 0 ? "Preparing " + rig.library.sounds[(size_t) rig.waitingSound].name + ". Only needed the first time"
                         : rig.host.lastError();
        g.setColour (alert.isNotEmpty() ? t.accent : t.textMuted);
        g.setFont (t.getFont (t.bodySize, alert.isNotEmpty()));
        g.drawFittedText (alert.isNotEmpty() ? alert : shown.empty() ? "No sound has that name" : "Up and Down play. Left and Right change group. Enter returns to Stage",
                          promptArea, juce::Justification::centredLeft, 2, 0.8f);
    }

private:
    struct Group { juce::String name; int count = 0; };

    struct Model final : juce::ListBoxModel
    {
        std::function<int()> rows;
        std::function<void (int, juce::Graphics&, int, int, bool)> draw;
        std::function<void (int)> click;
        std::function<juce::String (int)> name;
        int getNumRows() override { return rows(); }
        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override { draw (row, g, w, h, selected); }
        void listBoxItemClicked (int row, const juce::MouseEvent&) override { click (row); }
        juce::String getNameForRow (int row) override { return name (row); }
    };

    void drawRow (juce::Graphics& g, int w, int h, const juce::String& name, const juce::String& note, bool selected, bool playing) const
    {
        const auto& t = theme();
        if (playing) g.fillAll (t.accent); else if (selected) g.fillAll (t.surface);
        auto r = juce::Rectangle<int> (w, h).withTrimmedLeft (juce::roundToInt (t.margin)).withTrimmedRight (juce::roundToInt (t.margin));
        if (note.isNotEmpty())
        {
            const auto f = t.getFont (t.smallSize, false, true);
            g.setFont (f);
            g.setColour (playing ? t.onAccent : t.textMuted);
            g.drawText (note, r.removeFromRight (juce::roundToInt (juce::GlyphArrangement::getStringWidth (f, note)) + 2), juce::Justification::centredRight);
            r.removeFromRight (juce::roundToInt (t.gap));
        }
        g.setColour (playing ? t.onAccent : t.text);
        g.setFont (t.getFont (t.bodySize, playing || selected));
        g.drawFittedText (name, r, juce::Justification::centredLeft, 1, 0.8f);
    }

    void openGroup (int i)
    {
        if (! juce::isPositiveAndBelow (i, groups.size())) return;
        group = i;
        search.setText ({}, false);
        groupList.selectRow (i);
        fillSounds();
    }

    void fillSounds()
    {
        shown.clear();
        const auto words = juce::StringArray::fromTokens (search.getText(), true);
        for (int i = 0; i < (int) rig.library.sounds.size(); ++i)
        {
            const auto& s = rig.library.sounds[(size_t) i];
            auto fits = search.isEmpty() ? juce::isPositiveAndBelow (group, groups.size()) && s.group == groups[group].name : true;
            for (auto& w : words) fits = fits && (s.name + " " + s.group + " " + s.author).containsIgnoreCase (w);
            if (fits) shown.push_back (i);
        }
        playAt = 0;
        soundList.deselectAllRows();
        soundList.updateContent();
        soundList.scrollToEnsureRowIsOnscreen (0);
        for (int row = 0; row < (int) shown.size(); ++row) if (shown[(size_t) row] == rig.playingSound()) soundList.selectRow (row);
        drawn = "\n";
        soundList.repaint();
        repaint();
    }

    void select (int row)
    {
        if (shown.empty()) return;
        soundList.selectRow (juce::jlimit (0, (int) shown.size() - 1, row));
        playAt = juce::Time::getMillisecondCounter() + 250; // running through a list does not load everything on the way
    }

    void playSelected()
    {
        playAt = 0;
        const auto row = soundList.getSelectedRow();
        if (juce::isPositiveAndBelow (row, shown.size()) && shown[(size_t) row] != rig.playingSound()) rig.chooseSound (shown[(size_t) row]);
        refresh();
    }

    void leaveSearch() { if (auto* parent = getParentComponent()) parent->grabKeyboardFocus(); }

    juce::String noteFor (int i) const
    {
        const auto& s = rig.library.sounds[(size_t) i];
        return rig.library.hasFailed (s) ? "could not be prepared"
             : i == rig.waitingSound || i == rig.preparingSound ? "preparing"
             : search.isEmpty() ? s.author
             : s.group + (s.author.isEmpty() ? juce::String() : ", " + s.author);
    }

    RigController& rig;
    juce::Array<Group> groups;
    std::vector<int> shown; // positions in the library
    int group = 0, seenLibrary = -1, divider = 0;
    juce::uint32 playAt = 0;
    juce::String drawn;
    juce::Rectangle<int> promptArea;
    Model groupModel, soundModel;
    juce::ListBox groupList { {}, &groupModel }, soundList { {}, &soundModel };
    juce::TextEditor search;
    Command save { "S", "Save to a rig", true, [this] { rig.beginSave(); refresh(); } };

    // After the lists: gives the models what they show.
    const bool ready = [this]
    {
        groupModel.rows = [this] { return groups.size(); };
        groupModel.name = [this] (int i) { return juce::isPositiveAndBelow (i, groups.size()) ? groups[i].name : juce::String(); };
        groupModel.draw = [this] (int i, juce::Graphics& g, int w, int h, bool on) { if (juce::isPositiveAndBelow (i, groups.size())) drawRow (g, w, h, groups[i].name, juce::String (groups[i].count), on && search.isEmpty(), false); };
        groupModel.click = [this] (int i) { openGroup (i); };
        soundModel.rows = [this] { return (int) shown.size(); };
        soundModel.name = [this] (int i) { return juce::isPositiveAndBelow (i, shown.size()) ? rig.library.sounds[(size_t) shown[(size_t) i]].name : juce::String(); };
        soundModel.draw = [this] (int i, juce::Graphics& g, int w, int h, bool on)
        {
            if (juce::isPositiveAndBelow (i, shown.size()) && juce::isPositiveAndBelow (shown[(size_t) i], rig.library.sounds.size()))
                drawRow (g, w, h, rig.library.sounds[(size_t) shown[(size_t) i]].name, noteFor (shown[(size_t) i]), on, shown[(size_t) i] == rig.playingSound());
        };
        soundModel.click = [this] (int i) { select (i); playSelected(); };
        return true;
    }();
};
