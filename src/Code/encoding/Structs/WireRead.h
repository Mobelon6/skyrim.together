#pragma once
#include <Structs/GameId.h>
#include <TiltedCore/Serialization.hpp>

// Same TiltedCore 0.2.9 wire representation (7 payload bits + continuation).
// Unlike ReadVarInt, a missing group or an overlong 32-bit value is not zero.
namespace WireRead
{
template<class R,class T>
bool Bits(R& r,T& out,unsigned n) noexcept
{
    uint64_t value{};
    if (!r.ReadBits(value,n)) return false;
    out=static_cast<T>(value);
    return true;
}
template<class R>
bool UInt32(R& r,uint32_t& out) noexcept
{
    uint32_t value{};
    for (unsigned shift=0;shift<=28;shift+=7)
    {
        uint64_t part{},more{};
        if (!r.ReadBits(part,7)||!r.ReadBits(more,1)||
            (shift==28&&(part>15||more))) return false;
        value|=static_cast<uint32_t>(part)<<shift;
        if (!more) {out=value;return true;}
    }
    return false;
}
// Preserve the original sign-extended VarInt representation of signed
// inventory counts, soul values and exterior grid coordinates.
template<class R>
bool UInt64(R& r,uint64_t& out) noexcept
{
    uint64_t value{};
    for (unsigned shift=0;shift<=63;shift+=7)
    {
        uint64_t part{},more{};
        if (!r.ReadBits(part,7)||!r.ReadBits(more,1)||
            (shift==63&&(part>1||more))) return false;
        value|=part<<shift;
        if (!more) {out=value;return true;}
    }
    return false;
}
template<class R>
bool Int32(R& r,int32_t& out) noexcept
{
    uint64_t value{};
    if (!UInt64(r,value)) return false;
    const auto low=static_cast<uint32_t>(value);
    if (value>0xffffffffull&&
        ((value>>32)!=0xffffffffull||!(low&0x80000000u))) return false;
    out=static_cast<int32_t>(low);
    return true;
}
template<class R>
bool Float(R& r,float& out) noexcept
{
    return r.ReadBytes(reinterpret_cast<uint8_t*>(&out),sizeof(out));
}
template<class R>
bool Id(R& r,GameId& out) noexcept
{
    GameId value{};
    if (!UInt32(r,value.BaseId)||!UInt32(r,value.ModId)) return false;
    out=value;return true;
}
template<class R>
bool String(R& r,TiltedPhoques::String& out)
{
    uint32_t length{};
    if (!UInt32(r,length)||length>0xffffu) return false;
    out.resize(length);
    // ReadBytes aligns even for an empty string, as WriteString does.
    return r.ReadBytes(reinterpret_cast<uint8_t*>(out.data()),length);
}
}
