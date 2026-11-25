#pragma once

#include <cstdint>
#include <string_view>

#include <json.hpp>

#include "Core/Math/HIKARI_Transform3D.h"
#include "HIKARI/Project/PropertyFields.h"
#include "HIKARI/Project/WorldView.h"
#include "Scene/HIKARI_RuntimeObjectHandle.h"

namespace HIKARI {

class IInspectorBuilder;
class World;

} // namespace HIKARI

// ゲーム層（Runtime/Game）が SDK の窓口を作るための入口。SDK の非公開の構築（Internal の GameProjectSdkAccess）は
// Runtime/Project の外へ出さず、ここで必要な分だけ渡す。
namespace HIKARI::PROJECT {

PropertyFields MakeGamePropertyFields(PropertyFieldsMode mode, const nlohmann::json* loadArchive,
                                      nlohmann::json* saveArchive, IInspectorBuilder* inspector, bool watch) noexcept;
WorldView MakeGameWorldView(World& world) noexcept;

// 予制体を一つ湧かす要求を出す。根の物体の手綱（世界の命令が流れるまでは予約のまま）と要求の番号を返す。
// 受け付けられなければ手綱は無効。
struct GamePrefabSpawn {
    RuntimeObjectHandle root{};
    uint64_t request = 0u;
};
GamePrefabSpawn RequestGamePrefabSpawn(World& world, std::string_view prefabAssetGuid,
                                       const Transform3D& rootTransform) noexcept;
// 終わった要求（成功・失敗・取り消し）を世界へ返す。まだ途中なら false（次のフレームでまた呼ぶ）。
bool ReleaseFinishedGamePrefabRequest(World& world, uint64_t request) noexcept;

} // namespace HIKARI::PROJECT
