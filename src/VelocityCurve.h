#pragma once
#include <juce_core/juce_core.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

// Velocity map. Changed on the message thread, read lock-free on the MIDI thread.
class VelocityCurve
{
public:
    enum Preset { linear, soft, hard, custom, myTouch, numPresets };
    // Raw velocities of the player's soft, medium and loud strikes.
    struct Touch { int quiet = 0, medium = 0, loud = 0; };

    VelocityCurve() { rebuild(); }

    static const char* name (int preset)
    {
        constexpr const char* names[] { "Linear", "Soft", "Hard", "Custom", "My touch" };
        return names[preset];
    }

    void set (int newPreset)
    {
        preset = juce::jlimit (0, numPresets - 1, newPreset);
        if (preset == myTouch && ! hasTouch()) preset = linear;
        rebuild();
    }

    void next() { set (preset == custom && ! hasTouch() ? linear : (preset + 1) % numPresets); }

    void setExponent (double e) { exponent = juce::jlimit (0.3, 3.0, e); rebuild(); }

    // My touch only: above 1 pushes soft notes further below loud ones.
    void setContrast (double c) { contrast = juce::jlimit (0.5, 2.5, c); rebuild(); }

    // Extra contrast for the loaded patch only, on top of any preset. 1 = none.
    void setPatchOffset (double o) { patchOffset = juce::jlimit (0.5, 2.0, o); rebuild(); }

    // False, changing nothing, if the three levels are too close to tell apart.
    bool setTouch (Touch t)
    {
        if (t.quiet < 1 || t.medium < t.quiet + 5 || t.loud < t.medium + 5 || t.loud > 127) return false;
        touch = t;
        rebuild();
        return true;
    }

    int getPreset() const      { return preset; }
    double getExponent() const { return exponent; }
    double getContrast() const { return contrast; }
    double getPatchOffset() const { return patchOffset; }
    Touch getTouch() const     { return touch; }
    bool hasTouch() const      { return touch.loud > 0; }

    juce::uint8 map (int velocity) const noexcept { return table[(size_t) (velocity & 127)]; }

private:
    double shape (double v) const
    {
        if (preset == myTouch)
        {
            // Strikes land on typical pp, mf and ff values, with straight lines between them.
            const std::pair<double, double> points[] { { 1, 1 }, { touch.quiet, 8 }, { touch.medium, 58 }, { touch.loud, 120 }, { 127, 127 } };
            for (size_t i = 1; i < std::size (points); ++i)
                if (v <= points[i].first && points[i].first > points[i - 1].first)
                    return 127.0 * std::pow (juce::jmap (v, points[i - 1].first, points[i].first, points[i - 1].second, points[i].second) / 127.0, contrast);
            return 127;
        }
        const auto power = preset == soft ? 0.6 : preset == hard ? 1.6 : preset == custom ? exponent : 1.0;
        return 127.0 * std::pow (v / 127.0, power);
    }

    void rebuild()
    {
        table[0] = 0; // note-on with velocity 0 is a note-off
        for (int v = 1; v < 128; ++v)
            table[(size_t) v] = (juce::uint8) juce::jlimit (1, 127, juce::roundToInt (127.0 * std::pow (shape (v) / 127.0, patchOffset)));
    }

    std::array<std::atomic<juce::uint8>, 128> table {};
    int preset = linear;
    double exponent = 1.0, contrast = 1.0, patchOffset = 1.0;
    Touch touch;
};

// Guided soft / medium / loud strikes.
class VelocitySweep
{
public:
    static constexpr int strikesPerStep = 8;

    bool isActive() const { return step < 3; }
    int getStep() const   { return step; }
    int getCount() const  { return isActive() ? (int) strikes[(size_t) step].size() : 0; }
    void start()          { strikes = {}; step = 0; }
    void cancel()         { step = 3; }

    // True when this strike completes the sweep.
    bool add (int velocity)
    {
        if (! isActive()) return false;
        auto& s = strikes[(size_t) step];
        s.push_back (velocity);
        if ((int) s.size() < strikesPerStep) return false;
        return ++step == 3;
    }

    VelocityCurve::Touch result() const { return { median (strikes[0]), median (strikes[1]), median (strikes[2]) }; }

    juce::String describe() const
    {
        juce::StringArray parts;
        for (size_t i = 0; i < 3; ++i)
        {
            const auto [lo, hi] = std::minmax_element (strikes[i].begin(), strikes[i].end());
            constexpr const char* names[] { "soft", "medium", "loud" };
            parts.add (juce::String (names[i]) + " " + juce::String (*lo) + "-" + juce::String (*hi) + " (middle " + juce::String (median (strikes[i])) + ")");
        }
        return parts.joinIntoString (", ");
    }

private:
    static int median (std::vector<int> v)
    {
        std::sort (v.begin(), v.end());
        return v.empty() ? 0 : v[v.size() / 2];
    }

    std::array<std::vector<int>, 3> strikes;
    int step = 3;
};
