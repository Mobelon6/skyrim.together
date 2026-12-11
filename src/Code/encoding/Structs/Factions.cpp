#include <Structs/Factions.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include <stdexcept>

using TiltedPhoques::Serialization;

bool Factions::operator==(const Factions& acRhs) const noexcept
{
    return NpcFactions == acRhs.NpcFactions && ExtraFactions == acRhs.ExtraFactions;
}

bool Factions::operator!=(const Factions& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Factions::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    // Limit the number of factions to send
    Serialization::WriteVarInt(aWriter, NpcFactions.size() & 0x1FF);

    for (auto& entry : NpcFactions)
    {
        entry.Serialize(aWriter);
    }

    Serialization::WriteVarInt(aWriter, ExtraFactions.size() & 0x1FF);

    for (auto& entry : ExtraFactions)
    {
        entry.Serialize(aWriter);
    }
}

bool Factions::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    Factions decoded;
    auto read=[&](auto& entries)
    {
        uint32_t count{};
        if (!WireRead::UInt32(aReader,count)||count>0x1ffu) return false;
        for (uint32_t i=0;i<count;++i)
        {
            Faction entry{};
            if (!WireRead::Id(aReader,entry.Id)||!WireRead::Bits(aReader,entry.Rank,8)) return false;
            entries.push_back(entry);
        }
        return true;
    };
    if (!read(decoded.NpcFactions)||!read(decoded.ExtraFactions)) return false;
    *this=std::move(decoded);
    return true;
}
