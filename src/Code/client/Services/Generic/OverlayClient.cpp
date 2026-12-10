#include <TiltedOnlinePCH.h>

#include <OverlayRenderHandler.hpp>
#include <DInputHook.hpp>

#include <Services/OverlayClient.h>
#include <Services/PlayerService.h>
#include <Services/QuestRewardClient.h>
#include <Services/OverlayService.h>
#include <Services/TransportService.h>

#include <Messages/SendChatMessageRequest.h>
#include <Messages/TeleportRequest.h>

#include <Events/SetTimeCommandEvent.h>

#include <World.h>

OverlayClient::OverlayClient(TransportService& aTransport, TiltedPhoques::OverlayRenderHandler* apHandler)
    : TiltedPhoques::OverlayClient(apHandler)
    , m_transport(aTransport)
{
}

OverlayClient::~OverlayClient() noexcept
{
}

bool OverlayClient::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process, CefRefPtr<CefProcessMessage> message)
{
    if (!message || !World::Exists()) return false;
    if (message->GetName() == "ui-event")
    {
        auto pArguments = message->GetArgumentList();
        if (!pArguments) return false;

        auto eventName = pArguments->GetString(0).ToString();
        auto eventArgs = pArguments->GetList(1);
        if (!eventArgs) return false;

        if(eventName=="diagnosticsAction")
        {
            const int action=eventArgs->GetInt(0);
            auto note=eventArgs->GetString(1).ToString();
            if(note.size()>960)note.resize(960);
            World::Get().GetRunner().Queue([action,note=std::move(note)]{
                World::Get().GetOverlayService().DiagnosticsAction(action,note);});
            return true;
        }
        spdlog::info(eventName);
        spdlog::info(eventArgs->GetString(0).ToString());
        spdlog::info(std::to_string(eventArgs->GetInt(1)));
        // Do not log connection passwords.

#ifndef PUBLIC_BUILD
        LOG(INFO) << "event=ui_event name=" << eventName;
#endif

        if (eventName == "connect")
            ProcessConnectMessage(eventArgs);
        else if (eventName == "disconnect")
            ProcessDisconnectMessage();
        else if (eventName == "returnEntrance")
            World::Get().GetRunner().Queue([] { World::Get().ctx().at<PlayerService>().RequestRescueReturn(); });
        else if (eventName == "answerReward")
        {
            const uint32_t token=eventArgs->GetInt(0),player=eventArgs->GetInt(1);
            World::Get().GetRunner().Queue([token,player]{AnswerQuestReward(token,player);});
        }
        else if (eventName == "answerCarriage")
        {
            const uint32_t rider=eventArgs->GetInt(0),trip=eventArgs->GetInt(1);
            const bool yes=eventArgs->GetInt(2)!=0;
            World::Get().GetRunner().Queue([rider,trip,yes]{World::Get().GetOverlayService().AnswerCarriage(rider,trip,yes);});
        }
        else if (eventName == "revealPlayers")
            ProcessRevealPlayersMessage();
        else if (eventName == "sendMessage")
            ProcessChatMessage(eventArgs);
        else if (eventName == "setTime")
            ProcessSetTimeCommand(eventArgs);
        else if (eventName == "launchParty")
            World::Get().GetRunner().Queue([]{World::Get().GetPartyService().CreateParty();});
        else if (eventName == "leaveParty")
            World::Get().GetRunner().Queue([]{World::Get().GetPartyService().LeaveParty();});
        else if (eventName == "createPartyInvite")
        {
            uint32_t aPlayerId = eventArgs->GetInt(0);
            World::Get().GetRunner().Queue([aPlayerId]{World::Get().GetPartyService().CreateInvite(aPlayerId);});
        }
        else if (eventName == "acceptPartyInvite")
        {
            uint32_t aInviterId = eventArgs->GetInt(0);
            // push to main thread because the party service has to check validity of invite thread safely
            World::Get().GetRunner().Queue([aInviterId]() { World::Get().GetPartyService().AcceptInvite(aInviterId); });
        }
        else if (eventName == "kickPartyMember")
        {
            uint32_t aPlayerId = eventArgs->GetInt(0);
            World::Get().GetRunner().Queue([aPlayerId]{World::Get().GetPartyService().KickPartyMember(aPlayerId);});
        }
        else if (eventName == "changePartyLeader")
        {
            uint32_t aPlayerId = eventArgs->GetInt(0);
            World::Get().GetRunner().Queue([aPlayerId]{World::Get().GetPartyService().ChangePartyLeader(aPlayerId);});
        }
        else if (eventName == "teleportToPlayer")
            ProcessTeleportMessage(eventArgs);
        else if (eventName == "toggleDebugUI")
            ProcessToggleDebugUI();
        else if (eventName == "openPlayGuide")
            ProcessOpenPlayGuide();

        return true;
    }

    return false;
}

