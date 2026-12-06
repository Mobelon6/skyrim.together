#pragma once
#include "CampaignJournal.h"
#include <filesystem>
#include <string>

namespace CampaignReplication
{
using CampaignJournal::Head;
// LiveOnly: authority stopped accepting history; unlike Unavailable this
// is not a transient request/admission failure. No rows may be applied.
enum class Status : uint8_t { Current, Record, Conflict, Unavailable, LiveOnly, PickupDecision };
struct Pull
{
    uint64_t Campaign{}, Nonce{};
    std::string Profile;
    Head Base{};
};
struct Reply
{
    uint64_t Campaign{}, Nonce{};
    Status State{Status::Unavailable};
    Head Base{}, Target{};
    uint32_t Total{};
    std::string Row;
};

// Server exposes a read-only, single-record pull. It never accepts client writes.
Reply Serve(const CampaignJournal::Journal&, uint64_t campaign, std::string_view profile, const Pull&);
CampaignJournal::Result Receive(CampaignJournal::Journal&, const Pull&, const Reply&);

// Automatic campaign storage. Authority and local replica use separate directories.
class Link
{
public:
    enum class Mode { Disabled, Failed, Ready };
    bool OpenAutomatic(const std::filesystem::path& root,bool authority,uint64_t campaign,bool create);
    // A real live session with no authenticated history. Existing Failed
    // guards keep old receipt/replay paths off; no synthetic journal is made.
    bool OpenLiveOnly(uint64_t campaign);
    bool Automatic() const { return m_automatic; }
    static constexpr std::string_view AutomaticProfile="stm-v1";
    Mode State() const { return m_mode==Mode::Ready&&!Journal.Ready()?Mode::Failed:m_mode; }
    void Fail() { m_mode=Mode::Failed; }
    uint64_t Campaign{};
    std::string Profile;
    std::filesystem::path Root;
    CampaignJournal::Journal Journal;
private:
    Mode m_mode{Mode::Disabled};
    bool m_automatic{};
};
}
