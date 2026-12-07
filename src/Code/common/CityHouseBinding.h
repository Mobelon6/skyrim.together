#pragma once
#include <array>
#include <cstdint>

namespace CityHouseBinding
{
// Original Skyrim.esm HousePurchase QUST, CELL, KEYM and VMAD bindings.
// The five QF branches share stage 10; the receiver's current location
// cannot identify the purchased house. These are native script identities,
// not a catalog of home objects or a server ownership registry.
inline constexpr uint32_t Quest=0xA7B33, Gold=15, PlayerFaction=3505;
inline constexpr uint16_t PurchaseStage=10;
inline constexpr const char* Script="HousePurchaseScript";
inline constexpr const char* Fragments="QF_HousePurchase_000A7B33";
struct House { uint32_t Cell,Key; const char* Fragment; const char* Variable; };
inline constexpr std::array<House,5> Houses{{
    {91560,604936,"Fragment_0","WhiterunHouseVar"},
    {92678,686903,"Fragment_3","SolitudeHouseVar"},
    {93149,686902,"Fragment_5","RiftenHouseVar"},
    {93690,607121,"Fragment_6","MarkarthHouseVar"},
    {92024,136825,"Fragment_7","WindhelmHouseVar"}
}};
constexpr const House* Find(uint32_t cell) noexcept
{
    for (const auto& house:Houses) if (house.Cell==cell) return &house;
    return nullptr;
}
constexpr uint32_t Bit(uint32_t cell) noexcept
{
    for (uint32_t i=0;i<Houses.size();++i) if (Houses[i].Cell==cell) return 1u<<i;
    return 0;
}
}
