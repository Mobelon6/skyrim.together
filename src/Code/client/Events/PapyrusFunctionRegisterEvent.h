#pragma once

using TiltedPhoques::String;

/**
 * @brief Dispatched when the game code registers a Papyrus function internally.
 */
struct PapyrusFunctionRegisterEvent
{
    explicit PapyrusFunctionRegisterEvent(const char* acpFunctionName, const char* acpNamespace, void* apFunctionAddress, uint8_t aLongSignature)
        : Name(acpFunctionName)
        , Namespace(acpNamespace)
        , Function(apFunctionAddress)
        , LongSignature(aLongSignature)
    {
    }

    String Name;
    String Namespace;
    void* Function;
    uint8_t LongSignature; // legacy descriptor byte, not a universal call signature
};
