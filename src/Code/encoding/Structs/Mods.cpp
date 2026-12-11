#include <Structs/Mods.h>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include <algorithm>

using TiltedPhoques::Serialization;

bool Mods::operator==(const Mods& acRhs) const noexcept
{
    return ModList == acRhs.ModList;
}

bool Mods::operator!=(const Mods& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Mods::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    const uint16_t modCount = std::min(ModList.size(), size_t(4096)) & 0xFFFF;
    aWriter.WriteBits(modCount, 13);

    for (auto& entry : ModList)
    {
        aWriter.WriteBits(entry.Id, 16);
        Serialization::WriteBool(aWriter, entry.IsLite);
        Serialization::WriteString(aWriter, entry.Filename);
    }
}

bool Mods::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    uint16_t count{};
    if (!WireRead::Bits(aReader,count,13)) return false;
    Vector<Entry> decoded;
    for (uint32_t i=0;i<count;++i)
    {
        Entry entry{};
        if (!WireRead::Bits(aReader,entry.Id,16)||!WireRead::Bits(aReader,entry.IsLite,1)||
            !WireRead::String(aReader,entry.Filename)) return false;
        decoded.push_back(std::move(entry));
    }
    ModList=std::move(decoded);
    return true;
}
