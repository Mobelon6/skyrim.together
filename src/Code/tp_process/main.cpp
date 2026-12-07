#include <windows.h>
#include <charconv>
#include <include/cef_command_line.h>
#include <OverlayProc.hpp>
#include "ProcessHandler.h"

namespace
{
// The pinned TiltedUI browser handler already supplies --pid for every
// CEF child. Watch only that parent's process handle, never enumerate or
// terminate other processes. Normal CefExecuteProcess exit is unchanged.
DWORD WINAPI ParentExitMonitor(void* parent)
{
    const auto result=WaitForSingleObject(static_cast<HANDLE>(parent),INFINITE);
    CloseHandle(static_cast<HANDLE>(parent));
    // Once the browser process is gone there is no CEF owner to coordinate
    // shutdown. An orphan may otherwise retain the MO2 virtual filesystem.
    if(result==WAIT_OBJECT_0)TerminateProcess(GetCurrentProcess(),0);
    return 0;
}
bool WatchParent()
{
    auto args=CefCommandLine::CreateCommandLine();
    args->InitFromString(GetCommandLineW());
    if(!args->HasSwitch("type")||!args->HasSwitch("pid"))return true;
    const auto raw=args->GetSwitchValue("pid").ToString();
    DWORD pid{};
    const auto parsed=std::from_chars(raw.data(),raw.data()+raw.size(),pid);
    if(parsed.ec!=std::errc{}||parsed.ptr!=raw.data()+raw.size()||
        !pid||pid==GetCurrentProcessId())return true;
    auto parent=OpenProcess(SYNCHRONIZE,FALSE,pid);
    if(!parent)return GetLastError()!=ERROR_INVALID_PARAMETER;
    const auto thread=CreateThread(nullptr,0,&ParentExitMonitor,parent,0,nullptr);
    if(thread)CloseHandle(thread);
    else CloseHandle(parent);
    return true;
}
}

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    if(!WatchParent())return 0;
    return TiltedPhoques::UIMain(lpCmdLine,hInstance,[](){return new ProcessHandler;});
}
