#include "Scene/Sequencer/Serialization/HIKARI_PresentationCueJson.h"
#include <json.hpp>
#include <stdexcept>
#include <string>
#include "Scene/Sequencer/HIKARI_SequenceTrack.h"
#include "Scene/Sequencer/Tracks/HIKARI_PresentationCueLimits.h"

namespace HIKARI::SEQUENCER {
namespace {
// kind と bus の名前表。読み手・書き手・書式の説明（DescribePresentationCueFormat）が同じ表を使う。
struct CueKindName {
    const char* name;
    PresentationCueKind kind;
    const char* description;
};
constexpr CueKindName kCueKinds[]{
    {"audio", PresentationCueKind::Audio,
     "Plays the sound file soundPath (a project path under Assets/Audio) on the chosen bus. The voice starts when the "
     "cue starts, follows the sequence's pause, seek and playback speed, and stops when the cue ends. The audio "
     "fields (volume, bus, spatial, loop, fades, pitch ...) apply only to this kind."},
    {"vfx", PresentationCueKind::Vfx,
     "Spawns the VFX asset vfxAsset (an asset GUID of a .hvfx) when the cue starts, follows targetBinding every frame "
     "(0 = world origin) and stops it when the cue ends, so durationSeconds is also the longest the effect lives "
     "inside the sequence. Its time follows the sequence's playback speed."},
};
struct CueBusName {
    const char* name;
    GameProjectAudioBus bus;
};
constexpr CueBusName kCueBuses[]{
    {"Se", GameProjectAudioBus::Se},
    {"Bgm", GameProjectAudioBus::Bgm},
    {"Voice", GameProjectAudioBus::Voice},
};

const char* CueKindText(PresentationCueKind kind) {
    for (const CueKindName& entry : kCueKinds)
        if (entry.kind == kind)
            return entry.name;
    return kCueKinds[0].name;
}
bool ParseCueKind(const std::string& text, PresentationCueKind& out) {
    for (const CueKindName& entry : kCueKinds)
        if (text == entry.name) {
            out = entry.kind;
            return true;
        }
    return false;
}
const char* CueBusText(GameProjectAudioBus bus) {
    for (const CueBusName& entry : kCueBuses)
        if (entry.bus == bus)
            return entry.name;
    return kCueBuses[0].name;
}
bool ParseCueBus(const std::string& text, GameProjectAudioBus& out) {
    for (const CueBusName& entry : kCueBuses)
        if (text == entry.name) {
            out = entry.bus;
            return true;
        }
    return false;
}
} // namespace

void ReadPresentationCueJson(const nlohmann::json& sequence, PresentationCueTrack& out) {
    PresentationCueTrack candidate;
    bool found = false;
    if (const auto tracks = sequence.find("tracks"); tracks != sequence.end() && tracks->is_array()) {
        for (const auto& track : *tracks) {
            if (!track.is_object() || track.value("type", std::string{}) != "presentationCue")
                continue;
            if (found)
                throw std::runtime_error("Multiple presentation cue tracks are unsupported");
            found = true;
            candidate.enabled = track.value("enabled", true);
            const auto& clips = track.at("clips");
            if (!clips.is_array() || clips.size() > kMaximumPresentationCues)
                throw std::runtime_error("Invalid presentation cue list");
            for (const auto& node : clips) {
                PresentationCueClip clip;
                clip.id = node.at("id").get<uint64_t>();
                clip.name = node.value("name", "Cue");
                if (!ParseCueKind(node.at("kind").get<std::string>(), clip.kind))
                    throw std::runtime_error("Unknown presentation cue kind");
                clip.startSeconds = node.at("startSeconds").get<float>();
                clip.durationSeconds = node.at("durationSeconds").get<float>();
                clip.targetBinding.value = node.value("targetBinding", uint64_t{});
                clip.soundPath = node.value("soundPath", std::string{});
                clip.vfxAsset.value = node.value("vfxAsset", std::string{});
                clip.audio.volume = node.value("volume", 1.0f);
                if (!ParseCueBus(node.value("bus", std::string(CueBusText(GameProjectAudioBus::Se))), clip.audio.bus))
                    throw std::runtime_error("Unknown audio bus");
                clip.audio.spatial = node.value("spatial", false) ? 1u : 0u;
                clip.audio.maximumInstances = node.value("maximumInstances", 8u);
                clip.audio.priority = node.value("priority", 0);
                clip.audio.source.minimumDistance = node.value("minimumDistance", 1.0f);
                clip.audio.source.maximumDistance = node.value("maximumDistance", 30.0f);
                clip.audio.loop = node.value("loop", false) ? 1u : 0u;
                clip.fadeInSeconds = node.value("fadeInSeconds", 0.0f);
                clip.fadeOutSeconds = node.value("fadeOutSeconds", 0.0f);
                clip.sourceOffsetSeconds = node.value("sourceOffsetSeconds", 0.0f);
                clip.pitch = node.value("pitch", 1.0f);
                candidate.clips.push_back(std::move(clip));
            }
        }
    }
    std::string error;
    if (!ValidatePresentationCueTrack(candidate, error))
        throw std::runtime_error(error);
    out = std::move(candidate);
}
void WritePresentationCueJson(const PresentationCueTrack& track, nlohmann::json& tracks, bool includeDefaults) {
    if (track.clips.empty())
        return;
    nlohmann::json result{{"type", "presentationCue"}, {"enabled", track.enabled}, {"clips", nlohmann::json::array()}};
    for (const auto& clip : track.clips) {
        result["clips"].push_back({{"id", clip.id},
                                   {"name", clip.name},
                                   {"kind", CueKindText(clip.kind)},
                                   {"startSeconds", clip.startSeconds},
                                   {"durationSeconds", clip.durationSeconds},
                                   {"targetBinding", clip.targetBinding.value},
                                   {"soundPath", clip.soundPath},
                                   {"vfxAsset", clip.vfxAsset.value},
                                   {"volume", clip.audio.volume},
                                   {"bus", CueBusText(clip.audio.bus)},
                                   {"spatial", clip.audio.spatial != 0u},
                                   {"maximumInstances", clip.audio.maximumInstances},
                                   {"priority", clip.audio.priority},
                                   {"minimumDistance", clip.audio.source.minimumDistance},
                                   {"maximumDistance", clip.audio.source.maximumDistance}});
        // 音声の効果は既定から変えた時だけ書く（使っていない演出の文件を変えない）。
        auto& written = result["clips"].back();
        if (includeDefaults || clip.audio.loop != 0u)
            written["loop"] = clip.audio.loop != 0u;
        if (includeDefaults || clip.fadeInSeconds > 0.0f)
            written["fadeInSeconds"] = clip.fadeInSeconds;
        if (includeDefaults || clip.fadeOutSeconds > 0.0f)
            written["fadeOutSeconds"] = clip.fadeOutSeconds;
        if (includeDefaults || clip.sourceOffsetSeconds > 0.0f)
            written["sourceOffsetSeconds"] = clip.sourceOffsetSeconds;
        if (includeDefaults || clip.pitch != 1.0f)
            written["pitch"] = clip.pitch;
    }
    tracks.push_back(std::move(result));
}

namespace {
using Json = nlohmann::json;

// 欄の説明。appliesTo は "all"（どの kind にも）か kind の名前。説明文の唯一の宣言場所。
struct CueFieldDoc {
    const char* name;
    const char* appliesTo;
    const char* description;
};
constexpr CueFieldDoc kCueFieldDocs[]{
    {"id", "all", "Unique positive integer within the track."},
    {"name", "all", "Label shown on the timeline."},
    {"kind", "all", "What the cue does; see kinds."},
    {"startSeconds", "all", "When the cue starts, in seconds from the start of the sequence."},
    {"durationSeconds", "all",
     "How long the cue lasts, in seconds. The cue ends at startSeconds + durationSeconds, which must not pass the "
     "longest allowed sequence."},
    {"targetBinding", "all",
     "0 places the cue at the world origin. Otherwise the id of an entry in the sequence's bindings: the cue follows "
     "that object (a VFX cue is placed on it, a spatial sound plays from it). A binding that cannot be resolved when "
     "the sequence plays is reported as CueBindingMissing and the cue does not play."},
    {"soundPath", "audio",
     "Project-relative path of the sound file with forward slashes, starting with the prefix; no '..' and no drive "
     "letter."},
    {"vfxAsset", "vfx",
     "Asset GUID (32 hex characters) of the .hvfx to play; asset.query with type VfxEffect lists the project's "
     "effects with their GUIDs."},
    {"volume", "audio", "Base volume; the fades scale it."},
    {"bus", "audio", "Mixer bus the sound plays on; see values."},
    {"spatial", "audio",
     "true plays the sound from targetBinding's position in the world and needs a non-zero targetBinding; false plays "
     "it flat."},
    {"maximumInstances", "audio",
     "Limit on simultaneous voices of this cue's sound; once it is reached a new play is rejected."},
    {"priority", "audio",
     "Voice priority. When every mixer voice is busy a new cue replaces the lowest-priority playing voice only if its "
     "own priority is higher; otherwise it is rejected."},
    {"minimumDistance", "audio",
     "Spatial sounds only: start of the distance range, in metres, over which the sound attenuates."},
    {"maximumDistance", "audio",
     "Spatial sounds only: end of the distance range, in metres. Must be greater than minimumDistance."},
    {"loop", "audio", "true repeats the sound (wrapping at the end of the file) while the cue lasts."},
    {"fadeInSeconds", "audio", "Volume ramps up over this many seconds from the start of the cue (0 = no fade)."},
    {"fadeOutSeconds", "audio", "Volume ramps down over this many seconds before the end of the cue (0 = no fade)."},
    {"sourceOffsetSeconds", "audio", "Where in the sound file the cue starts playing, in seconds (0 = the beginning)."},
    {"pitch", "audio",
     "Playback speed and pitch factor (1 = unchanged); multiplied with the sequence's playback speed."},
};

const CueFieldDoc* FindCueFieldDoc(const std::string& name) {
    for (const CueFieldDoc& doc : kCueFieldDocs)
        if (name == doc.name)
            return &doc;
    return nullptr;
}

// 範囲は検証（PresentationCueTrack.cpp）と同じ定数から取る。
Json CueFieldRange(const std::string& name) {
    Json range = Json::object();
    const auto between = [&](double minimum, double maximum) {
        range["minimum"] = minimum;
        range["maximum"] = maximum;
    };
    if (name == "id")
        range["minimum"] = 1;
    else if (name == "startSeconds" || name == "sourceOffsetSeconds")
        between(0.0, kMaxSequenceDurationSeconds);
    else if (name == "durationSeconds") {
        range["exclusiveMinimum"] = 0;
        range["maximum"] = kMaxSequenceDurationSeconds;
    } else if (name == "volume")
        between(0.0, kPresentationCueVolumeMaximum);
    else if (name == "maximumInstances")
        between(1.0, kPresentationCueMaximumInstancesMaximum);
    else if (name == "pitch")
        between(kPresentationCuePitchMinimum, kPresentationCuePitchMaximum);
    else if (name == "fadeInSeconds" || name == "fadeOutSeconds")
        range["minimum"] = 0;
    else if (name == "minimumDistance")
        range["exclusiveMinimum"] = 0;
    else if (name == "soundPath") {
        range["prefix"] = kPresentationCueSoundRoot;
        range["maxLength"] = kPresentationCueSoundPathMaximum;
    }
    return range;
}

const char* CueJsonTypeName(const Json& value) {
    if (value.is_boolean())
        return "boolean";
    if (value.is_number_integer())
        return "integer";
    if (value.is_number())
        return "number";
    return "string";
}

Json WriteCueTrack(const std::vector<PresentationCueClip>& clips, bool includeDefaults) {
    PresentationCueTrack track;
    track.clips = clips;
    Json tracks = Json::array();
    WritePresentationCueJson(track, tracks, includeDefaults);
    return tracks.at(0);
}

// 例の片段から欄を 1 つ消して読み直す。読み手か検証が受け付けなければ必須。受け付けたら、読み直して全欄を書き直した
// 値が既定値になる（読み手が唯一の事実なので、既定値の写しを持たない）。
Json ProbeCueField(const Json& exampleClip, const std::string& key) {
    Json clip = exampleClip;
    clip.erase(key);
    Json track = Json::object();
    track["type"] = "presentationCue";
    track["enabled"] = true;
    track["clips"] = Json::array();
    track["clips"].push_back(clip);
    Json sequence = Json::object();
    sequence["tracks"] = Json::array();
    sequence["tracks"].push_back(track);
    PresentationCueTrack parsed;
    try {
        ReadPresentationCueJson(sequence, parsed);
    } catch (const std::exception&) {
        return Json{{"required", true}};
    }
    const Json rewritten = WriteCueTrack(parsed.clips, true);
    return Json{{"required", false}, {"default", rewritten.at("clips").at(0).at(key)}};
}

PresentationCueClip MakeExampleAudioCue() {
    PresentationCueClip clip;
    clip.id = 1u;
    clip.name = "Whoosh";
    clip.kind = PresentationCueKind::Audio;
    clip.startSeconds = 0.5f;
    clip.durationSeconds = 1.25f;
    clip.soundPath = std::string(kPresentationCueSoundRoot) + "Example.wav";
    clip.audio.volume = 0.8f;
    clip.audio.maximumInstances = 4u;
    clip.audio.priority = 1;
    clip.audio.source.minimumDistance = 2.0f;
    clip.audio.source.maximumDistance = 40.0f;
    clip.fadeInSeconds = 0.1f;
    clip.fadeOutSeconds = 0.2f;
    clip.sourceOffsetSeconds = 0.25f;
    clip.pitch = 1.1f;
    return clip;
}

PresentationCueClip MakeExampleVfxCue() {
    PresentationCueClip clip;
    clip.id = 2u;
    clip.name = "Impact";
    clip.kind = PresentationCueKind::Vfx;
    clip.startSeconds = 1.0f;
    clip.durationSeconds = 0.8f;
    clip.targetBinding.value = 1u;
    clip.vfxAsset.value = "00000000000000000000000000000001";
    return clip;
}
} // namespace

Json DescribePresentationCueFormat() {
    // 全欄を書いた片段（既定値の読み直し用）。見本は kind に関係する欄だけに絞り、読み手が受け付けるか確かめる。
    const Json fullTrack = WriteCueTrack({MakeExampleAudioCue(), MakeExampleVfxCue()}, true);
    const auto appliesTo = [](const CueFieldDoc& doc, const char* kind) {
        return std::string(doc.appliesTo) == "all" || std::string(doc.appliesTo) == kind;
    };
    Json exampleTrack = Json::object();
    exampleTrack["type"] = fullTrack.at("type");
    exampleTrack["enabled"] = fullTrack.at("enabled");
    exampleTrack["clips"] = Json::array();
    Json kinds = Json::array();
    for (const CueKindName& kind : kCueKinds) {
        Json example = Json::object();
        for (const Json& clip : fullTrack.at("clips")) {
            if (clip.at("kind") != kind.name)
                continue;
            for (const CueFieldDoc& doc : kCueFieldDocs)
                if (appliesTo(doc, kind.name))
                    example[doc.name] = clip.at(doc.name);
        }
        Json fields = Json::object();
        for (const CueFieldDoc& doc : kCueFieldDocs) {
            if (!appliesTo(doc, kind.name))
                continue;
            const std::string key = doc.name;
            Json info = Json::object();
            info["type"] = CueJsonTypeName(example.at(key));
            const Json probe = ProbeCueField(example, key);
            for (const auto& [probeKey, probeValue] : probe.items())
                info[probeKey] = probeValue;
            const Json range = CueFieldRange(key);
            for (const auto& [rangeKey, rangeValue] : range.items())
                info[rangeKey] = rangeValue;
            if (key == "kind") {
                info["values"] = Json::array();
                for (const CueKindName& entry : kCueKinds)
                    info["values"].push_back(entry.name);
            }
            if (key == "bus") {
                info["values"] = Json::array();
                for (const CueBusName& entry : kCueBuses)
                    info["values"].push_back(entry.name);
            }
            info["description"] = doc.description;
            fields[key] = std::move(info);
        }
        exampleTrack["clips"].push_back(example);
        kinds.push_back(Json{{"name", kind.name},
                             {"description", kind.description},
                             {"fields", std::move(fields)},
                             {"example", std::move(example)}});
    }

    // 絞った見本を、読み手と検証に実際に通す。
    Json sequence = Json::object();
    sequence["tracks"] = Json::array();
    sequence["tracks"].push_back(exampleTrack);
    std::string error;
    bool exampleValid = true;
    try {
        PresentationCueTrack parsed;
        ReadPresentationCueJson(sequence, parsed);
    } catch (const std::exception& exception) {
        exampleValid = false;
        error = exception.what();
    }

    // 説明表と書き手の欄が食い違っていないか（欄の改名や追加の検出用。空であるべき）。
    const Json& fullClip = fullTrack.at("clips").at(0);
    Json undocumented = Json::array();
    for (const auto& item : fullClip.items())
        if (FindCueFieldDoc(item.key()) == nullptr)
            undocumented.push_back(item.key());
    Json unusedDocs = Json::array();
    for (const CueFieldDoc& doc : kCueFieldDocs)
        if (!fullClip.contains(doc.name))
            unusedDocs.push_back(doc.name);

    Json trackFields = Json::array();
    for (const auto& item : exampleTrack.items())
        trackFields.push_back(item.key());
    Json buses = Json::array();
    for (const CueBusName& entry : kCueBuses)
        buses.push_back(entry.name);

    Json description = Json::object();
    description["trackType"] = "presentationCue";
    description["summary"] =
        "Presentation cues play a sound or a VFX asset at a time inside a sequence. They live in one optional entry of "
        "the sequence's tracks array, next to the cameraCut track; add it with replace_sequence (or include it in the "
        "tracks array you pass) as shown in example.";
    description["trackFields"] = std::move(trackFields);
    description["trackNote"] =
        "The track object takes exactly trackFields: it has no id of its own (cinematics.edit rejects any other key "
        "as Unknown or unsupported field), at most one presentationCue track exists per sequence, and an empty clips "
        "list is not written back.";
    description["limits"] =
        Json{{"maximumCues", kMaximumPresentationCues}, {"maximumSequenceSeconds", kMaxSequenceDurationSeconds}};
    description["kinds"] = std::move(kinds);
    description["buses"] = std::move(buses);
    description["example"] = exampleTrack;
    description["exampleValid"] = exampleValid;
    if (!exampleValid)
        description["exampleError"] = error;
    description["undocumentedFields"] = std::move(undocumented);
    description["unusedFieldDocs"] = std::move(unusedDocs);
    return description;
}
} // namespace HIKARI::SEQUENCER
