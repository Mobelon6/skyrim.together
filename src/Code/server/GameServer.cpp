#include <Components.h>
#include <GameServer.h>
#include <Services/CharacterService.h>
#include <Packet.hpp>

#include <Events/CharacterRemoveEvent.h>
#include <Events/OwnershipTransferEvent.h>
#include <Events/PacketEvent.h>
#include <Events/PlayerJoinEvent.h>
#include <Events/PlayerLeaveCellEvent.h>
#include <Events/PlayerLeaveEvent.h>
#include <Events/UpdateEvent.h>
#include <steam/isteamnetworkingutils.h>

#include <Messages/AuthenticationResponse.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/NotifyPlayerJoined.h>
#include <Messages/NotifyPlayerLeft.h>
#include <Messages/NotifySettingsChange.h>
#include <Messages/RequestGameplaySetting.h>
#include <Messages/RequestWorldReload.h>
#include <Messages/NotifyWorldReload.h>
#include <Messages/RequestDiagnosticCapture.h>
#include <Messages/NotifyDiagnosticCapture.h>
#include <DiagnosticSession.h>
#include <DiagnosticArchive.h>
#include <DiagnosticTransferIO.h>
#include <Messages/RequestDiagnosticTransfer.h>
#include <Messages/NotifyDiagnosticTransfer.h>
#include <DiagnosticPaths.h>
#include <Services/ObjectService.h>
#include <Services/InventoryService.h>
#include <Services/TradeService.h>
#include <Services/OverlayService.h>
#include <Messages/NotifyPlayerCellChanged.h>
#include <GameplaySetting.h>
#include <PairedSave.h>
#include <console/ConsoleRegistry.h>
#include <resources/ResourceCollection.h>

constexpr size_t kMaxServerNameLength = 128u;

// -- Cvars --
Console::Setting uServerPort{"GameServer:uPort", "Which port to host the server on", 10578u};
Console::Setting uMaxPlayerCount{"GameServer:uMaxPlayerCount", "Maximum number of players allowed on the server (going over the default of 8 is not recommended)", 8u};
Console::Setting bPremiumTickrate{"GameServer:bPremiumMode", "Server tick rate: 60 updates per second if true, 30 if false", true};

Console::StringSetting sServerName{"GameServer:sServerName", "Name that shows up in the server list", "Dedicated Together Server"};
Console::StringSetting sAdminPassword{"GameServer:sAdminPassword", "Password for server admins. Joining with it gives admin rights. Leave empty to disable", ""};
Console::StringSetting sPassword{"GameServer:sPassword", "Password players need to join the server. Leave empty to let anyone join", ""};
Console::Setting bAnnounceServer{"LiveServices:bAnnounceServer", "Whether to list the server on the public server list", false};

// Gameplay
// TODO: to make this easier for users, use game names for difficulty instead of int
Console::Setting uDifficulty{"Gameplay:uDifficulty", "Difficulty for all players: 0 Novice, 1 Apprentice, 2 Adept, 3 Expert, 4 Master, 5 Legendary", 4u};
Console::Setting bEnableGreetings{"Gameplay:bEnableGreetings", "Enables native NPC greetings", false};
Console::Setting bEnablePvp{"Gameplay:bEnablePvp", "Enables pvp", false};
Console::Setting bEnableDeathSystem{"Gameplay:bEnableDeathSystem", "Enables the custom multiplayer death system. Only disable it if you use another mod that replaces death", true};
Console::Setting bPairQuickSaves{"Gameplay:bPairQuickSaves", "Pair local server host quicksaves when the peer is ready", false};
Console::Setting uPeriodicSaveMinutes{"Gameplay:uPeriodicSaveMinutes", "Cooperative periodic saves, minutes (0 disables; opt-in until retention is validated)", 0u};
Console::Setting uTimeScale{"Gameplay:uTimeScale", "How many seconds pass ingame for every real second (0 to 1000). Changing this can make the game unstable", 20u};
Console::Setting bSyncPlayerCalendar{"Gameplay:bSyncPlayerCalendar", "Share calendar dates; time of day and elapsed rest time remain synchronized when false.", true};
Console::Setting bAutoPartyJoin{"Gameplay:bAutoPartyJoin", "Join parties automatically, as long as there is only one party in the server", true};
Console::Setting bAllowConsoleCommands{"Gameplay:bAllowConsoleCommands", "Lets players run console commands they type while connected. Turn it off to stop console trolling such as spawning enemies or killing NPCs. The console still opens for reading ids, and mods can still run commands", true};
// ModPolicy Stuff
Console::Setting bEnableModCheck{"ModPolicy:bEnableModCheck", "Refuse clients whose mods do not match Data/loadorder.txt", false, Console::SettingsFlags::kLocked};
Console::Setting bAllowSKSE{"ModPolicy:bAllowSKSE", "Allow players using SKSE to join. Applies even when bEnableModCheck is off", true, Console::SettingsFlags::kLocked};
Console::Setting bAllowMO2{"ModPolicy:bAllowMO2", "Allow players using Mod Organizer 2 to join. Applies even when bEnableModCheck is off", true, Console::SettingsFlags::kLocked};

// -- Commands --
Console::Command<> TogglePremium(
    "TogglePremium", "Toggle Premium Tickrate on/off",
    [](Console::ArgStack&)
    {
        bPremiumTickrate = !bPremiumTickrate;
        spdlog::get("ConOut")->info("Premium Tickrate has been {}.", bPremiumTickrate == true ? "enabled" : "disabled");
    });

Console::Command<> TogglePvp(
    "TogglePvp", "Toggle PvP on/off",
    [](Console::ArgStack&)
    {
        bEnablePvp = !bEnablePvp;
        spdlog::get("ConOut")->info("PvP has been {}.", bEnablePvp == true ? "enabled" : "disabled");
        GameServer::Get()->UpdateSettings();
    });

Console::Command<> ToggleConsoleCommands(
    "ToggleConsoleCommands", "Toggle whether players can run console commands they type",
    [](Console::ArgStack&)
    {
        bAllowConsoleCommands = !bAllowConsoleCommands;
        spdlog::get("ConOut")->info("Typed console commands have been {}.", bAllowConsoleCommands == true ? "allowed" : "turned off");
        GameServer::Get()->UpdateSettings();
    });

Console::Command<int64_t> SetDifficulty(
    "SetDifficulty", "Set server difficulty (0 being Novice and 5 being Legendary; default is 4)",
    [](Console::ArgStack& aStack)
    {
        auto aDiff = aStack.Pop<int64_t>();

        if (aDiff < 0 || aDiff > 5)
        {
            spdlog::warn(
                "Game difficulty is invalid (should be from 0 to 5, "
                "current value is {}), setting difficulty to 4 (master).",
                aDiff);

            aDiff = 4;
        }

        uDifficulty = (uint32_t)aDiff;

        GameServer::Get()->UpdateSettings();
        spdlog::get("ConOut")->info("Difficulty has been set to {}.", aDiff);
    });

Console::Command<> ShowVersion("version", "Show the version the server was compiled with", [](Console::ArgStack&) { spdlog::get("ConOut")->info("Server " BUILD_COMMIT); });

Console::Command<> CrashServer(
    "crash", "Crashes the server, don't use!",
    [](Console::ArgStack&)
    {
        int* i = 0;
        *i = 42;
    });

