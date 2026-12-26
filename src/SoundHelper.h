#pragma once
#include <juce_core/juce_core.h>
#include <memory>
#include <vector>

// Kontakt only opens its sound files through its own window. A second copy of this program does that once per sound,
// on a desktop nobody sees, and keeps the result. A crash or a hidden question there cannot reach the music.
class SoundHelper
{
public:
    SoundHelper();
    ~SoundHelper(); // stops the helper

    bool start (const juce::File& program, const juce::String& plugin, const juce::File& sound, const juce::File& result);
    bool isRunning();  // also ends one that takes too long
    void stop();

private:
    struct Process;
    std::unique_ptr<Process> process;
};

// What the helper does. Returns the exit code.
int prepareSound (const juce::StringArray& arguments);
constexpr auto prepareSwitch = "--prepare-sound";

// Name and folder of every Native Instruments library, as their installers register them.
std::vector<std::pair<juce::String, juce::String>> installedLibraries();
