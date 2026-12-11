#include <Structs/ActorValues.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

bool ActorValues::operator==(const ActorValues& acRhs) const noexcept
{
    return ActorValuesList == acRhs.ActorValuesList;
}

bool ActorValues::operator!=(const ActorValues& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void ActorValues::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ActorValuesList.size());
    for (auto& value : ActorValuesList)
    {
        Serialization::WriteVarInt(aWriter, value.first);
        Serialization::WriteFloat(aWriter, value.second);
    }

    Serialization::WriteVarInt(aWriter, ActorMaxValuesList.size());
    for (auto& value : ActorMaxValuesList)
    {
        Serialization::WriteVarInt(aWriter, value.first);
        Serialization::WriteFloat(aWriter, value.second);
    }
}

bool ActorValues::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ActorValues decoded;
    auto read=[&](auto& values)
    {
        uint32_t count{};
        if (!WireRead::UInt32(aReader,count)) return false;
        for (uint32_t i=0;i<count;++i)
        {
            uint32_t key{};
            float value{};
            if (!WireRead::UInt32(aReader,key)||!WireRead::Float(aReader,value)||
                values.find(key)!=values.end()) return false;
            values.insert({key,value});
        }
        return true;
    };
    if (!read(decoded.ActorValuesList)||!read(decoded.ActorMaxValuesList)) return false;
    *this=std::move(decoded);
    return true;
}