Console::Command<> ShowMoPoStatus(
    "ShowMOPOStats", "Shows the status of ModPolicy",
    [](Console::ArgStack&)
    {
        auto formatStatus = [](bool aToggle)
        {
            return aToggle ? "yes" : "no";
        };

        spdlog::get("ConOut")->info("Modcheck enabled: {}\nSKSE allowed: {}\nMO2 allowed: {}", formatStatus(bEnableModCheck), formatStatus(bAllowSKSE), formatStatus(bAllowMO2));
    });

// -- Constants --
constexpr char kBypassMoPoWarning[]{"ModCheck is disabled. This can lead to desync and other oddities. Make sure you know what you are doing. We "
                                    "may not be able to assist you if ModCheck was disabled."};

constexpr char kMopoRecordsMissing[]{"Failed to start: ModPolicy's ModCheck is enabled, but no mods are installed. Players won't be able "
                                     "to join! Please create a Data/ directory, and put a \"loadorder.txt\" file in there."
                                     "Check the wiki, which can be found on skyrim-together.com, for more details."};

static uint16_t GetUserTickRate()
{
    return bPremiumTickrate ? 60 : 30;
}

static bool IsMoPoActive()
{
    return bEnableModCheck;
}

ServerSettings GetSettings()
{
    ServerSettings settings{};
    settings.Difficulty = uDifficulty.value_as<uint8_t>();
    settings.GreetingsEnabled = bEnableGreetings;
    settings.PvpEnabled = bEnablePvp;
    // D-15: ordinary shared storage is always shared. Retain the existing wire field.
    settings.SyncPlayerHomes = true;
    settings.DeathSystemEnabled = bEnableDeathSystem;
    settings.SyncPlayerCalendar = bSyncPlayerCalendar;
    settings.AutoPartyJoin = bAutoPartyJoin;
    settings.ConsoleCommandsAllowed = bAllowConsoleCommands;
    settings.TimeScale = uTimeScale.value_as<uint32_t>();
    settings.PeriodicSaveMinutes=(std::min)(uPeriodicSaveMinutes.value_as<uint32_t>(),120u);
    settings.PairQuickSaves=bPairQuickSaves;
    return settings;
}

GameServer::GameServer(Console::ConsoleRegistry& aConsole) noexcept
    : m_lastFrameTime(std::chrono::high_resolution_clock::now())
    , m_startTime(std::chrono::high_resolution_clock::now())
    , m_commands(aConsole)
    , m_requestStop(false)
{
    BASE_ASSERT(s_pInstance == nullptr, "Server instance already exists?");
    s_pInstance = this;

    auto port = uServerPort.value_as<uint16_t>();
    while (!Host(port, GetUserTickRate()))
    {
        spdlog::warn("Port {} is already in use, trying {}", port, port + 1);
        port++;
    }

    // Validate the full INI/CLI value before narrowing it to the wire type.
    if (!GameplaySetting::Valid(GameplaySetting::Difficulty,uDifficulty.value_as<uint32_t>()))
    {
        spdlog::warn(
            "Game difficulty is invalid (should be from 0 to 5, current value is {}), setting difficulty to 4 "
            "(master).",
            uDifficulty.value_as<uint32_t>());

        uDifficulty = 4;
    }

    if (!bEnableDeathSystem)
    {
        spdlog::warn("The multiplayer death system is disabled on this server. We recommend that you ONLY do this if you have"
                     " a mod that replaces the vanilla death system. You should only disable our death system if you"
                     " absolutely know what you are doing!");
    }

    m_isPasswordProtected = strcmp(sPassword.value(), "") != 0;

    UpdateInfo();
    spdlog::info("Server {} started on port {}", BUILD_COMMIT, GetPort());
    UpdateTitle();

    m_pWorld = MakeUnique<World>();

    BindMessageHandlers();
    UpdateTimeScale();

    m_pResources = MakeUnique<Resources::ResourceCollection>();
}

GameServer::~GameServer()
{
    // Shutdown may drain the writer; no game update waits for disk I/O.
    auto& recorder=RuntimeDiagnostics::Recorder();
    recorder.Stop();
    recorder.Wait();
    try
    {
        auto& exporter=RuntimeDiagnostics::LocalExporter();
        exporter.Wait();
        const auto id=recorder.Id();
        // On normal shutdown the final writer may close after the last
        // server update. Export that exact capture while leaving all
        // original reports intact; do not read an unrelated capture.
        if(id&&m_diagnosticArchived!=id)
        {
            const auto path=RuntimeDiagnostics::ExportLocalReport(RuntimeDiagnostics::ServerReportRoot(),"server",id,0);
            const auto utf8=path.u8string();
            spdlog::info("STM local diagnostic ZIP: {}",std::string(utf8.begin(),utf8.end()));
        }
        else if(id&&exporter.GetState()==RuntimeDiagnostics::ExportState::Failed)
        {
            // Retry an unsuccessful current-capture export once at shutdown.
            const auto path=RuntimeDiagnostics::ExportLocalReport(RuntimeDiagnostics::ServerReportRoot(),"server",id,0);
            const auto utf8=path.u8string();
            spdlog::info("STM local diagnostic ZIP: {}",std::string(utf8.begin(),utf8.end()));
        }
    }
    catch(...){} // report failure must not block server shutdown
    s_pInstance = nullptr;
}

GameServer* GameServer::Get() noexcept
{
    return s_pInstance;
}

bool GameServer::IsPublicServer() const noexcept
{
    return bAnnounceServer;
}

bool GameServer::AllowsAutoPartyJoin() const noexcept
{
    return bAutoPartyJoin && !IsPublicServer();
}

void GameServer::Initialize()
{
    if (!CheckMoPo())
        return;


    BindServerCommands();
    m_pWorld->GetScriptService().Initialize(*m_pResources);
    // Previous local opt-in capture, if any. No network transfer or
    // startup requirement; the worker handles missing/partial files.
    try{RuntimeDiagnostics::LocalExporter().Start(RuntimeDiagnostics::ServerReportRoot(),"server",0,0,false,true);}
    catch(...){}
}

void GameServer::Kill()
{
    spdlog::info("Server shutdown requested");
    m_requestStop = true;
}

bool GameServer::CheckMoPo()
{
    if (!bEnableModCheck)
    {
        // TODO: re-enable this warning when mopo has good ui and the line endings problem is fixed
        // spdlog::warn(kBypassMoPoWarning);
    }
    // Server is not aware of any installed mods.
    else if (!m_pWorld->GetRecordCollection())
    {
        spdlog::error(kMopoRecordsMissing);
        Kill();
        return false;
    }
    else
        spdlog::info("ModPolicy is active");
    return true;
}

