#pragma once

/**
 * @brief Dispatched when the client initially connects to the server.
 */
struct ConnectedEvent
{
    ConnectedEvent(uint32_t aPlayerId,bool aWorldReload=false)
        : PlayerId(aPlayerId), WorldReload(aWorldReload)
    {
    }

    uint32_t PlayerId{};
    bool WorldReload{};
};
