#pragma once
#include "Rows.h"

// How the instrument answers the player. Left: the touch curve, for every sound. Right: the sound being played.
class SoundView final : public juce::Component
{
public:
    explicit SoundView (RigController& c) : rig (c)
    {
        const auto one = [] (double v) { return juce::String (v, 1); };
        touch.setRows ({
            { .label = "Curve",
              .options = [] { juce::StringArray names; for (int p = 0; p < VelocityCurve::numPresets; ++p) names.add (VelocityCurve::name (p)); return names; },
              .chosen = [this] { return rig.curve.getPreset(); },
              .choose = [this] (int p) { if (p == VelocityCurve::myTouch && ! rig.curve.hasTouch()) rig.sweep.start(); else rig.chooseCurve (p); } },
            { .label = "Contrast",
              .text = [this, one]
              {
                  const auto preset = rig.curve.getPreset();
                  return preset == VelocityCurve::custom ? one (rig.curve.getExponent()) : preset == VelocityCurve::myTouch ? one (rig.curve.getContrast()) : juce::String ("Fixed");
              },
              .textEms = 5,
              .actions = { { minus(), "", [this] { rig.changeContrast (-0.1); } }, { "+", "", [this] { rig.changeContrast (0.1); } } } },
            { .label = "My touch",
              .text = [this]
              {
                  const auto t = rig.curve.getTouch();
                  return rig.curve.hasTouch() ? "Soft " + juce::String (t.quiet) + ", medium " + juce::String (t.medium) + ", loud " + juce::String (t.loud) : juce::String ("Not measured");
              },
              .actions = { { "Measure my touch", "V", [this] { rig.sweep.start(); } } } } });
        sound.setRows ({
            { .label = "Volume trim",
              .text = [this] { return juce::String (rig.engine.patchTrimDb.load(), 0) + " dB"; },
              .textEms = 5,
              .actions = { { minus(), "", [this] { rig.changeTrim (-1.0f); } }, { "+", "", [this] { rig.changeTrim (1.0f); } } } },
            { .label = "Extra contrast",
              .text = [this, one] { return one (rig.curve.getPatchOffset()); },
              .textEms = 5,
              .actions = { { minus(), "", [this] { rig.changePatchContrast (-0.1); } }, { "+", "", [this] { rig.changePatchContrast (0.1); } } } },
            { .label = "Dynamics",
              .text = [this]
              {
                  const auto& r = rig.report;
                  return rig.profiler.isBusy() ? "Measuring, " + juce::String (rig.profiler.getPercent()) + " %. You can keep playing"
                       : r.name.isEmpty()      ? juce::String ("Not measured")
                       : r.error.isNotEmpty()  ? r.name + ": " + r.error
                                               : r.name + ": " + juce::String (r.peakSpan, 1) + " dB from soft to loud";
              },
              .problem = [this] { return rig.report.error.isNotEmpty() && ! rig.profiler.isBusy(); },
              .actions = { { "Measure this sound", "D", [this] { rig.measure(); } } } } });
        for (auto* list : { &touch, &sound })
        {
            list->onChange = [this] { refresh(); };
            addAndMakeVisible (list);
        }
    }

    void refresh()
    {
        touch.refresh();
        sound.refresh();

        // The graphs and texts redraw only when what they show has changed.
        juce::String now = rig.soundName() + rig.prompt() + rig.report.summary() + rig.previousSummary + juce::String (rig.sweep.getStep()) + "/" + juce::String (rig.sweep.getCount());
        for (int v = 1; v < 128; ++v) now << (int) rig.curve.map (v) << ',';
        const auto e = rig.midi.lastEvent.load();
        if (((e >> 20) & 15) == 9 && (e & 127) > 0) lastVelocity = (int) (e & 127);
        now << lastVelocity;
        if (now == drawn) return;
        drawn = now;
        touch.setVisible (! rig.sweep.isActive());
        repaint();
    }