void GameServer::BindMessageHandlers()
{
    auto handlerGenerator = [this](auto& x)
    {
        using T = typename std::remove_reference_t<decltype(x)>::Type;

        m_messageHandlers[T::Opcode] = [this](UniquePtr<ClientMessage>& apMessage, ConnectionId_t aConnectionId)
        {
            auto* pPlayer = m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId);

            if (!pPlayer)
            {
                spdlog::error("Connection {:x} is not associated with a player.", aConnectionId);
                Kick(aConnectionId);
                return;
            }

            const auto pRealMessage = CastUnique<T>(std::move(apMessage));

            m_pWorld->GetDispatcher().trigger(PacketEvent<T>(pRealMessage.get(), pPlayer));
        };

        return false;
    };

    ClientMessageFactory::Visit(handlerGenerator);

    // Override authentication request
    m_messageHandlers[AuthenticationRequest::Opcode] = [this](UniquePtr<ClientMessage>& apMessage, ConnectionId_t aConnectionId)
    {
        const auto pRealMessage = CastUnique<AuthenticationRequest>(std::move(apMessage));
        HandleAuthenticationRequest(aConnectionId, pRealMessage);
    };

    m_messageHandlers[RequestWorldReload::Opcode]=[this](UniquePtr<ClientMessage>& message,ConnectionId_t connection)
    {
        auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(connection);
        if(!player)return;
        const auto request=CastUnique<RequestWorldReload>(std::move(message));
        if(player->AcceptWorldReload(request->Token))ResetPlayerWorld(*player,request->Token);
    };

    m_messageHandlers[RequestDiagnosticCapture::Opcode]=[this](UniquePtr<ClientMessage>& message,ConnectionId_t connection)
    {
        const auto request=CastUnique<RequestDiagnosticCapture>(std::move(message));
        HandleDiagnosticCapture(*request,connection);
    };
    m_messageHandlers[RequestDiagnosticTransfer::Opcode]=[this](UniquePtr<ClientMessage>& message,ConnectionId_t connection)
    {
        const auto request=CastUnique<RequestDiagnosticTransfer>(std::move(message));
        HandleDiagnosticTransfer(*request,connection);
    };

    // The existing server admin session is the authority, never the party leader.
    m_messageHandlers[RequestGameplaySetting::Opcode] = [this](UniquePtr<ClientMessage>& message,ConnectionId_t connection)
    {
        if(!m_pWorld->GetPlayerManager().GetByConnectionId(connection))return;
        const auto request=CastUnique<RequestGameplaySetting>(std::move(message));
        if(!m_adminSessions.contains(connection)||!GameplaySetting::Valid(request->Key,request->Value))
        {SendGameplaySettings(connection);return;}
        const auto value=request->Value;
        using namespace GameplaySetting;
        switch(request->Key)
        {
        case Difficulty:uDifficulty=value;break;
        case Greetings:bEnableGreetings=value!=0;break;
        case PvP:bEnablePvp=value!=0;break;
        case Calendar:bSyncPlayerCalendar=value!=0;break;
        case AutoJoin:bAutoPartyJoin=value!=0;break;
        case ConsoleCommands:bAllowConsoleCommands=value!=0;break;
        case TimeScale:uTimeScale=value;UpdateTimeScale();break;
        case PeriodicSaveMinutes:uPeriodicSaveMinutes=value;break;
        case PairQuickSaves:bPairQuickSaves=value!=0;break;
        case QuickSaveInitiator:
        {
            auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(connection);
            auto* party=player?m_pWorld->GetPartyService().GetPlayerParty(player):nullptr;
            if(!party||party->Members.size()!=2||
                (value&&value!=party->Members[0]->GetId()&&value!=party->Members[1]->GetId()))
            {SendGameplaySettings(connection);return;}
            party->SelectedQuickInitiator=value;
            UpdateSettings();
            return; // transient session member identity, not an INI setting
        }
        default:return;
        }
        m_commands.MarkDirty();
        UpdateSettings();
    };
}

void GameServer::BindServerCommands()
{
    m_commands.RegisterCommand<>(
        "uptime", "Show how long the server has been running for",
        [this](Console::ArgStack&)
        {
            Uptime uptime = GetUptime();
            spdlog::get("ConOut")->info("Server uptime: {}w {}d {}h {}m", uptime.weeks, uptime.days, uptime.hours, uptime.minutes);
        });

    m_commands.RegisterCommand<>(
        "players", "List all players on this server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            uint32_t count = m_pWorld->GetPlayerManager().Count();
            if (count == 0)
            {
                out->warn("No players on here. Invite some friends!");
                return;
            }

            out->info("<------Players-({})--->", count);
            for (Player* pPlayer : m_pWorld->GetPlayerManager())
            {
                out->info("{}: {}", pPlayer->GetId(), pPlayer->GetUsername().c_str());
            }
        });

    m_commands.RegisterCommand<>(
        "mods", "List all installed mods on this server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            auto& mods = m_pWorld->ctx().at<ModsComponent>().GetServerMods();
            if (mods.size() == 0)
            {
                out->warn("No mods installed");
                return;
            }

            out->info("<------Mods-({})--->", mods.size());
            for (auto& it : mods)
            {
                out->info(it.first);
            }
        });

    m_commands.RegisterCommand<>(
        "resources", "List all loaded resources on the server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            if (!m_pResources || m_pResources->GetManifests().size() == 0)
            {
                out->warn("No resources loaded");
                return;
            }

            out->info("<------Resources-({})--->", m_pResources->GetManifests().size());
            m_pResources->ForEachManifest([&](const auto& aManifest) { out->info("{} -> {}", aManifest.Name.c_str(), aManifest.Description.c_str()); });
        });

    m_commands.RegisterCommand<>("quit", "Stop the server", [&](Console::ArgStack&) { Kill(); });

    m_commands.RegisterCommand<int64_t, int64_t>(
        "SetTime", "Set ingame hour and minute",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            auto hour = aStack.Pop<int64_t>();
            auto minute = aStack.Pop<int64_t>();
            auto timescale = m_pWorld->GetCalendarService().GetTimeScale();

            bool time_set_successfully = m_pWorld->GetCalendarService().SetTime(hour, minute, timescale);

            if (time_set_successfully)
            {
                out->info("Time set to {:02}:{:02}", hour, minute);
            }
            else
            {
                out->error("Hour must be between 0-23 and minute must be between 0-59");
            }
        });

    m_commands.RegisterCommand<int64_t, int64_t, int64_t>(
        "SetDate", "Set ingame day, month, and year",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            auto day = aStack.Pop<int64_t>();
            auto month = aStack.Pop<int64_t>();
            auto year = aStack.Pop<int64_t>();

            bool time_set_successfully = m_pWorld->GetCalendarService().SetDate(day, month, year);

            if (time_set_successfully)
            {
                out->info("Time set to {:02}/{:02}:{:02}", month, day, year);
            }
            else
            {
                out->error("Day must be from 1 through the last day of the selected month, month from 0 to 11, and year from 0 to 999.");
            }
        });

    m_commands.RegisterCommand<std::string>(
        "AddAdmin", "Add admin privileges to player",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            const auto& cUsername = aStack.Pop<String>();
            if (GetAdminByUsername(cUsername))
            {
                out->info("{} is already an admin", cUsername.c_str());
                return;
            }

            auto* pPlayer = PlayerManager::Get()->GetByUsername(cUsername);
            if (pPlayer)
            {
                AddAdminSession(pPlayer->GetConnectionId());
                out->info("{} admin privileges added", cUsername.c_str());
            }
            else
            {
                // retry after sanitizing username
                String backupUsername = SanitizeUsername(cUsername);
                pPlayer = PlayerManager::Get()->GetByUsername(backupUsername);

                if (pPlayer)
                {
                    AddAdminSession(pPlayer->GetConnectionId());
                    out->info("{} admin privileges added", cUsername.c_str());
                }
                else
                {
                    out->warn("{} is not a valid player", backupUsername.c_str());
                }
            }
        });
    m_commands.RegisterCommand<std::string>(
        "RemoveAdmin", "Remove admin privileges from player",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            const auto& cUsername = aStack.Pop<String>();
            auto* pPlayer = GetAdminByUsername(cUsername);

            if (pPlayer)
            {
                RemoveAdminSession(pPlayer->GetConnectionId());
                out->info("{} admin privileges revoked", cUsername.c_str());
            }
            else
            {
                // retry after sanitizing username
                String backupUsername = SanitizeUsername(cUsername);
                pPlayer = GetAdminByUsername(backupUsername);

                if (pPlayer)
                {
                    RemoveAdminSession(pPlayer->GetConnectionId());
                    out->info("{} admin privileges revoked", cUsername.c_str());
                }
                else
                {
                    out->warn("{} is not an admin", backupUsername.c_str());
                }
            }
        });
    m_commands.RegisterCommand<>(
        "admins", "List all admins",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            if (m_adminSessions.size() == 0)
            {
                out->warn("No admins");
                return;
            }

            String output = "Admins: ";
            bool _first = true;

            for (const auto& cAdminSession : m_adminSessions)
            {
                auto* pPlayer = PlayerManager::Get()->GetByConnectionId(cAdminSession);

                if (!pPlayer)
                {
                    out->error("Admin session not found: {}", cAdminSession);
                    continue;
                }

                const auto& cUsername = pPlayer->GetUsername();

                if (_first)
                {
                    _first = false;
                }
                else
                {
                    output += ", ";
                }
                output += cUsername;
            }

            out->info("{}", output.c_str());
        });
}

