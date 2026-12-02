#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Authoring/HIKARI_SequenceCameraEditing.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/Sequencer/Serialization/HIKARI_CinematicSequenceJson.h"
#include <algorithm>
#include <cmath>

namespace HIKARI::EDITOR {
namespace {
enum class EditKind { AppendShot, EditShot, RemoveShot, ScreenEffects, ReplaceSequence, Rename, ReduceKeys };
struct EditDefinition {
    const char* name;
    EditKind kind;
    bool needsId;
    const char* valueType;
};
constexpr EditDefinition edits[]{
    {"append_shot", EditKind::AppendShot, false, "object"},
    {"edit_shot", EditKind::EditShot, true, "object"},
    {"remove_shot", EditKind::RemoveShot, true, nullptr},
    {"set_screen_effects", EditKind::ScreenEffects, false, "array"},
    {"replace_sequence", EditKind::ReplaceSequence, false, "object"},
    {"rename", EditKind::Rename, false, "string"},
    {"reduce_keys", EditKind::ReduceKeys, false, nullptr},
};
// 保存時に消える未知のキーを成功扱いしない。項目名は serializer の出力を正とする。
void ValidateSuppliedStructure(const nlohmann::json& supplied, const nlohmann::json& canonical,
                               const std::string& path) {
    if (supplied.is_object()) {
        for (const auto& [key, value] : supplied.items()) {
            if (!canonical.is_object() || !canonical.contains(key))
                throw std::runtime_error("Unknown or unsupported field: " + path + "." + key +
                                         ". Use cinematics.schema for editable fields.");
            ValidateSuppliedStructure(value, canonical[key], path + "." + key);
        }
    } else if (supplied.is_array()) {
        if (!canonical.is_array() || supplied.size() > canonical.size())
            throw std::runtime_error("Unsupported entries in " + path);
        for (size_t i = 0; i < supplied.size(); ++i)
            ValidateSuppliedStructure(supplied[i], canonical[i], path + "[" + std::to_string(i) + "]");
    }
}

} // namespace
nlohmann::json CinematicsWorkspaceController::AuthoringCommandSchema() {
    using Json = nlohmann::json;
    auto variants = Json::array();
    for (const auto& edit : edits) {
        Json shape{{"type", "object"},
                   {"required", Json::array({"action"})},
                   {"additionalProperties", false},
                   {"properties", {{"action", {{"type", "string"}, {"enum", Json::array({edit.name})}}}}}};
        if (edit.needsId) {
            shape["required"].push_back("id");
            shape["properties"]["id"] = {{"type", "integer"}, {"minimum", 1}};
        }
        if (edit.valueType) {
            shape["required"].push_back("value");
            shape["properties"]["value"] = {{"type", edit.valueType}};
        }
        if (edit.kind == EditKind::ReduceKeys) {
            // 省略した shotId は全镜头。誤差の上限の既定は 2 mm / 0.05° / 0.05°。
            shape["properties"]["shotId"] = {{"type", "integer"}, {"minimum", 1}};
            shape["properties"]["positionToleranceMm"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"default", 2}};
            shape["properties"]["angleToleranceDeg"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"default", 0.05}};
            shape["properties"]["fovToleranceDeg"] = {{"type", "number"}, {"exclusiveMinimum", 0}, {"default", 0.05}};
        }
        variants.push_back(std::move(shape));
    }
    return {{"oneOf", std::move(variants)}};
}
nlohmann::json CinematicsWorkspaceController::DescribeAuthoring(DocumentSceneBase& scene) const {
    const auto& document = sequenceDocumentController_.GetDocument();
    const auto& settings = document.GetSettings(scene.GetSceneDocument().cinematics);
    const auto* sequence = FindCinematicSequence(settings, activeSequenceId_);
    if (!sequence && !settings.sequences.empty())
        sequence = &settings.sequences.front();
    nlohmann::json result;
    if (sequence)
        SerializeCinematicSequenceJson(*sequence, result);
    return result;
}

