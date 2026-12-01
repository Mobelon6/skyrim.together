#pragma once

// Only STM-owned persistent files use this path. Do not change STR's
// virtual resource path, game directory, current directory or MO2 hooks.
#if defined(_WIN32)
#include <windows.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace RuntimeDirectory
{
inline std::filesystem::path PhysicalExecutableDirectory()
{
    // USVFS reverse-routes GetModuleFileNameW to the virtual Data path.
    // Query the kernel process image instead, before the client maps Skyrim.
    // Never fall back to the virtual module path or working directory.
    std::vector<wchar_t> name(32768);
    DWORD length=static_cast<DWORD>(name.size());
    if (!QueryFullProcessImageNameW(GetCurrentProcess(),0,name.data(),&length) ||
        !length || length>=name.size())
        throw std::runtime_error("Cannot resolve physical STM executable path");
    const std::filesystem::path executable(std::wstring(name.data(),length));
    if (!executable.is_absolute() || !executable.has_filename())
        throw std::runtime_error("STM executable path is not absolute");
    return executable.parent_path();
}
}
#endif
