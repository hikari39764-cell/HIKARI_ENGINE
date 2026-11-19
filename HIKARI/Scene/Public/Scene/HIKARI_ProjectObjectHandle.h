#pragma once

#include "HIKARI/Project/WorldTypes.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI::PROJECT::INTERNAL {

// 項目側の物体句柄（世界の識別値＋物体値）と運行時句柄の相互変換。
// World 自身（预制体の実例化）と SDK のブリッジが同じ規則を使う。
inline RuntimeObjectHandle DecodeRuntimeHandle(GameProjectObjectHandle handle) noexcept {
    return handle.IsValid() ? RuntimeObjectHandle::FromValue(handle.value) : RuntimeObjectHandle{};
}

inline GameProjectObjectHandle EncodeRuntimeHandle(const World& world, RuntimeObjectHandle handle) noexcept {
    return handle.IsValid()
               ? GameProjectObjectHandle{GameProjectWorldHandle{world.GetRuntimeIdentity()}, handle.ToValue()}
               : GameProjectObjectHandle{};
}

inline bool IsObjectHandleForWorld(GameProjectObjectHandle handle, const World& world) noexcept {
    return handle.IsValid() && handle.world.value == world.GetRuntimeIdentity() &&
           DecodeRuntimeHandle(handle).IsValid();
}

} // namespace HIKARI::PROJECT::INTERNAL