bool CinematicsWorkspaceController::ExecuteAuthoring(DocumentSceneBase& scene, const nlohmann::json& command,
                                                     std::string& message, nlohmann::json* receipt) {
    auto& document = sequenceDocumentController_.GetDocument();
    if (!document.IsExternalDocument()) {
        message = TEXT::Localize("cine.openForAutomation");
        return false;
    }
    try {
        auto payload = DescribeAuthoring(scene);
        const auto action = command.at("action").get<std::string>();
        const auto definition =
            std::find_if(std::begin(edits), std::end(edits), [&](const auto& edit) { return action == edit.name; });
        if (definition == std::end(edits))
            throw std::runtime_error("Unknown authoring action");
        if (definition->needsId && !command.contains("id"))
            throw std::runtime_error("Missing required parameter: command.id");
        if (definition->valueType && !command.contains("value"))
            throw std::runtime_error("Missing required parameter: command.value");
        const auto kind = definition->kind;
        auto& clips = payload["tracks"][0]["clips"];
        std::string reduceMessage;
        if (kind == EditKind::ReduceKeys) {
            // 镜头の姿勢键を誤差の上限の中で少数にする（编辑器の「精简关键帧」と同じ処理）。綴りの間違いを黙って捨てない。
            for (const auto& item : command.items())
                if (const std::string& name = item.key();
                    name != "action" && name != "shotId" && name != "positionToleranceMm" &&
                    name != "angleToleranceDeg" && name != "fovToleranceDeg")
                    throw std::runtime_error("Unknown field for reduce_keys: " + name +
                                             ". Use shotId, positionToleranceMm, angleToleranceDeg, fovToleranceDeg.");
            CinematicSequence working;
            DeserializeCinematicSequenceJson(payload, working);
            SEQUENCER::ShotKeyTolerance tolerance;
            const auto limit = [&](const char* name, float& value) {
                if (!command.contains(name))
                    return;
                const auto& item = command.at(name);
                if (!item.is_number() || !(item.get<double>() > 0.0))
                    throw std::runtime_error(std::string(name) + " must be a positive number");
                value = item.get<float>();
            };
            limit("positionToleranceMm", tolerance.positionMillimeters);
            limit("angleToleranceDeg", tolerance.angleDegrees);
            limit("fovToleranceDeg", tolerance.fovDegrees);
            std::optional<uint64_t> shotId;
            if (command.contains("shotId"))
                shotId = command.at("shotId").get<uint64_t>();
            const auto reduction = ReduceSequenceShotKeys(working, shotId, tolerance);
            if (!reduction.found)
                throw std::runtime_error("Shot id was not found");
            reduceMessage = DescribeSequenceKeyReduction(reduction);
            if (receipt != nullptr) {
                // float の誤差をそのまま JSON にすると 0.05000000074505806 のような長い数になるので、小数 4 桁に丸める。
                const auto round4 = [](float value) { return std::round(static_cast<double>(value) * 1.0e4) / 1.0e4; };
                nlohmann::json shots = nlohmann::json::array();
                for (const auto& entry : reduction.shots)
                    shots.push_back({{"id", entry.shotId},
                                     {"name", entry.name},
                                     {"keysBefore", entry.reduction.keysBefore},
                                     {"keysAfter", entry.reduction.keysAfter},
                                     {"skipped", SEQUENCER::ToString(entry.reduction.skipped)},
                                     {"maxPositionErrorMm", round4(entry.reduction.error.positionMillimeters)},
                                     {"maxAngleErrorDeg", round4(entry.reduction.error.angleDegrees)},
                                     {"maxFovErrorDeg", round4(entry.reduction.error.fovDegrees)}});
                (*receipt)["reduceKeys"] = {{"keysBefore", reduction.keysBefore},
                                            {"keysAfter", reduction.keysAfter},
                                            {"maxPositionErrorMm", round4(reduction.error.positionMillimeters)},
                                            {"maxAngleErrorDeg", round4(reduction.error.angleDegrees)},
                                            {"maxFovErrorDeg", round4(reduction.error.fovDegrees)},
                                            {"tolerance",
                                             {{"positionToleranceMm", round4(tolerance.positionMillimeters)},
                                              {"angleToleranceDeg", round4(tolerance.angleDegrees)},
                                              {"fovToleranceDeg", round4(tolerance.fovDegrees)}}},
                                            {"shots", std::move(shots)}};
            }
            nlohmann::json reduced;
            SerializeCinematicSequenceJson(working, reduced);
            payload = std::move(reduced);
        } else if (kind == EditKind::AppendShot) {
            auto shot = command.at("value");
            if (!shot.is_object())
                throw std::runtime_error("Shot must be an object");
            uint64_t id = 1;
            for (const auto& s : clips)
                id = (std::max)(id, s.at("id").get<uint64_t>() + 1);
            shot["id"] = id;
            if (!shot.contains("camera"))
                shot["camera"] = nlohmann::json::object();
            if (!shot["camera"].contains("useScenePose"))
                shot["camera"]["useScenePose"] = false;
            clips.push_back(shot);
        } else if (kind == EditKind::EditShot || kind == EditKind::RemoveShot) {
            const auto id = command.at("id").get<uint64_t>();
            auto it = std::find_if(clips.begin(), clips.end(),
                                   [&](const auto& s) { return s.at("id").template get<uint64_t>() == id; });
            if (it == clips.end())
                throw std::runtime_error("Shot id was not found");
            if (kind == EditKind::RemoveShot)
                clips.erase(it);
            else {
                const auto& patch = command.at("value");
                it->merge_patch(patch);
                (*it)["id"] = id;
            }
        } else if (kind == EditKind::ScreenEffects)
            payload["screenEffects"] = command.at("value");
        else if (kind == EditKind::ReplaceSequence)
            payload = command.at("value");
        else if (kind == EditKind::Rename)
            payload["name"] = command.at("value");
        else
            throw std::runtime_error("Unknown authoring action");
        CinematicSequence candidate;
        DeserializeCinematicSequenceJson(payload, candidate);
        std::string error;
        if (!SEQUENCER::ValidatePresentationCueTrack(candidate.presentationCueTrack, error))
            throw std::runtime_error(error);
        nlohmann::json normalized;
        SerializeCinematicSequenceJson(candidate, normalized);
        ValidateSuppliedStructure(payload, normalized, "sequence");
        if (normalized == DescribeAuthoring(scene)) {
            message = reduceMessage.empty() ? "Sequence already has these values; no edit was recorded."
                                            : reduceMessage + TEXT::Localize("cine.reduceNoChange");
            return true;
        }
        auto before = document.GetSettings(scene.GetSceneDocument().cinematics);
        auto& sequence = ActiveSequence(scene);
        sequence = std::move(candidate);
        activeSequenceId_ = sequence.id;
        document.RecordApplied(std::move(before), 0);
        document.SealMerge();
        previewChanged_ = true;
        message = reduceMessage.empty() ? TEXT::Localize("cine.documentUpdated") : reduceMessage;
        return true;
    } catch (const std::exception& error) {
        message = error.what();
        return false;
    }
}
} // namespace HIKARI::EDITOR
