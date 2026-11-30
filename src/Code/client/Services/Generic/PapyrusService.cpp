#include <TiltedOnlinePCH.h>

#include <Events/PapyrusFunctionRegisterEvent.h>
#include <Services/PapyrusService.h>

#include <map>
#include <mutex>
#include <set>

namespace
{
struct NativeRegistry
{
    std::mutex Mutex;
    std::map<String, void*> Functions;
    std::set<String> Missing;
};

NativeRegistry& Registry() noexcept
{
    static NativeRegistry registry;
    return registry;
}
}

PapyrusService::PapyrusService(entt::dispatcher&) noexcept
{
}

const void* PapyrusService::Get(const String& acNamespace, const String& acFunction) noexcept
{
    auto& registry = Registry();
    const auto key = acNamespace + "::" + acFunction;
    bool logMissing = false;
    {
        std::lock_guard lock(registry.Mutex);
        const auto itor = registry.Functions.find(key);
        if (itor != registry.Functions.end() && itor->second)
            return itor->second;
        logMissing = registry.Missing.insert(key).second;
    }
    if (logMissing)
        spdlog::error("Papyrus callback not registered: {}::{}", acNamespace.c_str(), acFunction.c_str());
    return nullptr;
}

void PapyrusService::HandlePapyrusFunctionEvent(const PapyrusFunctionRegisterEvent& acEvent) noexcept
{
    auto& registry = Registry();
    const auto key = acEvent.Namespace + "::" + acEvent.Name;
    std::lock_guard lock(registry.Mutex);
    registry.Functions[key] = acEvent.Function;
    if (acEvent.Function)
        registry.Missing.erase(key);
}
