#pragma once

struct TESObjectREFR;
struct Actor;
struct TESBoundObject;

// The native activation can consume a reference before the game thread
// drains RunnerService. Keep identities, not borrowed native pointers.
struct ActivateEvent
{
    ActivateEvent(TESObjectREFR* apObject, Actor* apActivator, TESBoundObject* apObjectToGet,
        int32_t aCount, bool aDefaultProcessing, uint8_t aUnk1,
        TESObjectREFR::OpenState aPreActivationOpenState, bool aActivateFlag = false) noexcept;

    TESObjectREFR* ResolveObject() const noexcept;
    Actor* ResolveActivator() const noexcept;

    uint32_t ObjectId{}, ObjectHandle{}, ActivatorId{}, ActivatorHandle{}, ItemId{};
    int32_t Count;
    bool DefaultProcessing;
    uint8_t Unk1;
    TESObjectREFR::OpenState PreActivationOpenState;
    bool ActivateFlag;
};
