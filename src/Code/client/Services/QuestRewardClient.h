#pragma once
#include <cstdint>
struct TESObjectREFR;
struct TESBoundObject;
struct ExtraDataList;
struct NativeRewardContext
{
    uint32_t Quest{},Instance{};
    uint16_t Stage{};
};
NativeRewardContext CurrentNativeReward() noexcept;
// Observe the native grant; never suppress or substitute it.
struct QuestRewardObservation
{
    QuestRewardObservation(TESObjectREFR*,TESBoundObject*,ExtraDataList*,int32_t,TESObjectREFR*) noexcept;
    ~QuestRewardObservation() noexcept;
    QuestRewardObservation(const QuestRewardObservation&)=delete;
    QuestRewardObservation& operator=(const QuestRewardObservation&)=delete;
private:
    NativeRewardContext Context{};
    uint32_t Item{};
    uint64_t Version{},Generation{},WorldTicket{};
    bool Local{};
};
void QuestRewardInventoryTouched(TESObjectREFR*,uint32_t) noexcept;
void AnswerQuestReward(uint32_t token,uint32_t player) noexcept;
