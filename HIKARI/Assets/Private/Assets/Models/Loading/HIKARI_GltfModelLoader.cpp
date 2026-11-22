#include "Assets/Models/Loading/HIKARI_GltfModelLoader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <json.hpp>

#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfAccessorReader.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfAnimationReader.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfMaterialReader.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfMorphTargetReader.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfSceneReader.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfVrmReader.h"
#include "Assets/Models/Processing/HIKARI_ModelGeometryPostprocess.h"
#include "RenderContracts/Model/HIKARI_ModelBounds.h"

namespace HIKARI::ASSETS::MODELS {

namespace {
using nlohmann::json;

bool ReadBinaryFile(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        return false;
    }
    const std::streamsize size = ifs.tellg();
    if (size <= 0) {
        out.clear();
        return true;
    }
    out.resize(static_cast<size_t>(size));
    ifs.seekg(0, std::ios::beg);
    return ifs.read(reinterpret_cast<char*>(out.data()), size).good();
}

uint32_t ReadLittleEndianU32(const std::vector<uint8_t>& bytes, size_t offset) {
    uint32_t value = 0u;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

// glTF の JSON と、GLB（.glb / .vrm）なら BIN の塊。拡張子ではなく先頭の "glTF" で見分ける。
struct GltfContainer {
    json root;
    std::vector<uint8_t> binChunk;
    bool hasBinChunk = false;
};

// GLB は 12 バイトの頭（"glTF"、版 2、全長）のあと JSON の塊と任意の BIN の塊（各塊は長さ・種別・本体、4 バイト揃え）。
bool ReadGltfContainer(const std::filesystem::path& path, GltfContainer& out, std::string& outError) {
    std::vector<uint8_t> bytes;
    if (!ReadBinaryFile(path, bytes)) {
        outError = "cannot read source file";
        return false;
    }
    constexpr uint32_t kGlbMagic = 0x46546C67u;
    constexpr uint32_t kJsonChunkType = 0x4E4F534Au;
    constexpr uint32_t kBinChunkType = 0x004E4942u;
    if (bytes.size() < 12u || ReadLittleEndianU32(bytes, 0u) != kGlbMagic) {
        out.root = json::parse(bytes.begin(), bytes.end(), nullptr, false);
    } else {
        const uint32_t version = ReadLittleEndianU32(bytes, 4u);
        const size_t length = (std::min)(static_cast<size_t>(ReadLittleEndianU32(bytes, 8u)), bytes.size());
        if (version != 2u) {
            outError = "unsupported GLB version " + std::to_string(version);
            return false;
        }
        bool hasJsonChunk = false;
        for (size_t offset = 12u; offset + 8u <= length;) {
            const size_t chunkLength = ReadLittleEndianU32(bytes, offset);
            const uint32_t chunkType = ReadLittleEndianU32(bytes, offset + 4u);
            const size_t data = offset + 8u;
            if (chunkLength > length - data) {
                outError = "truncated GLB chunk";
                return false;
            }
            const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(data);
            const auto end = begin + static_cast<std::ptrdiff_t>(chunkLength);
            if (chunkType == kJsonChunkType && !hasJsonChunk) {
                out.root = json::parse(begin, end, nullptr, false);
                hasJsonChunk = true;
            } else if (chunkType == kBinChunkType && !out.hasBinChunk) {
                out.binChunk.assign(begin, end);
                out.hasBinChunk = true;
            }
            offset = data + ((chunkLength + 3u) & ~size_t{3u});
        }
        if (!hasJsonChunk) {
            outError = "GLB has no JSON chunk";
            return false;
        }
    }
    if (out.root.is_discarded() || !out.root.is_object()) {
        outError = "invalid glTF JSON";
        return false;
    }
    return true;
}

} // namespace

namespace {

// KHR_ / EXT_ 以外の拡張（VRM など）を名前ごとにまとめて原文で持つ。標準の拡張は引擎の読み手が扱う。
void CollectVendorExtensions(const json& root, ModelAsset& asset) {
    std::map<std::string, json> collected{};
    const auto vendor = [](const std::string& name) {
        return name.rfind("KHR_", 0u) != 0u && name.rfind("EXT_", 0u) != 0u;
    };
    if (const auto extensions = root.find("extensions"); extensions != root.end() && extensions->is_object()) {
        for (const auto& [name, value] : extensions->items()) {
            if (vendor(name)) {
                collected[name]["root"] = value;
            }
        }
    }
    for (const char* collection : {"nodes", "meshes", "materials", "skins", "textures", "images", "animations"}) {
        const auto items = root.find(collection);
        if (items == root.end() || !items->is_array()) {
            continue;
        }
        for (size_t index = 0u; index < items->size(); ++index) {
            const json& item = (*items)[index];
            const auto extensions = item.find("extensions");
            if (extensions == item.end() || !extensions->is_object()) {
                continue;
            }
            for (const auto& [name, value] : extensions->items()) {
                if (vendor(name)) {
                    collected[name][collection][std::to_string(index)] = value;
                }
            }
        }
    }
    for (auto& [name, value] : collected) {
        asset.importExtensions.push_back({name, value.dump(), {}, {}});
    }
}

} // namespace

bool LoadGltfModelSource(ModelAsset& asset, std::vector<AssetImportInputFile>* sourceInputs) {
    const std::filesystem::path gltfPath(asset.GetSourcePath());
    GltfContainer container;
    std::string containerError;
    if (!ReadGltfContainer(gltfPath, container, containerError)) {
        asset.importDiagnostics = {};
        asset.importDiagnostics.messages.push_back("[glTF] " + containerError);
        return false;
    }
    json& root = container.root;
    if (!root.contains("buffers") || !root["buffers"].is_array() || root["buffers"].empty()) {
        return false;
    }
    if (!root.contains("bufferViews") || !root["bufferViews"].is_array()) {
        return false;
    }
    if (!root.contains("accessors") || !root["accessors"].is_array()) {
        return false;
    }
    if (!root.contains("meshes") || !root["meshes"].is_array() || root["meshes"].empty()) {
        return false;
    }

    asset.importDiagnostics = {};

    const json& buffers = root["buffers"];
    const json& bufferViews = root["bufferViews"];
    const json& accessors = root["accessors"];
    const json& meshes = root["meshes"];

    std::vector<std::vector<uint8_t>> loadedBuffers(buffers.size());
    for (size_t i = 0; i < buffers.size(); ++i) {
        const std::string uri = buffers[i].value("uri", "");
        if (uri.empty()) {
            // GLB では uri の無い最初の buffer が BIN の塊。
            if (i == 0u && container.hasBinChunk) {
                loadedBuffers[i] = std::move(container.binChunk);
                continue;
            }
            asset.importDiagnostics.messages.push_back("[glTF] buffer without uri is only valid as the GLB BIN chunk");
            ++asset.importDiagnostics.unsupportedFeatureCount;
            return false;
        }
        if (uri.rfind("data:", 0) == 0) {
            if (!GLTF::DecodeDataUri(uri, loadedBuffers[i])) {
                asset.importDiagnostics.messages.push_back("[glTF] data uri buffer decode failed");
                ++asset.importDiagnostics.unsupportedFeatureCount;
                return false;
            }
        } else {
            const auto path = gltfPath.parent_path() / uri;
            if (sourceInputs)
                sourceInputs->push_back(CaptureAssetInputFile(path));
            if (!ReadBinaryFile(path, loadedBuffers[i]))
                return false;
        }
    }

    asset.nodes.clear();
    asset.meshes.clear();
    asset.materials.clear();
    asset.materialImportSources.clear();
    asset.textures.clear();
    asset.skins.clear();
    asset.animations.clear();
    asset.defaultSceneRootNode = 0;
    asset.importDiagnostics.sourceFormat = "glTF";

    if (root.contains("extensionsUsed") && root["extensionsUsed"].is_array()) {
        for (const auto& extensionNode : root["extensionsUsed"]) {
            if (!extensionNode.is_string()) {
                continue;
            }
            const std::string extension = extensionNode.get<std::string>();
            // VRMC_vrm は表情だけ読む（読まない部分は ReadVrmExpressions が診断に残す）。
            if (extension == "KHR_materials_unlit" || extension == "KHR_materials_emissive_strength" ||
                extension == "KHR_materials_specular" || extension == "VRMC_vrm" || extension == "VRMC_springBone") {
                continue;
            }
            ++asset.importDiagnostics.unsupportedFeatureCount;
            asset.importDiagnostics.unsupportedExtensions.push_back(extension);
            asset.importDiagnostics.messages.push_back("[glTF] unsupported extension: " + extension);
        }
    }

    const uint32_t defaultMaterialIndex = GLTF::ReadMaterials(gltfPath, root, loadedBuffers, asset);

    GLTF::ReadSceneHierarchyAndSkins(root, accessors, bufferViews, loadedBuffers, asset);

    for (size_t meshIndex = 0; meshIndex < meshes.size(); ++meshIndex) {
        const json& meshNode = meshes[meshIndex];
        if (!meshNode.contains("primitives") || !meshNode["primitives"].is_array()) {
            continue;
        }

        MeshAsset meshAsset{};
        meshAsset.name = meshNode.value("name", "Mesh" + std::to_string(meshIndex));

        const json& primitives = meshNode["primitives"];
        for (size_t primitiveIndex = 0; primitiveIndex < primitives.size(); ++primitiveIndex) {
            const json& primitive = primitives[primitiveIndex];
            const int primitiveMode = primitive.value("mode", 4);
            if (primitiveMode != 4) {
                ++asset.importDiagnostics.unsupportedPrimitiveModeCount;
                ++asset.importDiagnostics.fallbackPrimitiveCount;
                asset.importDiagnostics.messages.push_back(
                    "[glTF] unsupported primitive mode skipped: mesh=" + std::to_string(meshIndex) +
                    " primitive=" + std::to_string(primitiveIndex) + " mode=" + std::to_string(primitiveMode));
                continue;
            }
            if (!primitive.contains("attributes") || !primitive["attributes"].is_object()) {
                continue;
            }
            const json& attributes = primitive["attributes"];

            std::vector<float> positions;
            std::vector<float> normals;
            std::vector<float> texcoords;
            std::vector<float> texcoords1;
            std::vector<float> tangents;
            std::vector<float> colors4;
            std::vector<float> colors3;
            int vertexCount = 0;
            if (!GLTF::ReadFloatAccessor(accessors, bufferViews, loadedBuffers, attributes.value("POSITION", -1), 3,
                                         positions, &vertexCount)) {
                continue;
            }
            const bool hasNormals = GLTF::ReadFloatAccessor(accessors, bufferViews, loadedBuffers,
                                                            attributes.value("NORMAL", -1), 3, normals, nullptr);
            if (!hasNormals) {
                normals.assign(static_cast<size_t>(vertexCount) * 3u, 0.0f);
            }
            if (!GLTF::ReadNormalizedFloatAccessor(accessors, bufferViews, loadedBuffers,
                                                   attributes.value("TEXCOORD_0", -1), 2, texcoords, nullptr)) {
                texcoords.assign(static_cast<size_t>(vertexCount) * 2u, 0.0f);
            }
            const bool hasLightmapUv = GLTF::ReadNormalizedFloatAccessor(
                accessors, bufferViews, loadedBuffers, attributes.value("TEXCOORD_1", -1), 2, texcoords1, nullptr);
            if (!hasLightmapUv) {
                texcoords1.assign(static_cast<size_t>(vertexCount) * 2u, 0.0f);
            }
            GLTF::ReadFloatAccessor(accessors, bufferViews, loadedBuffers, attributes.value("TANGENT", -1), 4, tangents,
                                    nullptr);
            const bool hasColor4 = GLTF::ReadNormalizedFloatAccessor(
                accessors, bufferViews, loadedBuffers, attributes.value("COLOR_0", -1), 4, colors4, nullptr);
            const bool hasColor3 =
                !hasColor4 && GLTF::ReadNormalizedFloatAccessor(accessors, bufferViews, loadedBuffers,
                                                                attributes.value("COLOR_0", -1), 3, colors3, nullptr);

            std::vector<uint32_t> indices;
            if (!GLTF::ReadIndexAccessor(accessors, bufferViews, loadedBuffers, primitive.value("indices", -1),
                                         indices)) {
                indices.resize(static_cast<size_t>(vertexCount));
                for (int i = 0; i < vertexCount; ++i) {
                    indices[static_cast<size_t>(i)] = static_cast<uint32_t>(i);
                }
            }
            if (indices.size() < 3u || (indices.size() % 3u) != 0u) {
                ++asset.importDiagnostics.unsupportedFeatureCount;
                asset.importDiagnostics.messages.push_back(
                    "[glTF] triangle index count is invalid: mesh=" + std::to_string(meshIndex) +
                    " primitive=" + std::to_string(primitiveIndex));
                continue;
            }
            bool indicesInRange = true;
            for (uint32_t index : indices) {
                if (index >= static_cast<uint32_t>(vertexCount)) {
                    indicesInRange = false;
                    break;
                }
            }
            if (!indicesInRange) {
                ++asset.importDiagnostics.unsupportedFeatureCount;
                asset.importDiagnostics.messages.push_back(
                    "[glTF] index accessor references missing vertex: mesh=" + std::to_string(meshIndex) +
                    " primitive=" + std::to_string(primitiveIndex));
                continue;
            }

            MeshPrimitive primitiveAsset{};
            primitiveAsset.name = "Primitive" + std::to_string(primitiveIndex);
            primitiveAsset.layout = VertexLayoutKind::StaticPNTT;
            primitiveAsset.materialIndex = GLTF::PrimitiveMaterialIndex(root, primitive, defaultMaterialIndex);
            primitiveAsset.indices = indices;
            primitiveAsset.hasLightmapUv = hasLightmapUv;
            std::string morphMessage;
            if (!GLTF::ReadPrimitiveMorphTargets(primitive, accessors, bufferViews, loadedBuffers,
                                                 static_cast<uint32_t>(vertexCount), primitiveAsset.morphTargets,
                                                 morphMessage)) {
                ++asset.importDiagnostics.unsupportedFeatureCount;
                asset.importDiagnostics.messages.push_back(
                    "[glTF] morph targets skipped: mesh=" + std::to_string(meshIndex) +
                    " primitive=" + std::to_string(primitiveIndex) + " " + morphMessage);
            }
            if (primitive.contains("extensions") && primitive["extensions"].is_object()) {
                for (auto it = primitive["extensions"].begin(); it != primitive["extensions"].end(); ++it) {
                    ++asset.importDiagnostics.unsupportedFeatureCount;
                    ++asset.importDiagnostics.fallbackPrimitiveCount;
                    asset.importDiagnostics.unsupportedExtensions.push_back(it.key());
                    asset.importDiagnostics.messages.push_back("[glTF] unsupported primitive extension: " + it.key());
                }
            }
            primitiveAsset.staticVertices.reserve(static_cast<size_t>(vertexCount));

            for (int i = 0; i < vertexCount; ++i) {
                const size_t p = static_cast<size_t>(i) * 3u;
                const size_t t = static_cast<size_t>(i) * 2u;
                Vertex3D out{};
                out.position = {positions[p + 0], positions[p + 1], positions[p + 2]};
                out.normal = {normals[p + 0], normals[p + 1], normals[p + 2]};
                out.uv0 = {texcoords[t + 0], texcoords[t + 1]};
                out.uv1 = {texcoords1[t + 0], texcoords1[t + 1]};
                if (!tangents.empty()) {
                    const size_t tg = static_cast<size_t>(i) * 4u;
                    out.tangent = {tangents[tg + 0], tangents[tg + 1], tangents[tg + 2], tangents[tg + 3]};
                } else {
                    out.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
                }
                if (hasColor4) {
                    const size_t c = static_cast<size_t>(i) * 4u;
                    out.color0 = {colors4[c + 0], colors4[c + 1], colors4[c + 2], colors4[c + 3]};
                } else if (hasColor3) {
                    const size_t c = static_cast<size_t>(i) * 3u;
                    out.color0 = {colors3[c + 0], colors3[c + 1], colors3[c + 2], 1.0f};
                }
                primitiveAsset.staticVertices.push_back(out);
            }

            if (!hasNormals) {
                GenerateModelPrimitiveNormals(primitiveAsset);
                ++asset.importDiagnostics.missingNormalGeneratedCount;
            }
            // Tangent-space authoring is allowed after import. Generate a
            // stable basis from geometry/UVs even when the imported
            // material did not initially bind a normal or hair-flow map.
            if (tangents.empty()) {
                GenerateModelPrimitiveTangents(primitiveAsset);
                ++asset.importDiagnostics.missingTangentGeneratedCount;
            }

            if (attributes.contains("JOINTS_0") && attributes.contains("WEIGHTS_0")) {
                std::vector<std::array<uint16_t, 4>> joints;
                std::vector<std::array<float, 4>> weights;
                const bool hasJoints = GLTF::ReadJointAccessor(attributes.value("JOINTS_0", -1), accessors, bufferViews,
                                                               loadedBuffers, joints);
                const bool hasWeights = GLTF::ReadWeightAccessor(attributes.value("WEIGHTS_0", -1), accessors,
                                                                 bufferViews, loadedBuffers, weights);
                if (hasJoints && hasWeights && joints.size() == static_cast<size_t>(vertexCount) &&
                    weights.size() == static_cast<size_t>(vertexCount)) {
                    // 蒙皮かどうかは顶点布局だけで判断される（光照贴图 UV の生成なども静的布局の图元だけを書き換える）。
                    primitiveAsset.layout = VertexLayoutKind::SkinnedPNTTJW;
                    primitiveAsset.skinnedVertices.resize(static_cast<size_t>(vertexCount));
                    for (int i = 0; i < vertexCount; ++i) {
                        const Vertex3D& staticVertex = primitiveAsset.staticVertices[static_cast<size_t>(i)];
                        SkinnedVertex3D skinned{};
                        skinned.position = staticVertex.position;
                        skinned.normal = staticVertex.normal;
                        skinned.tangent = staticVertex.tangent;
                        skinned.uv0 = staticVertex.uv0;
                        skinned.uv1 = staticVertex.uv1;
                        skinned.color0 = staticVertex.color0;
                        for (size_t c = 0; c < 4; ++c) {
                            skinned.joints[c] = joints[static_cast<size_t>(i)][c];
                            skinned.weights[c] = weights[static_cast<size_t>(i)][c];
                        }
                        primitiveAsset.skinnedVertices[static_cast<size_t>(i)] = skinned;
                    }
                } else {
                    ++asset.importDiagnostics.unsupportedFeatureCount;
                    asset.importDiagnostics.messages.push_back(
                        "[glTF] JOINTS_0/WEIGHTS_0 unreadable or count mismatch, imported as static: mesh=" +
                        std::to_string(meshIndex) + " primitive=" + std::to_string(primitiveIndex));
                }
            }

            primitiveAsset.bounds = BOUNDS::ComputePrimitiveBounds(primitiveAsset);
            meshAsset.primitives.push_back(std::move(primitiveAsset));
            ++asset.importDiagnostics.clusteredStaticPrimitiveCount;
        }

        // glTF の決まりで網格の図元は同じ数の目標を持つ。数の違う図元は形態目標なしで取り込む。
        size_t morphTargetCount = 0u;
        for (const MeshPrimitive& primitiveAsset : meshAsset.primitives) {
            morphTargetCount = (std::max)(morphTargetCount, primitiveAsset.morphTargets.size());
        }
        for (size_t primitiveIndex = 0; primitiveIndex < meshAsset.primitives.size(); ++primitiveIndex) {
            MeshPrimitive& primitiveAsset = meshAsset.primitives[primitiveIndex];
            if (primitiveAsset.morphTargets.empty()) {
                continue;
            }
            if (primitiveAsset.morphTargets.size() != morphTargetCount) {
                ++asset.importDiagnostics.unsupportedFeatureCount;
                asset.importDiagnostics.messages.push_back(
                    "[glTF] morph targets skipped: mesh=" + std::to_string(meshIndex) + " primitive=" +
                    std::to_string(primitiveIndex) + " has " + std::to_string(primitiveAsset.morphTargets.size()) +
                    " targets, the mesh has " + std::to_string(morphTargetCount));
                primitiveAsset.morphTargets.clear();
                continue;
            }
            size_t deltaCount = 0u;
            for (const MorphTargetDeltas& target : primitiveAsset.morphTargets) {
                deltaCount += target.vertexIndices.size();
            }
            asset.importDiagnostics.messages.push_back(
                "[glTF] morph targets imported: mesh=" + std::to_string(meshIndex) +
                " primitive=" + std::to_string(primitiveIndex) + " targets=" + std::to_string(morphTargetCount) +
                " deltas=" + std::to_string(deltaCount));
        }
        GLTF::ReadMeshMorphTargetInfo(meshNode, morphTargetCount, meshAsset);

        if (!meshAsset.primitives.empty()) {
            meshAsset.bounds = BOUNDS::ComputeMeshBounds(meshAsset);
            asset.meshes.push_back(std::move(meshAsset));
        }
    }

    GLTF::ReadAnimations(root, accessors, bufferViews, loadedBuffers, asset);
    GLTF::ReadVrmExpressions(root, asset);
    GLTF::ReadVrmSpringBones(root, asset);
    CollectVendorExtensions(root, asset);
    // glTF は蒙皮網格の節点の変換を無視する（関節 × 逆バインドで模型空間）。描画は表面の節点も掛けるので焼いて単位にする。
    BakeSkinnedMeshNodes(asset);
    BOUNDS::EnsureModelBounds(asset);
    return !asset.meshes.empty();
}

} // namespace HIKARI::ASSETS::MODELS
