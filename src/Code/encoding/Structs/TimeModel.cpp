#include <Structs/TimeModel.h>
#include <cmath>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>

using TiltedPhoques::Serialization;

void TimeModel::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteFloat(aWriter, TimeScale);
    Serialization::WriteFloat(aWriter, Time);
    Serialization::WriteVarInt(aWriter, Day);
    Serialization::WriteVarInt(aWriter, Month);
    Serialization::WriteVarInt(aWriter, Year);
}

bool TimeModel::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    TimeModel decoded;
    using namespace WireRead;
    if (!Float(aReader,decoded.TimeScale)||!Float(aReader,decoded.Time)||
        !std::isfinite(decoded.TimeScale)||!std::isfinite(decoded.Time)||
        !UInt32(aReader,decoded.Day)||!UInt32(aReader,decoded.Month)||
        !UInt32(aReader,decoded.Year)) return false;
    *this=decoded;
    return true;
}
