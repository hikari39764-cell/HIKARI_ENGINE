#include "Assets/Models/Loading/Gltf/HIKARI_GltfMaterialReader.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_ModelAssetLookup.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"
#include "Assets/Models/Loading/Gltf/HIKARI_GltfAccessorReader.h"
#include "Assets/Models/Loading/HIKARI_ModelSourcePath.h"

namespace HIKARI::ASSETS::MODELS::GLTF {

using nlohmann::json;

namespace {

constexpr uint32_t kNoSourceMaterial = UINT32_MAX;

size_t CountTrianglePrimitivesWithoutMaterial(const json& root) {
    size_t count = 0u;
    if (!root.contains("meshes") || !root["meshes"].is_array()) {
        return count;
    }
    for (const json& mesh : root["meshes"]) {
        if (!mesh.contains("primitives") || !mesh["primitives"].is_array()) {
            continue;
        }
        for (const json& primitive : mesh["primitives"]) {
            if (primitive.value("mode", 4) == 4 &&
                PrimitiveMaterialIndex(root, primitive, kNoSourceMaterial) == kNoSourceMaterial) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

uint32_t PrimitiveMaterialIndex(const json& root, const json& primitive, uint32_t defaultMaterialIndex) {
    if (!primitive.contains("material") || !primitive["material"].is_number_integer()) {
        return defaultMaterialIndex;
    }
    const int64_t index = primitive["material"].get<int64_t>();
    const size_t materialCount =
        root.contains("materials") && root["materials"].is_array() ? root["materials"].size() : 0u;
    return index >= 0 && static_cast<uint64_t>(index) < materialCount ? static_cast<uint32_t>(index)
                                                                      : defaultMaterialIndex;
}

uint32_t ReadMaterials(const std::filesystem::path& gltfPath, const nlohmann::json& root,
                       const std::vector<std::vector<uint8_t>>& buffers, ModelAsset& asset) {
    MaterialSlotIdBuilder slotIds(MaterialSlotImporterSemantic::Gltf);
    size_t unnamedMaterialCount = 0u;

    if (root.contains("images") && root["images"].is_array()) {
        const json emptyViews = json::array();
        const json& bufferViews = root.contains("bufferViews") ? root["bufferViews"] : emptyViews;
        for (const auto& img : root["images"]) {
            TextureAsset3D tex{};
            EmbeddedTextureSource embedded{};
            tex.name = img.value("name", "");
            const std::string uri = img.value("uri", "");
            if (img.contains("bufferView") || uri.rfind("data:", 0) == 0) {
                const bool read =
                    img.contains("bufferView")
                        ? ReadBufferViewBytes(bufferViews, buffers, img.value("bufferView", -1), embedded.bytes)
                        : DecodeDataUri(uri, embedded.bytes);
                if (read) {
                    embedded.mimeType = img.value("mimeType", "");
                } else {
                    ++asset.importDiagnostics.unsupportedFeatureCount;
                    asset.importDiagnostics.messages.push_back("[glTF] embedded image could not be read: " + tex.name);
                }
            } else if (!uri.empty()) {
                tex.sourcePath = NormalizeModelSourcePath(gltfPath.parent_path() / uri);
            }
            asset.textures.push_back(std::move(tex));
            asset.embeddedTextureSources.push_back(std::move(embedded));
        }
    }

    if (root.contains("materials") && root["materials"].is_array()) {
        auto readTextureSlot = [&](const json& textureInfo, TextureSlot& slot) {
            const int textureIndex = textureInfo.value("index", -1);
            if (textureIndex >= 0 && root.contains("textures") && root["textures"].is_array() &&
                textureIndex < static_cast<int>(root["textures"].size())) {
                const int imageIndex = root["textures"][static_cast<size_t>(textureIndex)].value("source", -1);
                slot.textureIndex = imageIndex;
            }
            slot.texCoord = std::clamp(textureInfo.value("texCoord", 0), 0, 1);
            if (textureInfo.contains("extensions") && textureInfo["extensions"].is_object() &&
                textureInfo["extensions"].contains("KHR_texture_transform") &&
                textureInfo["extensions"]["KHR_texture_transform"].is_object()) {
                const json& transform = textureInfo["extensions"]["KHR_texture_transform"];
                if (transform.contains("scale") && transform["scale"].is_array() && transform["scale"].size() >= 2) {
                    slot.uvScale = {transform["scale"][0].get<float>(), transform["scale"][1].get<float>()};
                }
                if (transform.contains("offset") && transform["offset"].is_array() && transform["offset"].size() >= 2) {
                    slot.uvOffset = {transform["offset"][0].get<float>(), transform["offset"][1].get<float>()};
                }
                slot.uvRotation = transform.value("rotation", slot.uvRotation);
                if (transform.contains("texCoord") && transform["texCoord"].is_number_integer()) {
                    slot.texCoord = std::clamp(transform["texCoord"].get<int>(), 0, 1);
                }
            }
        };

        for (const auto& matNode : root["materials"]) {
            MaterialAsset mat{};
            mat.name = matNode.value("name", "");
            if (mat.name.empty()) {
                ++unnamedMaterialCount;
            }
            mat.slotId = slotIds.Next(mat.name);
            // glTF の metallicFactor の既定値は 1（Blender の書き出しは 1 のとき省く）。
            mat.metallicFactor = 1.0f;
            if (matNode.contains("pbrMetallicRoughness")) {
                const json& pbr = matNode["pbrMetallicRoughness"];
                if (pbr.contains("baseColorFactor") && pbr["baseColorFactor"].is_array() &&
                    pbr["baseColorFactor"].size() >= 4) {
                    mat.baseColorFactor = {
                        pbr["baseColorFactor"][0].get<float>(), pbr["baseColorFactor"][1].get<float>(),
                        pbr["baseColorFactor"][2].get<float>(), pbr["baseColorFactor"][3].get<float>()};
                }
                if (pbr.contains("baseColorTexture") && pbr["baseColorTexture"].is_object()) {
                    readTextureSlot(pbr["baseColorTexture"], mat.baseColorTexture);
                }
                mat.metallicFactor = pbr.value("metallicFactor", mat.metallicFactor);
                mat.roughnessFactor = pbr.value("roughnessFactor", mat.roughnessFactor);
                if (pbr.contains("metallicRoughnessTexture") && pbr["metallicRoughnessTexture"].is_object()) {
                    readTextureSlot(pbr["metallicRoughnessTexture"], mat.metallicRoughnessTexture);
                }
            }
            if (matNode.contains("normalTexture") && matNode["normalTexture"].is_object()) {
                readTextureSlot(matNode["normalTexture"], mat.normalTexture);
                mat.normalTexture.scale = matNode["normalTexture"].value("scale", mat.normalTexture.scale);
            }
            if (matNode.contains("occlusionTexture") && matNode["occlusionTexture"].is_object()) {
                readTextureSlot(matNode["occlusionTexture"], mat.occlusionTexture);
                mat.occlusionTexture.strength =
                    matNode["occlusionTexture"].value("strength", mat.occlusionTexture.strength);
            }
            if (matNode.contains("emissiveFactor") && matNode["emissiveFactor"].is_array() &&
                matNode["emissiveFactor"].size() >= 3) {
                mat.emissiveFactor = {matNode["emissiveFactor"][0].get<float>(),
                                      matNode["emissiveFactor"][1].get<float>(),
                                      matNode["emissiveFactor"][2].get<float>()};
            }
            if (matNode.contains("emissiveTexture") && matNode["emissiveTexture"].is_object()) {
                readTextureSlot(matNode["emissiveTexture"], mat.emissiveTexture);
            }

            const std::string alphaMode = matNode.value("alphaMode", "OPAQUE");
            if (alphaMode == "MASK") {
                mat.alphaMode = AlphaMode::Mask;
                mat.featureBits |= MATERIAL_FEATURES::AlphaMask;
            } else if (alphaMode == "BLEND") {
                mat.alphaMode = AlphaMode::Blend;
            } else {
                mat.alphaMode = AlphaMode::Opaque;
            }
            mat.alphaCutoff = matNode.value("alphaCutoff", mat.alphaCutoff);
            const bool importedDoubleSided = matNode.value("doubleSided", false);
            const TextureAsset3D* baseColorTexture = FindModelTexture(asset, mat.baseColorTexture);
            const std::string_view baseColorTextureName =
                baseColorTexture != nullptr ? std::string_view(baseColorTexture->name) : std::string_view{};
            const std::string_view baseColorTexturePath =
                baseColorTexture != nullptr ? std::string_view(baseColorTexture->sourcePath) : std::string_view{};
            if (MATERIAL_POLICY::HasThinTransparentCue(mat.name) ||
                MATERIAL_POLICY::HasThinTransparentCue(baseColorTextureName) ||
                MATERIAL_POLICY::HasThinTransparentCue(baseColorTexturePath)) {
                mat.featureBits |= MATERIAL_FEATURES::ThinTransparentSurface;
            }
            // Opaque の doubleSided は cluster の背面 cone culling を殺しやすい。
            // MaterialAsset には元の意図を保持し、実行時の有効化は MATERIAL_POLICY に任せる。
            mat.doubleSided = importedDoubleSided;

            if (matNode.contains("extensions") && matNode["extensions"].is_object()) {
                const json& extensions = matNode["extensions"];
                if (extensions.contains("KHR_materials_unlit")) {
                    mat.featureBits |= MATERIAL_FEATURES::Unlit;
                }
                if (extensions.contains("KHR_materials_emissive_strength") &&
                    extensions["KHR_materials_emissive_strength"].is_object()) {
                    mat.emissiveStrength =
                        extensions["KHR_materials_emissive_strength"].value("emissiveStrength", mat.emissiveStrength);
                }
                if (extensions.contains("KHR_materials_specular") && extensions["KHR_materials_specular"].is_object()) {
                    const json& specular = extensions["KHR_materials_specular"];
                    mat.specularFactor = specular.value("specularFactor", mat.specularFactor);
                    if (specular.contains("specularTexture") && specular["specularTexture"].is_object()) {
                        readTextureSlot(specular["specularTexture"], mat.specularTexture);
                    }
                    if (specular.contains("specularColorFactor") && specular["specularColorFactor"].is_array() &&
                        specular["specularColorFactor"].size() >= 3) {
                        mat.specularColorFactor = {specular["specularColorFactor"][0].get<float>(),
                                                   specular["specularColorFactor"][1].get<float>(),
                                                   specular["specularColorFactor"][2].get<float>()};
                    }
                    if (specular.contains("specularColorTexture") && specular["specularColorTexture"].is_object()) {
                        readTextureSlot(specular["specularColorTexture"], mat.specularColorTexture);
                    }
                }
                for (auto it = extensions.begin(); it != extensions.end(); ++it) {
                    // 厂商の拡張（VRMC_materials_mtoon など）は原文が残り、モジュールの取り込み処理器が扱う。
                    const bool vendor = !it.key().starts_with("KHR_") && !it.key().starts_with("EXT_");
                    if (it.key() == "KHR_materials_unlit" || it.key() == "KHR_materials_emissive_strength" ||
                        it.key() == "KHR_materials_specular" || vendor) {
                        continue;
                    }
                    ++asset.importDiagnostics.unsupportedFeatureCount;
                    asset.importDiagnostics.unsupportedExtensions.push_back(it.key());
                    asset.importDiagnostics.messages.push_back("[glTF] unsupported material extension: " + it.key());
                }
            }

            const bool hasEmissiveFactor = std::abs(mat.emissiveFactor.x) > 1e-6f ||
                                           std::abs(mat.emissiveFactor.y) > 1e-6f ||
                                           std::abs(mat.emissiveFactor.z) > 1e-6f;
            if (hasEmissiveFactor || mat.emissiveTexture.textureIndex >= 0) {
                mat.featureBits |= MATERIAL_FEATURES::Emissive;
            }
            asset.materials.push_back(std::move(mat));
        }
    }
    if (unnamedMaterialCount > 0u) {
        asset.importDiagnostics.messages.push_back(
            "[MaterialSlot] glTF materials without source names use the unnamed-material duplicate ordinal. count=" +
            std::to_string(unnamedMaterialCount));
    }
    const size_t primitivesWithoutMaterial = CountTrianglePrimitivesWithoutMaterial(root);
    if (!asset.materials.empty() && primitivesWithoutMaterial == 0u) {
        return 0u; // 既定材質を使う primitive は無い。
    }
    // 材質の割り当て忘れを示す既定材質。glTF 仕様の既定材質は白の metallic 1 だが、Blender（Cycles）が材質の無い物に
    // 使う 0.8 の灰色の非金属にそろえる（同じ glTF を Cycles で描いた参照と比べられる）。
    MaterialAsset fallback{};
    fallback.name = "DefaultGltfMaterial";
    fallback.baseColorFactor = {0.8f, 0.8f, 0.8f, 1.0f};
    fallback.slotId = slotIds.Next(fallback.name);
    asset.materials.push_back(std::move(fallback));
    if (primitivesWithoutMaterial > 0u) {
        asset.importDiagnostics.messages.push_back("[glTF] primitives without a material use DefaultGltfMaterial. "
                                                   "count=" +
                                                   std::to_string(primitivesWithoutMaterial));
    }
    return static_cast<uint32_t>(asset.materials.size() - 1u);
}

} // namespace HIKARI::ASSETS::MODELS::GLTF