/* Update Info fields from user facing CVARS.*/
void GameServer::UpdateInfo()
{
    const String cServerName = sServerName.c_str();

    if (cServerName.length() > kMaxServerNameLength)
    {
        spdlog::error("sServerName is longer than the limit of {} characters/bytes, and has been cut short", kMaxServerNameLength);
        m_info.name = cServerName.substr(0U, kMaxServerNameLength);
    }
    else
    {
        m_info.name = cServerName;
    }

    m_info.desc = "";
    m_info.icon_url = "";
    m_info.tagList = "";
    m_info.tick_rate = GetUserTickRate();
}

void GameServer::UpdateTimeScale()
{
    auto timescale = uTimeScale.value_as<float>();

    bool timescale_set_successfully = m_pWorld->GetCalendarService().SetTimeScale(timescale);

    if (!timescale_set_successfully)
    {
        spdlog::warn("TimeScale is invalid (should be from 0 to 1000, current value is {}), setting TimeScale to 20 (default)", timescale);

        uTimeScale = 20u;
    }
}

void GameServer::LeaveDiagnosticCapture(ConnectionId_t connection) noexcept
{
    const auto found=m_diagnosticClients.find(connection);
    if(found==m_diagnosticClients.end())return;
    const auto local=found->second.Local;
    const auto player=found->second.Player;
    RuntimeDiagnostics::RecordLazy("participant_left",[&]{
        return fmt::format("player={} client_capture={}",player,local);});
    m_diagnosticCohort.Stop(connection);
    m_diagnosticClients.erase(found);
    if(m_diagnosticClients.empty())RuntimeDiagnostics::Recorder().Stop();
}
void GameServer::HandleDiagnosticCapture(const RequestDiagnosticCapture& request,ConnectionId_t connection)
{
    auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(connection);
    if(!player||!request.Local)return;
    const auto found=m_diagnosticClients.find(connection);
    if(!request.Enabled)
    {
        if(found!=m_diagnosticClients.end()&&found->second.Local==request.Local)
            LeaveDiagnosticCapture(connection);
        return;
    }
    NotifyDiagnosticCapture reply{};
    reply.Local=request.Local;reply.Player=player->GetId();
    auto& recorder=RuntimeDiagnostics::Recorder();
    try
    {
        // This is a two-player diagnostic scope. Never restrict ordinary
        // connections or gameplay for diagnostic availability.
        if(m_pWorld->GetPlayerManager().Count()<=2)
        {
            if(recorder.GetState()==RuntimeDiagnostics::State::Failed)m_diagnosticClients.clear();
            if(!recorder.Accepting()&&m_diagnosticClients.empty())
                recorder.Start(RuntimeDiagnostics::ServerReportRoot(),"server",BUILD_COMMIT,RuntimeDiagnostics::ServerRevision());
            if(recorder.Accepting())
            {
                const auto existing=m_diagnosticClients.find(connection);
                if(existing!=m_diagnosticClients.end()&&existing->second.Local!=request.Local)
                    RuntimeDiagnostics::RecordLazy("participant_left",[&]{
                        return fmt::format("player={} client_capture={} reason=replaced",existing->second.Player,existing->second.Local);});
                m_diagnosticClients.insert_or_assign(connection,DiagnosticParticipant{request.Local,player->GetId()});
                reply.Server=recorder.Id();
                if(m_diagnosticCohort.Server!=reply.Server)EndDiagnosticTransfer(false);
                m_diagnosticCohort.Join(reply.Server,connection,request.Local,player->GetId(),
                    player->GetParty().JoinedPartyId.value_or(0));
                RuntimeDiagnostics::RecordLazy("participant_join",[&]{
                    return fmt::format("player={} client_capture={} server_capture={} party={}",
                        player->GetId(),request.Local,reply.Server,player->GetParty().JoinedPartyId.value_or(0));});
            }
        }
    }catch(...){}
    if(m_diagnosticClients.empty())recorder.Stop();
    // Only numeric correlation metadata; never send report contents here.
    player->Send(reply);
}

