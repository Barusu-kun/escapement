#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"

// Every look setting. Defaults are here; theme.json overrides them while the program runs.
struct Theme
{
    // Neutral greys plus one accent, used only for what is active or needs attention.
    juce::Colour background { 0xff111111 }, surface { 0xff1d1d1d }, line { 0xff333333 },
                 text { 0xfff4f4f4 }, textMuted { 0xff949494 }, accent { 0xffffb000 }, onAccent { 0xff111111 };
    float margin = 24, gap = 8, rowHeight = 36, headerHeight = 48, rigListWidth = 320, rounding = 4, lineWidth = 1, meterHeight = 4;
    float scale = 1; // the whole interface; plugin windows keep their own size
    float titleSize = 56, rigSize = 20, bodySize = 15, smallSize = 13;
    float fadeMs = 120, meterFallDbPerSecond = 24;
    juce::String font { "Inter" }; // or any font installed in Windows

    // One list for reading, writing and checking.
    template <typename Self, typename Fn>
    static void visit (Self& t, Fn&& f)
    {
        f ("colours", "background", t.background);     f ("colours", "surface", t.surface);
        f ("colours", "line", t.line);                 f ("colours", "text", t.text);
        f ("colours", "textMuted", t.textMuted);       f ("colours", "accent", t.accent);
        f ("colours", "onAccent", t.onAccent);
        f ("layout", "scale", t.scale);
        f ("layout", "margin", t.margin);              f ("layout", "gap", t.gap);
        f ("layout", "rowHeight", t.rowHeight);        f ("layout", "headerHeight", t.headerHeight);
        f ("layout", "rigListWidth", t.rigListWidth);  f ("layout", "rounding", t.rounding);
        f ("layout", "lineWidth", t.lineWidth);        f ("layout", "meterHeight", t.meterHeight);
        f ("fonts", "family", t.font);                 f ("fonts", "title", t.titleSize);
        f ("fonts", "rig", t.rigSize);                 f ("fonts", "body", t.bodySize);
        f ("fonts", "small", t.smallSize);
        f ("motion", "fadeMs", t.fadeMs);              f ("motion", "meterFallDbPerSecond", t.meterFallDbPerSecond);
    }

    juce::String toJson() const
    {
        juce::var root (new juce::DynamicObject());
        const auto put = [&] (const char* group, const char* name, const juce::var& value)
        {
            if (! root.hasProperty (group)) root.getDynamicObject()->setProperty (group, new juce::DynamicObject());
            root[group].getDynamicObject()->setProperty (name, value);
        };
        visit (*this, [&] (const char* group, const char* name, const auto& value)
        {
            if constexpr (std::is_same_v<std::decay_t<decltype (value)>, juce::Colour>)
                put (group, name, "#" + (value.isOpaque() ? value.toDisplayString (false) : value.toDisplayString (true)));
            else put (group, name, value);
        });
        return juce::JSON::toString (root);
    }

    // Missing entries keep their default. Any bad value refuses the whole text and names the culprit.
    static juce::Result fromJson (const juce::String& json, Theme& result)
    {
        juce::var root;
        if (const auto parsed = juce::JSON::parse (json, root); parsed.failed()) return parsed;
        if (root.getDynamicObject() == nullptr) return juce::Result::fail ("not a JSON object");

        Theme t;
        juce::String bad;
        visit (t, [&] (const char* group, const char* name, auto& value)
        {
            const auto v = root[group][name];
            if (v.isVoid()) return;
            using T = std::decay_t<decltype (value)>;
            auto ok = false;
            if constexpr (std::is_same_v<T, juce::Colour>)
            {
                const auto hex = v.toString().trimCharactersAtStart ("#");
                ok = v.isString() && (hex.length() == 6 || hex.length() == 8) && hex.containsOnly ("0123456789abcdefABCDEF");
                if (ok) value = juce::Colour::fromString (hex.length() == 6 ? "ff" + hex : hex);
            }
            else if constexpr (std::is_same_v<T, juce::String>)
            {
                ok = v.isString() && v.toString().isNotEmpty();
                if (ok) value = v.toString();
            }
            else
            {
                const auto isFontSize = juce::String (group) == "fonts";
                ok = (v.isInt() || v.isInt64() || v.isDouble()) && (double) v >= (isFontSize ? 6.0 : 0.0) && (double) v <= 1000.0;
                if (ok) value = (float) v;
            }
            if (! ok && bad.isEmpty()) bad = juce::String (group) + "." + name;
        });
        if (bad.isNotEmpty()) return juce::Result::fail ("bad value for " + bad);
        result = t;
        return juce::Result::ok();
    }

    // tabular: every digit is equally wide, so live values do not jitter.
    juce::Font getFont (float size, bool strong = false, bool tabular = false) const
    {
        static const auto regular = load ("InterRegular_ttf"), semiBold = load ("InterSemiBold_ttf");
        auto options = font == "Inter" ? juce::FontOptions (strong ? semiBold : regular).withHeight (size)
                                       : juce::FontOptions (font, size, strong ? juce::Font::bold : juce::Font::plain);
        return tabular ? options.withFeatureEnabled ("tnum") : options;
    }

private:
    static juce::Typeface::Ptr load (const char* resource)
    {
        int size = 0;
        const auto* data = BinaryData::getNamedResource (resource, size);
        return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);
    }
};

// The look in use. Message thread only.
inline Theme& theme() { static Theme t; return t; }

// Applies theme.json when it changes; a broken file leaves the last good look.
class ThemeFile
{
public:
    explicit ThemeFile (juce::File f) : file (std::move (f)) {}

    // True if the look or the message changed.
    bool poll()
    {
        if (! file.existsAsFile())
        {
            if (std::exchange (written, true)) return false;
            file.getParentDirectory().createDirectory();
            file.replaceWithText (Theme().toJson());
        }
        const auto modified = file.getLastModificationTime();
        if (modified == seen) return false;
        seen = modified;
        const auto result = Theme::fromJson (file.loadFileAsString(), theme());
        problem = result.wasOk() ? juce::String() : "theme.json was not applied: " + result.getErrorMessage();
        if (problem.isNotEmpty()) juce::Logger::writeToLog (problem);
        return true;
    }

    // Keeps what the settings page changed in theme().
    void save()
    {
        if (problem.isNotEmpty()) file.copyFileTo (file.withFileExtension ("broken.json")); // never lose a hand edit
        file.replaceWithText (theme().toJson());
        seen = file.getLastModificationTime();
        problem.clear();
    }

    juce::String problem;
    const juce::File file;

private:
    juce::Time seen;
    bool written = false;
};
