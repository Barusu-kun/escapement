#include <juce_audio_processors/juce_audio_processors.h>
#include "SoundHelper.h"
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

struct SoundHelper::Process
{
    ~Process()
    {
        if (job != nullptr) CloseHandle (job); // ends the helper too
        if (handle != nullptr) CloseHandle (handle);
        if (desktop != nullptr) CloseDesktop (desktop);
    }
    HANDLE job = nullptr, handle = nullptr;
    HDESK desktop = nullptr;
    juce::uint32 started = juce::Time::getMillisecondCounter();
};

SoundHelper::SoundHelper() = default;
SoundHelper::~SoundHelper() = default;
void SoundHelper::stop() { process.reset(); }

bool SoundHelper::start (const juce::File& program, const juce::String& plugin, const juce::File& sound, const juce::File& result)
{
    stop();
    auto p = std::make_unique<Process>();
    p->job = CreateJobObjectW (nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
    // Anything Kontakt itself starts, such as its licence service, is left alone.
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    if (p->job == nullptr || ! SetInformationJobObject (p->job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) return false;

    // Its windows live on their own desktop: never visible, and unable to take the keyboard.
    wchar_t desktopName[] = L"EscapementHelper";
    p->desktop = CreateDesktopW (desktopName, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (p->desktop == nullptr) return false;

    juce::String command;
    for (auto& a : { program.getFullPathName(), juce::String (prepareSwitch), plugin, sound.getFullPathName(), result.getFullPathName() }) command << a.quoted() << ' ';
    std::wstring line (command.toWideCharPointer());
    STARTUPINFOW info {};
    info.cb = sizeof info;
    info.lpDesktop = desktopName;
    PROCESS_INFORMATION made {};
    if (! CreateProcessW (program.getFullPathName().toWideCharPointer(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &info, &made)) return false;
    p->handle = made.hProcess;
    // Windows runs programs without a visible window at reduced speed; this asks for the normal one.
    PROCESS_POWER_THROTTLING_STATE speed { PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0 };
    SetProcessInformation (made.hProcess, ProcessPowerThrottling, &speed, sizeof speed);
    const auto held = AssignProcessToJobObject (p->job, made.hProcess);
    if (held) ResumeThread (made.hThread); else TerminateProcess (made.hProcess, 1);
    CloseHandle (made.hThread);
    if (held) process = std::move (p);
    return held;
}

bool SoundHelper::isRunning()
{
    if (process == nullptr) return false;
    if (WaitForSingleObject (process->handle, 0) == WAIT_TIMEOUT && juce::Time::getMillisecondCounter() - process->started < 90000) return true;
    stop();
    return false;
}

static void runMessages (int ms)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) ms;
    for (MSG m; juce::Time::getMillisecondCounter() < end; Sleep (2))
        while (PeekMessageW (&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage (&m); DispatchMessageW (&m); }
}

// Drops the file on the innermost window that takes files, exactly as Explorer would.
static bool dropFile (HWND top, const juce::File& file)
{
    HWND window = nullptr;
    EnumChildWindows (top, [] (HWND h, LPARAM result) -> BOOL { if (GetPropW (h, L"OleDropTargetInterface") != nullptr) *reinterpret_cast<HWND*> (result) = h; return TRUE; }, reinterpret_cast<LPARAM> (&window));
    if (window == nullptr) return false;
    ComPtr<IDropTarget> target = static_cast<IDropTarget*> (GetPropW (window, L"OleDropTargetInterface"));

    PIDLIST_ABSOLUTE id = nullptr;
    if (FAILED (SHParseDisplayName (file.getFullPathName().toWideCharPointer(), nullptr, &id, 0, nullptr))) return false;
    ComPtr<IShellFolder> folder;
    ComPtr<IDataObject> data;
    PCUITEMID_CHILD child = nullptr;
    if (SUCCEEDED (SHBindToParent (id, IID_PPV_ARGS (&folder), &child)))
        folder->GetUIObjectOf (nullptr, 1, &child, IID_IDataObject, nullptr, reinterpret_cast<void**> (data.GetAddressOf()));
    CoTaskMemFree (id);
    if (data == nullptr) return false;

    RECT r {};
    GetWindowRect (window, &r);
    const POINTL middle { (r.left + r.right) / 2, (r.top + r.bottom) / 2 };
    const auto step = [&] (auto&& call) { DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK; call (&effect); runMessages (150); return effect; };
    step ([&] (DWORD* e) { target->DragEnter (data.Get(), MK_LBUTTON, middle, e); });
    if (step ([&] (DWORD* e) { target->DragOver (MK_LBUTTON, middle, e); }) == DROPEFFECT_NONE) return false;
    step ([&] (DWORD* e) { target->Drop (data.Get(), 0, middle, e); });
    return true;
}

int prepareSound (const juce::StringArray& arguments)
{
    if (arguments.size() < 3) return 2;
    SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    OleInitialize (nullptr);

    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager (formats);
    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* f : formats.getFormats()) f->findAllTypesForFile (found, arguments[0]);
    juce::String problem;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    for (auto* d : found) if (d->isInstrument && plugin == nullptr) plugin = formats.createPluginInstance (*d, 44100.0, 512, problem);
    if (plugin == nullptr) return 3;
    plugin->disableNonMainBuses();
    plugin->prepareToPlay (44100.0, 512);

    std::unique_ptr<juce::AudioProcessorEditor> editor (plugin->createEditorAndMakeActive());
    if (editor == nullptr) return 4;
    editor->addToDesktop (juce::ComponentPeer::windowIsTemporary);
    editor->setVisible (true);
    runMessages (1500);

    const auto state = [&] { juce::MemoryBlock m; plugin->getStateInformation (m); return m; };
    const auto empty = state().getSize();
    if (! dropFile (static_cast<HWND> (editor->getPeer()->getNativeHandle()), juce::File (arguments[1]))) return 5;

    // Loaded once the state has clearly grown and then stays the same size.
    juce::AudioBuffer<float> sound (juce::jmax (2, plugin->getTotalNumOutputChannels()), 512);
    juce::MidiBuffer none;
    size_t last = 0;
    for (int same = 0; same < 4;) // a sound that never settles is ended by the rig
    {
        for (int i = 0; i < 20; ++i) { sound.clear(); plugin->processBlock (sound, none); }
        runMessages (400);
        const auto size = state().getSize();
        same = size > 2 * empty && size == last ? same + 1 : 0;
        last = size;
    }
    const auto result = state();
    const juce::File file (arguments[2]);
    file.getParentDirectory().createDirectory();
    return file.replaceWithData (result.getData(), result.getSize()) ? 0 : 6;
}

std::vector<std::pair<juce::String, juce::String>> installedLibraries()
{
    std::vector<std::pair<juce::String, juce::String>> list;
    HKEY makers = nullptr;
    if (RegOpenKeyExW (HKEY_LOCAL_MACHINE, L"SOFTWARE\\Native Instruments", 0, KEY_READ | KEY_WOW64_64KEY, &makers) != ERROR_SUCCESS) return list;
    wchar_t name[256];
    for (DWORD i = 0, length = 256; RegEnumKeyExW (makers, i, name, &length, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, length = 256)
    {
        wchar_t folder[1024] {};
        DWORD bytes = sizeof folder;
        if (RegGetValueW (makers, name, L"ContentDir", RRF_RT_REG_SZ, nullptr, folder, &bytes) == ERROR_SUCCESS && folder[0] != 0) list.emplace_back (name, folder);
    }
    RegCloseKey (makers);
    return list;
}
