#pragma once
#include <cstdint>
#include <string_view>
#include <array>

namespace StoryTravel
{
// DA09 original Skyrim/USSEP stage fragments:
// 200 movePlayerToSky, 300 movePlayerToEarth, 450 TeleportPlayerToSky,
// 500 movePlayerToEarth. They include latent waits and native controls/FX.
// DBEntranceQuest.OnSleepStart is individual and deliberately absent.
// DA16 TorporEffect sets 145. Its drinking-handler fragment yields
// before it moves the player and initializes the shared dream sequence.
// Early fallback only for proven latent fragments, until native fragment
// identification BEFORE its first movement is established. This is not
// the allowlist of quests eligible for native story travel observation.
constexpr bool EarlyFallback(uint32_t quest,uint16_t stage) noexcept
{
    return (quest==0x4E4E1&&(stage==200||stage==300||stage==450||stage==500))||
        (quest==0x242AF&&stage==145);
}
// Observe only actual original native player movement functions, not
// GetPosition, NPC movements, control locks or arbitrary Utility.Wait.
enum class Move:uint8_t {None,MoveTo,MoveToNode,MoveToInteractionLocation,TranslateTo,SplineTranslateTo,SplineTranslateToRefNode,FastTravel,Count};
constexpr bool Equal(std::string_view a,std::string_view b) noexcept
{
    if (a.size()!=b.size()) return false;
    const auto lower=[](char c){return c>='A'&&c<='Z'?char(c+'a'-'A'):c;};
    for (size_t i=0;i<a.size();++i) if(lower(a[i])!=lower(b[i])) return false;
    return true;
}
constexpr Move NativeMove(std::string_view type,std::string_view method) noexcept
{
    if (Equal(type,"Game")&&Equal(method,"FastTravel")) return Move::FastTravel;
    if (!Equal(type,"ObjectReference")) return Move::None;
    constexpr std::array names{"MoveTo","MoveToNode","MoveToInteractionLocation","TranslateTo","SplineTranslateTo","SplineTranslateToRefNode"};
    for (size_t i=0;i<names.size();++i)
        if(Equal(method,names[i])) return static_cast<Move>(i+1);
    return Move::None;
}
constexpr bool GeneratedQuestFragment(std::string_view script,std::string_view method,uint32_t argc) noexcept
{
    return !argc&&script.size()>3&&method.size()>9&&
        Equal(script.substr(0,3),"qf_")&&Equal(method.substr(0,9),"fragment_");
}
constexpr bool NeedsTarget(Move move) noexcept
{
    return move==Move::MoveTo||move==Move::MoveToNode||move==Move::MoveToInteractionLocation||
        move==Move::SplineTranslateToRefNode||move==Move::FastTravel;
}
constexpr bool CanObserve(Move move,bool localPlayer,bool validTarget,bool questFragment) noexcept
{
    return move!=Move::None&&move!=Move::Count&&questFragment&&
        (move==Move::FastTravel||localPlayer)&&(!NeedsTarget(move)||validTarget);
}
}