void OverlayClient::ProcessConnectMessage(CefRefPtr<CefListValue> aEventArgs)
{
    std::string baseIp = aEventArgs->GetString(0);
    if (baseIp == "localhost")
    {
        baseIp = "127.0.0.1";
    }

    uint16_t port = aEventArgs->GetInt(1) ? aEventArgs->GetInt(1) : 10578;
    const std::string password=aEventArgs->GetString(2);

    std::string endpoint = baseIp + ":" + std::to_string(port);

    World::Get().GetRunner().Queue([endpoint,password] { World::Get().GetTransport().ConnectWorld(endpoint,password); });
}

void OverlayClient::ProcessDisconnectMessage()
{
    World::Get().GetRunner().Queue([]() { World::Get().GetTransport().CloseWorld(); });
}

void OverlayClient::ProcessRevealPlayersMessage()
{
    // CEF has its own UI thread. Only the game thread may walk the actor
    // registry or apply a native magic effect.
    World::Get().GetRunner().Queue([]{
        auto& world=World::Get();
        world.GetOverlayService().SetActive(false);
        world.GetMagicService().StartRevealingOtherPlayers();
    });
}

void OverlayClient::ProcessChatMessage(CefRefPtr<CefListValue> aEventArgs)
{
    std::string contents = aEventArgs->GetString(1).ToString();
    if (!contents.empty())
    {
        SendChatMessageRequest messageRequest;
        messageRequest.MessageType = static_cast<ChatMessageType>(aEventArgs->GetInt(0));
        messageRequest.ChatMessage = contents;

        spdlog::info(L"Send chat message of type {}: '{}' ", messageRequest.MessageType, aEventArgs->GetString(1).ToWString());

        World::Get().GetRunner().Queue([request=std::move(messageRequest)]{
            World::Get().GetTransport().Send(request);
        });
    }
}

void OverlayClient::ProcessSetTimeCommand(CefRefPtr<CefListValue> aEventArgs)
{
    const uint8_t hours = static_cast<uint8_t>(aEventArgs->GetInt(0));
    const uint8_t minutes = static_cast<uint8_t>(aEventArgs->GetInt(1));
    World::Get().GetRunner().Queue([hours,minutes]{
        auto& world=World::Get();
        const uint32_t senderId=world.GetTransport().GetLocalPlayerId();
        world.GetDispatcher().trigger(SetTimeCommandEvent(hours,minutes,senderId));
    });
}

void OverlayClient::ProcessTeleportMessage(CefRefPtr<CefListValue> aEventArgs)
{
    TeleportRequest request{};
    request.PlayerId = aEventArgs->GetInt(0);

    World::Get().GetRunner().Queue([request]{World::Get().GetTransport().Send(request);});
}

void OverlayClient::ProcessToggleDebugUI()
{
    World::Get().GetRunner().Queue([]{
        auto& debug=World::Get().GetDebugService();
        debug.m_showDebugStuff=!debug.m_showDebugStuff;
    });
}

void OverlayClient::ProcessOpenPlayGuide()
{
    ShellExecuteW(nullptr, L"open", LR"(https://wiki.tiltedphoques.com/tilted-online/general-information/playguide)", nullptr, nullptr, SW_SHOWNORMAL);
}

void OverlayClient::SetUIVisible(bool aVisible) noexcept
{
    if (!World::Exists()) return;
    auto pRenderer = GetOverlayRenderHandler();
    auto& overlay=World::Get().GetOverlayService();
    overlay.SetActive(aVisible&&bool(pRenderer));
    const bool visible=overlay.GetActive()&&overlay.GetInGame();
    TiltedPhoques::DInputHook::Get().SetEnabled(visible);
    if (pRenderer) pRenderer->SetCursorVisible(visible);
}
