#include <TiltedOnlinePCH.h>

#include <Events/PapyrusFunctionRegisterEvent.h>

#include <Services/PapyrusService.h>

PapyrusService::PapyrusService(entt::dispatcher& aDispatcher) noexcept
{
    m_papyrusFunctionRegisterConnection = aDispatcher.sink<PapyrusFunctionRegisterEvent>().connect<&PapyrusService::HandlePapyrusFunctionEvent>(this);
}

PapyrusBinding PapyrusService::Get(const String& acNamespace, const String& acFunction) const noexcept
{
    return Get(acNamespace + "::" + acFunction);
}

PapyrusBinding PapyrusService::Get(const String& key) const noexcept
{
    const std::lock_guard lock(m_functionsMutex);
    const auto itor = m_functions.find(key);
    if (itor != std::end(m_functions))
        return itor->second;

    return {};
}

void PapyrusService::HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent& acEvent) noexcept
{
    if(!acEvent.Function)return;
    const std::lock_guard lock(m_functionsMutex);
    m_functions[acEvent.Namespace + "::" + acEvent.Name] = {acEvent.Function, acEvent.LongSignature};
}
