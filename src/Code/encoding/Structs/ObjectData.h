#pragma once

#include <Structs/GameId.h>
#include <Structs/LockData.h>
#include <Structs/Inventory.h>
#include <Structs/GridCellCoords.h>

struct ObjectData
{
    ObjectData() = default;
    ~ObjectData() = default;

    bool operator==(const ObjectData& acRhs) const noexcept;
    bool operator!=(const ObjectData& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    uint32_t ServerId{};
    GameId Id{};
    GameId CellId{};
    GameId WorldSpaceId{};
    GridCellCoords CurrentCoords{};
    LockData CurrentLockData{};
    bool HasLockState{};
    Inventory CurrentInventory{};
    bool IsSenderFirst{};
    bool HasInventory{}; // false is unknown, not a known empty container
    uint32_t InventoryGeneration{}; // one native reset cycle
    bool NativeReset{}; // request: observed native reset; direct response: echo of that request (not a broadcast)
    bool InventoryOnly{};
    enum : uint8_t { GeneratedInventory=0, SavedInventory=1, LiveInventory=2 };
    uint8_t InventoryBasis{}; // actual native-load evidence or accepted live change
    bool VendorInventory{}; // observed native VENC stock; not player money or price
};