    void resized() override
    {
        const auto& t = theme();
        const auto margin = juce::roundToInt (t.margin), title = juce::roundToInt (t.rigSize * 1.4f);
        auto area = getLocalBounds();
        leftArea = area.removeFromLeft (area.getWidth() / 2);
        divider = leftArea.getRight();
        leftArea = leftArea.reduced (margin);
        rightArea = area.reduced (margin);
        const auto place = [&] (juce::Rectangle<int> column, RowList& list)
        {
            column.removeFromTop (title + juce::roundToInt (t.gap));
            list.setBounds (column.removeFromTop (list.arrange (column.getWidth())));
            column.removeFromTop (juce::roundToInt (t.gap));
            return column;
        };
        curveArea = place (leftArea, touch);
        reportArea = place (rightArea, sound);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        g.setColour (t.line);
        g.fillRect ((float) divider, 0.0f, t.lineWidth, (float) getHeight());

        const auto title = [&] (juce::Rectangle<int> area, const juce::String& s)
        {
            g.setColour (t.text);
            g.setFont (t.getFont (t.rigSize, true));
            g.drawFittedText (s, area.removeFromTop (juce::roundToInt (t.rigSize * 1.4f)), juce::Justification::centredLeft, 1, 0.7f);
        };
        title (rightArea, rig.soundName());
        paintReport (g, reportArea);
        if (rig.sweep.isActive()) { paintSweep (g, leftArea); return; }
        title (leftArea, "Touch, for every sound");
        paintCurve (g, curveArea);
    }

private:
    // Axes for both graphs: soft to loud, upwards is louder.
    static juce::Rectangle<float> paintAxes (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& across, const juce::String& up)
    {
        const auto& t = theme();
        const auto text = juce::roundToInt (t.smallSize * 1.6f);
        g.setColour (t.textMuted);
        g.setFont (t.getFont (t.smallSize));
        g.drawText (up, area.removeFromTop (text), juce::Justification::centredLeft);
        g.drawText (across, area.removeFromBottom (text), juce::Justification::centredRight);
        const auto r = area.toFloat();
        g.setColour (t.line);
        g.fillRect (r.withWidth (t.lineWidth));
        g.fillRect (r.withTop (r.getBottom() - t.lineWidth));
        return r;
    }

    void paintCurve (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        const auto& t = theme();
        if (area.getHeight() < 90) return;
        const auto r = paintAxes (g, area.withHeight (juce::jmin (area.getHeight(), area.getWidth())), "Your key strength", "What the instrument gets");
        const auto at = [&] (double in, double out) { return juce::Point<float> (r.getX() + (float) (in / 127.0) * r.getWidth(), r.getBottom() - (float) (out / 127.0) * r.getHeight()); };
        g.setColour (t.line);
        g.drawLine ({ at (0, 0), at (127, 127) }, t.lineWidth); // no change
        juce::Path p;
        p.startNewSubPath (at (1, rig.curve.map (1)));
        for (int v = 2; v < 128; ++v) p.lineTo (at (v, rig.curve.map (v)));
        g.setColour (t.text);
        g.strokePath (p, juce::PathStrokeType (2.0f));
        if (lastVelocity == 0) return;
        const auto out = (int) rig.curve.map (lastVelocity);
        const auto dot = at (lastVelocity, out);
        g.setColour (t.accent);
        g.fillEllipse (juce::Rectangle<float> (8, 8).withCentre (dot));
        g.setFont (t.getFont (t.smallSize, true, true));
        g.drawText ("Last key " + juce::String (lastVelocity) + " to " + juce::String (out), r.toNearestInt().withTrimmedLeft (8).removeFromTop (18), juce::Justification::centredLeft);
    }