bool GameServer::DiagnosticPairConnected() const noexcept
{
    const auto& cohort=m_diagnosticCohort;
    if(cohort.Invalid||cohort.Used||cohort.Count!=2||m_pWorld->GetPlayerManager().Count()!=2)return false;
    for(const auto& member:cohort.Members)
    {
        const auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(member.Conn);
        if(!player||player->GetId()!=member.Player||player->GetParty().JoinedPartyId.value_or(0)!=member.Party)
            return false;
    }
    return true;
}
void GameServer::EndDiagnosticTransfer(bool success) noexcept
{
    using namespace DiagnosticTransfer;
    const auto* to=m_diagnosticCohort.Receiver();
    const auto* from=m_diagnosticCohort.Sender();
    try
    {
        for(const auto& member:m_diagnosticCohort.Members)
        {
            if(member.Consent==Action{}||!m_pWorld->GetPlayerManager().GetByConnectionId(member.Conn))continue;
            NotifyDiagnosticTransfer notice;
            auto& p=notice.Transfer;
            p.Op=success?Action::Done:Action::Failed;p.Server=m_diagnosticCohort.Server;
            p.Local=to?to->Local:0;p.Other=from?from->Local:0;
            Send(member.Conn,notice);
        }
    }catch(...){}
    if(success||m_diagnosticReady)m_diagnosticCohort.Used=true;
    m_diagnosticCohort.ClearConsent();
    m_diagnosticFlow={};m_diagnosticReady=false;
    m_diagnosticRead.reset();m_diagnosticDeadline={};
}
void GameServer::HandleDiagnosticTransfer(const RequestDiagnosticTransfer& request,ConnectionId_t conn)
{
    using namespace DiagnosticTransfer;
    using Clock=std::chrono::steady_clock;
    const auto& p=request.Transfer;
    auto& cohort=m_diagnosticCohort;
    auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(conn);
    if(!player)return;
    const auto reject=[&]{
        NotifyDiagnosticTransfer n;n.Transfer.Op=Action::Failed;
        n.Transfer.Server=p.Server;n.Transfer.Local=p.Local;
        Send(conn,n);
    };
    try
    {
        if(p.Op==Action::Receive||p.Op==Action::Share)
        {
            if(!DiagnosticPairConnected()||RuntimeDiagnostics::Recorder().Id()!=cohort.Server||
               RuntimeDiagnostics::Recorder().Accepting()||!cohort.Authorize(conn,p))
            {reject();return;}
            if(m_diagnosticDeadline==Clock::time_point{})m_diagnosticDeadline=Clock::now()+std::chrono::minutes(2);
            if(cohort.Ready())m_diagnosticDeadline=Clock::now()+std::chrono::seconds(30);
            return;
        }
        const auto* member=cohort.Find(conn);
        if(!member||member->Consent==Action{}||p.Server!=cohort.Server)return;
        if(p.Op==Action::Cancel)
        {
            if(p.Local==member->Local||cohort.Matches(p))EndDiagnosticTransfer(false);
            return;
        }
        if(!m_diagnosticReady||!DiagnosticPairConnected()||!cohort.Matches(p))return;
        const auto* to=cohort.Receiver();
        const auto* from=cohort.Sender();
        if(p.Op==Action::Done&&conn==to->Conn&&m_diagnosticFlow.Complete)
        {EndDiagnosticTransfer(true);return;}
        if(p.Op==Action::Pull&&conn==to->Conn)
        {
            if(!m_diagnosticFlow.Pull(p))
            {EndDiagnosticTransfer(false);return;}
            m_diagnosticDeadline=Clock::now()+std::chrono::seconds(30);
            // Receiver paces pulls; one outstanding request bounds the queue.
            NotifyDiagnosticTransfer notice;notice.Transfer=p;
            if(p.From==Source::Peer){Send(from->Conn,notice);return;}
            if(p.From!=Source::Server||!m_diagnosticRead||m_diagnosticRead->State!=1)
            {EndDiagnosticTransfer(false);return;}
            const auto& bytes=m_diagnosticRead->Report.Bytes;
            if(p.Offset>=bytes.size()||bytes.size()>MaxReport){EndDiagnosticTransfer(false);return;}
            auto& chunk=notice.Transfer;
            chunk.Op=Action::Chunk;chunk.Total=static_cast<uint32_t>(bytes.size());
            chunk.Size=std::min(ChunkSize,chunk.Total-chunk.Offset);
            std::copy_n(reinterpret_cast<const uint8_t*>(bytes.data()+chunk.Offset),chunk.Size,chunk.Data.begin());
            if(!m_diagnosticFlow.Chunk(chunk)){EndDiagnosticTransfer(false);return;}
            Send(to->Conn,notice);
            return;
        }
        if(p.Op==Action::Chunk&&conn==from->Conn&&p.From==Source::Peer)
        {
            if(!m_diagnosticFlow.Chunk(p)){EndDiagnosticTransfer(false);return;}
            NotifyDiagnosticTransfer notice;notice.Transfer=p;Send(to->Conn,notice);
            m_diagnosticDeadline=Clock::now()+std::chrono::seconds(30);
        }
    }
    catch(...){EndDiagnosticTransfer(false);}
}
void GameServer::UpdateDiagnosticTransfer() noexcept
{
    using namespace DiagnosticTransfer;
    using Clock=std::chrono::steady_clock;
    if(m_diagnosticDeadline==Clock::time_point{})return;
    try
    {
        if(!DiagnosticPairConnected()||Clock::now()>=m_diagnosticDeadline||
           RuntimeDiagnostics::Recorder().Id()!=m_diagnosticCohort.Server)
        {EndDiagnosticTransfer(false);return;}
        if(!m_diagnosticCohort.Ready()||m_diagnosticReady)return;
        const auto state=RuntimeDiagnostics::Recorder().GetState();
        if(RuntimeDiagnostics::Accepts(state)||state==RuntimeDiagnostics::State::Stopping)return;
        if(!m_diagnosticRead)
        {
            m_diagnosticRead=RuntimeDiagnostics::TransferReadJob::Start(
                RuntimeDiagnostics::ServerReportRoot(),"server",m_diagnosticCohort.Server);
            return;
        }
        if(m_diagnosticRead->State==0)return;
        if(m_diagnosticRead->State!=1){EndDiagnosticTransfer(false);return;}
        // The worker has read the exact last closed capture. The receiving
        // worker independently validates source revision and full membership
        // before writing a ZIP; no world state or raw logs are read.
        const auto* to=m_diagnosticCohort.Receiver();
        const auto* from=m_diagnosticCohort.Sender();
        NotifyDiagnosticTransfer notice;auto& p=notice.Transfer;
        p.Op=Action::Ready;p.Server=m_diagnosticCohort.Server;p.Local=to->Local;p.Other=from->Local;
        m_diagnosticReady=true;
        m_diagnosticDeadline=Clock::now()+std::chrono::seconds(30);
        Send(to->Conn,notice);Send(from->Conn,notice);
    }catch(...){EndDiagnosticTransfer(false);}
}

void GameServer::OnUpdate()
{
    UpdateDiagnosticTransfer();
    try
    {
        // A server-side capture was explicitly started by a participant.
        // Keep an independent local archive after the writer closes; never
        // transmit it or infer peer consent from its existence.
        auto& diagnostic=RuntimeDiagnostics::Recorder();
        const auto diagnosticState=diagnostic.GetState();
        static auto priorExport=RuntimeDiagnostics::ExportState::Idle;
        auto& exporter=RuntimeDiagnostics::LocalExporter();
        if((diagnosticState==RuntimeDiagnostics::State::Complete||
            diagnosticState==RuntimeDiagnostics::State::Incomplete||
            diagnosticState==RuntimeDiagnostics::State::Failed)&&diagnostic.Id()&&
            diagnostic.Id()!=m_diagnosticArchived&&exporter.GetState()!=RuntimeDiagnostics::ExportState::Working)
        {
            m_diagnosticArchived=diagnostic.Id();
            exporter.Start(RuntimeDiagnostics::ServerReportRoot(),"server",m_diagnosticArchived);
            priorExport=RuntimeDiagnostics::ExportState::Working;
        }
        const auto exportState=exporter.GetState();
        if(exportState!=priorExport)
        {
            if(exportState==RuntimeDiagnostics::ExportState::Complete)
            {
                const auto path=exporter.Path().u8string();
                spdlog::info("STM local diagnostic ZIP: {}",std::string(path.begin(),path.end()));
            }
            else if(exportState==RuntimeDiagnostics::ExportState::Failed)
                spdlog::warn("STM local diagnostic ZIP failed; original report retained");
            priorExport=exportState;
        }
    }
    catch(...){} // diagnostics must never interrupt the server update
    if(!m_diagnosticClients.empty()&&(RuntimeDiagnostics::Recorder().GetState()==RuntimeDiagnostics::State::Failed||
        m_pWorld->GetPlayerManager().Count()>2))
    {
        RuntimeDiagnostics::RecordLazy("capture_scope_end",[]{return "more than two connected players";});
        RuntimeDiagnostics::Recorder().Stop();
        for(const auto& [connection,participant]:m_diagnosticClients)
        {
            NotifyDiagnosticCapture unavailable{};
            unavailable.Local=participant.Local;unavailable.Player=participant.Player;
            Send(connection,unavailable);
        }
        m_diagnosticClients.clear();
        m_diagnosticCohort.Invalid=true;
        EndDiagnosticTransfer(false);
    }
    const auto cNow = std::chrono::high_resolution_clock::now();
    const auto cDelta = cNow - m_lastFrameTime;
    m_lastFrameTime = cNow;

    const auto cDeltaSeconds = std::chrono::duration_cast<std::chrono::duration<float>>(cDelta).count();

    auto& dispatcher = m_pWorld->GetDispatcher();

    dispatcher.trigger(UpdateEvent{cDeltaSeconds});

    if (m_requestStop)
        Close();
}

