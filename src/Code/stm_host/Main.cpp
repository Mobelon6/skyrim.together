#include <windows.h>
#include <tlhelp32.h>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

static bool Running(const fs::path& exe)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok && !found; ok = Process32NextW(snapshot, &entry))
    {
        if (_wcsicmp(entry.szExeFile, exe.filename().c_str())) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[32768];
        DWORD size = 32768;
        found = QueryFullProcessImageNameW(process, 0, path, &size) && !_wcsicmp(path, exe.c_str());
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}

static bool Start(const fs::path& exe, DWORD flags)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, flags, nullptr,
                        exe.parent_path().c_str(), &startup, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

int main()
{
    wchar_t path[32768];
    const DWORD size = GetModuleFileNameW(nullptr, path, 32768);
    if (!size || size >= 32768) return 1;
    const auto folder = fs::path(path).parent_path();
    const auto server = folder / L"SkyrimTogetherServer.exe";
    const auto game = folder / L"SkyrimSE.exe";
    std::error_code error;
    if (!fs::is_regular_file(game, error) || !fs::is_regular_file(server, error))
        MessageBoxW(nullptr, L"STMHost requires SkyrimTogetherServer.exe and SkyrimSE.exe in its own folder.", L"STM", MB_ICONERROR);
    else if (!Running(server) && !Start(server, CREATE_NEW_CONSOLE))
        MessageBoxW(nullptr, L"Cannot start SkyrimTogetherServer.exe", L"STM", MB_ICONERROR);
    else if (!Start(game, 0))
        MessageBoxW(nullptr, L"Cannot start SkyrimSE.exe. The server was left running.", L"STM", MB_ICONERROR);
    else return 0;
    return 1;
}
