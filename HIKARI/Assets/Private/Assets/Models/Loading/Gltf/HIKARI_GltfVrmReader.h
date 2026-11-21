#pragma once

#include "Assets/Models/Loading/Gltf/HIKARI_GltfAccessorReader.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"

namespace HIKARI::ASSETS::MODELS::GLTF {

// VRM 1.0（VRMC_vrm）の表情を読む。preset と custom の各表情の形態目標の組を、節点から網格の番号へ直して入れる
// （網格と形態目标を読んだ後に呼ぶ。範囲外の組は落とす）。材質の色・UV の組は読まない（診断に残す）。
void ReadVrmExpressions(const Json& root, ModelAsset& asset);

// VRM 1.0 の摆動骨（VRMC_springBone 1.0）を読む。節点の番号は ModelAsset::nodes と同じ。範囲外の節点・碰撞体・組を
// 指す要素は落とし、関節が 2 つ未満の鎖は入れない（診断に数を残す）。
void ReadVrmSpringBones(const Json& root, ModelAsset& asset);

} // namespace HIKARI::ASSETS::MODELS::GLTF
