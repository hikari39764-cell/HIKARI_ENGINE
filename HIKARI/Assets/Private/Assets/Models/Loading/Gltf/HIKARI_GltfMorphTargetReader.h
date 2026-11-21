#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Assets/Models/Loading/Gltf/HIKARI_GltfAccessorReader.h"
#include "RenderContracts/Model/HIKARI_ModelAssetTypes.h"

namespace HIKARI::ASSETS::MODELS::GLTF {

// 図元の targets から POSITION / NORMAL の差分を疎な形で読む（動かない頂点は落とす）。TANGENT の差分は読まず、描画で
// 変形後の法線に合わせて接線を直交化し直す。targets が無ければ空で true。読めない目標があれば false と理由を返し、
// 図元は形態目標なしで取り込む。
bool ReadPrimitiveMorphTargets(const Json& primitive, const Json& accessors, const Json& bufferViews,
                               const BufferStorage& buffers, uint32_t vertexCount,
                               std::vector<MorphTargetDeltas>& outTargets, std::string& outMessage);

// 網格の形態目標の名前（extras.targetNames、無ければ "Target<番号>"）と既定の重み（weights、無ければ 0）を
// targetCount 個そろえる。
void ReadMeshMorphTargetInfo(const Json& mesh, size_t targetCount, MeshAsset& outMesh);

} // namespace HIKARI::ASSETS::MODELS::GLTF
