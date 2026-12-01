#include "Scene/Sequencer/Assets/HIKARI_SequenceAsset.h"
#include "Core/Text/HIKARI_OutMessage.h"

#include <utility>

#include <json.hpp>

#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Scene/Sequencer/Serialization/HIKARI_CinematicSequenceJson.h"

namespace HIKARI {

namespace {} // namespace

std::vector<AssetDependencyDesc> CollectSequenceDependencies(const CinematicSequence& sequence) {
    std::vector<AssetDependencyDesc> result;
    for (const auto& cue : sequence.presentationCueTrack.clips) {
        if (cue.kind == SEQUENCER::PresentationCueKind::Vfx)
            result.push_back({cue.vfxAsset, {}, "Sequence.VfxCue"});
        else
            result.push_back({{}, cue.soundPath, "Sequence.AudioCue"});
    }
    for (const auto& text : sequence.textTrack.clips)
        if (text.style.IsValid())
            result.push_back({text.style, {}, "Sequence.TextStyle"});
    return result;
}

bool LoadSequenceAsset(const std::filesystem::path& path, const AssetGuid& authoritativeGuid, SequenceAsset& outAsset,
                       std::string* outError) {
    nlohmann::json root{};
    std::string ioMessage{};
    if (!SERIALIZATION::JSON::ReadJsonFile(path, root, &ioMessage)) {
        SetMessage(outError, "Unable to read sequence asset: " + ioMessage);
        return false;
    }
    if (!root.is_object()) {
        SetMessage(outError, "Invalid sequence asset JSON");
        return false;
    }
    const uint32_t version = root.value("formatVersion", 0u);
    if (version != SequenceAsset::kFormatVersion) {
        SetMessage(outError, "Unsupported sequence asset version");
        return false;
    }
    const auto sequenceIt = root.find("sequence");
    if (sequenceIt == root.end() || !sequenceIt->is_object()) {
        SetMessage(outError, "Sequence asset has no sequence payload");
        return false;
    }

    SequenceAsset loaded{};
    loaded.guid = authoritativeGuid;
    if (!loaded.guid.IsValid()) {
        loaded.guid.value = root.value("guid", std::string{});
    }
    loaded.displayName = root.value("displayName", path.stem().string());
    try {
        DeserializeCinematicSequenceJson(*sequenceIt, loaded.sequence);
    } catch (const std::exception& error) {
        SetMessage(outError, error.what());
        return false;
    }
    if (loaded.displayName.empty()) {
        loaded.displayName = loaded.sequence.name;
    }
    outAsset = std::move(loaded);
    if (outError != nullptr) {
        outError->clear();
    }
    return true;
}

std::vector<SequenceValidationIssue> ValidateSequenceTracks(const CinematicSequence& sequence) {
    std::vector<SequenceValidationIssue> issues;
    std::string error;
    if (!SEQUENCER::ValidatePresentationCueTrack(sequence.presentationCueTrack, error))
        issues.push_back({"presentationCueTrack", std::move(error)});
    error.clear();
    if (!SEQUENCER::ValidateSequenceEventTrack(sequence.eventTrack, error))
        issues.push_back({"eventTrack", std::move(error)});
    error.clear();
    if (!SEQUENCER::ValidateSequenceTextTrack(sequence.textTrack, error))
        issues.push_back({"textTrack", std::move(error)});
    error.clear();
    if (!SEQUENCER::ValidateAnimationTracks(sequence.animationTracks, sequence.bindings, error))
        issues.push_back({"animationTracks", std::move(error)});
    error.clear();
    if (!SEQUENCER::ValidateSequenceSpeedTrack(sequence.speedTrack, error))
        issues.push_back({"speed", std::move(error)});
    return issues;
}

bool SaveSequenceAsset(const std::filesystem::path& path, const SequenceAsset& asset, std::string* outError) {
    if (const auto issues = ValidateSequenceTracks(asset.sequence); !issues.empty()) {
        SetMessage(outError, issues.front().message);
        return false;
    }
    CinematicSequence normalized = asset.sequence;
    NormalizeCinematicSequence(normalized);
    nlohmann::json sequenceJson{};
    SerializeCinematicSequenceJson(normalized, sequenceJson);
    nlohmann::json root{{"assetType", "Sequence"},
                        {"formatVersion", SequenceAsset::kFormatVersion},
                        {"guid", asset.guid.value},
                        {"displayName", asset.displayName.empty() ? normalized.name : asset.displayName},
                        {"sequence", std::move(sequenceJson)}};

    std::string ioMessage{};
    if (!SERIALIZATION::JSON::WriteJsonFile(path, root, &ioMessage)) {
        SetMessage(outError, "Unable to write sequence asset: " + ioMessage);
        return false;
    }
    if (outError != nullptr) {
        outError->clear();
    }
    return true;
}

} // namespace HIKARI
