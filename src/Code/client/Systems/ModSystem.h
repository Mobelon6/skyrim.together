#pragma once

struct Mods;
struct GameId;

/**
 * @brief Makes sure that different clients can have independent load orders and mods.
 */
struct ModSystem
{
    ModSystem(entt::dispatcher& aDispatcher) noexcept;
    ~ModSystem() = default;

    TP_NOCOPYMOVE(ModSystem);

    // Offline native inventory read/apply only. The scope is never entered
    // while connected; local identifiers must never reach the network.
    static constexpr uint32_t LocalFormMarker=0xfffffffeu;
    class ScopedLocalForms
    {
    public:
        ScopedLocalForms() noexcept {++s_localDepth;}
        ~ScopedLocalForms(){--s_localDepth;}
        ScopedLocalForms(const ScopedLocalForms&)=delete;
        ScopedLocalForms& operator=(const ScopedLocalForms&)=delete;
    };

    bool GetServerModId(uint32_t aGameId, uint32_t& aModId, uint32_t& aBaseId) const noexcept;
    bool GetServerModId(uint32_t aGameId, GameId& aServerId) const noexcept;
    uint32_t GetGameId(uint32_t aServerId, uint32_t aFormId) const noexcept;
    uint32_t GetGameId(const GameId& acGameId) const noexcept;

protected:
    void HandleMods(const Mods& acMods) noexcept;

private:
    inline static thread_local unsigned s_localDepth{};
    struct GameMod
    {
        uint16_t id;
        bool isLite;
    };

    entt::scoped_connection m_modsConnection;
    Map<uint16_t, uint32_t> m_liteToServer;
    Map<uint32_t, GameMod> m_serverToGame;
    uint32_t m_standardToServer[0x100];
};
