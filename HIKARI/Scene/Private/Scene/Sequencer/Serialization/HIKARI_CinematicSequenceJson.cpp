#include "Scene/Sequencer/Serialization/HIKARI_ShotPresentationJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_PresentationCueJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_SequenceEventJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_SequenceTextJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_ObjectTrackJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_AnimationTrackJson.h"
#include "Scene/Sequencer/Serialization/HIKARI_CinematicSequenceJson.h"

#include <string>
#include <utility>

#include <stdexcept>

namespace HIKARI {

namespace {
using nlohmann::json;

const char* ToString(SEQUENCER::CameraCutTransitionMode mode) noexcept {
    return mode == SEQUENCER::CameraCutTransitionMode::EaseInOut ? "easeInOut" : "cut";
}

SEQUENCER::CameraCutTransitionMode CameraTransitionModeFromString(const std::string& value) noexcept {
    return value == "easeInOut" || value == "blend" ? SEQUENCER::CameraCutTransitionMode::EaseInOut
                                                    : SEQUENCER::CameraCutTransitionMode::Cut;
}

void DeserializeBindings(const json& sequenceNode, SEQUENCER::SequenceBindingTable& bindings) {
    const auto bindingsIt = sequenceNode.find("bindings");
    if (bindingsIt == sequenceNode.end() || !bindingsIt->is_array()) {
        return;
    }

    for (const json& bindingNode : *bindingsIt) {
        if (!bindingNode.is_object()) {
            continue;
        }
        SEQUENCER::SequenceBinding binding{};
        if (const auto idIt = bindingNode.find("id"); idIt != bindingNode.end() && idIt->is_number_unsigned()) {
            binding.id.value = idIt->get<uint64_t>();
        }
        if (const auto nameIt = bindingNode.find("name"); nameIt != bindingNode.end() && nameIt->is_string()) {
            binding.name = nameIt->get<std::string>();
        }
        const std::string targetKind = bindingNode.value("targetKind", std::string{"sceneObject"});
        if (targetKind == "slot") {
            binding.targetKind = SEQUENCER::SequenceBindingTargetKind::Slot;
            binding.slotName = bindingNode.value("slotName", binding.name);
        }
        if (const auto objectIt = bindingNode.find("sceneObjectId");
            objectIt != bindingNode.end() && objectIt->is_number_unsigned()) {
            binding.sceneObjectId.value = objectIt->get<uint64_t>();
        }
        binding.required = bindingNode.value("required", true);
        bindings.push_back(std::move(binding));
    }
    SEQUENCER::NormalizeSequenceBindings(bindings);
}

SEQUENCER::CameraCutClip DeserializeCameraCutClip(const json& clipNode) {
    SEQUENCER::CameraCutClip clip{};
    if (const auto idIt = clipNode.find("id"); idIt != clipNode.end() && idIt->is_number_unsigned()) {
        clip.id = idIt->get<uint64_t>();
    }
    if (const auto bindingIt = clipNode.find("cameraBindingId");
        bindingIt != clipNode.end() && bindingIt->is_number_unsigned()) {
        clip.cameraBindingId.value = bindingIt->get<uint64_t>();
    }
    if (const auto startIt = clipNode.find("startTimeSeconds"); startIt != clipNode.end() && startIt->is_number()) {
        clip.startTimeSeconds = startIt->get<float>();
    }
    if (const auto durationIt = clipNode.find("durationSeconds");
        durationIt != clipNode.end() && durationIt->is_number()) {
        clip.durationSeconds = durationIt->get<float>();
    }
    if (const auto transitionIt = clipNode.find("transition");
        transitionIt != clipNode.end() && transitionIt->is_object()) {
        if (const auto modeIt = transitionIt->find("mode"); modeIt != transitionIt->end() && modeIt->is_string()) {
            clip.transition.mode = CameraTransitionModeFromString(modeIt->get<std::string>());
        }
        if (const auto durationIt = transitionIt->find("durationSeconds");
            durationIt != transitionIt->end() && durationIt->is_number()) {
            clip.transition.durationSeconds = durationIt->get<float>();
        }
    }
    clip.sourceOffsetSeconds = clipNode.value("sourceOffsetSeconds", 0.0f);
    clip.camera = SEQUENCER::ReadShotCamera(clipNode.value("camera", json{}));
    clip.effects = SEQUENCER::ReadScreenEffects(clipNode.value("effects", json{}));
    return clip;
}

void DeserializeCameraCutTrack(const json& sequenceNode, CinematicSequence& sequence) {
    const auto tracksIt = sequenceNode.find("tracks");
    if (tracksIt == sequenceNode.end() || !tracksIt->is_array()) {
        return;
    }
    for (const json& trackNode : *tracksIt) {
        if (!trackNode.is_object() || trackNode.value("type", std::string{}) != "cameraCut") {
            continue;
        }
        if (const auto idIt = trackNode.find("id"); idIt != trackNode.end() && idIt->is_number_unsigned()) {
            sequence.cameraCutTrack.id.value = idIt->get<uint64_t>();
        }
        sequence.cameraCutTrack.enabled = trackNode.value("enabled", true);
        const auto clipsIt = trackNode.find("clips");
        if (clipsIt != trackNode.end() && clipsIt->is_array()) {
            for (const json& clipNode : *clipsIt) {
                if (clipNode.is_object()) {
                    sequence.cameraCutTrack.clips.push_back(DeserializeCameraCutClip(clipNode));
                }
            }
        }
        return;
    }
}

CinematicSequence DeserializeSequence(const json& sequenceNode, CinematicSequenceId fallbackId,
                                      std::string fallbackName) {
    CinematicSequence sequence{};
    sequence.id = fallbackId;
    sequence.name = std::move(fallbackName);
    if (const auto idIt = sequenceNode.find("id"); idIt != sequenceNode.end() && idIt->is_number_unsigned()) {
        sequence.id.value = idIt->get<uint64_t>();
    }
    if (const auto nameIt = sequenceNode.find("name"); nameIt != sequenceNode.end() && nameIt->is_string()) {
        sequence.name = nameIt->get<std::string>();
    }
    if (const auto durationIt = sequenceNode.find("durationSeconds");
        durationIt != sequenceNode.end() && durationIt->is_number()) {
        sequence.durationSeconds = durationIt->get<float>();
    }

    DeserializeBindings(sequenceNode, sequence.bindings);
    DeserializeCameraCutTrack(sequenceNode, sequence);
    // 現行形式だけを読む。旧全体時間トラックを黙って捨てて成功しない。
    for (const auto& track : sequenceNode.value("tracks", json::array()))
        if (track.value("type", "") == "cameraTransform" || track.value("type", "") == "cameraLens")
            throw std::runtime_error("Camera animation must belong to its shot (Sequence v5).");
    SEQUENCER::ReadPresentationCueJson(sequenceNode, sequence.presentationCueTrack);
    SEQUENCER::ReadSequenceEventJson(sequenceNode, sequence.eventTrack);
    SEQUENCER::ReadSequenceTextJson(sequenceNode, sequence.textTrack);
    SEQUENCER::ReadObjectTrackJson(sequenceNode, sequence.objectTracks);
    SEQUENCER::ReadAnimationTrackJson(sequenceNode, sequence.bindings, sequence.animationTracks);
    SEQUENCER::ReadSequenceSpeedJson(sequenceNode, sequence.speedTrack);
    sequence.screenEffects = SEQUENCER::ReadScreenEffects(sequenceNode.value("screenEffects", json{}));
    NormalizeCinematicSequence(sequence);
    return sequence;
}

json SerializeBinding(const SEQUENCER::SequenceBinding& binding) {
    json output = {
        {"id", binding.id.value},
        {"name", binding.name},
        {"required", binding.required},
        {"targetKind", binding.targetKind == SEQUENCER::SequenceBindingTargetKind::Slot ? "slot" : "sceneObject"}};
    if (binding.targetKind == SEQUENCER::SequenceBindingTargetKind::Slot) {
        output["slotName"] = binding.slotName;
    } else {
        output["sceneObjectId"] = binding.sceneObjectId.value;
    }
    return output;
}

json SerializeCameraCutClip(const SEQUENCER::CameraCutClip& clip) {
    return {{"id", clip.id},
            {"cameraBindingId", clip.cameraBindingId.value},
            {"camera", SEQUENCER::WriteShotCamera(clip.camera)},
            {"effects", SEQUENCER::WriteScreenEffects(clip.effects)},
            {"startTimeSeconds", clip.startTimeSeconds},
            {"durationSeconds", clip.durationSeconds},
            {"sourceOffsetSeconds", clip.sourceOffsetSeconds},
            {"transition",
             {{"mode", ToString(clip.transition.mode)}, {"durationSeconds", clip.transition.durationSeconds}}}};
}
} // namespace

void DeserializeSceneCinematicsJson(const nlohmann::json& input, SceneCinematicsSettings& settings) {
    if (!input.is_object()) {
        NormalizeSceneCinematicsSettings(settings);
        return;
    }

    settings.sequences.clear();
    if (const auto defaultIt = input.find("defaultSequenceId");
        defaultIt != input.end() && defaultIt->is_number_unsigned()) {
        settings.defaultSequenceId.value = defaultIt->get<uint64_t>();
    }

    const auto sequencesIt = input.find("sequences");
    if (sequencesIt != input.end() && sequencesIt->is_array()) {
        for (const nlohmann::json& sequenceNode : *sequencesIt) {
            if (!sequenceNode.is_object()) {
                continue;
            }
            const CinematicSequenceId fallbackId{static_cast<uint64_t>(settings.sequences.size() + 1)};
            settings.sequences.push_back(
                DeserializeSequence(sequenceNode, fallbackId, "Sequence " + std::to_string(fallbackId.value)));
        }
    }
    NormalizeSceneCinematicsSettings(settings);
}

void SerializeSceneCinematicsJson(const SceneCinematicsSettings& settings, nlohmann::json& output) {
    output = nlohmann::json::object();
    output["defaultSequenceId"] = settings.defaultSequenceId.value;
    output["sequences"] = nlohmann::json::array();
    for (const CinematicSequence& sequence : settings.sequences) {
        nlohmann::json sequenceNode = {{"id", sequence.id.value},
                                       {"name", sequence.name},
                                       {"durationSeconds", sequence.durationSeconds},
                                       {"bindings", nlohmann::json::array()},
                                       {"tracks", nlohmann::json::array()}};
        for (const SEQUENCER::SequenceBinding& binding : sequence.bindings) {
            sequenceNode["bindings"].push_back(SerializeBinding(binding));
        }

        nlohmann::json cameraTrackNode = {{"id", sequence.cameraCutTrack.id.value},
                                          {"type", "cameraCut"},
                                          {"enabled", sequence.cameraCutTrack.enabled},
                                          {"clips", nlohmann::json::array()}};
        for (const SEQUENCER::CameraCutClip& clip : sequence.cameraCutTrack.clips) {
            cameraTrackNode["clips"].push_back(SerializeCameraCutClip(clip));
        }
        sequenceNode["tracks"].push_back(std::move(cameraTrackNode));
        SEQUENCER::WritePresentationCueJson(sequence.presentationCueTrack, sequenceNode["tracks"]);
        SEQUENCER::WriteSequenceEventJson(sequence.eventTrack, sequenceNode["tracks"]);
        SEQUENCER::WriteSequenceTextJson(sequence.textTrack, sequenceNode["tracks"]);
        SEQUENCER::WriteObjectTrackJson(sequence.objectTracks, sequenceNode["tracks"]);
        // 动画轨と变速は使っている時だけ書く（使っていない演出の文件は今までと同じ内容になる）。
        SEQUENCER::WriteAnimationTrackJson(sequence.animationTracks, sequenceNode["tracks"]);
        sequenceNode["screenEffects"] = SEQUENCER::WriteScreenEffects(sequence.screenEffects);
        SEQUENCER::WriteSequenceSpeedJson(sequence.speedTrack, sequenceNode);
        output["sequences"].push_back(std::move(sequenceNode));
    }
}

void DeserializeCinematicSequenceJson(const nlohmann::json& input, CinematicSequence& sequence) {
    sequence = DeserializeSequence(input, CinematicSequenceId{1}, "Sequence");
}

void SerializeCinematicSequenceJson(const CinematicSequence& sequence, nlohmann::json& output) {
    SceneCinematicsSettings settings{};
    settings.sequences = {sequence};
    settings.defaultSequenceId = sequence.id.IsValid() ? sequence.id : CinematicSequenceId{1};
    nlohmann::json wrapper{};
    SerializeSceneCinematicsJson(settings, wrapper);
    if (wrapper.contains("sequences") && wrapper["sequences"].is_array() && !wrapper["sequences"].empty()) {
        output = std::move(wrapper["sequences"][0]);
    } else {
        output = nlohmann::json::object();
    }
}

nlohmann::json DescribeCinematicSequenceFormat() {
    // 既定の演出（镜头 1 つ）を書き出し器に通したものが、編集できる欄の見本。欄名と既定値は書き出し器が唯一の事実。
    CinematicSequence sequence{};
    sequence.cameraCutTrack.clips.emplace_back();
    sequence.cameraCutTrack.clips.back().camera.useScenePose = false;
    json written{};
    SerializeCinematicSequenceJson(sequence, written);
    json format = json::object();
    format["schema"] = "hikari.sequence.format";
    format["sequence"] = std::move(written);
    format["curveKey"] = "[seconds,value,inSlope,outSlope,interpolation,optionalShape]";
    format["timeUnit"] = "seconds";
    format["rotationUnit"] = "degrees";
    format["presentationCue"] = SEQUENCER::DescribePresentationCueFormat();
    format["animationTrack"] = SEQUENCER::DescribeAnimationTrackFormat();
    format["speed"] = SEQUENCER::DescribeSequenceSpeedFormat();
    format["cameraKeys"] =
        "A cameraCut clip's camera.keys are the keys a person edits in the editor: write only the keys the composition "
        "needs (a few per shot) and let interpolation and camera motion effects carry the movement. Do not bake one key "
        "per frame (a shot with hundreds of keys cannot be edited by hand). Already-baked keys are reduced within a "
        "tolerance (default 2 mm / 0.05 deg / 0.05 deg) by cinematics.edit {\"action\":\"reduce_keys\"}.";
    format["tracksOrder"] =
        "Writers emit tracks in this order and cinematics.edit compares supplied tracks by position: cameraCut, "
        "presentationCue, event, text, object (one per bound object), animation (one per bound object).";
    return format;
}

} // namespace HIKARI
