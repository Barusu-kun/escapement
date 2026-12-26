#pragma once
#include <juce_core/juce_core.h>

namespace PianoUsb
{
    bool isConnected();
    // True if the WinMM device interface path sits under the P-143's USB device.
    bool ownsInterface (const juce::String& interfacePath);

    inline bool nameLooksLikePiano (const juce::String& name)
    {
        for (auto* known : { "Digital Piano", "P-143", "P-145", "Yamaha" })
            if (name.containsIgnoreCase (known)) return true;
        return false;
    }
}
