#pragma once

#include "TradeProperties.h"
#include <map>

namespace LiveDropHistory
{
inline constexpr std::string_view Kind = "live-drop-v1";

struct Snapshot
{
    uint64_t Token{}, Creator{};
    TradeProperties::FormKey Item, Location;
    uint32_t Remaining{};
    bool Exterior{};

    std::string Encode() const
    {
        return std::to_string(Token) + " " + std::to_string(Creator) + " " + Item.Encode() + " " +
            Location.Encode() + " " + std::to_string(Remaining) + " " + (Exterior ? "1" : "0");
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
    if (!item || !item->Valid() || !location || !location->Valid() ||
        !id(fields[0], snapshot.Token) || !id(fields[1], snapshot.Creator) ||
        !TradeProperties::Number(fields[4], snapshot.Remaining) || snapshot.Remaining > INT32_MAX ||
        (payload != "0" && payload != "1")) return {};
    snapshot.Item = std::move(*item);
    snapshot.Location = std::move(*location);
    snapshot.Exterior = payload == "1";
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
        snapshot.Remaining > previous.Remaining) return false;

    previous.Remaining = snapshot.Remaining;
    return true;
}
}
