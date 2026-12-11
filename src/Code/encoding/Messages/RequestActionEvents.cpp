#include <Messages/RequestActionEvents.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

void RequestActionEvents::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Actions.size());

    for (const auto& [serverId, actions] : Actions)
    {
        Serialization::WriteVarInt(aWriter, serverId);
        const auto epoch = Epochs.find(serverId);
        Serialization::WriteVarInt(aWriter, epoch == Epochs.end() ? 0u : epoch->second);
        Serialization::WriteVarInt(aWriter, actions.size());

        for (const auto& action : actions)
            action.GenerateDifferential(ActionEvent{}, aWriter);
    }
}

void RequestActionEvents::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    using namespace WireRead;
    uint32_t count{};
    if (!UInt32(aReader,count)) return InvalidateDecode();
    Actions.clear();Epochs.clear();
    for (uint32_t i=0;i<count;++i)
    {
        uint32_t id{},epoch{},actionCount{};
        if (!UInt32(aReader,id)||!UInt32(aReader,epoch)||!UInt32(aReader,actionCount)||
            Actions.find(id)!=Actions.end()) return InvalidateDecode();
        auto& actions=Actions[id];
        if (epoch) Epochs[id]=epoch;
        for (uint32_t j=0;j<actionCount;++j)
        {
            ActionEvent action{};
            if (!action.ApplyDifferential(aReader)) return InvalidateDecode();
            actions.push_back(std::move(action));
        }
    }
}
