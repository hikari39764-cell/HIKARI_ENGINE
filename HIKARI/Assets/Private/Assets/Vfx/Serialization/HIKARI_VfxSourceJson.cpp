#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJson.h"

#include <algorithm>
#include <exception>
#include <iterator>
#include <unordered_map>
#include <utility>

#include <json.hpp>

#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJsonInternal.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"

namespace HIKARI::VFX::SERIALIZATION {
namespace {
using Json = nlohmann::json;

bool ParseRoot(const Json& root, VfxAssetData& outAsset, std::string& outError, bool validate) {
    try {
        VfxAssetData parsed{};
        if (!INTERNAL::ReadVfxSourceDocument(root, parsed, outError, validate)) {
            return false;
        }
        outAsset = std::move(parsed);
        return true;
    } catch (const std::exception& exception) {
        outError = "failed to read VFX source JSON: " + std::string(exception.what());
        return false;
    }
}

bool ParseText(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError, bool validate) {
    const Json root = Json::parse(jsonText.begin(), jsonText.end(), nullptr, false);
    if (root.is_discarded()) {
        outError = "failed to parse VFX source JSON";
        return false;
    }
    return ParseRoot(root, outAsset, outError, validate);
}

bool LoadFile(const std::filesystem::path& path, VfxAssetData& outAsset, std::string& outError) {
    Json root{};
    if (!::HIKARI::SERIALIZATION::JSON::ReadJsonFile(path, root, &outError)) {
        return false;
    }
    return ParseRoot(root, outAsset, outError, true);
}

// 入力と書き直した JSON を並べて、入力にだけある欄を集める。オブジェクトは同名の欄で、配列は要素が全部 id を持つなら
// id で（書き出しは層・キーなどを並べ替えるため）、そうでなければ同じ長さの時だけ添字で対応づける。型が違う所
// （例：Vec3 を {x,y,z} で書いた流体の欄）は形式の違いなので降りない。
void CollectUnknownFields(const Json& source, const Json& written, const std::string& path,
                          const std::string& subjectId, std::vector<VfxUnknownSourceField>& outFields) {
    if (source.is_object() && written.is_object()) {
        std::string ownSubject = subjectId;
        if (const auto id = source.find("id"); id != source.end() && id->is_string())
            ownSubject = id->get<std::string>();
        for (auto field = source.begin(); field != source.end(); ++field) {
            const std::string fieldPath = path.empty() ? field.key() : path + "." + field.key();
            const auto counterpart = written.find(field.key());
            if (counterpart == written.end()) {
                outFields.push_back({fieldPath, ownSubject,
                                     "'" + field.key() + "' is not a field of this .hvfx object, so it was ignored (" +
                                         fieldPath + "); check the spelling against vfx.capabilities format.fields"});
                continue;
            }
            CollectUnknownFields(*field, *counterpart, fieldPath, ownSubject, outFields);
        }
        return;
    }
    if (!source.is_array() || !written.is_array())
        return;
    const auto hasId = [](const Json& element) {
        const auto id = element.is_object() ? element.find("id") : element.end();
        return element.is_object() && id != element.end() && id->is_string();
    };
    const bool byId =
        std::all_of(source.begin(), source.end(), hasId) && std::all_of(written.begin(), written.end(), hasId);
    std::unordered_map<std::string, const Json*> writtenById{};
    if (byId)
        for (const Json& element : written)
            writtenById.emplace(element["id"].get<std::string>(), &element);
    for (size_t index = 0; index < source.size(); ++index) {
        const Json* counterpart = nullptr;
        if (byId) {
            const auto found = writtenById.find(source[index]["id"].get<std::string>());
            counterpart = found == writtenById.end() ? nullptr : found->second;
        } else if (source.size() == written.size()) {
            counterpart = &written[index];
        }
        if (counterpart != nullptr)
            CollectUnknownFields(source[index], *counterpart, path + "[" + std::to_string(index) + "]", subjectId,
                                 outFields);
    }
}

constexpr const char* kRemoveKey = "__remove";

// パッチの emitters を層ごとに当てる。patchLayers の各要素は id を持つ層オブジェクト。
bool MergeLayerPatches(Json& emitters, const Json& patchLayers, std::string& outError) {
    if (!patchLayers.is_array()) {
        outError = "patch.emitters must be an array of layer objects, each with the id of the layer to change";
        return false;
    }
    for (size_t index = 0; index < patchLayers.size(); ++index) {
        const std::string where = "patch.emitters[" + std::to_string(index) + "]";
        Json layerPatch = patchLayers[index];
        const auto id = layerPatch.is_object() ? layerPatch.find("id") : layerPatch.end();
        if (!layerPatch.is_object() || id == layerPatch.end() || !id->is_string() || id->get<std::string>().empty()) {
            outError = where + " must be an object with a non-empty string id";
            return false;
        }
        const std::string layerId = id->get<std::string>();
        bool remove = false;
        if (const auto marker = layerPatch.find(kRemoveKey); marker != layerPatch.end()) {
            if (!marker->is_boolean()) {
                outError = where + "." + kRemoveKey + " must be true or false";
                return false;
            }
            remove = marker->get<bool>();
            layerPatch.erase(marker);
        }
        const auto existing = std::find_if(emitters.begin(), emitters.end(), [&layerId](const Json& layer) {
            const auto found = layer.is_object() ? layer.find("id") : layer.end();
            return layer.is_object() && found != layer.end() && found->is_string() &&
                   found->get<std::string>() == layerId;
        });
        if (remove) {
            if (existing == emitters.end()) {
                outError = where + ": layer '" + layerId + "' does not exist, so it cannot be removed";
                return false;
            }
            emitters.erase(existing);
        } else if (existing != emitters.end()) {
            existing->merge_patch(layerPatch);
        } else {
            // 新しい層。RFC 7386 のとおり、空のオブジェクトへ重ねて null の欄を落とす。
            Json layer = Json::object();
            layer.merge_patch(layerPatch);
            emitters.push_back(std::move(layer));
        }
    }
    return true;
}
} // namespace

bool ParseVfxSourceJson(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError) {
    return ParseText(jsonText, outAsset, outError, true);
}

bool ParseVfxSourceJsonUnvalidated(std::string_view jsonText, VfxAssetData& outAsset, std::string& outError) {
    return ParseText(jsonText, outAsset, outError, false);
}

bool ParseVfxSourceJsonUnvalidated(const nlohmann::json& root, VfxAssetData& outAsset, std::string& outError) {
    return ParseRoot(root, outAsset, outError, false);
}

nlohmann::json MakeVfxSourceJson(const VfxAssetData& asset) { return INTERNAL::WriteVfxSourceDocument(asset); }

std::string ExtractVfxSourceFieldPath(std::string_view readerError) {
    const size_t colon = readerError.find(": ");
    if (colon == std::string_view::npos)
        return {};
    const size_t start = colon + 2;
    const size_t end = readerError.find(' ', start);
    const std::string candidate(readerError.substr(start, end == std::string_view::npos ? end : end - start));
    static constexpr std::string_view kRootFields[]{"version", "name", "durationSeconds", "loop", "inputs", "emitters"};
    const bool pathLike = candidate.find_first_of(".[") != std::string::npos ||
                          std::find(std::begin(kRootFields), std::end(kRootFields), candidate) != std::end(kRootFields);
    return pathLike ? candidate : std::string{};
}

std::vector<VfxUnknownSourceField> FindUnknownVfxSourceFields(const nlohmann::json& source,
                                                              const VfxAssetData& parsed) {
    std::vector<VfxUnknownSourceField> fields{};
    CollectUnknownFields(source, INTERNAL::WriteVfxSourceDocument(parsed), {}, {}, fields);
    return fields;
}

bool ApplyVfxSourcePatch(nlohmann::json& document, const nlohmann::json& patch, std::string& outError) {
    if (!document.is_object() || !patch.is_object()) {
        outError = "the document and the patch must both be JSON objects";
        return false;
    }
    Json standardPatch = patch;
    Json patchLayers{};
    const bool hasLayers = standardPatch.contains("emitters");
    if (hasLayers) {
        patchLayers = std::move(standardPatch["emitters"]);
        standardPatch.erase("emitters");
    }
    Json merged = document;
    merged.merge_patch(standardPatch);
    if (hasLayers) {
        const auto emitters = merged.find("emitters");
        if (emitters == merged.end() || !emitters->is_array()) {
            outError = "the document has no emitters array to merge the layer patches into";
            return false;
        }
        if (!MergeLayerPatches(*emitters, patchLayers, outError))
            return false;
    }
    document = std::move(merged);
    outError.clear();
    return true;
}

bool SerializeVfxSourceJson(const VfxAssetData& asset, std::string& outJsonText, std::string& outError) {
    if (!INTERNAL::ValidateVfxSourceAsset(asset, outError)) {
        return false;
    }
    try {
        outJsonText = INTERNAL::WriteVfxSourceDocument(asset).dump(2) + '\n';
        outError.clear();
        return true;
    } catch (const std::exception& exception) {
        outError = "failed to serialize VFX source JSON: " + std::string(exception.what());
        return false;
    }
}

bool LoadVfxSourceJson(const std::filesystem::path& path, VfxAssetData& outAsset, std::string& outError) {
    return LoadFile(path, outAsset, outError);
}

bool SaveVfxSourceJson(const std::filesystem::path& path, const VfxAssetData& asset, std::string& outError) {
    if (!INTERNAL::ValidateVfxSourceAsset(asset, outError)) {
        return false;
    }
    return ::HIKARI::SERIALIZATION::JSON::WriteJsonFile(path, INTERNAL::WriteVfxSourceDocument(asset), &outError);
}

} // namespace HIKARI::VFX::SERIALIZATION
