#include "PianoUsb.h"
#define NOMINMAX
#include <windows.h>
#include <cfgmgr32.h>
#include <vector>

static constexpr auto usbId = L"USB\\VID_0499&PID_1718";

bool PianoUsb::isConnected()
{
    constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG size = 0;
    if (CM_Get_Device_ID_List_SizeW (&size, usbId, flags) != CR_SUCCESS || size < 2) return false;
    std::vector<wchar_t> ids (size);
    return CM_Get_Device_ID_ListW (usbId, ids.data(), size, flags) == CR_SUCCESS && ids[0] != 0;
}

bool PianoUsb::ownsInterface (const juce::String& path)
{
    // \\?\SWD#MMDEVAPI#name#{guid}  ->  SWD\MMDEVAPI\name
    if (! path.startsWith ("\\\\?\\")) return false;
    auto id = path.substring (4).upToLastOccurrenceOf ("#{", false, false).replaceCharacter ('#', '\\');

    DEVINST node = 0;
    if (CM_Locate_DevNodeW (&node, const_cast<wchar_t*> (id.toWideCharPointer()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return false;

    do
    {
        wchar_t name[MAX_DEVICE_ID_LEN + 1] {};
        if (CM_Get_Device_IDW (node, name, MAX_DEVICE_ID_LEN, 0) == CR_SUCCESS
            && juce::String (name).startsWithIgnoreCase (juce::String (usbId)))
            return true;
    } while (CM_Get_Parent (&node, node, 0) == CR_SUCCESS);

    return false;
}
