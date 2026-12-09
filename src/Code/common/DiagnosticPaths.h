#pragma once
#include <filesystem>
#include <cstdlib>
#ifdef _WIN32
#include <common/RuntimeDirectory.h>
#endif
namespace RuntimeDiagnostics
{
// Per-user physical storage outside the virtual Data tree. No ESS dependency
// and no fallback to the current working directory.
inline std::filesystem::path ReportRoot()
{
#ifdef _WIN32
    wchar_t buffer[32768]{};
    const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",buffer,static_cast<DWORD>(sizeof(buffer)/sizeof(buffer[0])));
    if(!length||length>=sizeof(buffer)/sizeof(buffer[0]))return {};
    const std::filesystem::path root(std::wstring(buffer,length));
#else
    const auto* state=std::getenv("XDG_STATE_HOME");
    const auto* home=std::getenv("HOME");
    std::filesystem::path root=state&&*state?std::filesystem::path(state):
        home&&*home?std::filesystem::path(home)/".local"/"state":std::filesystem::path{};
#endif
    return root.is_absolute()?root/"STM"/"Diagnostics":std::filesystem::path{};
}
inline std::filesystem::path ServerRevision() noexcept
{
    try
    {
#ifdef _WIN32
        return RuntimeDirectory::PhysicalExecutableDirectory()/"BUILD-REVISION.txt";
#else
        std::error_code error;
        auto exe=std::filesystem::read_symlink("/proc/self/exe",error);
        if(!error&&exe.is_absolute())return exe.parent_path()/"BUILD-REVISION.txt";
#endif
    }catch(...){}
    return {};
}
}
