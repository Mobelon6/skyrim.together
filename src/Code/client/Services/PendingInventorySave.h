#pragma once
#include <cstdint>
struct ModSystem;
struct ObjectData;
struct Inventory;

// Optional SKSE-backed pending state; the DLL owns only records not yet
// materialized in a native inventory. Absence of the adapter is nonfatal.
namespace PendingInventorySave
{
bool Any() noexcept;
bool Has(uint32_t form) noexcept;
bool Restored(uint32_t form) noexcept;
bool Conflicted(uint32_t form) noexcept;
void Detach() noexcept;
void Erase(uint32_t form) noexcept;
void MarkConflict(uint32_t form) noexcept;
void MarkLocalAddition(uint32_t form) noexcept; // confirmed solo addition; preserve any existing conflict
void MarkLocalWithdrawal(uint32_t form,uint32_t base) noexcept; // no merge authority for a pending matching base
bool Store(ModSystem&,const ObjectData&,bool exactCycle,bool corpse=false,uint32_t pick=0) noexcept;
bool IsCorpse(uint32_t form) noexcept;
bool Read(ModSystem&,uint32_t form,uint32_t cell,bool vendor,Inventory&,bool& exactCycle,bool corpse=false,uint32_t pick=0,bool* conflict=nullptr) noexcept;
}
