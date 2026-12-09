#pragma once
#include <filesystem>
#include <cstdlib>
#ifdef _WIN32
#include <common/RuntimeDirectory.h>
#endif
namespace RuntimeDiagnostics
{
// Use the same ordinary VFS path as the existing process logs.
inline std::filesystem::path ReportRoot(const std::filesystem::path& logs)
{
    return logs.is_absolute()?logs/"Diagnostics":std::filesystem::path{};
}
inline std::filesystem::path ServerReportRoot()
{
    std::error_code error;
    const auto logs=std::filesystem::absolute("logs",error);
    return error?std::filesystem::path{}:ReportRoot(logs);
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
