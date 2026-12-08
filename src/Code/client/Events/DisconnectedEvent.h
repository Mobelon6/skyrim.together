#pragma once

/**
 * @brief Dispatched when the client disconnects from the server.
 */
struct DisconnectedEvent
{
    explicit DisconnectedEvent(bool aWorldReplaced=false,bool aKeepSession=false) : WorldReplaced(aWorldReplaced), KeepSession(aKeepSession) {}
    // True if native cleanup can no longer resolve old world references safely.
    bool WorldReplaced{};
    // Reuse native-world cleanup without ending the authenticated session.
    bool KeepSession{};
};
