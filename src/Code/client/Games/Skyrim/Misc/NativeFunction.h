#pragma once

#include <Misc/BSFixedString.h>

struct NativeFunction
{
    virtual ~NativeFunction() = 0;

    void* pad8;
    BSFixedString functionName;
    BSFixedString typeName;
    uint8_t pad20[0x50 - 0x20];
    void* functionAddress;
};
// AE 1.6.1170 allocates 0x58 bytes, including the final callback pointer.
static_assert(sizeof(NativeFunction)==0x58);

static_assert(offsetof(NativeFunction, functionName) == 0x10);
static_assert(offsetof(NativeFunction, typeName) == 0x18);
static_assert(offsetof(NativeFunction, functionAddress) == 0x50);
