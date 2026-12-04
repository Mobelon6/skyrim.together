#include <TiltedOnlinePCH.h>
#include <Services/WorldEncounterService.h>
#include <Services/TransportService.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/PartyJoinedEvent.h>
#include <Events/PartyLeftEvent.h>
#include <Events/UpdateEvent.h>
#include <Forms/TESGlobal.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <PlayerCharacter.h>
#include <World.h>
#include <Services/ScriptedTravelClient.h>
#include <cryptopp/sha.h>
#include <array>
#include <filesystem>
#include <fstream>

namespace
{
constexpr auto kRequestTimeout = std::chrono::seconds(5);
constexpr auto kRetryDelay = std::chrono::seconds(2);

void SetEncountersEnabled(bool enabled)
{
    if (auto* setting = Cast<TESGlobal>(TESForm::GetById(0xB8EC1)))
        setting->f = enabled ? 1.f : 0.f;
}

bool VerifiedEncounterScript() noexcept
{
#ifndef TP_SKYRIM_1_6_1170
    return false;
#else
    try
    {
        // The game reads this loose Data path through the same MO2 process.
        // An unknown override must never advertise the pre-start guard.
        constexpr std::array<CryptoPP::byte, 32> expected{
            0x0d, 0x55, 0x36, 0xc6, 0x5b, 0x63, 0x19, 0x52,
            0x24, 0xc1, 0x71, 0x8d, 0x9c, 0x44, 0x4d, 0xc0,
            0x79, 0x16, 0x1e, 0xe5, 0x44, 0xc1, 0xcd, 0xe6,
            0x02, 0xeb, 0xbe, 0xa0, 0x1d, 0x40, 0x6f, 0xcc
        };
        wchar_t gamePath[32768];
        const auto length = GetModuleFileNameW(nullptr, gamePath, std::size(gamePath));
        if (!length || length >= std::size(gamePath)) return false;
        const auto path = std::filesystem::path(gamePath).parent_path() / "Data" / "Scripts" / "WETriggerScript.pex";
        std::ifstream input(path, std::ios::binary);
        std::array<CryptoPP::byte, 4008> bytes{};
        if (!input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) || input.peek() != EOF) return false;
        std::array<CryptoPP::byte, 32> actual{};
        CryptoPP::SHA256().CalculateDigest(actual.data(), bytes.data(), bytes.size());
        return actual == expected;
    }
    catch (...) { return false; }
#endif
}

bool DescribeEncounter(World& world, uint32_t form, RequestWorldEncounter& request) noexcept
{
    auto* player = PlayerCharacter::Get();
    auto* ref = Cast<TESObjectREFR>(TESForm::GetById(form));
    if (!player || !ref || ref->IsTemporary() || ref->IsDeleted() || ref->IsDisabled()) return false;
    const auto* cell = ref->GetParentCellEx();
    const auto* space = ref->GetWorldSpace();
    if (!cell || !cell->IsAttached() || !space || player->GetWorldSpace() != space) return false;
    auto& mods = world.GetModSystem();
    if (!mods.GetServerModId(form, request.Trigger) || !mods.GetServerModId(cell->formID, request.Cell) ||
        !mods.GetServerModId(space->formID, request.WorldSpace)) return false;
    request.Grid = GridCellCoords::CalculateGridCellCoords(ref->position.x, ref->position.y);
    return true;
}
}

WorldEncounterService::WorldEncounterService(World& world, TransportService& transport, entt::dispatcher& dispatcher) noexcept
    : m_world(world), m_transport(transport)
    , m_connect(dispatcher.sink<ConnectedEvent>().connect<&WorldEncounterService::OnConnected>(this))
    , m_disconnect(dispatcher.sink<DisconnectedEvent>().connect<&WorldEncounterService::OnDisconnected>(this))
    , m_partyJoin(dispatcher.sink<PartyJoinedEvent>().connect<&WorldEncounterService::OnPartyJoined>(this))
    , m_partyLeft(dispatcher.sink<PartyLeftEvent>().connect<&WorldEncounterService::OnPartyLeft>(this))
    , m_notify(dispatcher.sink<NotifyWorldEncounter>().connect<&WorldEncounterService::OnNotify>(this))
    , m_update(dispatcher.sink<UpdateEvent>().connect<&WorldEncounterService::OnUpdate>(this))
{
}

