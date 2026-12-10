#include <TiltedOnlinePCH.h>

#include <Events/PapyrusFunctionRegisterEvent.h>

#include <Services/PapyrusService.h>

PapyrusService::PapyrusService(entt::dispatcher& aDispatcher) noexcept
{
    m_papyrusFunctionRegisterConnection = aDispatcher.sink<PapyrusFunctionRegisterEvent>().connect<&PapyrusService::HandlePapyrusFunctionEvent>(this);
}

PapyrusService::Registry& PapyrusService::Bindings() noexcept
{
    static Registry registry;
    return registry;
}

PapyrusBinding PapyrusService::Get(const String& acNamespace, const String& acFunction) noexcept
{
    return Get(acNamespace + "::" + acFunction);
}

PapyrusBinding PapyrusService::Get(const String& key) noexcept
{
    auto& registry = Bindings();
    const std::lock_guard lock(registry.Mutex);
    const auto itor = registry.Functions.find(key);
    if (itor != std::end(registry.Functions))
        return itor->second;

    return {};
}

void PapyrusService::HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent& acEvent) noexcept
{
    PublishBinding(acEvent);
}

void PapyrusService::PublishBinding(const PapyrusFunctionRegisterEvent& acEvent) noexcept
{
    if(!acEvent.Function)return;
    auto& registry = Bindings();
    const std::lock_guard lock(registry.Mutex);
    registry.Functions[acEvent.Namespace + "::" + acEvent.Name] = {acEvent.Function, acEvent.LongSignature};
}
