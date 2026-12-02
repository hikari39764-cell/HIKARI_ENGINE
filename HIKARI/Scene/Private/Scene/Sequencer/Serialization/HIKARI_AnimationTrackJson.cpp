#include "Scene/Sequencer/Serialization/HIKARI_AnimationTrackJson.h"

#include <stdexcept>
#include <string>

#include "Scene/Sequencer/HIKARI_SequenceTrack.h"

namespace HIKARI::SEQUENCER {
namespace {
using Json = nlohmann::json;

AnimationTrackClip ReadAnimationClip(const Json& node) {
    if (!node.is_object())
        throw std::runtime_error("Animation clip must be an object");
    AnimationTrackClip clip;
    clip.id = node.at("id").get<uint64_t>();
    clip.clipName = node.at("clipName").get<std::string>();
    clip.startSeconds = node.at("startSeconds").get<float>();
    clip.durationSeconds = node.at("durationSeconds").get<float>();
    clip.clipStartSeconds = node.value("clipStartSeconds", 0.0f);
    clip.playRate = node.value("playRate", 1.0f);
    clip.loop = node.value("loop", false);
    clip.maskRoot = node.value("maskRoot", std::string{});
    clip.weight = node.value("weight", 1.0f);
    clip.blendInSeconds = node.value("blendInSeconds", 0.0f);
    clip.blendOutSeconds = node.value("blendOutSeconds", 0.0f);
    return clip;
}

Json WriteAnimationClip(const AnimationTrackClip& clip) {
    return Json{{"id", clip.id},
                {"clipName", clip.clipName},
                {"startSeconds", clip.startSeconds},
                {"durationSeconds", clip.durationSeconds},
                {"clipStartSeconds", clip.clipStartSeconds},
                {"playRate", clip.playRate},
                {"loop", clip.loop},
                {"maskRoot", clip.maskRoot},
                {"weight", clip.weight},
                {"blendInSeconds", clip.blendInSeconds},
                {"blendOutSeconds", clip.blendOutSeconds}};
}

// 欄の説明表：名前、型、既定（無ければ必須）、範囲。説明は書き手の欄と突き合わせる。
struct FieldDoc {
    const char* name;
    const char* description;
};
constexpr FieldDoc kTrackFieldDocs[]{
    {"type", "Always \"animation\"."},
    {"id", "Unique non-zero id among animation tracks."},
    {"name", "Display name of the row in the timeline."},
    {"enabled", "false skips the track (no layer is set)."},
    {"targetBinding", "Id of an entry in the sequence's bindings array. The bound object needs a ModelComponent and an "
                      "AnimatorComponent. At most one animation track per binding."},
    {"restoreOnStop",
     "true removes the overlay when the sequence stops. false keeps the last pose at runtime (the editor preview "
     "always removes it)."},
    {"clips", "Clips on this track; they must not overlap in time."},
};
constexpr FieldDoc kClipFieldDocs[]{
    {"id", "Unique non-zero id inside the track."},
    {"clipName", "Name of an animation clip of the bound object's model asset (required)."},
    {"startSeconds", "Sequence time where the clip starts (required)."},
    {"durationSeconds", "Length on the sequence timeline (required, > 0)."},
    {"clipStartSeconds", "Seconds into the source animation at startSeconds (>= 0)."},
    {"playRate", "Source seconds per sequence second (0.01..16)."},
    {"loop", "true wraps at the end of the source animation; false holds its last pose."},
    {"maskRoot", "Node where the overlay starts; empty = whole skeleton (the model's root node)."},
    {"weight", "Overlay weight 0..1."},
    {"blendInSeconds", "Linear ramp from 0 to weight at the clip start."},
    {"blendOutSeconds", "Linear ramp from weight to 0 at the clip end (blendIn + blendOut <= durationSeconds)."},
};
constexpr FieldDoc kSegmentFieldDocs[]{
    {"id", "Unique non-zero id among segments."},
    {"startSeconds", "Sequence (asset) time where the segment starts."},
    {"durationSeconds", "Asset-time length (> 0)."},
    {"rate", "Clock rate inside the segment (0.05..8; 0.5 = half speed). Overlapping segments multiply."},
    {"easeInSeconds", "Smoothstep from 1 to rate at the start (0 = jump)."},
    {"easeOutSeconds", "Smoothstep from rate back to 1 at the end (0 = jump)."},
};
constexpr FieldDoc kHoldFieldDocs[]{
    {"id", "Unique non-zero id among holds."},
    {"atSeconds", "Asset time where the clock stops (hit stop)."},
    {"holdSeconds", "Real seconds the clock stays at atSeconds (0 < hold <= 10)."},
};

template <size_t N>
Json DescribeFields(const FieldDoc (&docs)[N], const Json& written) {
    Json fields = Json::object();
    for (const FieldDoc& doc : docs) {
        Json info = Json::object();
        info["description"] = doc.description;
        if (written.contains(doc.name))
            info["default"] = written.at(doc.name);
        fields[doc.name] = std::move(info);
    }
    return fields;
}
} // namespace

void ReadAnimationTrackJson(const Json& sequence, const SequenceBindingTable& bindings,
                            std::vector<AnimationTrack>& out) {
    std::vector<AnimationTrack> candidate;
    if (const auto tracks = sequence.find("tracks"); tracks != sequence.end() && tracks->is_array()) {
        for (const auto& node : *tracks) {
            if (!node.is_object() || node.value("type", std::string{}) != "animation")
                continue;
            AnimationTrack track;
            track.id = node.at("id").get<uint64_t>();
            track.name = node.value("name", std::string("Animation"));
            track.enabled = node.value("enabled", true);
            track.targetBinding.value = node.at("targetBinding").get<uint64_t>();
            track.restoreOnStop = node.value("restoreOnStop", true);
            const auto& clips = node.at("clips");
            if (!clips.is_array() || clips.size() > kMaximumAnimationTrackClips)
                throw std::runtime_error("Invalid animation clip list");
            for (const auto& clipNode : clips)
                track.clips.push_back(ReadAnimationClip(clipNode));
            candidate.push_back(std::move(track));
        }
    }
    NormalizeAnimationTracks(candidate);
    std::string error;
    if (!ValidateAnimationTracks(candidate, bindings, error))
        throw std::runtime_error(error);
    out = std::move(candidate);
}

void WriteAnimationTrackJson(const std::vector<AnimationTrack>& tracks, Json& outTracks) {
    for (const auto& track : tracks) {
        Json node{{"type", "animation"},
                  {"id", track.id},
                  {"name", track.name},
                  {"enabled", track.enabled},
                  {"targetBinding", track.targetBinding.value},
                  {"restoreOnStop", track.restoreOnStop},
                  {"clips", Json::array()}};
        for (const auto& clip : track.clips)
            node["clips"].push_back(WriteAnimationClip(clip));
        outTracks.push_back(std::move(node));
    }
}

void ReadSequenceSpeedJson(const Json& sequence, SequenceSpeedTrack& out) {
    SequenceSpeedTrack candidate;
    if (const auto speed = sequence.find("speed"); speed != sequence.end()) {
        if (!speed->is_object())
            throw std::runtime_error("speed must be an object");
        if (const auto segments = speed->find("segments"); segments != speed->end()) {
            if (!segments->is_array() || segments->size() > kMaximumSequenceSpeedSegments)
                throw std::runtime_error("Invalid speed segment list");
            for (const auto& node : *segments) {
                SequenceSpeedSegment segment;
                segment.id = node.at("id").get<uint64_t>();
                segment.startSeconds = node.at("startSeconds").get<float>();
                segment.durationSeconds = node.at("durationSeconds").get<float>();
                segment.rate = node.at("rate").get<float>();
                segment.easeInSeconds = node.value("easeInSeconds", 0.0f);
                segment.easeOutSeconds = node.value("easeOutSeconds", 0.0f);
                candidate.segments.push_back(segment);
            }
        }
        if (const auto holds = speed->find("holds"); holds != speed->end()) {
            if (!holds->is_array() || holds->size() > kMaximumSequenceSpeedHolds)
                throw std::runtime_error("Invalid speed hold list");
            for (const auto& node : *holds) {
                SequenceSpeedHold hold;
                hold.id = node.at("id").get<uint64_t>();
                hold.atSeconds = node.at("atSeconds").get<float>();
                hold.holdSeconds = node.at("holdSeconds").get<float>();
                candidate.holds.push_back(hold);
            }
        }
    }
    NormalizeSequenceSpeedTrack(candidate);
    std::string error;
    if (!ValidateSequenceSpeedTrack(candidate, error))
        throw std::runtime_error(error);
    out = std::move(candidate);
}

void WriteSequenceSpeedJson(const SequenceSpeedTrack& track, Json& sequence) {
    if (track.Empty())
        return;
    Json speed{{"segments", Json::array()}, {"holds", Json::array()}};
    for (const auto& segment : track.segments)
        speed["segments"].push_back({{"id", segment.id},
                                     {"startSeconds", segment.startSeconds},
                                     {"durationSeconds", segment.durationSeconds},
                                     {"rate", segment.rate},
                                     {"easeInSeconds", segment.easeInSeconds},
                                     {"easeOutSeconds", segment.easeOutSeconds}});
    for (const auto& hold : track.holds)
        speed["holds"].push_back({{"id", hold.id}, {"atSeconds", hold.atSeconds}, {"holdSeconds", hold.holdSeconds}});
    sequence["speed"] = std::move(speed);
}

Json DescribeAnimationTrackFormat() {
    AnimationTrack track;
    track.id = 1u;
    track.name = "Hero";
    track.targetBinding.value = 1u;
    AnimationTrackClip clip;
    clip.id = 1u;
    clip.clipName = "Attack";
    clip.startSeconds = 0.5f;
    clip.durationSeconds = 1.2f;
    clip.blendInSeconds = 0.1f;
    clip.blendOutSeconds = 0.2f;
    track.clips.push_back(clip);
    Json tracks = Json::array();
    WriteAnimationTrackJson({track}, tracks);
    const Json& example = tracks.at(0);

    // 見本を読み手に通す（結び先 1 番がある演出として）。
    SequenceBindingTable bindings;
    SequenceBinding binding;
    binding.id.value = 1u;
    binding.name = "Hero";
    bindings.push_back(binding);
    Json sequence = Json::object();
    sequence["tracks"] = tracks;
    bool exampleValid = true;
    std::string error;
    try {
        std::vector<AnimationTrack> parsed;
        ReadAnimationTrackJson(sequence, bindings, parsed);
    } catch (const std::exception& exception) {
        exampleValid = false;
        error = exception.what();
    }
    Json description = Json::object();
    description["trackType"] = "animation";
    description["summary"] =
        "Animation tracks overlay animation clips of the bound object's model on its Animator (a masked pose layer, "
        "reset every frame with no internal blend), both in Play and in the editor preview. Outside every clip the "
        "layer is removed. Add one entry per bound object to the sequence's tracks array (after the object tracks) "
        "with replace_sequence.";
    description["evaluation"] =
        "For sequence time t inside a clip: source = clipStartSeconds + (t - startSeconds) * playRate; loop wraps by "
        "the source clip length, otherwise clamps to [0, length]; weight = weight * linear blend-in/out ramp.";
    description["trackFields"] = DescribeFields(kTrackFieldDocs, example);
    description["clipFields"] = DescribeFields(kClipFieldDocs, example.at("clips").at(0));
    description["requiredClipFields"] = Json::array({"id", "clipName", "startSeconds", "durationSeconds"});
    description["limits"] = Json{{"maximumTracks", kMaximumAnimationTracks},
                                 {"maximumClipsPerTrack", kMaximumAnimationTrackClips},
                                 {"playRate", Json::array({kMinimumAnimationPlayRate, kMaximumAnimationPlayRate})}};
    description["example"] = example;
    description["exampleValid"] = exampleValid;
    if (!exampleValid)
        description["exampleError"] = error;
    return description;
}

Json DescribeSequenceSpeedFormat() {
    SequenceSpeedTrack track;
    SequenceSpeedSegment segment;
    segment.id = 1u;
    segment.startSeconds = 2.0f;
    segment.durationSeconds = 1.5f;
    segment.rate = 0.45f;
    segment.easeInSeconds = 0.2f;
    segment.easeOutSeconds = 0.3f;
    track.segments.push_back(segment);
    SequenceSpeedHold hold;
    hold.id = 1u;
    hold.atSeconds = 4.2f;
    hold.holdSeconds = 0.06f;
    track.holds.push_back(hold);
    Json sequence = Json::object();
    WriteSequenceSpeedJson(track, sequence);
    bool exampleValid = true;
    std::string error;
    try {
        SequenceSpeedTrack parsed;
        ReadSequenceSpeedJson(sequence, parsed);
    } catch (const std::exception& exception) {
        exampleValid = false;
        error = exception.what();
    }
    Json description = Json::object();
    description["field"] = "speed";
    description["summary"] =
        "Optional object on the sequence (next to screenEffects) that changes the sequence clock itself, in Play and "
        "in the editor preview. Each frame the clock advances realDelta * playbackRate * rate(t). Inside a segment "
        "rate = lerp(1, segment.rate, w) with w = smoothstep ease-in times (1 - smoothstep ease-out); overlapping "
        "segments multiply. A hold stops the clock at atSeconds for holdSeconds of real time (ignored when playing "
        "backwards). Times are asset (sequence) seconds; the editor shows asset and real length. Omit the field or "
        "leave both lists empty when unused (it is then not written back).";
    description["segmentFields"] = DescribeFields(kSegmentFieldDocs, sequence.at("speed").at("segments").at(0));
    description["holdFields"] = DescribeFields(kHoldFieldDocs, sequence.at("speed").at("holds").at(0));
    description["requiredSegmentFields"] = Json::array({"id", "startSeconds", "durationSeconds", "rate"});
    description["requiredHoldFields"] = Json::array({"id", "atSeconds", "holdSeconds"});
    description["limits"] = Json{{"maximumSegments", kMaximumSequenceSpeedSegments},
                                 {"maximumHolds", kMaximumSequenceSpeedHolds},
                                 {"rate", Json::array({kMinimumSequenceSpeedRate, kMaximumSequenceSpeedRate})},
                                 {"maximumHoldSeconds", kMaximumSequenceSpeedHoldSeconds}};
    description["example"] = sequence.at("speed");
    description["exampleValid"] = exampleValid;
    if (!exampleValid)
        description["exampleError"] = error;
    return description;
}
} // namespace HIKARI::SEQUENCER
