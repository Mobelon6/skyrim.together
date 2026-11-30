#pragma once

#include <Misc/GameVM.h>

struct TESForm;
struct TESObjectREFR;
struct PapyrusFunctionRegisterEvent;

/**
 * @brief Handles registering and executing Papyrus functions.
 */
struct PapyrusService
{
    PapyrusService(entt::dispatcher& aDispatcher) noexcept;
    ~PapyrusService() noexcept = default;

    TP_NOCOPYMOVE(PapyrusService);

    // Native registrations can precede the first World update (or World itself).
    // The process-wide registry is published synchronously by the native hook.
    static const void* Get(const String& acNamespace, const String& acFunction) noexcept;
    static void HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent&) noexcept;
};

template <class Return, class Type, class... Args> struct PapyrusFunction
{
    using TFunction = Return(__fastcall*)(BSScript::IVirtualMachine*, uint32_t, const Type*, Args...);

    PapyrusFunction(const void* apAddress)
        : m_pFunction(reinterpret_cast<TFunction>(apAddress))
    {
    }

    Return operator()(const Type* apThis, Args... args) const noexcept
    {
        if (!m_pFunction)
            return Return{};
        auto* vm = GameVM::Get();
        if (!vm || !vm->virtualMachine)
        {
            spdlog::error("Papyrus member callback unavailable: VM not initialized");
            return Return{};
        }
        return m_pFunction(vm->virtualMachine, 0, apThis, std::forward<Args>(args)...);
    }

private:
    TFunction m_pFunction;
};

template <class Return, class... Args> struct GlobalPapyrusFunction
{
    using TFunction = Return(__fastcall*)(BSScript::IVirtualMachine*, Args...);

    GlobalPapyrusFunction(const void* apAddress)
        : m_pFunction(reinterpret_cast<TFunction>(apAddress))
    {
    }

    Return operator()(Args... args) const noexcept
    {
        if (!m_pFunction)
            return Return{};
        auto* vm = GameVM::Get();
        if (!vm || !vm->virtualMachine)
        {
            spdlog::error("Papyrus global callback unavailable: VM not initialized");
            return Return{};
        }
        return m_pFunction(vm->virtualMachine, std::forward<Args>(args)...);
    }

private:
    TFunction m_pFunction;
};

struct RefrOrInventoryObj
{
    const TESObjectREFR* pRefr;
    TESForm* pInventoryForm;
    uint16_t itemCount;
};

template <class Return, class Type, class... Args> struct LatentPapyrusFunction
{
    using TFunction = Return(__fastcall*)(BSScript::IVirtualMachine*, uint32_t, const RefrOrInventoryObj&, Args...);

    LatentPapyrusFunction(const void* apAddress)
        : m_pFunction(reinterpret_cast<TFunction>(apAddress))
    {
    }

    Return operator()(const Type* apThis, Args... args) const noexcept
    {
        if (!m_pFunction)
            return Return{};
        auto* vm = GameVM::Get();
        if (!vm || !vm->virtualMachine)
        {
            spdlog::error("Papyrus latent callback unavailable: VM not initialized");
            return Return{};
        }
        RefrOrInventoryObj self{apThis, nullptr, 0};
        return m_pFunction(vm->virtualMachine, 0, self, std::forward<Args>(args)...);
    }

private:
    TFunction m_pFunction;
};

// Resolve per invocation: a missing registration is never cached, and re-registration is visible.
#define PAPYRUS_FUNCTION(returnType, scope, name, ...) PapyrusFunction<returnType, scope, __VA_ARGS__> s_p##name(PapyrusService::Get(#scope, #name));
#define GLOBAL_PAPYRUS_FUNCTION(returnType, scope, name, ...) GlobalPapyrusFunction<returnType, __VA_ARGS__> s_p##name(PapyrusService::Get(#scope, #name));
#define LATENT_PAPYRUS_FUNCTION(returnType, scope, name, ...) LatentPapyrusFunction<returnType, scope, __VA_ARGS__> s_p##name(PapyrusService::Get(#scope, #name));
