#include <TiltedOnlinePCH.h>
#include <World.h>
#include <OverlayApp.hpp>
#include <Services/OverlayClient.h>
#include <Services/OverlayService.h>
#include <PlayerCharacter.h>
#include <Interface/UI.h>

void OverlayService::SetPeerRange(uint32_t peer, bool withinRange) noexcept
{
    if (!m_pOverlay) return;
    auto args = CefListValue::Create();
    args->SetDouble(0, peer);
    args->SetBool(1, withinRange);
    m_pOverlay->ExecuteAsync("peerRange", args);
}

void OverlayService::QueueRewardChoice(uint32_t form,const char* label,std::string self,std::string peer,
                                      std::function<void(bool)> choice,std::function<bool()> needed) noexcept
{
    if (!m_world.GetPartyService().IsInParty()||!choice||self.empty()||peer.empty()||(needed&&!needed())) return;
    for (const auto& item:m_progress)
        if (item.Form==form) return;
    if (++m_progressToken==0) ++m_progressToken;
    m_progress.push_back({form,m_progressToken,label?label:"",std::move(self),std::move(peer),
        std::move(choice),std::move(needed)});
}

void OverlayService::AnswerProgress(uint32_t token, bool accept) noexcept
{
    if (m_progress.empty() || m_progress.front().Token != token || !m_showingProgress) return;
    auto item = std::move(m_progress.front());
    m_progress.pop_front();
    m_showingProgress = false;
    m_pOverlay->ExecuteAsync("hideProgress");
    m_gameOverlayClient->SetUIVisible(false);
    if (m_world.GetPartyService().IsInParty() && (!item.Needed || item.Needed()))
        item.Choose(accept);
}

void OverlayService::ClearProgress() noexcept
{
    m_progress.clear();
    m_peaceSession.clear();
    m_favorSettlements.clear();
    if (m_showingProgress && m_pOverlay && m_gameOverlayClient)
    {
        m_pOverlay->ExecuteAsync("hideProgress");
        m_gameOverlayClient->SetUIVisible(false);
    }
    m_showingProgress = false;
}

void OverlayService::UpdateProgress() noexcept
{
    // A result stays queued across the reward dialogue, loading screens and a carriage invitation.
    if (m_progress.empty() || m_showingProgress || m_offer || m_active || m_observerCamera || m_requestedTalk ||
        !m_gameOverlayClient || !m_pOverlay || !m_inGame || !UI::Get() || UI::Get()->BlocksPartyHud()) return;
    auto* player = PlayerCharacter::Get();
    if (!player || player->IsDead()) return;
    if (player->IsInCombat())
    {
        auto* threat = player->GetCombatTarget();
        if (threat && (!m_peaceSession.count(threat->formID) || threat->IsInCombat())) return;
    }
    auto& item = m_progress.front();
    if (item.Needed && !item.Needed())
    {
        m_progress.pop_front();
        return;
    }
    auto args = CefListValue::Create();
    args->SetInt(0, item.Token);
    args->SetString(1, item.Label);
    args->SetString(2, item.SelfName);
    args->SetString(3, item.PeerName);
    m_showingProgress = true;
    m_pOverlay->ExecuteAsync("offerProgress", args);
    m_gameOverlayClient->SetUIVisible(true);
}

void OverlayService::ResetSessionProgress() noexcept
{
    ClearInteraction();
    ClearCarriage();
    m_conversations.clear();
    ClearDialogueHud();
}

void OverlayService::ShowRescueReturn(bool visible) noexcept
{
    if (!m_pOverlay || !m_gameOverlayClient) return;
    auto args = CefListValue::Create();
    args->SetBool(0,visible);
    m_pOverlay->ExecuteAsync("rescueReturn",args);
    if (visible || GetActive()) m_gameOverlayClient->SetUIVisible(visible);
}
