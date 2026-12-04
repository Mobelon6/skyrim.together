#pragma once

#include "TradeProperties.h"
#include "HomePlacement.h"
#include <map>

namespace LiveDropHistory
{
inline constexpr std::string_view Kind = "live-drop-v1";
inline constexpr std::string_view ExistingReferencePrefix = "existing ";
inline constexpr size_t MaxPlacementBytes = 1250;

struct Placement
{
    TradeProperties::FormKey Cell;
    HomePlacement::Pose Pose{};
    std::string Variant;

    std::string Encode() const { return Cell.Encode() + " " + HomePlacement::EncodePose(Pose) + " " + Variant; }
};

inline std::optional<Placement> DecodePlacement(std::string_view payload)
{
    if (payload.size() > MaxPlacementBytes) return {};
    const auto cellEnd = payload.find(' ');
    if (cellEnd == payload.npos) return {};
    auto cell = TradeProperties::DecodeForm(payload.substr(0, cellEnd));
    payload.remove_prefix(cellEnd + 1);
    const auto poseEnd = payload.find(' ');
    if (poseEnd == payload.npos) return {};
    const auto pose = HomePlacement::DecodePose(payload.substr(0, poseEnd));
    payload.remove_prefix(poseEnd + 1);
    const auto props = TradeProperties::Decode(payload);
    if (!cell || !cell->Valid() || !pose || !props) return {};
    return Placement{std::move(*cell), *pose, std::string(payload)};
}

struct Snapshot
{
    uint64_t Token{}, Creator{};
    TradeProperties::FormKey Item, Location;
    uint32_t Remaining{};
    bool Exterior{};
    std::optional<Placement> Ground{};
    bool Settled{};

    std::string Encode() const
    {
        return std::to_string(Token) + " " + std::to_string(Creator) + " " + Item.Encode() + " " +
            Location.Encode() + " " + std::to_string(Remaining) + " " + (Exterior ? "1" : "0") +
            (Settled ? "-released" : "") +
            (Ground ? " " + Ground->Encode() : std::string{});
    }
};

inline std::optional<Snapshot> Decode(std::string_view payload)
{
    std::array<std::string_view, 5> fields;
    for (auto& field : fields)
    {
        const auto end = payload.find(' ');
        if (end == payload.npos) return {};
        field = payload.substr(0, end);
        payload.remove_prefix(end + 1);
    }
    const auto id = [](std::string_view field, uint64_t& value)
    {
        if (field.empty() || field.front() == '0') return false;
        const auto number = std::from_chars(field.data(), field.data() + field.size(), value);
        return number.ec == std::errc{} && number.ptr == field.data() + field.size();
    };
    Snapshot snapshot;
    auto item = TradeProperties::DecodeForm(fields[2]);
    auto location = TradeProperties::DecodeForm(fields[3]);
    const auto groundStart = payload.find(' ');
    auto exterior = payload.substr(0, groundStart);
    if (exterior.ends_with("-released"))
    {
        snapshot.Settled = true;
        exterior.remove_suffix(std::string_view("-released").size());
    }
    if (!item || !item->Valid() || !location || !location->Valid() ||
        !id(fields[0], snapshot.Token) || !id(fields[1], snapshot.Creator) ||
        !TradeProperties::Number(fields[4], snapshot.Remaining) || snapshot.Remaining > INT32_MAX ||
        (exterior != "0" && exterior != "1")) return {};
    snapshot.Item = std::move(*item);
    snapshot.Location = std::move(*location);
    snapshot.Exterior = exterior == "1";
    if (groundStart != payload.npos)
    {
        snapshot.Ground = DecodePlacement(payload.substr(groundStart + 1));
        if (!snapshot.Ground) return {};
    }
    if (snapshot.Settled && !snapshot.Ground) return {};
    return snapshot;
}

inline bool Apply(std::map<uint64_t, Snapshot>& stacks, const Snapshot& snapshot)
{
    const auto [it, inserted] = stacks.try_emplace(snapshot.Token, snapshot);
    if (inserted) return true;

    auto& previous = it->second;
    if (previous.Creator != snapshot.Creator || previous.Item.Plugin != snapshot.Item.Plugin ||
        previous.Item.Local != snapshot.Item.Local || previous.Location.Plugin != snapshot.Location.Plugin ||
        previous.Location.Local != snapshot.Location.Local || previous.Exterior != snapshot.Exterior ||
        snapshot.Remaining > previous.Remaining ||
        (previous.Ground && snapshot.Ground && previous.Ground->Variant!=snapshot.Ground->Variant)) return false;

    previous.Remaining = snapshot.Remaining;
    if (snapshot.Ground && (!previous.Settled || snapshot.Settled))
    {
        previous.Ground = snapshot.Ground;
        previous.Settled = snapshot.Settled;
    }
    return true;
}
}
