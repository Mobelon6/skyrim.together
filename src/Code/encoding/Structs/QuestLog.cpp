
#include <Structs/QuestLog.h>
#include <Structs/WireRead.h>

#include <TiltedCore/Serialization.hpp>
#include <Structs/Mods.h>
#include <algorithm>

using TiltedPhoques::Serialization;

bool QuestLog::operator==(const QuestLog& acRhs) const noexcept
{
    return Entries == acRhs.Entries;
}

bool QuestLog::operator!=(const QuestLog& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void QuestLog::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    aWriter.WriteBits(Entries.size() & 0xFFFF, 16);
    for (auto& e : Entries)
    {
        e.Id.Serialize(aWriter);

        // id's can be in the full 16 bit range
        aWriter.WriteBits(e.Stage, 16);
    }
}

bool QuestLog::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    uint16_t count{};
    if (!WireRead::Bits(aReader,count,16)) return false;
    Vector<Entry> decoded;
    for (uint32_t i=0;i<count;++i)
    {
        Entry entry{};
        if (!WireRead::Id(aReader,entry.Id)||!WireRead::Bits(aReader,entry.Stage,16)) return false;
        decoded.push_back(entry);
    }
    Entries=std::move(decoded);
    return true;
}