void GameServer::OnConsume(const void* apData, const uint32_t aSize, const ConnectionId_t aConnectionId)
{
    ViewBuffer buf((uint8_t*)apData, aSize);
    Buffer::Reader reader(&buf);

    const ClientMessageFactory factory;
    auto pMessage = factory.Extract(reader);
    if (!pMessage)
    {
        spdlog::error("Couldn't parse packet from {:x}", aConnectionId);
        return;
    }

    m_messageHandlers[pMessage->GetOpcode()](pMessage, aConnectionId);
}

void GameServer::OnConnection(const ConnectionId_t aHandle)
{
    spdlog::info("Connection received {:x}", aHandle);
    UpdateTitle();
}

void GameServer::OnDisconnection(const ConnectionId_t aConnectionId, EDisconnectReason aReason)
{
    LeaveDiagnosticCapture(aConnectionId);
    m_diagnosticCohort.Disconnect(aConnectionId);
    if(m_diagnosticCohort.Invalid)EndDiagnosticTransfer(false);
    m_adminSessions.erase(aConnectionId);

    auto* pPlayer = m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId);

    spdlog::info("Connection ended {:x} - '{}' disconnected", aConnectionId, (pPlayer != NULL ? pPlayer->GetUsername().c_str() : "NULL"));

    m_pWorld->GetScriptService().HandlePlayerQuit(aConnectionId, aReason);

    if (pPlayer)
    {
        m_pWorld->ctx().at<OverlayService>().ResetPlayerWorld(pPlayer->GetId());
        if (const auto& cell = pPlayer->GetCellComponent())
        {
            const auto oldCell = cell.Cell;
            pPlayer->SetCellComponent(CellIdComponent{{}, {}, {}});
            m_pWorld->GetDispatcher().trigger(PlayerLeaveCellEvent(oldCell));
        }

        m_pWorld->GetDispatcher().trigger(PlayerLeaveEvent(pPlayer));

        NotifyPlayerLeft notify{};
        notify.PlayerId = pPlayer->GetId();
        notify.Username = pPlayer->GetUsername();
        SendToPlayers(notify);

        ReleasePlayerActors(*pPlayer);

        m_pWorld->GetPlayerManager().Remove(pPlayer);
    }

    UpdateTitle();
}

void GameServer::ReleasePlayerActors(Player& player)
{
    const auto character=player.GetCharacter();
    auto ownerView=m_pWorld->view<OwnerComponent>();
    for(auto entity:ownerView)
    {
        if(character&&entity==*character)
        {
            m_pWorld->GetDispatcher().enqueue(CharacterRemoveEvent(World::ToInteger(entity)));
            continue;
        }
        auto& owner=ownerView.get<OwnerComponent>(entity);
        auto& declined=owner.InvalidOwners;
        declined.erase(std::remove(declined.begin(),declined.end(),&player),declined.end());
        if(owner.GetOwner()==&player)
            m_pWorld->GetDispatcher().enqueue(OwnershipTransferEvent(entity));
    }
    m_pWorld->GetDispatcher().update();
    m_pWorld->GetCharacterService().ForgetCharacterMessages(player.GetId());
    player.ClearCharacter();
}

void GameServer::ResetPlayerWorld(Player& player,uint64_t token)
{
    // A native ESS reload retains the authenticated membership. Cancel an
    // export in progress, not the capture used to diagnose that reload.
    if(m_diagnosticDeadline!=std::chrono::steady_clock::time_point{})
        EndDiagnosticTransfer(false);
    // Do not run PlayerLeaveEvent or authentication again: membership, admin
    // rights, player ID, mod mapping and the peer's game stay intact.
    m_pWorld->ctx().at<OverlayService>().ResetPlayerWorld(player.GetId());
    m_pWorld->ctx().at<TradeService>().ResetPlayerWorld(player.GetId());
    m_pWorld->ctx().at<ObjectService>().ResetPlayerWorld(player);
    m_pWorld->ctx().at<InventoryService>().ResetPlayerWorld(player.GetId());
    m_pWorld->GetPartyService().ResetPlayerWorld(player);
    if(const auto& cell=player.GetCellComponent())
    {
        const auto old=cell.Cell;
        player.SetCellComponent(CellIdComponent{{},{},{}});
        m_pWorld->GetDispatcher().trigger(PlayerLeaveCellEvent(old));
    }
    ReleasePlayerActors(player);
    // Peer removes the old replica and location; discovery registers the new
    // actor/cell using the normal STR messages after the reliable barrier.
    NotifyPlayerCellChanged location{};location.PlayerId=player.GetId();
    SendToPlayers(location,&player);
    RuntimeDiagnostics::RecordLazy("world_reload_ack",[&]{return fmt::format("player={} token={}",player.GetId(),token);});
    NotifyWorldReload ready;ready.Token=token;player.Send(ready);
    SendGameplaySettings(player.GetConnectionId());
    m_pWorld->GetPartyService().RefreshPlayer(player);
    m_pWorld->GetCalendarService().SendCurrentTime(player);
    m_pWorld->ctx().at<ObjectService>().RefreshPlayer(player);
}

bool GameServer::Send(const ConnectionId_t aConnectionId, const ServerMessage& acServerMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const
{
    static thread_local TiltedPhoques::ScratchAllocator s_allocator{1 << 18};

    Buffer buffer(1 << 20);
    Buffer::Writer writer(&buffer);
    writer.WriteBits(0, 8); // Skip the first byte as it is used by packet

    acServerMessage.Serialize(writer);

    TiltedPhoques::PacketView packet(reinterpret_cast<char*>(buffer.GetWriteData()), static_cast<uint32_t>(writer.Size()));
    const bool queued = Server::Send(aConnectionId, &packet, aPacketFlags);
    s_allocator.Reset();
    if (!queued) spdlog::warn("STM: outgoing packet rejected for connection {}", aConnectionId);
    return queued;
}

void GameServer::SendToLoaded(const ServerMessage& acServerMessage) const
{
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer->GetCellComponent())
            pPlayer->Send(acServerMessage);
    }
}

void GameServer::SendToPlayers(const ServerMessage& acServerMessage, const Player* apExcludedPlayer) const
{
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer != apExcludedPlayer)
            pPlayer->Send(acServerMessage);
    }
}

// NOTE: this doesn't check objects in range, only characters in range.
bool GameServer::SendToPlayersInRange(const ServerMessage& acServerMessage, const entt::entity acOrigin, const Player* apExcludedPlayer) const
{
    if (!m_pWorld->valid(acOrigin))
    {
        spdlog::error("Entity is invalid: {:X}", World::ToInteger(acOrigin));
        return false;
    }

    const auto view = m_pWorld->view<CellIdComponent>();
    const auto it = view.find(acOrigin);

    if (it == view.end())
    {
        spdlog::warn("Cell component not found for entity {:X}", World::ToInteger(acOrigin));
        return false;
    }

    const auto& cellComponent = view.get<CellIdComponent>(*it);

    bool queued = true;
    bool isDragon = false;
    if (const auto* characterComponent = m_pWorld->try_get<CharacterComponent>(acOrigin))
        isDragon = characterComponent->IsDragon();

    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (cellComponent.IsInRange(pPlayer->GetCellComponent(), isDragon) && pPlayer != apExcludedPlayer)
            queued = pPlayer->Send(acServerMessage) && queued;
    }

    return queued;
}

