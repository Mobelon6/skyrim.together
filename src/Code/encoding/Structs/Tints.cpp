#include <Structs/Tints.h>
#include <bit>
#include <Structs/WireRead.h>
#include <TiltedCore/Serialization.hpp>
#include <stdexcept>

using TiltedPhoques::Serialization;

bool Tints::Entry::operator==(const Entry& acRhs) const noexcept
{
    return Alpha == acRhs.Alpha && Type == acRhs.Type && Color == acRhs.Color && Name == acRhs.Name;
}

bool Tints::Entry::operator!=(const Entry& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

bool Tints::operator==(const Tints& acRhs) const noexcept
{
    return Entries == acRhs.Entries;
}

bool Tints::operator!=(const Tints& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Tints::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    aWriter.WriteBits(Entries.size(), 8);

    for (auto& entry : Entries)
    {
        Serialization::WriteVarInt(aWriter, entry.Type);
        aWriter.WriteBits(entry.Color, 32);
        entry.Name.Serialize(aWriter);
        aWriter.WriteBits(*reinterpret_cast<const uint32_t*>(&entry.Alpha), 32);
    }
}

bool Tints::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    using namespace WireRead;
    uint8_t count{};
    if (!Bits(aReader,count,8)) return false;
    Entries.clear();
    for (unsigned i=0;i<count;++i)
    {
        Entry entry{};
        uint32_t alpha{};
        if (!UInt32(aReader,entry.Type)||!Bits(aReader,entry.Color,32)||
            !entry.Name.Deserialize(aReader)||!Bits(aReader,alpha,32)) return false;
        entry.Alpha=std::bit_cast<float>(alpha);
        Entries.push_back(std::move(entry));
    }
    return true;
}