void WorldEncounterService::OnConnected(const ConnectedEvent&) noexcept
{
    const auto package = VerifiedEncounterScript();
    {
        std::lock_guard lock(m_gateMutex);
        m_connected = true;
        m_packageMatches = package;
    }
    SetEncountersEnabled(false);
    if (!package) spdlog::warn("STM npc trace: world encounter guard unavailable in the active profile");
}

void WorldEncounterService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    {
        std::lock_guard lock(m_gateMutex);
        m_connected = false;
    }
    Reset();
    SetEncountersEnabled(true);
}

void WorldEncounterService::Reset() noexcept
{
    std::lock_guard lock(m_gateMutex);
    m_enabled = m_inParty = false;
    m_attempts.clear();
}

void WorldEncounterService::OnPartyJoined(const PartyJoinedEvent&) noexcept
{
    {
        std::lock_guard lock(m_gateMutex);
        m_inParty = true;
        if (!m_connected || !m_packageMatches) return;
    }
    RequestWorldEncounter request{};
    request.Kind = WorldEncounter::Request::Ready;
    m_transport.Send(request);
}

void WorldEncounterService::OnPartyLeft(const PartyLeftEvent&) noexcept
{
    {
        std::lock_guard lock(m_gateMutex);
        m_inParty = m_enabled = false;
    }
    SetEncountersEnabled(false);
}

bool WorldEncounterService::Gate(uint32_t form, int operation, int permit) noexcept
{
    using WorldEncounter::Request;
    try
    {
        uint64_t nonce{};
        auto action = operation == 0 ? Request::Start : Request::Rearm;
        const auto epoch = ScriptedTravelEpoch();
        {
            std::lock_guard lock(m_gateMutex);
            if (!m_connected) return !permit;
            if (!form || operation < 0 || operation > 2 || m_world.IsLoadingSave()) return false;
            const auto entry = m_attempts.find(form);
            if (operation != 0)
            {
                if (entry == m_attempts.end() || entry->second.Status != State::Entered ||
                    entry->second.LoadEpoch != epoch) return false;
                nonce = entry->second.Wire.Nonce;
                if (operation == 2 && nonce != static_cast<uint64_t>(permit)) return false;
            }
            else
            {
                if (!m_enabled) return false;
                if (permit)
                {
                    if (entry == m_attempts.end() || entry->second.Wire.Nonce != static_cast<uint64_t>(permit) ||
                        entry->second.Status != State::Granted || entry->second.LoadEpoch != epoch ||
                        entry->second.Wire.LocationEpoch != m_transport.GetLocationEpoch() ||
                        Clock::now() >= entry->second.Deadline) return false;
                    entry->second.Status = State::Entered;
                    nonce = entry->second.Wire.Nonce;
                    action = Request::Entered;
                }
                else if (entry != m_attempts.end())
                    return false;
            }
        }
        m_world.GetRunner().Queue([this, form, nonce, action, epoch]
        {
            if (m_world.IsLoadingSave() || epoch != ScriptedTravelEpoch()) return;
            if (action == Request::Start) SendStart(form, epoch);
            else SendResult(form, nonce, action);
        });
        return action == Request::Entered;
    }
    catch (...) { return false; }
}

bool WorldEncounterService::Started(uint32_t form) const noexcept
{
    std::lock_guard lock(m_gateMutex);
    const auto it = m_attempts.find(form);
    return it != m_attempts.end() && it->second.Status == State::Entered &&
        it->second.LoadEpoch == ScriptedTravelEpoch();
}

