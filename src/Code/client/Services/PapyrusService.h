#pragma once

#include <Misc/GameVM.h>
#include <mutex>

struct TESForm;
struct TESObjectREFR;
struct PapyrusFunctionRegisterEvent;

struct PapyrusBinding
{
    const void* Address{};
    bool LongSignature{};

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

    PapyrusBinding Get(const String& acNamespace, const String& acFunction) const noexcept;
    PapyrusBinding Get(const String& key) const noexcept;

    void HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent&) noexcept;

private:
    // Papyrus registration and native lookups can run on different threads.
    mutable std::mutex m_functionsMutex;
    Map<String, PapyrusBinding> m_functions;

    entt::scoped_connection m_papyrusFunctionRegisterConnection;
};

template <class Return, class Type, class... Args> struct PapyrusFunction
{
    using TFunction = Return(__fastcall*)(BSScript::IVirtualMachine*, uint32_t, const Type*, Args...);

    using ShortFunction = Return(__fastcall*)(const Type*, Args...);

    explicit PapyrusFunction(PapyrusBinding binding) : m_binding(binding) {}

    explicit operator bool() const noexcept { return static_cast<bool>(m_binding); }

    Return operator()(const Type* apThis, Args... args) const noexcept
    {
        auto* vm = GameVM::Get();
        if (!m_binding || !vm || !vm->virtualMachine || !apThis)
            return Return();
        if (m_binding.LongSignature)
            return reinterpret_cast<TFunction>(m_binding.Address)(vm->virtualMachine, 0, apThis, std::forward<Args>(args)...);
        return reinterpret_cast<ShortFunction>(m_binding.Address)(apThis, std::forward<Args>(args)...);
    }

private:
    PapyrusBinding m_binding;
};

template<class Scope, class Result, class... Args>
using PapyrusMember = PapyrusFunction<Result, Scope, Args...>;

#define PAPYRUS_FUNCTION(scope, name, ...) \
    static const String key##name = #scope "::" #name; \
    const PapyrusMember<scope, __VA_ARGS__> s_p##name(World::Get().ctx().at<PapyrusService>().Get(key##name));
