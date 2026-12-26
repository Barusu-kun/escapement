#include "AudioEngine.h"
#include "PianoUsb.h"
#include "RigController.h"
#include "ui/SettingsView.h"
#include "ui/SoundView.h"
#include "ui/SoundsView.h"
#include "VelocityCurve.h"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <windows.h>

static std::atomic<int> allocations { 0 };
void* operator new (std::size_t n)                   { ++allocations; if (auto* p = std::malloc (n ? n : 1)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept              { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }

static int failures = 0;
static void check (bool ok, const char* what)
{
    std::printf ("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (! ok) ++failures;
}

struct FakeDevice final : juce::AudioIODevice
{
    FakeDevice() : AudioIODevice ("fake", "fake") {}
    juce::StringArray getOutputChannelNames() override { return {}; }
    juce::StringArray getInputChannelNames() override { return {}; }
    juce::Array<double> getAvailableSampleRates() override { return {}; }
    juce::Array<int> getAvailableBufferSizes() override { return {}; }
    int getDefaultBufferSize() override { return 128; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 128; }
    double getCurrentSampleRate() override { return 44100.0; }
    int getCurrentBitDepth() override { return 16; }
    juce::BigInteger getActiveOutputChannels() const override { return {}; }
    juce::BigInteger getActiveInputChannels() const override { return {}; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
};

// Plugins need their window messages, which nothing else delivers here.
static void runMessages (int ms)
{
    const auto end = GetTickCount64() + (ULONGLONG) ms;
    for (MSG m; GetTickCount64() < end; Sleep (1))
        while (PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage (&m); DispatchMessageW (&m); }
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceRuntime;
    static AudioEngine engine;
    static float left[128], right[128];
    float* out[] { left, right };

    // Renders some blocks and returns the peak of the last one.
    const auto peakAfter = [&] (int blocks)
    {
        float peak = 0;
        for (int b = 0; b < blocks; ++b)
        {
            engine.render (out, 2, 128);
            peak = 0;
            for (int i = 0; i < 128; ++i) peak = juce::jmax (peak, std::abs (left[i]), std::abs (right[i]));
        }
        return peak;
    };

    FakeDevice device;
    engine.audioDeviceAboutToStart (&device);

    check (peakAfter (1) == 0.0f, "silent with no notes");
    engine.postMidi ({ 0x90, 69, 100 });
    check (peakAfter (20) > 0.01f, "note-on sounds");
    engine.postMidi ({ 0x80, 69, 0 });
    check (peakAfter (400) < 0.0001f, "note-off releases");

    engine.postMidi ({ 0xb0, 64, 127 });
    engine.postMidi ({ 0x90, 69, 100 });
    engine.postMidi ({ 0x80, 69, 0 });
    check (peakAfter (100) > 0.01f, "pedal holds a released note");
    engine.postMidi ({ 0xb0, 64, 0 });
    check (peakAfter (400) < 0.0001f, "pedal-up releases it");

    engine.postMidi ({ 0xb0, 64, 127 });
    engine.postMidi ({ 0x90, 60, 127 });
    peakAfter (10);
    engine.panic();
    check (peakAfter (400) < 0.0001f, "panic silences held and sustained notes");

    engine.postMidi ({ 0x90, 60, 60 });
    check (peakAfter (20) > 0.063f, "a normal key press is above -24 dBFS at the starting volume");
    engine.panic();
    peakAfter (400);

    engine.playSoundCheck();
    check (peakAfter (20) > 0.063f, "sound check is audible");
    check (peakAfter (600) < 0.0001f, "sound check stops by itself");

    engine.masterDb = 0.0f;
    for (int n = 21; n <= 108; ++n) engine.postMidi ({ 0x90, (juce::uint8) n, 127 });
    float loudest = 0;
    for (int b = 0; b < 300; ++b) loudest = juce::jmax (loudest, peakAfter (1));
    check (loudest > 0.5f && loudest <= SafetyLimiter::ceiling, "88 loud keys stay under the limiter ceiling");

    SafetyLimiter limiter;
    limiter.prepare (44100.0);
    left[0] = std::numeric_limits<float>::quiet_NaN(); right[0] = 50.0f; left[1] = 0.1f; right[1] = 0.1f;
    limiter.process (out, 2, 2);
    check (left[0] == 0.0f && right[0] <= SafetyLimiter::ceiling, "limiter removes NaN and huge peaks");
    limiter.prepare (44100.0);
    left[0] = right[0] = 0.5f;
    limiter.process (out, 2, 1);
    check (left[0] == 0.5f, "limiter leaves normal levels alone");

    const auto before = allocations.load();
    for (int b = 0; b < 200; ++b)
    {
        engine.postMidi ({ 0x90, (juce::uint8) (40 + b % 40), 90 });
        engine.audioDeviceIOCallbackWithContext (nullptr, 0, out, 2, 128, {});
    }
    check (allocations.load() == before, "audio callback makes no C++ heap allocations");

    engine.panic();
    peakAfter (400);
    for (int i = 0; i < 3000; ++i) engine.postMidi ({ 0x90, 60, 100 });
    check (peakAfter (400) < 0.0001f, "MIDI queue overflow cannot leave a stuck note");

    check (PianoUsb::nameLooksLikePiano ("Digital Piano-1") && ! PianoUsb::nameLooksLikePiano ("Focusrite USB ASIO"), "piano name matching");
    check (! PianoUsb::ownsInterface ("Microsoft GS Wavetable Synth"), "non-USB port is not the piano");

    auto blocked = MidiRouter::isVoiceChange ({ 0xc0, 48, 0 });
    for (int cc : { 0, 32, 91, 93 }) blocked &= MidiRouter::isVoiceChange ({ 0xb0, (juce::uint8) cc, 64 });
    check (blocked && ! MidiRouter::isVoiceChange ({ 0xb0, 64, 127 }) && ! MidiRouter::isVoiceChange ({ 0x90, 91, 80 }),
           "choosing a piano voice never reaches the plugin, notes and pedal do");

    Theme look;
    look.accent = juce::Colour (0x80123456);
    look.gap = 7;
    Theme readBack;
    check (Theme::fromJson (look.toJson(), readBack).wasOk() && readBack.toJson() == look.toJson() && readBack.accent == look.accent, "a theme reads back as written");
    auto refused = true;
    for (auto* bad : { "{ broken", "[]", "{\"colours\":{\"accent\":\"red\"}}", "{\"fonts\":{\"body\":0}}", "{\"layout\":{\"gap\":\"wide\"}}" })
    {
        const auto result = Theme::fromJson (bad, readBack);
        std::printf ("INFO  theme %s: %s\n", bad, result.wasOk() ? "ACCEPTED" : result.getErrorMessage().toRawUTF8());
        refused &= result.failed() && readBack.gap == 7;
    }
    check (refused, "a broken theme is refused and the last good one stays");
    const auto digits = look.getFont (20, false, true);
    check (digits.getTypefacePtr()->getName().startsWith ("Inter")
             && std::abs (juce::GlyphArrangement::getStringWidth (digits, "1111") - juce::GlyphArrangement::getStringWidth (digits, "8888")) < 0.01f,
           "the font is built in and its live numbers do not jitter");

    VelocityCurve curve;
    auto ordered = true;
    for (int p = 0; p < VelocityCurve::numPresets; ++p)
    {
        if (p == VelocityCurve::myTouch) ordered &= curve.setTouch ({ 28, 62, 84 });
        curve.set (p);
        ordered &= curve.getPreset() == p && curve.map (0) == 0 && curve.map (1) >= 1 && curve.map (127) == 127;
        for (int v = 2; v < 128; ++v) ordered &= curve.map (v) >= curve.map (v - 1);
    }
    check (ordered, "every velocity curve rises, keeps note-off at 0 and reaches 127");
    check (curve.map (28) == 8 && curve.map (62) == 58 && curve.map (84) == 120, "My touch maps soft, medium and loud strikes");
    curve.setTouch ({ 1, 42, 112 });
    const auto spread = [&] { return curve.map (112) - curve.map (42); };
    const auto normal = spread();
    curve.setContrast (1.5);
    check (normal >= 60 && spread() > normal && curve.map (127) == 127 && curve.map (0) == 0, "contrast widens the gap between medium and loud");
    std::printf ("INFO  your touch, raw 24/42/70/88/112 plays at");
    curve.setContrast (1.0);
    for (int v : { 24, 42, 70, 88, 112 }) std::printf (" %d", curve.map (v));
    std::printf ("\n");
    curve.set (VelocityCurve::soft);
    const auto softer = curve.map (64);
    curve.set (VelocityCurve::hard);
    check (softer > 64 && curve.map (64) < 64, "Soft plays louder and Hard quieter than linear");
    check (! curve.setTouch ({ 60, 62, 64 }), "an unclear velocity test is refused");

    VelocitySweep sweep;
    sweep.start();
    auto finished = false;
    for (int level : { 20, 60, 110 })
        for (int i = 0; i < VelocitySweep::strikesPerStep; ++i) finished = sweep.add (level + i);
    check (finished && sweep.result().quiet == 24 && sweep.result().loud == 114, "velocity test finishes after three steps");

    curve.set (VelocityCurve::linear);
    curve.setPatchOffset (1.5);
    check (curve.map (64) < 64 && curve.map (127) == 127, "patch contrast works on top of a preset");
    curve.setPatchOffset (1.0);

    const auto analysed = [] (std::array<float, 8> rms, float brighter)
    {
        VelocityReport r;
        for (size_t i = 0; i < 8; ++i) r.steps[i] = { rms[i] + 6.0f, rms[i], 1000.0f + brighter * (float) i };
        r.analyse();
        return r;
    };
    const auto has = [] (const VelocityReport& r, const char* text) { return r.findings.joinIntoString ("|").contains (text); };
    const auto even = analysed ({ -20, -20, -20, -20, -20, -20, -20, -20 }, 0);
    check (even.rmsSpan == 0.0f && has (even, "barely follows"), "profiler: even patch");
    const auto ceiling = analysed ({ -50, -44, -38, -32, -26, -20, -19.8f, -19.6f }, 100);
    check (has (ceiling, "flat from velocity 96") && has (ceiling, "brighter") && ! has (ceiling, "Dead zone"), "profiler: ceiling and brightness");
    const auto gap = analysed ({ -50, -44, -38, -37.9f, -26, -20, -14, -8 }, 0);
    check (has (gap, "from 48 to 64") && ! has (gap, "Ceiling"), "profiler: dead zone in the middle");
    const auto quiet = analysed ({ -90, -90, -38, -32, -26, -20, -14, -8 }, 0);
    check (has (quiet, "Silent up to velocity 32") && std::abs (quiet.rmsSpan - 30.0f) < 0.01f, "profiler: silent soft notes");

    engine.resetTiming();
    engine.masterDb = 12.0f;
    for (int n = 40; n < 60; ++n) engine.postMidi ({ 0x90, (juce::uint8) n, 127 });
    peakAfter (20);
    check (engine.limiterHits > 0 && engine.limiterWorst < 0.9f, "limiter activity is counted");
    engine.panic();
    engine.masterDb = -6.0f; // before the pause, because volume glides
    peakAfter (600);
    engine.resetTiming();
    engine.postMidi ({ 0x90, 60, 127 });
    peakAfter (20);
    check (engine.limiterHits == 0, "limiter stays idle on a single loud note");
    engine.panic();
    peakAfter (400);

    // Real plugin, if one is installed.
    const auto data = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("EscapementSelfTest");
    {
        PluginHost host (engine, data);
        host.scan ({});
        const auto surge = juce::File ("C:/Program Files/Common Files/VST3/Surge Synth Team/Surge XT.vst3").exists();
        if (! surge)
        {
            std::printf ("SKIP  Surge XT is not installed\n");
        }
        else
        {
            auto allLoad = true;
            for (int i = 0; i < host.count(); ++i)
            {
                host.load (host.instrumentId (i));
                allLoad &= host.lastError().isEmpty() && host.loaded() != nullptr;
                std::printf ("INFO  loaded %s %s\n", host.name().toRawUTF8(), host.lastError().toRawUTF8());
            }
            check (allLoad, "every installed VST3 instrument loads");
            // Samplers start empty, so the sound checks need Surge.
            host.load (host.instrumentId (host.instrumentNames().indexOf ("Surge XT")));
            std::printf ("INFO  instrument: %s\n", host.name().toRawUTF8());
            const auto loudestOf = [&] (int blocks) { float p = 0; for (int b = 0; b < blocks; ++b) p = juce::jmax (p, peakAfter (1)); return p; };
            engine.masterDb = -6.0f;
            loudestOf (50);
            engine.postMidi ({ 0x90, 60, 100 });
            const auto level = loudestOf (200);
            std::printf ("INFO  one note at velocity 100: %.1f dB\n", juce::Decibels::gainToDecibels (level));
            check (level > 0.01f, "VST3 instrument sounds");

            for (int v : { 20, 64, 120 })
            {
                engine.panic();
                loudestOf (400);
                engine.postMidi ({ 0x90, 60, (juce::uint8) v });
                std::printf ("INFO  velocity %d: %.1f dB\n", v, juce::Decibels::gainToDecibels (loudestOf (200)));
            }
            engine.panic();
            loudestOf (400);

            const auto profile = [&]
            {
                PatchProfiler profiler;
                VelocityReport r;
                const auto started = juce::Time::getMillisecondCounter();
                profiler.start (host.createCopy(), host.nameWithPatch(), 44100.0);
                while (! profiler.collect (r) && juce::Time::getMillisecondCounter() - started < 60000) juce::Thread::sleep (20);
                std::printf ("INFO  profile in %.1f s: %s; %s\n%s\n", (juce::Time::getMillisecondCounter() - started) / 1000.0,
                             r.summary().toRawUTF8(), r.findings.joinIntoString ("; ").toRawUTF8(), r.table().toRawUTF8());
                return r;
            };
            if (host.name() == "Surge XT")
            {
                check (std::abs (profile().rmsSpan) < 1.0f, "profiler finds Surge's default patch even");
                for (auto* p : host.loaded()->getParameters())
                    if (p->getName (100).containsIgnoreCase ("velocity") && p->getName (100).containsIgnoreCase ("A ")) { std::printf ("INFO  set %s\n", p->getName (100).toRawUTF8()); p->setValueNotifyingHost (0.0f); }
                loudestOf (50);
                check (profile().rmsSpan > 6.0f, "profiler sees the live patch's velocity setting through the copy");
            }

            const auto beforePlugin = allocations.load();
            for (int b = 0; b < 200; ++b)
            {
                engine.postMidi ({ (juce::uint8) (b % 2 ? 0x80 : 0x90), 64, 90 });
                engine.audioDeviceIOCallbackWithContext (nullptr, 0, out, 2, 128, {});
            }
            std::printf ("INFO  host-side allocations while hosting: %d\n", allocations.load() - beforePlugin);
            check (allocations.load() == beforePlugin, "hosting a VST3 makes no C++ heap allocations on our side");

            engine.postMidi ({ 0xb0, 64, 127 });
            for (int n : { 48, 52, 55, 60 }) engine.postMidi ({ 0x90, (juce::uint8) n, 100 });
            loudestOf (100);
            engine.panic();
            const auto tail = loudestOf (20);
            peakAfter (1000);
            const auto after = peakAfter (1);
            std::printf ("INFO  after panic: %.1f dB at once, %.1f dB after 3 s\n", juce::Decibels::gainToDecibels (tail), juce::Decibels::gainToDecibels (after));
            check (after < 0.001f, "panic silences the VST3 instrument");

            // Rigs: the live sound (velocity-sensitive by now) goes to rig 1, a default Surge to rig 2.
            const RigStore store (data.getChildFile ("rigs"));
            Rig rig;
            rig.name = juce::String::fromUTF8 ("Pi\xc3\xa8" "ce \"1\"");
            rig.instrument = host.id();
            rig.trimDb = -3.0f;
            rig.contrast = 1.2;
            rig.pianoVoice = "108/0/1";
            rig.state = host.getState();
            const auto savedTwice = store.save ("rig-1", rig) && store.save ("rig-1", rig);
            const auto back = store.load ("rig-1", true);
            check (savedTwice && back && back->name == rig.name && back->instrument == rig.instrument && back->trimDb == -3.0f
                     && std::abs (back->contrast - 1.2) < 0.001 && back->pianoVoice == rig.pianoVoice && back->state == rig.state, "a rig reads back as saved");
            check (store.load ("rig-1.previous", true).has_value(), "replacing a rig keeps the previous one");
            check (! store.load ("rig-5", true), "an empty rig is not an error");
            data.getChildFile ("rigs/rig-3.json").replaceWithText ("{ broken");
            check (! store.load ("rig-3", false), "a damaged rig file is refused");

            const auto levelAt = [&] (int velocity)
            {
                engine.panic();
                loudestOf (1000);
                engine.postMidi ({ 0x90, 60, (juce::uint8) velocity });
                const auto l = loudestOf (200);
                engine.postMidi ({ 0x80, 60, 0 });
                return juce::Decibels::gainToDecibels (l);
            };
            host.moveToSlot (1);
            check (host.preload (2, rig.instrument, rig.state) && host.load (rig.instrument, nullptr, 3) && host.activeSlot() == 3, "rigs load beside each other");
            const auto evenSpan = levelAt (120) - levelAt (20);
            const auto switchStart = juce::Time::getMillisecondCounterHiRes();
            host.select (2);
            std::printf ("INFO  switch to a loaded rig: %.1f ms\n", juce::Time::getMillisecondCounterHiRes() - switchStart);
            const auto touchSpan = levelAt (120) - levelAt (20);
            std::printf ("INFO  velocity range: default rig %.1f dB, restored rig %.1f dB\n", evenSpan, touchSpan);
            check (evenSpan < 3.0f && touchSpan > 6.0f, "each rig keeps its own sound settings");

            // Leave with the pedal and a key down, let go while away, come back.
            engine.postMidi ({ 0xb0, 64, 127 });
            engine.postMidi ({ 0x90, 60, 100 });
            loudestOf (50);
            host.select (3);
            check (loudestOf (50) < 0.001f, "the old sound does not leak into the new rig");
            engine.postMidi ({ 0x80, 60, 0 });
            engine.postMidi ({ 0xb0, 64, 0 });
            loudestOf (20);
            host.select (2);
            loudestOf (700);
            check (loudestOf (50) < 0.001f, "no stuck note when coming back to a rig");
            host.select (3);
            engine.postMidi ({ 0xb0, 64, 127 });
            loudestOf (5);
            host.select (2);
            engine.postMidi ({ 0x90, 60, 100 });
            engine.postMidi ({ 0x80, 60, 0 });
            loudestOf (300);
            check (loudestOf (50) > 0.001f, "a pedal held during the switch still sustains");
            engine.panic();
            loudestOf (400);

            host.load ({});
            check (host.activeSlot() == 0 && host.isLoaded (2), "leaving a rig keeps it loaded");
        }
    }
    // The whole path without a window or devices: save, name, link, close, come back.
    if (juce::File ("C:/Program Files/Common Files/VST3/Surge Synth Team/Surge XT.vst3").exists())
    {
        data.getChildFile ("rigs").deleteRecursively();
        auto asked = 0;
        {
            auto rig = std::make_unique<RigController> (data);
            rig->loadSounds();
            rig->askName = [&] (int n) { asked = n; };
            rig->playInstrument (rig->host.instrumentId (rig->host.instrumentNames().indexOf ("Surge XT")));
            rig->pressRig (4);
            check (rig->host.activeSlot() == 0 && rig->prompt().contains ("empty"), "an empty rig number explains itself");
            rig->beginSave();
            rig->pressRig (4);
            rig->setName (4, " Stage lead ");
            rig->beginLink();
            rig->pianoVoiceChosen ("108/0/48");
            rig->playInstrument ({});
            rig->pianoVoiceChosen ("108/0/48");
            check (asked == 4 && rig->host.activeSlot() == 4, "save, link and call a rig from the piano");

            // The same actions with the mouse, at the smallest window size.
            StageView stage (*rig);
            stage.setVisible (true);
            stage.setSize (820, 512);
            const auto click = [&] (int x, int y)
            {
                auto* button = dynamic_cast<juce::Button*> (stage.getComponentAt (x, y));
                if (button != nullptr) button->onClick();
                return button == nullptr ? juce::String() : button->getName();
            };
            const auto inside = [&]
            {
                for (auto* child : stage.getChildren())
                    if (child->isVisible() && (child->getBounds().isEmpty() || ! stage.getLocalBounds().contains (child->getBounds()))) return false;
                return true;
            };
            rig->playInstrument ({});
            const auto rowFour = click (100, 512 * 7 / 18);
            check (rowFour == "4" && rig->host.activeSlot() == 4, "clicking a rig plays it");
            const auto db = rig->engine.masterDb.load();
            for (auto* child : stage.getChildren())
                if (child->getName() == "+") click (child->getBounds().getCentreX(), child->getBounds().getCentreY());
            check (rig->engine.masterDb == db + 1.0f, "clicking changes the volume");
            const auto fitsSmall = inside();
            stage.setSize (1900, 1000);
            check (fitsSmall && inside(), "every control stays inside the window at any size");

            // Removing keeps the sound playing and can be undone; the voice link comes back too.
            rig->removeRig (4);
            const auto removed = ! rig->rigs[4] && rig->host.activeSlot() == 0 && rig->host.name() == "Surge XT" && rig->hasPreviousRig (4);
            rig->restoreRig (4);
            check (removed && rig->rigs[4] && rig->rigs[4]->name == "Stage lead" && rig->rigs[4]->pianoVoice == "108/0/48", "a removed rig can be brought back");
            // "Previous version" on the rig being played: there and back.
            const auto oldName = rig->rigs[4]->name;
            rig->setName (4, "Newer name");
            rig->beginSave(); rig->pressRig (4);
            rig->restoreRig (4);
            const auto older = rig->rigs[4] && rig->host.activeSlot() == 4 && rig->host.name() == "Surge XT";
            rig->restoreRig (4);
            check (older && rig->rigs[4] && rig->host.activeSlot() == 4, "a rig can switch to its previous version and back");
            rig->setName (4, oldName);
            rig->restoreRig (7);
            check (! rig->rigs[7] && rig->prompt().contains ("cannot be read"), "nothing to bring back is explained");
            rig->pressRig (4);

            // The library: choosing sounds without any instrument window.
            {
                auto& all = rig->library.sounds;
                const auto find = [&] (const juce::String& name, Sound::Kind kind) { for (int i = 0; i < (int) all.size(); ++i) if (all[(size_t) i].name == name && all[(size_t) i].kind == kind) return i; return -1; };
                auto readable = 0, tried = 0;
                for (size_t i = 0; i < all.size(); i += 10)
                    if (all[i].kind == Sound::Kind::surge) { ++tried; readable += rig->library.state (all[i]).has_value() ? 1 : 0; }
                std::printf ("INFO  %d sounds, %d of %d Surge files read\n", (int) all.size(), readable, tried);
                check (tried > 200 && readable == tried, "Surge's sound files are found and readable");

                const auto settle = [&] { runMessages (50); };
                rig->chooseSound (find ("Bloom", Sound::Kind::surge));
                settle();
                auto* const plugin = rig->host.loaded();
                const auto first = rig->host.getState();
                rig->chooseSound (find ("Church", Sound::Kind::surge));
                check (rig->host.activeSlot() == 0 && rig->rigs[4] && rig->host.isLoaded (4) && rig->soundName() == "Church" && rig->playingSound() >= 0
                       && rig->host.loaded() == plugin && first.getSize() > 1000, "choosing sounds leaves the rigs alone and reuses the instrument");

                // Sounds that wait for key pressure, played as the piano plays them: strikes only.
                FakeDevice speaker;
                rig->engine.audioDeviceAboutToStart (&speaker);
                rig->engine.masterDb = 0.0f;
                const auto strike = [&] (int velocity)
                {
                    std::vector<float> l ((size_t) speaker.getCurrentBufferSizeSamples()), r2 (l.size());
                    float* outs[] { l.data(), r2.data() };
                    const auto run = [&] (double seconds)
                    {
                        auto top = 0.0f;
                        for (auto n = (int) (seconds * speaker.getCurrentSampleRate() / (double) l.size()); --n >= 0;)
                        {
                            rig->engine.render (outs, 2, (int) l.size());
                            for (auto v : l) top = juce::jmax (top, std::abs (v));
                            if (n % 32 == 0) runMessages (1);
                        }
                        return top;
                    };
                    run (0.3);
                    rig->engine.postMidi ({ 0x90, 60, (juce::uint8) velocity });
                    const auto top = run (1.2);
                    rig->engine.postMidi ({ 0x80, 60, 0 });
                    run (1.0);
                    return juce::Decibels::gainToDecibels (top);
                };
                auto allSound = true, allFollow = true;
                for (auto* name : { "Erhu", "Miles Trumpet", "Talking Synth (Adult)", "Talking Synth (Alien)", "Talking Synth (Child)", "Talking Synth (Young Adult)" })
                {
                    rig->chooseSound (find (name, Sound::Kind::surge));
                    const auto soft = strike (30), hard = strike (110);
                    std::printf ("INFO  %s: soft %.1f dB, hard %.1f dB\n", name, soft, hard);
                    allSound &= rig->host.strikeAsPressure() && soft > -45.0f && hard > -25.0f;
                    allFollow &= hard > soft + 3.0f;
                }
                check (allSound, "sounds that need key pressure can be heard");
                check (allFollow, "and striking harder makes them louder");
                rig->chooseSound (find ("Erhu", Sound::Kind::surge));
                const auto erhu = rig->host.getState();
                check (rig->host.load (rig->host.id(), &erhu, 5) && rig->host.strikeAsPressure() && strike (90) > -30.0f, "a saved Erhu rig sounds without saving it again");
                rig->chooseSound (find ("Church", Sound::Kind::surge));
                check (! rig->host.strikeAsPressure(), "other sounds do not get pressure");

                const auto bad = data.getChildFile ("bad.fxp");
                bad.replaceWithText (juce::String::repeatedString ("CcnK", 40));
                auto broken = all[(size_t) find ("Bloom", Sound::Kind::surge)];
                broken.file = bad;
                check (! rig->library.state (broken), "a damaged sound file is refused");

                SoundsView browser (*rig);
                auto picture = [&] (int width, const char* name)
                {
                    const auto shots = juce::SystemStats::getEnvironmentVariable ("P143_SHOTS", {});
                    browser.setSize (width, width * 5 / 8);
                    browser.refresh();
                    juce::Image page (juce::Image::RGB, width, width * 5 / 8, true);
                    { juce::Graphics pg (page); pg.fillAll (theme().background); browser.paintEntireComponent (pg, false); }
                    if (shots.isEmpty()) return;
                    const auto file = juce::File (shots).getChildFile (juce::String (name) + ".png");
                    file.deleteFile();
                    juce::FileOutputStream out2 (file);
                    juce::PNGImageFormat().writeImageToStream (page, out2);
                };
                picture (820, "sounds-first");
                for (int i = 0; i < 3; ++i) browser.handleKey (juce::KeyPress (juce::KeyPress::rightKey));
                browser.handleKey (juce::KeyPress (juce::KeyPress::downKey));
                const auto wasPlaying = rig->playingSound();
                browser.handleKey (juce::KeyPress (juce::KeyPress::returnKey));

                // Kontakt, from sound file to sound, prepared by the real program.
                const auto dark = find ("Piano Uno - Dark", Sound::Kind::kontakt);
                rig->helperProgram = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory().getParentDirectory().getParentDirectory()
                                       .getChildFile ("Escapement_artefacts/Release/Escapement.exe");
                if (dark < 0 || ! rig->helperProgram.existsAsFile()) std::printf ("SKIP  no Piano Uno or no built program\n");
                else
                {
                    rig->chooseSound (dark);
                    check (rig->waitingSound == dark && rig->playingSound() != dark, "a new Kontakt sound waits while the old one keeps playing");
                    picture (980, "sounds-preparing");
                    const auto until = juce::Time::getMillisecondCounter() + 40000;
                    while (rig->waitingSound >= 0 && juce::Time::getMillisecondCounter() < until) { rig->tick(); runMessages (100); }
                    check (rig->playingSound() == dark && rig->soundName() == "Piano Uno - Dark" && rig->host.name().startsWith ("Kontakt"), "a Kontakt sound plays without its window");
                    if (auto copy = rig->host.createCopy())
                    {
                        copy->prepareToPlay (44100.0, 512);
                        juce::AudioBuffer<float> b (juce::jmax (2, copy->getTotalNumOutputChannels()), 512);
                        auto heard = 0.0f;
                        for (int i = 0; i < 400 && heard < 0.001f; ++i)
                        {
                            juce::MidiBuffer m;
                            if (i % 80 == 0) m.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                            b.clear();
                            copy->processBlock (b, m);
                            heard = juce::jmax (heard, b.getMagnitude (0, 0, 512));
                            runMessages (5);
                        }
                        copy->releaseResources();
                        check (heard > 0.001f, "and it makes sound");
                    }
                    const auto again = juce::Time::getMillisecondCounter();
                    rig->playInstrument ({});
                    rig->chooseSound (dark);
                    check (rig->playingSound() == dark, "a prepared sound plays at once");
                    std::printf ("INFO  prepared sound chosen again in %d ms\n", (int) (juce::Time::getMillisecondCounter() - again));
                    picture (820, "sounds-kontakt");
                }
                juce::ignoreUnused (wasPlaying);
                rig->helperProgram = juce::File();
                rig->pressRig (4);
            }

            // Every settings page and the sound page, small and large.
            ThemeFile themeFile (data.getChildFile ("theme.json"));
            themeFile.poll();
            SettingsView settings (*rig, themeFile);
            SoundView sounds (*rig);
            auto pagesWork = true;
            for (auto size : { 820, 1900 })
                for (int i = 0; i < (int) settings.getSections().size(); ++i)
                {
                    settings.setSize (size, size / 2);
                    sounds.setSize (size, size / 2);
                    settings.open (i);
                    sounds.refresh();
                    for (auto& row : settings.getSections()[(size_t) i].rows())
                    {
                        const auto choices = row.options ? row.options().size() : 0;
                        auto ok = choices > 0 || (row.text && row.text().isNotEmpty()) || ! row.actions.empty(); // never a blank row
                        if (row.options) ok &= row.chosen() < juce::jmax (1, choices) && row.choose != nullptr;
                        for (auto& a : row.actions) ok &= a.run != nullptr;
                        if (! ok) std::cout << "      bad row: " << settings.getSections()[(size_t) i].name << ", " << row.label << ", choices " << choices << std::endl;
                        pagesWork &= ok;
                    }
                    juce::Image image (juce::Image::ARGB, size, size / 2, true);
                    juce::Graphics g (image);
                    settings.paintEntireComponent (g, false);
                    sounds.paintEntireComponent (g, false);
                    if (const auto shots = juce::SystemStats::getEnvironmentVariable ("P143_SHOTS", {}); shots.isNotEmpty()) // pictures for review
                    {
                        juce::Image page (juce::Image::RGB, size, size / 2, true);
                        { // drawing ends with the Graphics
                            juce::Graphics pg (page);
                            pg.fillAll (theme().background);
                            settings.paintEntireComponent (pg, false);
                        }
                        juce::FileOutputStream picture (juce::File (shots).getChildFile (settings.getSections()[(size_t) i].name + juce::String (size) + ".png"));
                        juce::PNGImageFormat().writeImageToStream (page, picture);
                    }
                }
            check (pagesWork, "every settings page opens, with working rows");

            const auto pick = [&] (const char* section, const char* label, int choice)
            {
                for (auto& s : settings.getSections())
                    if (s.name == section)
                        for (auto& row : s.rows()) if (row.label == label) { row.choose (choice); return row.chosen() == choice; }
                return false;
            };
            const auto looks = pick ("Appearance", "Accent", 2) && pick ("Appearance", "Size", 1) && pick ("General", "Always on top", 0) && pick ("Piano", "Its own sound", 1);
            Theme saved;
            check (looks && Theme::fromJson (themeFile.file.loadFileAsString(), saved).wasOk() && saved.accent == juce::Colour (0xff6fb1ff) && saved.scale == 1.25f, "look settings apply and are written to the theme file");
            theme() = Theme();
            check (Autostart::set (true, "Escapement self-test") && Autostart::isOn ("Escapement self-test") && Autostart::set (false, "Escapement self-test") && ! Autostart::isOn ("Escapement self-test"),
                   "starting with Windows can be turned on and off");
            rig->audio.restore ("ASIO - Not here", 256);
            rig->windowState = "10 20 900 640";

            rig->changeTrim (-5.0f);
        }
        auto rig = std::make_unique<RigController> (data);
        rig->loadSounds();
        check (rig->host.activeSlot() == 4 && rig->rigs[4]->name == "Stage lead" && rig->engine.patchTrimDb == -5.0f && rig->host.name() == "Surge XT",
               "closing and reopening brings the last sound back");
        check (rig->alwaysOnTop && rig->midi.isLocalOff() && rig->audio.getManualChoice() == "ASIO - Not here" && rig->audio.getRequestedBuffer() == 256 && rig->windowState == "10 20 900 640",
               "settings are remembered");
    }
    data.deleteRecursively();

    std::printf ("INFO  piano on USB: %s\n", PianoUsb::isConnected() ? "yes" : "no");
    for (auto& d : juce::MidiInput::getAvailableDevices())
        std::printf ("INFO  MIDI in '%s' owned by piano USB: %s  [%s]\n", d.name.toRawUTF8(),
                     PianoUsb::ownsInterface (d.identifier) ? "yes" : "no", d.identifier.toRawUTF8());
    return failures == 0 ? 0 : 1;
}