    void paintReport (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        const auto& t = theme();
        const auto& report = rig.report;
        if (report.name.isEmpty() || report.error.isNotEmpty()) return;

        const auto line = juce::roundToInt (t.bodySize * 1.6f);
        juce::StringArray notes = report.findings;
        if (report.overlapping) notes.add ("Notes overlapped, so treat this as approximate");
        const auto atVolume = report.loudestPeakDb + rig.engine.masterDb.load() + rig.engine.patchTrimDb.load();
        notes.add ("Loudest single note at your volume: " + juce::String (atVolume, 1) + " dB. The limiter starts at -1 dB");
        if (rig.previousSummary.isNotEmpty()) notes.add ("Before: " + rig.previousSummary);

        auto text = area.removeFromBottom (juce::jmin (area.getHeight(), notes.size() * line));
        for (int i = 0; i < notes.size(); ++i)
        {
            g.setColour (i < report.findings.size() ? t.text : t.textMuted);
            g.setFont (t.getFont (t.bodySize, false, true));
            g.drawFittedText (notes[i], text.removeFromTop (line), juce::Justification::centredLeft, 1, 0.7f);
        }
        area.removeFromBottom (juce::roundToInt (t.gap));

        // The numbers sit under their points.
        const auto small = juce::roundToInt (t.smallSize * 1.6f);
        if (area.getHeight() < 3 * small + 60) return;
        auto table = area.removeFromBottom (3 * small);
        const auto names = juce::roundToInt (t.smallSize * 6);
        const auto r = paintAxes (g, area.withTrimmedLeft (names), {}, "Loudness of each key strength").reduced (0, 4);
        const auto step = r.getWidth() / (float) report.steps.size();
        const auto cells = [&] (const juce::String& name, juce::Colour colour, auto&& value)
        {
            auto rowArea = table.removeFromTop (small);
            g.setFont (t.getFont (t.smallSize, false, true));
            g.setColour (t.textMuted);
            g.drawText (name, rowArea.removeFromLeft (names), juce::Justification::centredLeft);
            g.setColour (colour);
            for (size_t i = 0; i < report.steps.size(); ++i)
                g.drawFittedText (value (i), juce::Rectangle<float> (r.getX() + step * (float) i, (float) rowArea.getY(), step, (float) small).toNearestInt(), juce::Justification::centred, 1, 0.7f);
        };
        cells ("Strength", t.textMuted, [&] (size_t i) { return juce::String (VelocityReport::velocities[i]); });
        cells ("Peak dB", t.text, [&] (size_t i) { return juce::String (report.steps[i].peakDb, 1); });
        cells ("Bright Hz", t.text, [&] (size_t i) { return juce::String (juce::roundToInt (report.steps[i].centroidHz)); });

        juce::Path p;
        for (size_t i = 0; i < report.steps.size(); ++i)
        {
            const juce::Point<float> at { r.getX() + step * ((float) i + 0.5f), juce::jmap (juce::jlimit (-60.0f, 0.0f, report.steps[i].peakDb), -60.0f, 0.0f, r.getBottom(), r.getY()) };
            if (i == 0) p.startNewSubPath (at); else p.lineTo (at);
            g.setColour (t.text);
            g.fillEllipse (juce::Rectangle<float> (5, 5).withCentre (at));
        }
        g.strokePath (p, juce::PathStrokeType (2.0f));
    }

    void paintSweep (juce::Graphics& g, juce::Rectangle<int> area) const
    {
        const auto& t = theme();
        constexpr const char* how[] { "Play softly, as in a quiet passage", "Play at a comfortable medium strength", "Play as hard as you ever would" };
        const auto text = [&] (const juce::String& s, float size, bool strong, juce::Colour colour, float lines)
        {
            g.setColour (colour);
            g.setFont (t.getFont (size, strong, true));
            g.drawFittedText (s, area.removeFromTop (juce::roundToInt (size * 1.3f * lines)), juce::Justification::topLeft, (int) lines, 0.8f);
            area.removeFromTop (juce::roundToInt (t.gap));
        };
        text ("Step " + juce::String (rig.sweep.getStep() + 1) + " of 3", t.bodySize, false, t.textMuted, 1);
        text (how[rig.sweep.getStep()], t.titleSize * 0.6f, true, t.text, 2);
        text (juce::String (rig.sweep.getCount()) + " of " + juce::String (VelocitySweep::strikesPerStep) + " notes", t.titleSize * 0.6f, true, t.accent, 1);
        text ("Single notes, on different parts of the keyboard. Esc cancels", t.bodySize, false, t.textMuted, 2);
    }

    RigController& rig;
    RowList touch, sound;
    juce::Rectangle<int> leftArea, rightArea, curveArea, reportArea;
    int divider = 0, lastVelocity = 0;
    juce::String drawn;
};
