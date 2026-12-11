#include <StringCache.h>
#include <iostream>

bool StringCache::Contains(const TiltedPhoques::String& acValue) const noexcept
{
    return m_stringToId.contains(acValue);
}

std::optional<uint32_t> StringCache::operator[](const TiltedPhoques::String& acValue) const noexcept
{
    if (const auto itor = m_stringToId.find(acValue); itor != std::end(m_stringToId))
        return itor->second;

    return std::nullopt;
}

std::optional<const TiltedPhoques::String> StringCache::operator[](uint32_t aValue) const noexcept
{
    if (aValue < m_idToString.size())
        return m_idToString[aValue];

    return std::nullopt;
}

uint32_t StringCache::Add(const TiltedPhoques::String& acValue) noexcept
{
    if (auto id = this->operator[](acValue))
        return *id;

    if (m_idToString.size()>=MaxEntries) return UncachedId;

    const auto allocatedId = m_idToString.size();
    m_stringToId[acValue] = allocatedId & 0xFFFFFFFF;
    m_idToString.push_back(acValue);

    return allocatedId;
}

void StringCache::AddWanted(const TiltedPhoques::String& acValue) noexcept
{
    if (m_idToString.size()<MaxEntries&&!Contains(acValue))
        m_wantedStrings.insert(acValue);
}

size_t StringCache::Size() const noexcept
{
    return m_idToString.size();
}

StringCacheUpdate StringCache::Serialize(uint32_t& aStartId) const noexcept
{
    StringCacheUpdate update;
    update.StartId = aStartId;

    if (aStartId < m_idToString.size())
    {
        auto itor = std::begin(m_idToString);
        std::advance(itor, aStartId);

        update.Values.insert(std::begin(update.Values), itor, std::end(m_idToString));

        aStartId = m_idToString.size();
    }

    return update;
}

bool StringCache::Deserialize(const StringCacheUpdate& aMessage) noexcept
{
    // A gap or duplicate would shift every subsequent cached animation
    // name. Check the entire contiguous append before altering either map.
    if (aMessage.StartId!=m_idToString.size()||
        aMessage.Values.size()>MaxEntries-aMessage.StartId) return false;

    TiltedPhoques::Set<TiltedPhoques::String> seen;
    for (const auto& value:aMessage.Values)
        if (Contains(value)||!seen.insert(value).second) return false;

    for (const auto& value:aMessage.Values)
        Add(value);
    return true;
}

void StringCache::Clear() noexcept
{
    m_idToString.clear();
    m_wantedStrings.clear();
    m_stringToId.clear();
}

bool StringCache::ProcessDirty() noexcept
{
    if (m_wantedStrings.empty())
        return false;

    const auto previous=m_idToString.size();
    for (auto& s : m_wantedStrings)
    {
        if (m_idToString.size()>=MaxEntries) break;
        Add(s);
    }

    ClearDirty();

    // Once the dictionary reaches its wire limit, new names continue
    // through the existing literal-string serialization path.
    return m_idToString.size()!=previous;
}

void StringCache::ClearDirty() noexcept
{
    m_wantedStrings.clear();
}

StringCache& StringCache::Get() noexcept
{
    TiltedPhoques::ScopedAllocator _{TiltedPhoques::Allocator::GetDefault()};
    {
        static StringCache s_instance;
        return s_instance;
    }
}

StringCache::StringCache()
{
}
