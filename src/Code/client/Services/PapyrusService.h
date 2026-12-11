#pragma once

#include <Misc/GameVM.h>
#include <mutex>

struct TESForm;
struct TESObjectREFR;
struct PapyrusFunctionRegisterEvent;

struct PapyrusBinding
{
    const void* Address{};
    // Raw byte reported by the legacy native descriptor, not a proven ABI.
    // The STR member wrapper must never dispatch on this value.
    uint8_t LongSignature{};

    explicit operator bool() const noexcept { return Address != nullptr; }
};

/**
 * @brief Handles registering and executing Papyrus functions.
 */
struct PapyrusService
{
    PapyrusService(entt::dispatcher& aDispatcher) noexcept;
    ~PapyrusService() noexcept = default;

    TP_NOCOPYMOVE(PapyrusService);

    static PapyrusBinding Get(const String& acNamespace, const String& acFunction) noexcept;
    static PapyrusBinding Get(const String& key) noexcept;
    static void PublishBinding(const PapyrusFunctionRegisterEvent&) noexcept;

    void HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent&) noexcept;

private:
    // Hooks are installed before World::Create. Initialize the single
    // process registry on first access, not in an ECS service constructor.
    struct Registry
    {
        std::mutex Mutex;
        Map<String, PapyrusBinding> Functions;
    };
    static Registry& Bindings() noexcept;

    entt::scoped_connection m_papyrusFunctionRegisterConnection;
};

template <class Return, class Type, class... Args> struct PapyrusFunction
{
    using TFunction = Return(__fastcall*)(BSScript::IVirtualMachine*, uint32_t, const Type*, Args...);

    // Preserve STR's engine member callback contract. The SKSE template
    // flag is not an authoritative description of Bethesda callbacks.
    // Crash 2026-12-12: Actor::IsInCombat was registered with a zero byte,
    // yet dereferenced the actor passed in R8, not RCX.
    explicit PapyrusFunction(PapyrusBinding binding) : m_binding(binding) {}

    explicit operator bool() const noexcept { return static_cast<bool>(m_binding); }

    Return operator()(const Type* apThis, Args... args) const noexcept
    {
        auto* vm = GameVM::Get();
        if (!m_binding || !vm || !vm->virtualMachine || !apThis)
            return Return();
        return reinterpret_cast<TFunction>(m_binding.Address)(vm->virtualMachine, 0, apThis, std::forward<Args>(args)...);
    }

private:
    PapyrusBinding m_binding;
};

template<class Scope, class Result, class... Args>
using PapyrusMember = PapyrusFunction<Result, Scope, Args...>;

#define PAPYRUS_FUNCTION(scope, name, ...) \
    static const String key##name = #scope "::" #name; \
    const PapyrusMember<scope, __VA_ARGS__> s_p##name(PapyrusService::Get(key##name));
