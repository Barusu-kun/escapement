#pragma once
#include "SettingsView.h"
#include "SoundView.h"
#include "SoundsView.h"

extern "C" __declspec (dllimport) unsigned int __stdcall MapVirtualKeyW (unsigned int, unsigned int);

// 1-9 from the number row or the numeric keypad, 0 for anything else. French layouts send other characters there without Shift.
static int rigKey (const juce::KeyPress& key)
{
    for (int n = 1; n <= RigStore::numRigs; ++n)
        if (const auto code = key.getKeyCode(); code == '0' + n || code == juce::KeyPress::numberPad0 + n
                                                || code == (int) (MapVirtualKeyW ((unsigned int) ('0' + n), 2) & 0xffff))
            return n;
    return 0;
}

// Left: the three views used while playing. Right: the connection, and Settings in the corner.
class Header final : public juce::Component
{
public:
    explicit Header (std::function<void (int)> select)
    {
        for (int i = 0; i < 4; ++i)
        {
            constexpr const char* names[] { "Stage", "Sounds", "Touch", "Settings" };
            addAndMakeVisible (tabs.add (new Option (names[i], [select, i] { select (i); })));
        }
    }

    void show (int view, const juce::String& newStatus, bool isProblem)
    {
        for (int i = 0; i < 4; ++i) tabs[i]->setToggleState (i == view, juce::dontSendNotification);
        if (newStatus == status && isProblem == problem) return;
        status = newStatus;
        problem = isProblem;
        setTitle (status);
        repaint();
    }

    void resized() override
    {
        const auto margin = juce::roundToInt (theme().margin);
        auto r = getLocalBounds().reduced (margin, 0);
        for (int i = 0; i < 3; ++i)
        {
            tabs[i]->setBounds (r.removeFromLeft (tabs[i]->idealWidth()));
            r.removeFromLeft (margin);
        }
        tabs[3]->setBounds (r.removeFromRight (tabs[3]->idealWidth()));
        statusArea = r.withTrimmedRight (margin);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.setColour (t.line);
        g.fillRect (getLocalBounds().toFloat().removeFromBottom (t.lineWidth));
        g.setColour (problem ? t.accent : t.textMuted);
        g.setFont (t.getFont (t.bodySize, problem, true));
        g.drawFittedText (status, statusArea, juce::Justification::centredRight, 1, 0.8f);
    }

private:
    juce::OwnedArray<Option> tabs;
    juce::String status;
    bool problem = false;
    juce::Rectangle<int> statusArea;
};

class MainView final : public juce::Component, private juce::Timer
{
public:
    explicit MainView (const juce::File& dataFolder) : rig (dataFolder), themeFile (dataFolder.getChildFile ("theme.json"))
    {
        setWantsKeyboardFocus (true);
        rig.askName = [this] (int n) { showView (0); stage.editName (n); };
        rig.helperProgram = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        stage.chooseSound = [this] { showView (1); };
        sounds.done = [this] { showView (0); };
        rig.openDevices();
        rig.loadSounds();
        themeFile.poll();
        for (auto* v : views) addChildComponent (v);
        addAndMakeVisible (header);
        settings.lookChanged = [this] { applyLook(); };
        settings.windowChanged = [this] { if (window != nullptr) window->setAlwaysOnTop (rig.alwaysOnTop); };
        setSize (980, 700);
        stage.themeChanged (themeFile.problem);
        showView (0);
        startTimerHz (10);
    }

    ~MainView() override { logDisplay(); }

    // The window gets its size limits, last place and level from here.
    void attach (juce::ResizableWindow& w)
    {
        window = &w;
        applyLook();
        if (rig.windowState.isNotEmpty()) w.restoreWindowStateFromString (rig.windowState);
        w.setAlwaysOnTop (rig.alwaysOnTop);
    }

    void detach()
    {
        if (window != nullptr) rig.windowState = window->getWindowStateAsString();
        window = nullptr;
    }

    void resized() override
    {
        const auto scale = lookScale();
        const auto transform = juce::AffineTransform::scale (scale);
        auto area = juce::Rectangle<int> (juce::roundToInt ((float) getWidth() / scale), juce::roundToInt ((float) getHeight() / scale));
        header.setTransform (transform);
        header.setBounds (area.removeFromTop (juce::roundToInt (theme().headerHeight)));
        for (auto* v : views)
        {
            v->setTransform (transform);
            v->setBounds (area);
        }
    }

    void paint (juce::Graphics& g) override { g.fillAll (theme().background); }
    void paintOverChildren (juce::Graphics&) override { ++frames; }

