#pragma once

#include <Services/RunnerService.h>
#include <Services/TransportService.h>
#include <Services/PartyService.h>
#include <Services/CharacterService.h>
#include <Services/OverlayService.h>
#include <Services/CharacterService.h>
#include <Services/MagicService.h>
#include <Services/DebugService.h>

#include <Systems/ModSystem.h>

#include <Structs/ServerSettings.h>
#include <atomic>
#include <mutex>

struct World : entt::registry
{
    World();
    ~World();

    void Update() noexcept;
    static bool Exists() noexcept;
    void BeginSaveLoad() noexcept;
    void EndSaveLoad() noexcept;
    void NoteWorldLoaded() noexcept;
    void MarkTrackingReset() noexcept { m_trackingReset.store(true,std::memory_order_release); }
    // VM frames can be dispatched to a different worker. Only the current
    // serialized World::Update scope may admit deferred save commands.
    bool IsSaveFrame() const noexcept {return s_saveFrame==this||IsGameThread();}
    bool IsGameThread() const noexcept {return GetCurrentThreadId()==m_gameThreadId;}
    bool IsLoadingSave() const noexcept { return m_loadDepth.load(std::memory_order_acquire)!=0; }
    bool IsWorldResetPending() const noexcept { return IsLoadingSave() || m_lateReset.load(std::memory_order_acquire); }

    RunnerService& GetRunner() noexcept;
    TransportService& GetTransport() noexcept;
    ModSystem& GetModSystem() noexcept;

    PartyService& GetPartyService() noexcept { return ctx().at<PartyService>(); }
    const PartyService& GetPartyService() const noexcept { return ctx().at<const PartyService>(); }
    CharacterService& GetCharacterService() noexcept { return ctx().at<CharacterService>(); }
    const CharacterService& GetCharacterService() const noexcept { return ctx().at<const CharacterService>(); }
    OverlayService& GetOverlayService() noexcept { return ctx().at<OverlayService>(); }
    const OverlayService& GetOverlayService() const noexcept { return ctx().at<const OverlayService>(); }
    DebugService& GetDebugService() noexcept { return ctx().at<DebugService>(); }
    const DebugService& GetDebugService() const noexcept { return ctx().at<const DebugService>(); }
    MagicService& GetMagicService() noexcept { return ctx().at<MagicService>(); }
    const MagicService& GetMagicService() const noexcept { return ctx().at<const MagicService>(); }

    auto& GetDispatcher() noexcept { return m_dispatcher; }

    const ServerSettings& GetServerSettings() const noexcept { return m_serverSettings; }
    void SetServerSettings(ServerSettings aServerSettings) noexcept { m_serverSettings = aServerSettings; }

    [[nodiscard]] uint64_t GetTick() const noexcept;

    static void Create() noexcept;
    [[nodiscard]] static World& Get() noexcept;

private:
    void ResetWorldTracking() noexcept;
    std::recursive_mutex m_frameMutex;
    std::atomic<unsigned> m_loadDepth{};
    std::atomic<bool> m_lateReset{},m_trackingReset{};
    inline static thread_local const World* s_saveFrame{};
    std::atomic<uint32_t> m_gameThreadId{};
    bool m_inWorldFrame{};
    entt::dispatcher m_dispatcher;
    RunnerService m_runner;
    TransportService m_transport;
    ModSystem m_modSystem;
    ServerSettings m_serverSettings{};

    std::chrono::high_resolution_clock::time_point m_lastFrameTime;
};
