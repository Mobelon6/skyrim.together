#include <Structs/CachedString.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include "StringCache.h"

using TiltedPhoques::Serialization;

CachedString& CachedString::operator=(const TiltedPhoques::String& acRhs) noexcept
{
    String::operator=(acRhs);
    return *this;
}

void CachedString::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    const auto cId = StringCache::Get()[*this];

    Serialization::WriteBool(aWriter, cId.has_value());
    if (cId)
    {
        Serialization::WriteVarInt(aWriter, *cId);
    }
    else
    {
        Serialization::WriteString(aWriter, *this);

        StringCache::Get().AddWanted(*this);
    }
}

bool CachedString::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    bool hasId{};
    if (!WireRead::Bits(aReader,hasId,1)) return false;
    if (hasId)
    {
        uint32_t id{};
        if (!WireRead::UInt32(aReader,id)) return false;
        const auto value=StringCache::Get()[id];
        if (!value) return false;
        *this=*value;
    }
    else
    {
        TiltedPhoques::String value;
        if (!WireRead::String(aReader,value)) return false;
        *this=value;
        StringCache::Get().AddWanted(*this);
    }
    return true;
}
