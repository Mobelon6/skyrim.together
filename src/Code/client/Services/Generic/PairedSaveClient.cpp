#include <DiagnosticSession.h>
#include <spdlog/fmt/fmt.h>
#include <TiltedOnlinePCH.h>
#include <Services/PairedSaveClient.h>
#include <Games/NativeSave.h>
#include <Messages/NotifyPairedSave.h>
#include <Messages/RequestPairedSave.h>
#include <PairedSave.h>
#include <World.h>
#include <Utils.h>
#include <chrono>

namespace
{
uint64_t lastToken{},active{},pendingQuick{},lastLocalQuick{};
bool activeQuick{},activeInitiator{};
PairedSave::Phase stage{PairedSave::Idle};
bool InDuo()
{
    if(!World::Exists())return false;
    auto& w=World::Get();
    return !w.IsLoadingSave()&&w.GetTransport().IsOnline()&&w.GetPartyService().IsInParty()&&
        w.GetPartyService().GetPartyMembers().size()==2;
}
bool Reply(uint64_t token,PairedSave::Phase phase,bool success)
{
    if(!InDuo())return false;
    RequestPairedSave message;message.Token=token;message.Phase=phase;message.Success=success;
    const bool sent=World::Get().GetTransport().Send(message);
    RuntimeDiagnostics::RecordLazy("paired_save_reply",[&]{return fmt::format(
        "token={} phase={} native_success={} sent={}",token,static_cast<unsigned>(phase),success,sent);});
    return sent;
}
}

void PairedSaveClient::PartyChanged() noexcept
{
    const bool hostPending=pendingQuick||(active&&activeInitiator);
    const bool partial=active&&stage==PairedSave::Write;
    active=pendingQuick=0;activeQuick=activeInitiator=false;stage=PairedSave::Idle;
    if(hostPending)Utils::ShowHudMessage("Совместное сохранение не подтверждено. Проверьте локальные сохранения.");
    else if(partial)Utils::ShowHudMessage("Совместное сохранение: запись на обоих ПК не подтверждена.");
}

void PairedSaveClient::Reset() noexcept
{lastToken=active=pendingQuick=0;activeQuick=activeInitiator=false;stage=PairedSave::Idle;NativeSave::ResetEvidence();}

uint64_t PairedSaveClient::NextQuickToken() noexcept
{
    const auto wall=static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    lastLocalQuick=(std::max)(wall,(std::max)(lastLocalQuick,lastToken)+1);
    return lastLocalQuick;
}

bool PairedSaveClient::RequestQuick(uint64_t token,bool filesMissing) noexcept
{
    const auto local=[&](const char* reason){
        RuntimeDiagnostics::RecordLazy("quick_local_only",[&]{return fmt::format("token={} reason={}",token,reason);});
        return false;
    };
    if(!InDuo())return local("no_duo");
    const auto& settings=World::Get().GetServerSettings();
    if(!settings.PairQuickSaves)return local("disabled");
    if(!settings.CanStartPairedQuick)return local("other_initiator");
    if(!filesMissing&&!NativeSave::HasQuick(token))return local("no_evidence");
    if(!Reply(token,PairedSave::QuickStart,true))return false;
    pendingQuick=token;
    if(filesMissing)Utils::ShowHudMessage("Ваши файлы не подтверждены. Запрошено сохранение напарника.");
    else Utils::ShowHudMessage("Ваша игра сохранена. Запрошено сохранение напарника.");
    return true;
}

void PairedSaveClient::WriteFinished(uint64_t token,bool ok) noexcept
{
    if(token&&token==active&&stage==PairedSave::Write&&InDuo())Reply(token,PairedSave::Write,ok);
}

void PairedSaveClient::OnMessage(const NotifyPairedSave& msg) noexcept
{
    if(!InDuo()||!msg.Token)return;
    RuntimeDiagnostics::RecordLazy("paired_save_notice",[&]{return fmt::format(
        "token={} phase={} quick={} initiator={}",msg.Token,static_cast<unsigned>(msg.Phase),msg.Quick,msg.Initiator);});
    const bool initiator=msg.Quick&&msg.Initiator==World::Get().GetTransport().GetLocalPlayerId();
    if(msg.Phase==PairedSave::Prepare)
    {
        if(msg.Token<=lastToken)return;
        lastToken=active=msg.Token;stage=PairedSave::Prepare;
        activeQuick=msg.Quick;activeInitiator=initiator;
        Reply(active,stage,initiator?(pendingQuick==active||NativeSave::HasQuick(active)):msg.Quick?NativeSave::QuickReady():NativeSave::Ready());
        return;
    }
    if(initiator&&msg.Token==pendingQuick&&msg.Token!=active&&msg.Phase==PairedSave::Cancelled)
    {
        pendingQuick=0;
        Utils::ShowHudMessage("Совместное сохранение не подтверждено. Проверьте локальные сохранения.");
        return;
    }
    if(msg.Token!=active||msg.Quick!=activeQuick||initiator!=activeInitiator)return;
    if(msg.Phase==PairedSave::Complete && stage!=PairedSave::Write)return;
    if(msg.Phase==PairedSave::Write&&stage==PairedSave::Prepare)
    {
        stage=PairedSave::Write;
        const auto token=active;
        const bool quick=activeQuick,host=activeInitiator;
        World::Get().GetRunner().Queue([token,quick,host]{
            if(token!=active||stage!=PairedSave::Write||!InDuo())return;
            if(host)WriteFinished(token,NativeSave::HasQuick(token));
            else if(!(quick?NativeSave::WriteQuick(token):NativeSave::WritePeriodic(token)))
                WriteFinished(token,false);
            // Enqueue success is not write success. Poll reports the actual result.
        });
    }
    else if(msg.Phase==PairedSave::Complete||msg.Phase==PairedSave::Partial||msg.Phase==PairedSave::Cancelled)
    {
        active=0;activeQuick=activeInitiator=false;stage=PairedSave::Idle;
        if(msg.Token==pendingQuick)pendingQuick=0;
        if(msg.Phase==PairedSave::Complete)
        {
            Utils::ShowHudMessage("Совместное сохранение создано.");
            const auto token=msg.Token;const bool quick=msg.Quick;
            World::Get().GetRunner().Queue([token,quick]{if(InDuo()){if(quick)NativeSave::RotateQuick(token);else NativeSave::RotatePeriodic(token);}});
        }
        else if(initiator)Utils::ShowHudMessage("Совместное сохранение не подтверждено. Проверьте локальные сохранения.");
        else if(msg.Phase==PairedSave::Partial)Utils::ShowHudMessage("Совместное сохранение: запись на обоих ПК не подтверждена.");
        // Failed/partial pairs keep all files. Proof is per kind/token;
        // it must not clear a newer quicksave on cancellation of periodic work.
    }
}