void GameServer::SendToParty(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const Player* apExcludeSender) const
{
    if (!acPartyComponent.JoinedPartyId.has_value())
    {
        spdlog::warn("Party does not exist, canceling broadcast.");
        return;
    }

    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer == apExcludeSender)
            continue;

        const auto& partyComponent = pPlayer->GetParty();
        if (partyComponent.JoinedPartyId == acPartyComponent.JoinedPartyId)
        {
            pPlayer->Send(acServerMessage);
        }
    }
}

void GameServer::SendToPartyInRange(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const entt::entity acOrigin, const Player* apExcludeSender) const
{
    if (!acPartyComponent.JoinedPartyId.has_value())
    {
        spdlog::warn("Party does not exist, canceling broadcast.");
        return;
    }

    const auto view = m_pWorld->view<CellIdComponent>();
    const auto it = view.find(acOrigin);

    if (it == view.end())
    {
        spdlog::warn("Cell component not found for entity {:X}", World::ToInteger(acOrigin));
        return;
    }

    const auto& cellComponent = view.get<CellIdComponent>(*it);

    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer == apExcludeSender)
            continue;

        if (!cellComponent.IsInRange(pPlayer->GetCellComponent(), false))
            continue;

        if (pPlayer->GetParty().JoinedPartyId != acPartyComponent.JoinedPartyId)
            continue;

        pPlayer->Send(acServerMessage);
    }
}

static String PrettyPrintModList(const Vector<Mods::Entry>& acMods)
{
    String text;
    for (size_t i = 0; i < acMods.size(); i++)
    {
        text += acMods[i].Filename;
        if (i != (acMods.size() - 1))
            text += ", ";
    }

    return text;
}

bool GameServer::ValidateAuthParams(ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest)
{
    return false;
}

void GameServer::HandleAuthenticationRequest(const ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest)
{
    if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId)) return; // already joined
    const auto info = GetConnectionInfo(aConnectionId);

    char remoteAddress[48]{};
    info.m_addrRemote.ToString(remoteAddress, 48, false);

    AuthenticationResponse serverResponse;
    serverResponse.Version = BUILD_COMMIT;

    using RT = AuthenticationResponse::ResponseType;
    auto sendKick = [&](const RT type)
    {
        serverResponse.Type = type;
        Send(aConnectionId, serverResponse);
        // the previous message is a lingering kick, it still gets delivered.
        Kick(aConnectionId);
    };
#if 1
    // to make our testing life a bit easier.
    if (acRequest->Version != BUILD_COMMIT)
    {
        spdlog::info("New player {:x} '{}' tried to connect with client {} - Version mismatch", aConnectionId, remoteAddress, acRequest->Version.c_str());
        sendKick(RT::kWrongVersion);
        return;
    }
#endif

    if (m_pWorld->GetPlayerManager().Count() >= uMaxPlayerCount.value_as<uint32_t>())
    {
        sendKick(RT::kServerFull);
        return;
    }

    bool skseProblem = !bAllowSKSE && acRequest->SKSEActive;
    bool mo2Problem = !bAllowMO2 && acRequest->MO2Active;

    if (skseProblem || mo2Problem)
    {
        TiltedPhoques::String response;
        if (skseProblem)
            response += "SKSE ";
        if (mo2Problem)
            response += "MO2 ";

        spdlog::info("New player {:x} '{}' tried to connect, but {}{} disallowed - Kicked.", aConnectionId, remoteAddress, response.c_str(), skseProblem && mo2Problem ? "are" : "is");

        serverResponse.SKSEActive = acRequest->SKSEActive;
        serverResponse.MO2Active = acRequest->MO2Active;
        sendKick(RT::kClientModsDisallowed);
        return;
    }

    bool adminPasswordUsed = acRequest->Token == sAdminPassword.value() && !sAdminPassword.empty();

    // check if the proper server password was supplied.
    if (acRequest->Token == sPassword.value() || adminPasswordUsed)
    {
        // Private local host: no manual password setup when no admin password
        // was configured. Preserve explicit credentials and remote authorization.
        const bool localAdmin=sAdminPassword.empty()&&!bAnnounceServer.value_as<bool>()&&
            IsLocalSaveHost(aConnectionId);
        if (adminPasswordUsed || localAdmin)
        {
            m_adminSessions.insert(aConnectionId);
            spdlog::warn("New admin session for {:x} '{}'", aConnectionId, remoteAddress);
        }

        Mods& responseList = serverResponse.UserMods;
        auto& modsComponent = m_pWorld->ctx().at<ModsComponent>();

        if (IsMoPoActive())
        {
            // mods that exist on the client, but not on the server
            // modscomponent contains a list filled in by the recordcollection
            Mods modsToRemove;

            const auto& userMods = acRequest->UserMods.ModList;
            for (const Mods::Entry& mod : userMods)
            {
                // if the client has more mods than the server..
                if (!modsComponent.IsInstalled(mod.Filename))
                {
                    modsToRemove.ModList.push_back(mod);
                }
            }

            // TODO(Vince): if you have a better to do this than two for loops
            // let me know!
            // Also, for the future, lets think about a mode that allows more than the server installed mods
            // but requires essential mods?

            // mods that may exist on the server, but not on the client
            for (const auto& entry : modsComponent.GetServerMods())
            {
                const auto it = std::find_if(userMods.begin(), userMods.end(), [&](const Mods::Entry& it) { return it.Filename == entry.first; });

                if (it == userMods.end())
                {
                    Mods::Entry removeEntry;
                    removeEntry.Filename = entry.first;
                    removeEntry.Id = 0;
                    modsToRemove.ModList.push_back(removeEntry);
                }
            }

            if (modsToRemove.ModList.size() > 0)
            {
                String text = PrettyPrintModList(modsToRemove.ModList);
                // "ModPolicy: refusing connection {:x} because essential mods are missing: {}"
                // for future reference ^
                spdlog::info("ModPolicy: refusing connection {:x} because the following mods are installed on the client: {}", aConnectionId, text.c_str());

                serverResponse.UserMods.ModList = std::move(modsToRemove.ModList);
                sendKick(RT::kModsMismatch);
                return;
            }
        }

        // Note: to lower traffic we only send the mod ids the user can fix in order as other ids will lead to a
        // null form id anyway
        Vector<String> playerMods;
        Vector<uint16_t> playerModsIds;

        size_t i = 0;
        for (auto& mod : acRequest->UserMods.ModList)
        {
            const uint32_t id = mod.IsLite ? modsComponent.AddLite(mod.Filename) : modsComponent.AddStandard(mod.Filename);

            Mods::Entry entry;
            entry.Filename = mod.Filename;
            entry.Id = static_cast<uint16_t>(id);
            entry.IsLite = mod.IsLite;

            playerMods.push_back(mod.Filename);
            playerModsIds.push_back(entry.Id);
            responseList.ModList.push_back(entry);
        }

        Player* pPlayer = m_pWorld->GetPlayerManager().Create(aConnectionId);
        if (!pPlayer) { Kick(aConnectionId); return; }
        pPlayer->SetEndpoint(remoteAddress);
        pPlayer->SetDiscordId(acRequest->DiscordId);
        pPlayer->SetUsername(std::move(acRequest->Username));
        pPlayer->SetMods(playerMods);
        pPlayer->SetModIds(playerModsIds);
        pPlayer->SetLevel(acRequest->Level);

        // this event is shit, needs to be fixed, i know
        auto [canceled, reason] = m_pWorld->GetScriptService().HandlePlayerJoin(aConnectionId);
        // The script may already have disconnected this player.
        if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId)!=pPlayer) return;
        if (canceled)
        {
            spdlog::info("New player {:x} has a been rejected because \"{}\".", aConnectionId, reason.c_str());
            Kick(aConnectionId); // synchronous OnDisconnection owns removal
            return;
        }

        serverResponse.PlayerId = pPlayer->GetId();

        auto modList = PrettyPrintModList(acRequest->UserMods.ModList);
        spdlog::info("New player '{}' [{:x}] connected with {} mods\n\t: {}", pPlayer->GetUsername().c_str(), aConnectionId, acRequest->UserMods.ModList.size(), modList.c_str());

        serverResponse.Settings = GetSettings();
        serverResponse.Settings.CanEditGameplay=m_adminSessions.contains(aConnectionId);
        FillQuickSaveSettings(serverResponse.Settings,aConnectionId);

        serverResponse.Type = AuthenticationResponse::ResponseType::kAccepted;
        if (!Send(aConnectionId, serverResponse))
        {
            Kick(aConnectionId);
            return;
        }

        uint32_t startId = 0;
        auto initStringCache = StringCache::Get().Serialize(startId);

        if (!Send(aConnectionId, initStringCache))
        {
            Kick(aConnectionId);
            return;
        }
        pPlayer->SetStringCacheId(startId);
        bool rosterQueued=true;

        for (auto* pOtherPlayer : m_pWorld->GetPlayerManager())
        {
            if (pOtherPlayer == pPlayer)
                continue;

            NotifyPlayerJoined notify{};
            notify.PlayerId = pOtherPlayer->GetId();
            notify.Username = pOtherPlayer->GetUsername();

            auto& cellComponent = pOtherPlayer->GetCellComponent();
            notify.WorldSpaceId = cellComponent.WorldSpaceId;
            notify.CellId = cellComponent.Cell;

            notify.Level = pOtherPlayer->GetLevel();

            spdlog::debug("[GameServer] New notify player {:x} {}", notify.PlayerId, notify.Username.c_str());

            if (!Send(aConnectionId, notify))
            {
                rosterQueued=false;
                break;
            }
        }
        // Kick removes from the player map. Leave the loop first.
        if (!rosterQueued)
        {
            Kick(aConnectionId);
            return;
        }

        m_pWorld->GetDispatcher().trigger(PlayerJoinEvent(pPlayer, acRequest->WorldSpaceId, acRequest->CellId, acRequest->PlayerTime));
    }
    else
    {
        spdlog::info("New player {:x} '{}' has a bad password, kicking.", aConnectionId, remoteAddress);
        sendKick(RT::kWrongPassword);
    }
}

