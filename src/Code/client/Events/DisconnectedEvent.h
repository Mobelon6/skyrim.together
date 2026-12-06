#pragma once

/**
 * @brief Dispatched when the client disconnects from the server.
 */
struct DisconnectedEvent
{
    explicit DisconnectedEvent(bool aWorldReplaced=false) : WorldReplaced(aWorldReplaced) {}
    // True if native cleanup can no longer resolve old world references safely.
    bool WorldReplaced{};
};
