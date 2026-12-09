#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <algorithm>
#include <chrono>

namespace DiagnosticTransfer
{
// One bounded reliable chunk per pull. A report remains local unless
// both authenticated participants explicitly select complementary roles.
inline constexpr uint32_t ChunkSize=8192;
inline constexpr uint32_t MaxReport=64u*1024u*1024u;
enum class Action:uint8_t { Receive=1, Share, Ready, Pull, Chunk, Cancel, Done, Failed };
enum class Source:uint8_t { Peer=1, Server=2 };
struct Packet
{
    Action Op{};
    Source From{};
    uint64_t Server{},Local{},Other{};
    uint32_t Peer{},Offset{},Total{},Size{};
    std::array<uint8_t,ChunkSize> Data{};
    bool ValidChunk() const noexcept
    {
        return Op==Action::Chunk&&Total&&Total<=MaxReport&&Offset<Total&&Size&&
            Size==std::min(ChunkSize,Total-Offset);
    }
    template<class W> void Write(W& w)const noexcept
    {
        w.WriteBits(static_cast<uint8_t>(Op),8);w.WriteBits(static_cast<uint8_t>(From),8);
        w.WriteBits(Server,64);w.WriteBits(Local,64);w.WriteBits(Other,64);
        w.WriteBits(Peer,32);w.WriteBits(Offset,32);w.WriteBits(Total,32);
        const auto size=Size<=ChunkSize?Size:0u;
        w.WriteBits(size,16);if(size)w.WriteBytes(Data.data(),size);
    }
    template<class R> bool Read(R& r)noexcept
    {
        uint64_t op{},from{},peer{},offset{},total{},size{};
        if(!r.ReadBits(op,8)||!r.ReadBits(from,8)||!r.ReadBits(Server,64)||
           !r.ReadBits(Local,64)||!r.ReadBits(Other,64)||!r.ReadBits(peer,32)||
           !r.ReadBits(offset,32)||!r.ReadBits(total,32)||!r.ReadBits(size,16)||
           size>ChunkSize||op<1||op>static_cast<uint8_t>(Action::Failed)||
           (size&&!r.ReadBytes(Data.data(),static_cast<size_t>(size))))
        {Op={};Size=0;return false;}
        Op=static_cast<Action>(op);From=static_cast<Source>(from);
        Peer=static_cast<uint32_t>(peer);Offset=static_cast<uint32_t>(offset);
        Total=static_cast<uint32_t>(total);Size=static_cast<uint32_t>(size);
        if((Op==Action::Chunk&&!ValidChunk())||(Op!=Action::Chunk&&Size))
        {Op={};Size=0;return false;}
        return true;
    }
};

// Connection-scoped, latest capture only. This is diagnostic authorization,
// not a permanent entitlement to other people's files.
template<class Connection> struct Cohort
{
    struct Member
    {
        Connection Conn{};
        uint64_t Local{},Party{};
        uint32_t Player{};
        bool Stopped{};
        Action Consent{};
    };
    uint64_t Server{};
    std::array<Member,2> Members{};
    unsigned Count{};
    bool Invalid{},Used{};
    void Reset(uint64_t server=0) noexcept {*this={};Server=server;}
    Member* Find(Connection conn)noexcept
    {for(unsigned i=0;i<Count;++i)if(Members[i].Conn==conn)return &Members[i];return nullptr;}
    const Member* Find(Connection conn)const noexcept
    {for(unsigned i=0;i<Count;++i)if(Members[i].Conn==conn)return &Members[i];return nullptr;}
    void Join(uint64_t server,Connection conn,uint64_t local,uint32_t player,uint64_t party)noexcept
    {
        if(Server!=server)Reset(server);
        if(Invalid)return;
        // A repeated join (including F9/reconnect) makes this report's
        // correlation ambiguous under the current analyzer.
        if(!server||!local||!player||!party||Count>=2||Find(conn)||
           (Count&&(Members[0].Stopped||Members[0].Local==local||
                    Members[0].Player==player||Members[0].Party!=party)))
        {Invalid=true;return;}
        Members[Count++]={conn,local,party,player,false,{}};
    }
    void Stop(Connection conn) noexcept {if(auto* m=Find(conn))m->Stopped=true;}
    void Disconnect(Connection conn)noexcept {if(Find(conn))Invalid=true;}
    bool Authorize(Connection conn,const Packet& p)noexcept
    {
        if(Invalid||Used||Count!=2||p.Server!=Server||
           (p.Op!=Action::Receive&&p.Op!=Action::Share))return false;
        auto* m=Find(conn);
        if(!m||m->Local!=p.Local||!Members[0].Stopped||!Members[1].Stopped)return false;
        auto& other=Members[m==&Members[0]?1:0];
        if(p.Peer!=other.Player||m->Consent!=Action{})return false;
        // Same-role selections are not an exchange. No data until both
        // explicitly choose complementary roles.
        if(other.Consent==p.Op)return false;
        m->Consent=p.Op;return true;
    }
    const Member* Receiver()const noexcept
    {for(unsigned i=0;i<Count;++i)if(Members[i].Consent==Action::Receive)return &Members[i];return nullptr;}
    const Member* Sender()const noexcept
    {for(unsigned i=0;i<Count;++i)if(Members[i].Consent==Action::Share)return &Members[i];return nullptr;}
    bool Ready()const noexcept{return !Invalid&&!Used&&Receiver()&&Sender();}
    bool Matches(const Packet& p)const noexcept
    {
        const auto* to=Receiver();const auto* from=Sender();
        return Ready()&&p.Server==Server&&p.Local==to->Local&&p.Other==from->Local;
    }
    void ClearConsent()noexcept{for(auto& m:Members)m.Consent={};}
};

// Flow control: receiver asks for exactly the next offset, only one
// outstanding block. A malformed/repeated/unrequested block is rejected.
struct Flow
{
    Source Current{Source::Peer};
    uint32_t Offset{},Total{};
    bool Pending{},Complete{};
    bool Pull(const Packet& p)noexcept
    {
        if(Complete||Pending||p.Op!=Action::Pull||p.From!=Current||
           p.Offset!=Offset||p.Size||p.Total)return false;
        Pending=true;return true;
    }
    bool Chunk(const Packet& p)noexcept
    {
        if(!Pending||Complete||p.From!=Current||p.Offset!=Offset||
           !p.ValidChunk()||(Total&&p.Total!=Total))return false;
        Total=p.Total;Offset+=p.Size;Pending=false;
        if(Offset==Total)
        {
            if(Current==Source::Peer){Current=Source::Server;Offset=Total=0;}
            else Complete=true;
        }
        return true;
    }
};
}