    bool keyPressed (const juce::KeyPress& key) override
    {
        const auto handled = handleKey (key);
        if (handled) refresh();
        return handled;
    }

private:
    bool handleKey (const juce::KeyPress& key)
    {
        if (key == juce::KeyPress::escapeKey)
        {
            if (rig.sweep.isActive()) { rig.sweep.cancel(); rig.midi.panic(); }
            else if (! rig.cancelPending()) rig.panic ("Esc");
            return true;
        }
        if (const auto n = rigKey (key); n > 0) { rig.pressRig (n); return true; }
        if (view == 1 && sounds.handleKey (key)) return true;
        rig.cancelPending();

        const auto code = juce::CharacterFunctions::toUpperCase ((juce::juce_wchar) key.getKeyCode());
        if (key == juce::KeyPress::spaceKey)         rig.panic ("Space");
        else if (key == juce::KeyPress::upKey)       rig.changeVolume (1.0f);
        else if (key == juce::KeyPress::downKey)     rig.changeVolume (-1.0f);
        else if (key == juce::KeyPress::pageUpKey)   rig.changeTrim (1.0f);
        else if (key == juce::KeyPress::pageDownKey) rig.changeTrim (-1.0f);
        else if (key == juce::KeyPress::homeKey)     rig.changePatchContrast (-0.1);
        else if (key == juce::KeyPress::endKey)      rig.changePatchContrast (0.1);
        else if (key == juce::KeyPress::leftKey)     rig.changeContrast (-0.1);
        else if (key == juce::KeyPress::rightKey)    rig.changeContrast (0.1);
        else if (code == 'W') showView ((view + 1) % (int) std::size (views));
        else if (code == 'S') { rig.beginSave(); if (view != 1) showView (0); }
        else if (code == 'N') rig.rename();
        else if (code == 'M') { rig.beginLink(); showView (0); }
        else if (code == 'I') showView (1);
        else if (code == 'F') { showView (1); sounds.startSearch(); }
        else if (code == 'L') rig.midi.setLocalOff (! rig.midi.isLocalOff());
        else if (code == 'D') { rig.measure(); showView (rig.profiler.isBusy() ? 2 : view); }
        else if (code == 'V') { rig.sweep.start(); showView (2); }
        else if (code == 'C') rig.nextCurve();
        else if (code == 'T') rig.engine.playSoundCheck();
        else if (code == 'P') rig.audio.openDriverPanel();
        else if (code == 'O') rig.audio.nextOutput();
        else if (code == 'B') rig.audio.nextBufferSize();
        else if (code == 'R') { rig.logReadout(); logDisplay(); }
        else return false;
        return true;
    }

    void showView (int newView)
    {
        view = newView;
        for (int i = 0; i < (int) std::size (views); ++i) views[i]->setVisible (i == view);
        refresh();
    }

    // Only the open view works; the others catch up when they are shown.
    void refresh()
    {
        if (view == 0) stage.refresh(); else if (view == 1) sounds.refresh(); else if (view == 2) sound.refresh(); else settings.refresh();
        if (view != 1) rig.toPrepare.clear();

        // One line: what is wrong, or that all is well.
        const auto problem = rig.midi.inputName().isEmpty() ? "Waiting for the piano"
                           : rig.audio.current() == nullptr ? "No sound output"
                           : rig.audio.isShared()           ? "Shared mode: higher latency"
                           : ! rig.audio.isPiano()          ? "Playing through the PC, not the piano" : "";
        const auto ok = juce::String (problem).isEmpty();
        header.show (view, ok ? "Playing through the piano, " + juce::String (rig.audio.latencyMs(), 1) + " ms" : juce::String (problem), ! ok);
    }

    static float lookScale() { return juce::jlimit (0.75f, 2.0f, theme().scale); }

    // After any change of the theme.
    void applyLook()
    {
        if (window != nullptr) window->setResizeLimits (juce::roundToInt (820 * lookScale()), juce::roundToInt (560 * lookScale()), 4000, 3000);
        resized();
        header.resized(); // sizes inside can change while the outside stays the same
        sound.resized();
        sounds.resized();
        settings.resized();
        stage.themeChanged (themeFile.problem);
        repaint();
        refresh();
    }

    void logDisplay()
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        juce::Logger::writeToLog ("Display: " + renderer + ", " + juce::String (frames * 1000.0 / juce::jmax (1.0, now - framesSince), 1) + " frames/s");
        frames = 0;
        framesSince = now;
    }

    void timerCallback() override
    {
        rig.tick();
        if (themeFile.poll()) applyLook();
        if (renderer.isEmpty())
            if (auto* peer = getPeer()) renderer = peer->getAvailableRenderingEngines()[peer->getCurrentRenderingEngine()];
        refresh();
    }

    RigController rig;
    ThemeFile themeFile;
    StageView stage { rig };
    SoundsView sounds { rig };
    SoundView sound { rig };
    SettingsView settings { rig, themeFile };
    juce::Component* const views[4] { &stage, &sounds, &sound, &settings };
    int view = 0;
    Header header { [this] (int v) { showView (v); } };
    juce::ResizableWindow* window = nullptr;
    double lastFrame = 0;
    // Runs at the screen's own rate; nothing is drawn unless it moved.
    juce::VBlankAttachment vblank { this, [this] (double seconds)
    {
        const auto ms = (float) juce::jlimit (0.0, 100.0, (seconds - std::exchange (lastFrame, seconds)) * 1000.0);
        if (stage.isVisible()) stage.frame (ms);
    } };
    juce::String renderer;
    int frames = 0;
    double framesSince = juce::Time::getMillisecondCounterHiRes();
};
