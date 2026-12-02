#pragma once

#include <common/LiveDropMotion.h>
#include <TiltedCore/Serialization.hpp>

namespace LiveDropMotion
{
using TiltedPhoques::Serialization;

inline void Write(TiltedPhoques::Buffer::Writer& writer,const Sample& sample) noexcept
{
    Serialization::WriteVarInt(writer,static_cast<uint8_t>(sample.State));
    if (sample.State==Phase::None) return;
    Serialization::WriteVarInt(writer,sample.Tick);
    for (auto value : sample.Position) Serialization::WriteFloat(writer,value);
    for (auto angle : sample.Rotation) Serialization::WriteFloat(writer,angle);
}

inline Sample Read(TiltedPhoques::Buffer::Reader& reader) noexcept
{
    Sample sample;
    const auto phase=Serialization::ReadVarInt(reader);
    if (!phase) return sample;
    if (phase>static_cast<uint8_t>(Phase::Released))
    {
        sample.State=Phase::Invalid;
        return sample;
    }
    sample.State=static_cast<Phase>(phase);
    sample.Tick=Serialization::ReadVarInt(reader);
    for (auto& value : sample.Position) value=Serialization::ReadFloat(reader);
    for (auto& angle : sample.Rotation) angle=Serialization::ReadFloat(reader);
    return sample;
}
}
