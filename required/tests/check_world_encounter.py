"""Compile the production encounter handler against a two-player world."""
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / "Code/server/Services/WorldEncounter.cpp").read_text()
handler = source[source.index("void OverlayService::OnWorldEncounter"):]
fixture = r"""
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

struct GameId
{
    uint32_t BaseId{}, ModId{};
    explicit operator bool() const { return BaseId || ModId; }
    uint64_t LogFormat() const { return (uint64_t{ModId} << 32) | BaseId; }
};
struct GridCellCoords
{
    static constexpr int m_gridsToLoad = 5;
    int32_t X{}, Y{};
};
struct CellIdComponent
{
    GameId Cell{}, WorldSpace{};
    GridCellCoords CenterCoords{};
    bool HasExteriorEstate() const { return false; }
    bool IsInRange(const CellIdComponent& other, bool) const
    {
        return WorldSpace.LogFormat() == other.WorldSpace.LogFormat();
    }
};
namespace HomeScope { bool Private(uint32_t mod) { return mod == 42; } }
namespace WorldEncounter
{
enum class Request { Ready, Start, Entered, Cancel, Rearm };
enum class Reply { Enabled, Granted, Denied };
}
struct RequestWorldEncounter
{
    WorldEncounter::Request Kind{};
    GameId Trigger{}, Cell{}, WorldSpace{};
    GridCellCoords Grid{};
    uint64_t Nonce{}, LocationEpoch{};
};
struct NotifyWorldEncounter
{
    WorldEncounter::Reply Kind{};
    GameId Trigger{};
    uint64_t Nonce{};
};
struct Player
{
    uint32_t Id;
    uint64_t Epoch{1};
    CellIdComponent Presence{{11, 0}, {10, 0}, {}};
    std::vector<NotifyWorldEncounter> Replies;
    uint32_t GetId() const { return Id; }
    uint64_t LocationEpoch() const { return Epoch; }
    uint32_t GetCharacter() const { return Id; }
    const CellIdComponent& GetCellComponent() const { return Presence; }
    void Send(const NotifyWorldEncounter& notice) { Replies.push_back(notice); }
};
template<class T> struct PacketEvent { Player* pPlayer; T Packet; };
struct PlayerLeaveEvent { Player* pPlayer; };
struct PartyService
{
    struct Party { std::vector<Player*> Members; } Players;
    Party* GetPlayerParty(const Player*) { return &Players; }
};
struct World
{
    PartyService Party;
    PartyService& GetPartyService() { return Party; }
};
namespace CampaignAccess
{
struct Access { uint64_t Campaign; };
Access Authority() { return {100}; }
uint64_t Character(const Player& player) { return player.GetId(); }
}
namespace spdlog { void error(const char*, const char*) { assert(false); } }
struct OverlayService
{
    struct EncounterRun { uint32_t PlayerId; uint64_t Nonce; bool Entered; };
    World m_world;
    std::map<std::pair<uint64_t, uint64_t>, EncounterRun> m_encounters;
    std::set<uint32_t> m_encounterReady;
    void OnWorldEncounter(const PacketEvent<RequestWorldEncounter>&) noexcept;
    void OnEncounterPlayerLeft(const PlayerLeaveEvent&) noexcept;
};
"""
test = r"""
int main()
{
    using WorldEncounter::Reply;
    using WorldEncounter::Request;
    Player leader{1}, guest{2};
    OverlayService events;
    events.m_world.Party.Players.Members = {&leader, &guest};
    auto send = [&](Player& from, Request kind, uint64_t nonce,
                    uint64_t epoch = 1, uint32_t trigger = 50, GridCellCoords grid = {})
    {
        events.OnWorldEncounter({&from, {kind, {trigger, 0}, {11, 0}, {10, 0}, grid, nonce, epoch}});
    };
    send(leader, Request::Ready, 0);
    assert(leader.Replies.empty());
    send(guest, Request::Ready, 0);
    assert(leader.Replies.back().Kind == Reply::Enabled && guest.Replies.back().Kind == Reply::Enabled);

    send(leader, Request::Start, 7, 2);
    assert(leader.Replies.back().Kind == Reply::Denied);
    send(leader, Request::Start, 7, 1, 50, {INT32_MIN, 0});
    assert(leader.Replies.back().Kind == Reply::Denied);
    send(guest, Request::Start, 7);
    assert(guest.Replies.back().Kind == Reply::Granted && guest.Replies.back().Nonce == 7);
    send(leader, Request::Start, 7);
    assert(leader.Replies.back().Kind == Reply::Denied);
    send(leader, Request::Cancel, 7);
    send(guest, Request::Entered, 7);
    send(guest, Request::Cancel, 7);
    send(leader, Request::Start, 8);
    assert(leader.Replies.back().Kind == Reply::Denied);
    send(guest, Request::Rearm, 8);
    assert(events.m_encounters.size() == 1);
    send(guest, Request::Rearm, 7);
    send(leader, Request::Start, 8);
    assert(leader.Replies.back().Kind == Reply::Granted);

    send(guest, Request::Start, 9, 1, 51);
    assert(guest.Replies.back().Kind == Reply::Granted);
    send(guest, Request::Cancel, 9, 1, 51);
    send(leader, Request::Start, 9, 1, 51);
    assert(leader.Replies.back().Kind == Reply::Granted);
    events.OnEncounterPlayerLeft({&leader});
    send(guest, Request::Start, 10, 1, 52);
    assert(guest.Replies.back().Kind == Reply::Denied);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    (path / "handler.cpp").write_text(fixture + handler + test)
    subprocess.run(["g++", "-std=c++20", "-fsanitize=undefined",
                    str(path / "handler.cpp"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("PASS encounter readiness, first valid request from either player, stale location, exact rearm and cancel")
