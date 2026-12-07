#include <TiltedOnlinePCH.h>
#include <Services/PairedSaveClient.h>
#include <Games/NativeSave.h>
#include <Messages/NotifyPairedSave.h>
#include <Messages/RequestPairedSave.h>
#include <PairedSave.h>
#include <World.h>
#include <Utils.h>

namespace
{
uint64_t lastToken{},active{};
PairedSave::Phase stage{PairedSave::Idle};
bool InDuo()
{
    if(!World::Exists())return false;
    auto& w=World::Get();
    return !w.IsLoadingSave()&&w.GetTransport().IsOnline()&&w.GetPartyService().IsInParty()&&
        w.GetPartyService().GetPartyMembers().size()==2;
}
void Reply(uint64_t token,PairedSave::Phase phase,bool success)
{
    if(!InDuo())return;
    RequestPairedSave message;message.Token=token;message.Phase=phase;message.Success=success;
    World::Get().GetTransport().Send(message);
}
}

void PairedSaveClient::Reset() noexcept
{lastToken=active=0;stage=PairedSave::Idle;NativeSave::ResetEvidence();}

void PairedSaveClient::OnMessage(const NotifyPairedSave& msg) noexcept
{
    if(!InDuo()||!msg.Token)return;
    if(msg.Phase==PairedSave::Prepare)
    {
        if(msg.Token<=lastToken)return;
        lastToken=active=msg.Token;stage=PairedSave::Prepare;
        Reply(active,stage,NativeSave::Ready());
        return;
    }
    if(msg.Token!=active)return;
    if(msg.Phase==PairedSave::Write&&stage==PairedSave::Prepare)
    {
        stage=PairedSave::Write;
        const auto token=active;
        // Run outside network packet dispatch, on the ordinary game thread.
        World::Get().GetRunner().Queue([token]{
            if(token!=active||stage!=PairedSave::Write||!InDuo())return;
            const bool ok=NativeSave::WritePeriodic(token);
            Reply(token,PairedSave::Write,ok);
        });
    }
    else if(msg.Phase==PairedSave::Complete||msg.Phase==PairedSave::Partial||msg.Phase==PairedSave::Cancelled)
    {
        active=0;stage=PairedSave::Idle;
        if(msg.Phase==PairedSave::Complete)
        {
            Utils::ShowHudMessage("Совместное сохранение создано.");
            const auto token=msg.Token;
            World::Get().GetRunner().Queue([token]{if(InDuo())NativeSave::RotatePeriodic(token);});
        }
        else NativeSave::ResetEvidence();
        if(msg.Phase==PairedSave::Partial)Utils::ShowHudMessage("Совместное сохранение: запись на обоих ПК не подтверждена.");
    }
}