void WorldEncounterService::SendStart(uint32_t form, uint64_t epoch) noexcept
{
    try
    {
        RequestWorldEncounter request{};
        if (!DescribeEncounter(m_world, form, request)) return;
        request.Kind = WorldEncounter::Request::Start;
        request.LocationEpoch = m_transport.GetLocationEpoch();
        if (!request.LocationEpoch) return;
        {
            std::lock_guard lock(m_gateMutex);
            if (!m_enabled || m_attempts.contains(form) || m_nextNonce == INT32_MAX) return;
            request.Nonce = ++m_nextNonce;
            m_attempts.emplace(form, Attempt{request, epoch, Clock::now()+kRequestTimeout});
        }
        if (!m_transport.Send(request))
        {
            std::lock_guard lock(m_gateMutex);
            m_attempts.erase(form);
        }
    }
    catch (...) {}
}

void WorldEncounterService::SendResult(uint32_t form, uint64_t nonce, WorldEncounter::Request kind) noexcept
{
    RequestWorldEncounter request{};
    {
        std::lock_guard lock(m_gateMutex);
        const auto it = m_attempts.find(form);
        if (it == m_attempts.end() || it->second.Wire.Nonce != nonce || it->second.Status != State::Entered)
            return;
        request = it->second.Wire;
    }
    request.Kind = kind;
    if (m_transport.Send(request) && kind == WorldEncounter::Request::Rearm)
    {
        std::lock_guard lock(m_gateMutex);
        m_attempts.erase(form);
    }
}

void WorldEncounterService::OnNotify(const NotifyWorldEncounter& notice) noexcept
{
    using WorldEncounter::Reply;
    if (notice.Kind == Reply::Enabled)
    {
        bool enabled;
        {
            std::lock_guard lock(m_gateMutex);
            enabled = m_enabled = m_connected && m_packageMatches && m_inParty;
        }
        SetEncountersEnabled(enabled);
        return;
    }
    const auto form = m_world.GetModSystem().GetGameId(notice.Trigger);
    RequestWorldEncounter site{};
    const bool ready = form && DescribeEncounter(m_world, form, site);
    {
        std::lock_guard lock(m_gateMutex);
        const auto it = m_attempts.find(form);
        if (it == m_attempts.end()) return;
        auto& attempt = it->second;
        if (attempt.Wire.Nonce != notice.Nonce || attempt.Status != State::Waiting) return;
        if (notice.Kind == Reply::Denied)
        {
            attempt.Status = State::Denied;
            attempt.Deadline = Clock::now()+kRetryDelay;
            return;
        }
        if (notice.Kind != Reply::Granted || !m_enabled || m_world.IsLoadingSave() ||
            Clock::now() >= attempt.Deadline || attempt.LoadEpoch != ScriptedTravelEpoch() ||
            m_transport.GetLocationEpoch() != attempt.Wire.LocationEpoch ||
            !ready || site.Cell != attempt.Wire.Cell || site.WorldSpace != attempt.Wire.WorldSpace)
        {
            attempt.Deadline = Clock::now();
            return;
        }
        attempt.Status = State::Granted;
    }
    if (EncounterPapyrus::Dispatch(form, static_cast<int>(notice.Nonce))) return;
    std::lock_guard lock(m_gateMutex);
    const auto it = m_attempts.find(form);
    if (it != m_attempts.end() && it->second.Status == State::Granted)
        it->second.Deadline = Clock::now();
}

void WorldEncounterService::OnUpdate(const UpdateEvent&) noexcept
{
    std::unique_lock lock(m_gateMutex);
    const auto now = Clock::now();
    for (auto it = m_attempts.begin(); it != m_attempts.end();)
    {
        const auto& attempt = it->second;
        if (attempt.Status == State::Entered ||
            (m_enabled && now < attempt.Deadline && attempt.LoadEpoch == ScriptedTravelEpoch() &&
                m_transport.GetLocationEpoch() == attempt.Wire.LocationEpoch))
        {
            ++it;
            continue;
        }
        const bool cancel = attempt.Status != State::Denied;
        auto request = attempt.Wire;
        // Erase the permit before telling the server that the body cannot run.
        it = m_attempts.erase(it);
        if (cancel)
        {
            request.Kind = WorldEncounter::Request::Cancel;
            m_transport.Send(request);
        }
    }
}