void GameServer::SendGameplaySettings(ConnectionId_t connection) const
{
    NotifySettingsChange notify{};
    notify.Settings=GetSettings();
    notify.Settings.CanEditGameplay=m_adminSessions.contains(connection);
    FillQuickSaveSettings(notify.Settings,connection);
    const bool sent=Send(connection,notify);
    RuntimeDiagnostics::RecordLazy("paired_save_settings",[&]{return
        "enabled="+std::to_string(notify.Settings.PairQuickSaves)+" allowed="+std::to_string(notify.Settings.CanStartPairedQuick)+
        " minutes="+std::to_string(notify.Settings.PeriodicSaveMinutes)+" peer="+std::to_string(notify.Settings.QuickSavePeer)+" sent="+std::to_string(sent);});
}

uint32_t GameServer::GetPeriodicSaveMinutes() const noexcept
{return (std::min)(uPeriodicSaveMinutes.value_as<uint32_t>(),120u);}

bool GameServer::PairQuickSavesEnabled() const noexcept
{return bPairQuickSaves;}

bool GameServer::IsLocalSaveHost(ConnectionId_t connection) const noexcept
{
    const auto info=GetConnectionInfo(connection);
    return info.m_eState==k_ESteamNetworkingConnectionState_Connected&&info.m_addrRemote.IsLocalHost();
}

void GameServer::FillQuickSaveSettings(ServerSettings& settings,ConnectionId_t connection) const noexcept
{
    auto* player=m_pWorld->GetPlayerManager().GetByConnectionId(connection);
    const auto* party=player?m_pWorld->GetPartyService().GetPlayerParty(player):nullptr;
    if(!party||party->Members.size()!=2)return;
    auto* first=party->Members[0];
    auto* second=party->Members[1];
    if(!first||!second||(player!=first&&player!=second))return;
    auto* peer=player==first?second:first;
    settings.QuickSavePeer=peer->GetId();
    const auto selected=party->SelectedQuickInitiator;
    settings.QuickSaveChoice=selected==player->GetId()?1u:selected==peer->GetId()?2u:0u;
    settings.CanStartPairedQuick=PairedSave::QuickInitiator(selected,first->GetId(),second->GetId(),
        IsLocalSaveHost(first->GetConnectionId()),IsLocalSaveHost(second->GetConnectionId()))==player->GetId();
}

void GameServer::UpdateSettings()
{
    for(auto* player:m_pWorld->GetPlayerManager())
        SendGameplaySettings(player->GetConnectionId());
}

GameServer::Uptime GameServer::GetUptime() const noexcept
{
    auto duration = std::chrono::high_resolution_clock::now() - m_startTime;
    auto weeks = std::chrono::duration_cast<std::chrono::weeks>(duration);
    duration -= weeks;
    auto days = std::chrono::duration_cast<std::chrono::days>(duration);
    duration -= days;
    auto hours = std::chrono::duration_cast<std::chrono::hours>(duration);
    duration -= hours;
    auto minutes = std::chrono::duration_cast<std::chrono::minutes>(duration);
    return {weeks.count(), days.count(), hours.count(), minutes.count()};
}

void GameServer::UpdateTitle() const
{
    const auto name = m_info.name.empty() ? "Private server" : m_info.name;
    const char* playerText = GetClientCount() <= 1 ? " player" : " players";

    const auto title = fmt::format("{} - {} {} - {} Ticks - " BUILD_BRANCH "@" BUILD_COMMIT, name.c_str(), GetClientCount(), playerText, GetTickRate());

#if TP_PLATFORM_WINDOWS
    SetConsoleTitleA(title.c_str());
#else
    std::cout << "\033]0;" << title << "\007";
#endif
}

Player* GameServer::GetAdminByUsername(const String& acUsername) const noexcept
{
    for (auto session : m_adminSessions)
    {
        if (auto* pPlayer = PlayerManager::Get()->GetByConnectionId(session))
        {
            if (pPlayer->GetUsername() == acUsername)
                return pPlayer;
        }
    }

    return nullptr;
}

Player const* GameServer::GetAdminByUsername(const String& acUsername) noexcept
{
    for (auto session : m_adminSessions)
    {
        if (auto const* pPlayer = PlayerManager::Get()->GetByConnectionId(session))
        {
            if (pPlayer->GetUsername() == acUsername)
                return pPlayer;
        }
    }

    return nullptr;
}

String GameServer::SanitizeUsername(const String& acUsername) const noexcept
{
    String username = acUsername;

    // space in username handling | "_" -> space
    std::ranges::replace(username, '_', ' ');

    return username;
}
