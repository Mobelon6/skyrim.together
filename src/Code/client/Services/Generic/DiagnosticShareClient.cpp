#include <TiltedOnlinePCH.h>
#include <Services/DiagnosticShareClient.h>
#include <DiagnosticTransferIO.h>
#include <DiagnosticTransfer.h>
#include <DiagnosticPaths.h>
#include <Messages/RequestDiagnosticTransfer.h>
#include <Messages/NotifyDiagnosticTransfer.h>
#include <World.h>
#include <Services/TransportService.h>
#include <Services/PartyService.h>

namespace DiagnosticShareClient
{
namespace
{
using namespace DiagnosticTransfer;
using Clock=std::chrono::steady_clock;
struct Transfer
{
    State Status{State::Idle};
    bool Receive{};
    uint64_t Local{},Server{},Other{};
    uint32_t Player{},Peer{},SentOffset{};
    Flow Incoming;
    std::shared_ptr<RuntimeDiagnostics::TransferReadJob> Read;
    std::shared_ptr<RuntimeDiagnostics::TransferWriteJob> Write;
    std::string PeerBytes,ServerBytes;
    std::filesystem::path Result;
    Clock::time_point Deadline{},NextPull{};
};
Transfer& Job(){static auto* job=new Transfer;return *job;}
bool Active(State state) noexcept
{return state==State::Preparing||state==State::Awaiting||state==State::Sending||state==State::Receiving||state==State::Building;}
bool CurrentPair(World& world,const Transfer& job)
{
    if(world.IsLoadingSave()||!world.GetTransport().IsOnline()||
       world.GetTransport().GetLocalPlayerId()!=job.Player)return false;
    const auto& party=world.GetPartyService();
    if(!party.IsInParty()||party.GetPartyMembers().size()!=2)return false;
    bool own=false,peer=false;
    for(const auto id:party.GetPartyMembers()){own=own||id==job.Player;peer=peer||id==job.Peer;}
    return own&&peer;
}
Packet Control(const Transfer& job,Action action)
{
    Packet p;p.Op=action;p.Server=job.Server;
    p.Local=job.Receive?job.Local:job.Other;p.Other=job.Receive?job.Other:job.Local;
    return p;
}
bool Send(World& world,const Packet& packet)
{
    RequestDiagnosticTransfer request;request.Transfer=packet;
    return world.GetTransport().Send(request);
}
void Fail(World& world,bool notify)
{
    auto& job=Job();
    if(notify&&job.Server&&world.GetTransport().IsOnline())
    {
        Packet p;p.Op=Action::Cancel;p.Server=job.Server;p.Local=job.Local;
        Send(world,p);
    }
    job=Transfer{};job.Status=State::Failed;
}
bool Matches(const Transfer& job,const Packet& p)
{
    return p.Server==job.Server&&p.Local==(job.Receive?job.Local:job.Other)&&
        p.Other==(job.Receive?job.Other:job.Local)&&job.Other!=0;
}
}
State GetState() noexcept{return Job().Status;}
std::filesystem::path Path(){return Job().Result;}
void Start(World& world,bool receive) noexcept
{
    auto& job=Job();
    if(Active(job.Status))return;
    try
    {
        auto& recorder=RuntimeDiagnostics::Recorder();
        if(recorder.Accepting()||recorder.GetState()==RuntimeDiagnostics::State::Stopping||!recorder.Id()||
           world.IsLoadingSave()||!world.GetTransport().IsOnline()||
           !world.GetPartyService().IsInParty()||world.GetPartyService().GetPartyMembers().size()!=2)
        {Fail(world,false);return;}
        job=Transfer{};job.Receive=receive;job.Local=recorder.Id();
        job.Player=world.GetTransport().GetLocalPlayerId();
        for(const auto id:world.GetPartyService().GetPartyMembers())if(id!=job.Player)job.Peer=id;
        if(!job.Player||!job.Peer||!CurrentPair(world,job)){Fail(world,false);return;}
        job.Read=RuntimeDiagnostics::TransferReadJob::Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),"client",job.Local);
        job.Status=State::Preparing;job.Deadline=Clock::now()+std::chrono::seconds(30);
    }
    catch(...){Fail(world,false);}
}
void Cancel(World& world) noexcept
{
    try
    {
        // Once the worker owns all received buffers it may finish the local
        // archive even if the network is gone. No further report is sent.
        if(Active(Job().Status)&&Job().Status!=State::Building)Fail(world,true);
    }catch(...){Job().Status=State::Failed;}
}
void Update(World& world) noexcept
{
    auto& job=Job();
    if(!Active(job.Status))return;
    try
    {
        if(job.Status==State::Building)
        {
            if(job.Write->State==0)return;
            if(job.Write->State!=1){Fail(world,true);return;}
            job.Result=job.Write->Path;
            if(CurrentPair(world,job))Send(world,Control(job,Action::Done));
            job.Write.reset();job.Status=State::Complete;
            return;
        }
        if(!CurrentPair(world,job)||RuntimeDiagnostics::Recorder().Id()!=job.Local||Clock::now()>=job.Deadline)
        {Fail(world,true);return;}
        if(job.Status==State::Preparing)
        {
            if(job.Read->State==0)return;
            if(job.Read->State!=1){Fail(world,false);return;}
            // The read worker has already parsed the closed report. Do not
            // scan game state or infer membership from filenames alone.
            const auto link=job.Read->Link;
            if(link.Client!=job.Local||link.Player!=job.Player||!link.Server){Fail(world,false);return;}
            job.Server=link.Server;
            Packet p;p.Op=job.Receive?Action::Receive:Action::Share;
            p.Server=job.Server;p.Local=job.Local;p.Peer=job.Peer;
            if(!Send(world,p)){Fail(world,false);return;}
            job.Status=State::Awaiting;job.Deadline=Clock::now()+std::chrono::minutes(2);
        }
        else if(job.Status==State::Receiving&&!job.Incoming.Pending&&!job.Incoming.Complete&&Clock::now()>=job.NextPull)
        {
            auto p=Control(job,Action::Pull);p.From=job.Incoming.Current;p.Offset=job.Incoming.Offset;
            if(!job.Incoming.Pull(p)||!Send(world,p)){Fail(world,true);return;}
            job.Deadline=Clock::now()+std::chrono::seconds(30);
        }
    }
    catch(...){Fail(world,true);}
}
void OnMessage(World& world,const NotifyDiagnosticTransfer& message) noexcept
{
    auto& job=Job();
    if(!Active(job.Status)||job.Status==State::Preparing||job.Status==State::Building)return;
    try
    {
        const auto& p=message.Transfer;
        if(p.Server!=job.Server||(p.Local!=job.Local&&p.Other!=job.Local))return;
        if(!CurrentPair(world,job)){Fail(world,true);return;}
        if(p.Op==Action::Failed){Fail(world,false);return;}
        if(p.Op==Action::Ready&&job.Status==State::Awaiting)
        {
            if((job.Receive?p.Local:p.Other)!=job.Local)return;
            job.Other=job.Receive?p.Other:p.Local;
            if(!job.Other||job.Other==job.Local){Fail(world,true);return;}
            job.Status=job.Receive?State::Receiving:State::Sending;
            job.Deadline=Clock::now()+std::chrono::seconds(30);
            return;
        }
        if(!Matches(job,p))return;
        if(p.Op==Action::Done&&job.Status==State::Sending)
        {
            job.Read.reset();job.Status=State::Complete;return;
        }
        if(p.Op==Action::Pull&&job.Status==State::Sending&&p.From==Source::Peer)
        {
            const auto& bytes=job.Read->Report.Bytes;
            if(p.Offset!=job.SentOffset||p.Offset>=bytes.size()||bytes.size()>MaxReport)
            {Fail(world,true);return;}
            auto chunk=p;chunk.Op=Action::Chunk;chunk.Total=static_cast<uint32_t>(bytes.size());
            chunk.Size=std::min(ChunkSize,chunk.Total-chunk.Offset);
            std::copy_n(reinterpret_cast<const uint8_t*>(bytes.data()+chunk.Offset),chunk.Size,chunk.Data.begin());
            if(!Send(world,chunk)){Fail(world,true);return;}
            job.SentOffset+=chunk.Size;
            // After the final peer block, the server report and local ZIP
            // may take longer. Server still enforces a 30s inactivity limit.
            job.Deadline=Clock::now()+(job.SentOffset==bytes.size()?std::chrono::minutes(30):std::chrono::seconds(30));
            return;
        }
        if(p.Op==Action::Chunk&&job.Status==State::Receiving)
        {
            auto& target=p.From==Source::Peer?job.PeerBytes:job.ServerBytes;
            if(p.Offset!=target.size()||!job.Incoming.Chunk(p)){Fail(world,true);return;}
            if(target.empty())target.reserve(p.Total);
            target.append(reinterpret_cast<const char*>(p.Data.data()),p.Size);
            job.NextPull=Clock::now()+std::chrono::milliseconds(25);
            job.Deadline=Clock::now()+std::chrono::seconds(30);
            if(job.Incoming.Complete)
            {
                job.Write=RuntimeDiagnostics::TransferWriteJob::Start(RuntimeDiagnostics::ReportRoot(TiltedPhoques::GetPath()/"logs"),
                    std::move(job.Read->Report),job.Other,std::move(job.PeerBytes),job.Server,std::move(job.ServerBytes));
                job.Read.reset();job.Status=State::Building;
            }
        }
    }
    catch(...){Fail(world,true);}
}
}
