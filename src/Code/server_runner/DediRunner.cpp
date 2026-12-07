
#include "DediRunner.h"
#include <common/RuntimeDirectory.h>

#include <console/CommandSettingsProvider.h>

#include <chrono>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <base/threading/ThreadUtils.h>

namespace
{
constexpr char kSettingsFileName[] = "STServer.ini";
constexpr char kGenerateConfigArg[] = "--generate-config";

// Windows: resolve the physical server executable directory (also under MO2).
// Non-Windows: preserve the existing libuv executable-path lookup.
fs::path ExecutableSettingsPath()
{
#if defined(_WIN32)
    return RuntimeDirectory::PhysicalExecutableDirectory()/kConfigPathName/kSettingsFileName;
#else
    std::vector<char> name(131072);
    size_t length=name.size();
    if (uv_exepath(name.data(), &length)!=0 || !length || length>=name.size())
        throw std::runtime_error("Cannot resolve server executable path");
    const auto executable=fs::u8path(name.data(),name.data()+length);
    if (!executable.is_absolute())
        throw std::runtime_error("Server executable path is not absolute");
    return executable.parent_path()/kConfigPathName/kSettingsFileName;
#endif
}

// Import the former working-directory configuration once, without
// overwriting an existing destination or deleting the old file.
void PrepareSettingsPath(const fs::path& target,const fs::path& legacy)
{
    fs::create_directories(target.parent_path());
    if (!fs::exists(target) && fs::is_regular_file(legacy))
        fs::copy_file(legacy,target,fs::copy_options::none);
    if (fs::exists(target) && !fs::is_regular_file(target))
        throw std::runtime_error("Server settings path is not a regular file");
}

DediRunner* s_pRunner{nullptr};
} // namespace

// imports
GS_IMPORT void RegisterServerSettings(Console::ConsoleRegistry& conReg);
GS_IMPORT TiltedPhoques::UniquePtr<IGameServerInstance> CreateGameServer(Console::ConsoleRegistry& conReg);
// needs to be global
Console::Setting bConsole{"bConsole", "Enable the console", true};

DediRunner* GetDediRunner() noexcept
{
    return s_pRunner;
}

DediRunner::DediRunner(int argc, char** argv)
    : m_console(KCompilerStopThisBullshit)
{
    s_pRunner = this;

    uv_loop_init(&m_loop);

    // settings must be registered before they can be loaded
    RegisterServerSettings(m_console);
    if (!LoadSettings(argc, argv))
        return;

    m_pServerInstance = CreateGameServer(m_console);

    // it is here for now..
    m_pServerInstance->Initialize();
    if (m_useIni)
        SaveSettingsToIni(m_console, m_SettingsPath);
}

DediRunner::~DediRunner()
{
    if (m_useIni)
        SaveSettingsToIni(m_console, m_SettingsPath);
    uv_loop_close(&m_loop);
}

bool DediRunner::LoadSettings(int argc, char** argv)
{
    try
    {
        // Preserve the explicit output path used by CI and developer tooling.
        if (argc > 1 && std::strcmp(argv[1], kGenerateConfigArg) == 0)
        {
            const fs::path path = argc > 2 ? fs::path(argv[2]) : ExecutableSettingsPath();
            if (path.has_parent_path())
                fs::create_directories(path.parent_path());
            SaveSettingsToIni(m_console, path);
            if (!fs::is_regular_file(path) || !fs::file_size(path))
                throw std::runtime_error("Server settings file was not generated");
            const auto utf8=path.u8string();
            spdlog::info("Generated {}",std::string(utf8.begin(),utf8.end()));
            return false;
        }

        // Create the normal INI even when a launcher supplies arguments.
        // Explicit command-line mode retains its old settings semantics
        // and must not overwrite persistent settings with temporary options.
        m_SettingsPath=ExecutableSettingsPath();
        PrepareSettingsPath(m_SettingsPath,fs::current_path()/kConfigPathName/kSettingsFileName);
        const bool existed=fs::exists(m_SettingsPath);
        if (!existed)
            SaveSettingsToIni(m_console,m_SettingsPath);
        if (!fs::is_regular_file(m_SettingsPath) || !fs::file_size(m_SettingsPath))
            throw std::runtime_error("Server settings file was not created or is empty");
        const auto utf8=m_SettingsPath.u8string();
        spdlog::info("STM server configuration: {}",std::string(utf8.begin(),utf8.end()));
        if (argc > 1)
        {
            LoadSettingsFromCommand(m_console, argc, argv);
            return true;
        }
        if (existed)
            LoadSettingsFromIni(m_console,m_SettingsPath);
        m_useIni=true;
        return true;
    }
    catch (const std::exception& e)
    {
        spdlog::error("Cannot initialize STM server configuration: {}",e.what());
        return false;
    }
}

struct Context
{
    TiltedPhoques::String data;
    DediRunner* instance;
};

void DediRunner::ReadStdin(uv_stream_t* apStream, ssize_t aRead, const uv_buf_t* acpBuffer)
{
    auto* ctx = static_cast<Context*>(apStream->data);

    if (aRead < 0)
    {
        if (aRead == UV_EOF)
            uv_close(reinterpret_cast<uv_handle_t*>(&apStream), nullptr);
    }
    else if (aRead > 0)
    {
        for (auto i = 0; i < aRead; ++i)
        {
            if (acpBuffer->base[i] == '\n')
            {
                ctx->instance->HandleConsole(ctx->data);
                ctx->data = "";
            }
            else
                ctx->data += acpBuffer->base[i];
        }
    }

    // OK to free buffer as write_data copies it.
    if (acpBuffer->base)
        TiltedPhoques::Allocator::GetDefault()->Free(acpBuffer->base);
}

void DediRunner::AllocateBuffer(uv_handle_t* apHandle, size_t aSuggestedSize, uv_buf_t* apBuffer)
{
    *apBuffer = uv_buf_init(static_cast<char*>(TiltedPhoques::Allocator::GetDefault()->Allocate(aSuggestedSize)), static_cast<uint32_t>(aSuggestedSize));
}

void DediRunner::PrintExecutorArrowHack()
{
    // Force:
    // This is a hack to get the executor arrow.
    // If you find a way to do this through the ConOut log channel
    // please let me know (The issue is the forced formatting for that channel and the forced null termination)
    // fmt::print(">>>");
}

void DediRunner::RunGSThread()
{
    while (m_pServerInstance->IsListening())
    {
        m_pServerInstance->Update();
        // Flush network changes through the existing INI provider, even without terminal IO.
        if(m_console.ConsumeDirty()&&m_useIni) SaveSettingsToIni(m_console,m_SettingsPath);
        if (bConsole)
        {
            uv_run(&m_loop, UV_RUN_NOWAIT);
            if (m_console.Update())
                PrintExecutorArrowHack();
        }
    }
}

void DediRunner::StartTerminalIO()
{
    spdlog::get("ConOut")->info("Server started, type /help for a list of commands.");
    PrintExecutorArrowHack();

    uv_tty_init(&m_loop, &m_tty, 0, 1);
    uv_tty_set_mode(&m_tty, UV_TTY_MODE_NORMAL);

    static Context ctx;
    ctx.instance = this;

    m_tty.data = &ctx;

    uv_read_start(reinterpret_cast<uv_stream_t*>(&m_tty), AllocateBuffer, ReadStdin);
}

void DediRunner::RequestKill()
{
    m_pServerInstance->Shutdown();

#if defined(_WIN32)
    // work around Control Handler exception (Control-C) being set
    // https://cdn.discordapp.com/attachments/675107843573022779/941772837339930674/unknown.png
    // being set.
    if (IsDebuggerPresent())
    {
        using namespace std::chrono_literals;
        std::this_thread::sleep_for(300ms);
    }
#endif
}

void DediRunner::HandleConsole(const TiltedPhoques::String& acCommand)
{
    using exr = Console::ConsoleRegistry::ExecutionResult;

    exr r = m_console.TryExecuteCommand(acCommand);

    PrintExecutorArrowHack();

    if (r == exr::kDirty && m_useIni)
        SaveSettingsToIni(m_console, m_SettingsPath);
}
