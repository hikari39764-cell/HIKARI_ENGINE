#include "Editor/Controllers/DocumentScene/HIKARI_DocumentSceneEditorController.h"

#include "RenderContracts/Model/HIKARI_ModelBounds.h"
#include "Core/HIKARI_AssetGuid.h"
#include "Core/HIKARI_Logger.h"
#include "Core/HIKARI_TimeService.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
#include "Core/Serialization/Json/HIKARI_JsonMath.h"
#include "Core/Text/HIKARI_EnumNames.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Authoring/HIKARI_SceneObjectObservation.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Diagnostics/HIKARI_PerformanceCapture.h"
#include "Runtime/Game/HIKARI_GameDiagnostics.h"
#include "Core/Paths/HIKARI_ExecutablePath.h"
#include "Editor/Agent/HIKARI_AgentConnection.h"
#include "Editor/Agent/HIKARI_HeadlessEngineRun.h"
#include "Editor/Play/HIKARI_EditorPlaySession.h"
#include "Editor/Preview/HIKARI_EditorPreviewCapture.h"
#include "Physics/HIKARI_PhysicsWorldService.h"
#include "Runtime/Presentation/HIKARI_FramePresentationService.h"
#include "Runtime/Services/HIKARI_RuntimeServices.h"
#include "Physics/Components/HIKARI_ColliderComponent.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"
#include "Scene/HIKARI_ComponentRegistry.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Scene/Navigation/HIKARI_NavigationWorldService.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace HIKARI {
namespace {

using EDITOR::EditorOperationParameterType;

constexpr uint32_t kMaximumStepTicks = 3600u;
constexpr uint32_t kMaximumRunTicks = 36000u;
constexpr size_t kMaximumRunCaptures = 64u;
constexpr size_t kMaximumRunActions = 64u;
constexpr size_t kMaximumRuntimeObjects = 64u;
constexpr size_t kMaximumLogRecords = 500u;
// 結果の problems の総数の上限と、そのうち起動の間の分の上限（回の分に最低 30 件を残す）。
constexpr size_t kMaximumRunLogRecords = 50u;
constexpr size_t kMaximumStartupLogRecords = 20u;
// trackObjects：記録する物体の数、記録の間隔（tick）、結果に残す最大の数。
constexpr size_t kMaximumTrackedObjects = 16u;
constexpr uint64_t kTrackSampleTicks = 30u;
constexpr size_t kMaximumTrackSamples = 21u;
// 動作表（actions）で使える操作。schema の enum と文書はここから来る。
constexpr std::string_view kRunActionOperations[] = {"vfx.spawn", "vfx.clear", "sequence.play", "sequence.stop"};

constexpr TEXT::EnumName<EDITOR::EditorPlayState> kPlayStateNames[] = {
    {EDITOR::EditorPlayState::Stopped, "stopped"},          {EDITOR::EditorPlayState::Starting, "starting"},
    {EDITOR::EditorPlayState::Running, "running"},          {EDITOR::EditorPlayState::Paused, "paused"},
    {EDITOR::EditorPlayState::StopRequested, "stopping"},   {EDITOR::EditorPlayState::Draining, "stopping"},
    {EDITOR::EditorPlayState::RestoringEditor, "stopping"}, {EDITOR::EditorPlayState::Failed, "failed"},
};

constexpr TEXT::EnumName<CORE::LogLevel> kLogLevelNames[] = {
    {CORE::LogLevel::Info, "info"},
    {CORE::LogLevel::Warn, "warning"},
    {CORE::LogLevel::Error, "error"},
    {CORE::LogLevel::D3D12, "d3d12"},
};

namespace JsonMath = SERIALIZATION::JSON::MATH;

bool ReadVec3Parameter(const nlohmann::json& parameters, const char* key, MATH::Vec3& outValue) {
    const auto found = parameters.find(key);
    if (found == parameters.end() || !found->is_array() || found->size() != 3u)
        return false;
    for (size_t index = 0u; index < 3u; ++index) {
        if (!(*found)[index].is_number())
            return false;
    }
    outValue = {(*found)[0].get<float>(), (*found)[1].get<float>(), (*found)[2].get<float>()};
    return MATH::IsFinite(outValue.x) && MATH::IsFinite(outValue.y) && MATH::IsFinite(outValue.z);
}

// camera と captureAt の {tick, camera} の機位（構造は schema が検証済み）。固定機位は position と target が有限で
// 重ならないこと。物体の周りは azimuth・elevation・distance（既定 0・20・6）。物体が実在するかは撮る時に確かめる。
bool ReadViewpoint(const nlohmann::json& value, CAMERA::ViewCameraOverride& outView, std::string& outError) {
    outView = {};
    outView.fovDegrees = value.value("fovDegrees", 0.0f);
    if (value.contains("objectId")) {
        outView.orbit = true;
        outView.objectId = SceneObjectId{value["objectId"].get<uint64_t>()};
        outView.azimuthDegrees = value.value("azimuth", 0.0f);
        outView.elevationDegrees = value.value("elevation", 20.0f);
        outView.distance = value.value("distance", 6.0f);
        if (MATH::IsFinite(outView.azimuthDegrees) && MATH::IsFinite(outView.elevationDegrees) &&
            MATH::IsFinite(outView.distance))
            return true;
        outError = "camera azimuth, elevation and distance must be finite numbers.";
        return false;
    }
    if (ReadVec3Parameter(value, "position", outView.position) && ReadVec3Parameter(value, "target", outView.target) &&
        MATH::Length(outView.target - outView.position) > 1.0e-3f)
        return true;
    outError = "camera position and target must be finite [x, y, z] points that are not the same point.";
    return false;
}

// 入力轨道は引数の track（JSON 本体）か path（.hinputtrack、相対パスは项目根から）で受け取る。
bool ReadTrackParameter(const nlohmann::json& parameters, const std::filesystem::path& projectRoot,
                        INPUT::InputTrack& outTrack, std::string& outError) {
    if (parameters.contains("track"))
        return INPUT::ReadInputTrack(parameters["track"], outTrack, outError);
    std::filesystem::path path = TEXT::PathFromUtf8(parameters.value("path", std::string{}));
    if (!path.empty() && !path.is_absolute())
        path = projectRoot / path;
    if (path.empty()) {
        outError = "Provide track (an InputTrack object) or path (a .hinputtrack file).";
        return false;
    }
    return INPUT::LoadInputTrack(path, outTrack, outError);
}

// 指定機位の schema（camera と captureAt の {tick, camera} が共用）：{position, target} か、物体の表示位置の周りの
// {objectId, azimuth, elevation, distance}。どちらも fovDegrees を付けられる。allowGame は "game"（ゲームの相机）も許す。
nlohmann::json ViewpointSchema(bool allowGame) {
    const nlohmann::json fov{{"type", "number"}, {"minimum", 10}, {"maximum", 120}};
    nlohmann::json choices =
        nlohmann::json::array({{{"type", "object"},
                                {"required", nlohmann::json::array({"position", "target"})},
                                {"additionalProperties", false},
                                {"properties",
                                 {{"position", EDITOR::EditorOperationVec3Schema()},
                                  {"target", EDITOR::EditorOperationVec3Schema()},
                                  {"fovDegrees", fov}}}},
                               {{"type", "object"},
                                {"required", nlohmann::json::array({"objectId"})},
                                {"additionalProperties", false},
                                {"properties",
                                 {{"objectId", {{"type", "integer"}, {"minimum", 1}}},
                                  {"azimuth", {{"type", "number"}}},
                                  {"elevation", {{"type", "number"}, {"minimum", -89}, {"maximum", 89}}},
                                  {"distance", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 10000}}},
                                  {"fovDegrees", fov}}}}});
    if (allowGame)
        choices.push_back({{"type", "string"}, {"enum", nlohmann::json::array({"game"})}});
    return {{"oneOf", std::move(choices)}};
}

// play.run と play.background の共通の引数宣言。ticks だけは範囲が違うので呼び出し側から受け取る。
// 無頭の依頼（request.json）も play.run の宣言で検証するので、依頼に書ける引数はここに揃える。
std::vector<EDITOR::EditorOperationParameter> AgentRunParameters(EDITOR::EditorOperationParameter ticks) {
    nlohmann::json actionOperations = nlohmann::json::array();
    for (const std::string_view operation : kRunActionOperations)
        actionOperations.push_back(std::string(operation));
    const nlohmann::json actionSchema{{"type", "array"},
                                      {"maxItems", kMaximumRunActions},
                                      {"items",
                                       {{"type", "object"},
                                        {"required", nlohmann::json::array({"tick", "operation"})},
                                        {"additionalProperties", false},
                                        {"properties",
                                         {{"tick", {{"type", "integer"}, {"minimum", 0}}},
                                          {"operation", {{"type", "string"}, {"enum", std::move(actionOperations)}}},
                                          {"parameters", {{"type", "object"}}}}}}}};
    const nlohmann::json perfSchema{
        {"type", "object"},
        {"required", nlohmann::json::array({"from", "to"})},
        {"additionalProperties", false},
        {"properties",
         {{"from", {{"type", "integer"}, {"minimum", 0}}}, {"to", {{"type", "integer"}, {"minimum", 1}}}}}};
    const nlohmann::json captureEverySchema{
        {"type", "object"},
        {"required", nlohmann::json::array({"every", "count"})},
        {"additionalProperties", false},
        {"properties",
         {{"from", {{"type", "integer"}, {"minimum", 0}, {"maximum", kMaximumRunTicks}}},
          {"every", {{"type", "integer"}, {"minimum", 1}, {"maximum", kMaximumRunTicks}}},
          {"count", {{"type", "integer"}, {"minimum", 1}, {"maximum", kMaximumRunCaptures}}}}}};
    const nlohmann::json captureAtSchema{
        {"type", "array"},
        {"maxItems", kMaximumRunCaptures},
        {"items",
         {{"oneOf", nlohmann::json::array(
                        {{{"type", "integer"}, {"minimum", 0}},
                         {{"type", "object"},
                          {"required", nlohmann::json::array({"tick"})},
                          {"additionalProperties", false},
                          {"properties",
                           {{"tick", {{"type", "integer"}, {"minimum", 0}}}, {"camera", ViewpointSchema(true)}}}}})}}}};
    return {std::move(ticks),
            {"track", EditorOperationParameterType::Json, false, "Optional InputTrack object"},
            {"path", EditorOperationParameterType::String, false, "Optional .hinputtrack file instead of track"},
            {"captureAt", EditorOperationParameterType::Json, false,
             "Ticks to capture the game view; with captureEvery at most " + std::to_string(kMaximumRunCaptures) +
                 " captures in total. The capture of tick N shows the world after tick N is simulated (tick 0 is the "
                 "same frame as tick 1); each result reports its simulatedTick and the game code's fixedTickIndex. An "
                 "item may be {tick, camera} with its own viewpoint, or camera \"game\" for the game camera.",
             captureAtSchema},
            {"camera", EditorOperationParameterType::Json, false,
             "Default viewpoint for every capture: {position, target} or {objectId, azimuth, elevation, distance} "
             "around the object's displayed position, optional fovDegrees. Only the rendered view changes; game "
             "cameras, audio, game code and fluid simulation keep the game camera.",
             ViewpointSchema(false)},
            {"captureEvery", EditorOperationParameterType::Json, false,
             "Burst captures: count captures every `every` ticks from `from` (default 0), merged with captureAt, "
             "using the default camera",
             captureEverySchema},
            {"contactSheet", EditorOperationParameterType::Json, false,
             "Also write one contact sheet of all captures, each cell labelled with its tick: columns (default about "
             "square), crop [x, y, width, height] as fractions of the frame (default whole frame), cellWidth in "
             "pixels (default 384). The MCP tool returns only this sheet to the model; the frames stay on disk with "
             "their paths in captures.",
             EDITOR::ContactSheetSchema()},
            {"trackObjects",
             EditorOperationParameterType::Json,
             false,
             "Up to 16 scene object ids whose world positions are recorded every 30 ticks (evidence of where things "
             "moved)",
             {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 1}}}}},
            {"actions", EditorOperationParameterType::Json, false,
             "Up to " + std::to_string(kMaximumRunActions) +
                 " actions run during the run, each {tick, operation, parameters}: operation is vfx.spawn, vfx.clear, "
                 "sequence.play or sequence.stop and parameters are that operation's own. An action at tick N runs "
                 "after tick N is simulated; its effect first appears in the capture of tick N+1. A failed action is "
                 "reported in actions and problems; the run goes on.",
             actionSchema},
            {"perf", EditorOperationParameterType::Json, false,
             "Optional {from, to} tick range (from < to <= ticks) to time frame interval, GPU passes and CPU sections "
             "(result perf)",
             perfSchema}};
}

// play.run と play.background の共通の引数
// （ticks、track / path、captureAt、captureEvery、contactSheet、trackObjects、actions、pauseAfter、perf）を読む。
// 構造は引数宣言の schema が検証済みとして読む（登録操作の実行か、無頭の依頼の検証を通ってくる）。
EDITOR::EditorOperationResult ReadAgentPlayRun(const nlohmann::json& parameters,
                                               const std::filesystem::path& projectRoot,
                                               EDITOR::AGENT::AgentPlayRun& run) {
    run.ticks = parameters.value("ticks", 600u);
    run.pauseAfter = parameters.value("pauseAfter", true);
    if (parameters.contains("track") || parameters.contains("path")) {
        INPUT::InputTrack track;
        std::string error;
        if (!ReadTrackParameter(parameters, projectRoot, track, error))
            return EDITOR::OperationFailure("INVALID_INPUT_TRACK", std::move(error));
        run.input = std::move(track);
    }
    // 整次の既定機位。captureAt の整数と captureEvery の截图はこれで撮り、無ければゲームの相机。
    std::optional<CAMERA::ViewCameraOverride> defaultCamera{};
    std::string cameraError;
    if (const auto camera = parameters.find("camera"); camera != parameters.end()) {
        CAMERA::ViewCameraOverride view;
        if (!ReadViewpoint(*camera, view, cameraError))
            return EDITOR::OperationFailure("INVALID_CAPTURE_CAMERA", std::move(cameraError));
        defaultCamera = view;
    }
    // captureAt の項は整数（既定機位で撮る）か {tick, camera}（camera は機位か "game"）。
    for (const nlohmann::json& item : parameters.value("captureAt", nlohmann::json::array())) {
        const nlohmann::json& tick = item.is_object() ? item["tick"] : item;
        if (tick.get<uint64_t>() > run.ticks)
            return EDITOR::OperationFailure("INVALID_CAPTURE_TICK", "captureAt ticks must be within ticks.");
        EDITOR::AGENT::AgentPlayRun::Capture capture{tick.get<uint32_t>(), defaultCamera};
        if (item.is_object() && item.contains("camera")) {
            capture.camera.reset();
            if (!item["camera"].is_string()) {
                CAMERA::ViewCameraOverride view;
                if (!ReadViewpoint(item["camera"], view, cameraError))
                    return EDITOR::OperationFailure("INVALID_CAPTURE_CAMERA", std::move(cameraError));
                capture.camera = view;
            }
        }
        run.captureSchedule.push_back(std::move(capture));
    }
    if (const auto burst = parameters.find("captureEvery"); burst != parameters.end()) {
        const uint64_t from = burst->value("from", uint64_t{0});
        const uint64_t every = burst->at("every").get<uint64_t>();
        const uint64_t count = burst->at("count").get<uint64_t>();
        // from と every は schema が kMaximumRunTicks 以下に、count は kMaximumRunCaptures 以下に抑えているので、
        // 64 ビットで掛けても足しても溢れない。
        const uint64_t last = from + every * (count - 1u);
        if (last > run.ticks)
            return EDITOR::OperationFailure("INVALID_CAPTURE_TICK",
                                            "captureEvery ends at tick " + std::to_string(last) + ", beyond ticks.");
        for (uint64_t index = 0u; index < count; ++index)
            run.captureSchedule.push_back({static_cast<uint32_t>(from + every * index), defaultCamera});
    }
    std::stable_sort(run.captureSchedule.begin(), run.captureSchedule.end(),
                     [](const EDITOR::AGENT::AgentPlayRun::Capture& left,
                        const EDITOR::AGENT::AgentPlayRun::Capture& right) { return left.tick < right.tick; });
    // 同じフレームに記録する截图は同じ機位でなければならない（锁歩の 1 フレームの主ビューは 1 つ）。同じ tick で機位も
    // 同じなら 1 枚にまとめる。
    std::vector<EDITOR::AGENT::AgentPlayRun::Capture> schedule;
    for (EDITOR::AGENT::AgentPlayRun::Capture& capture : run.captureSchedule) {
        if (!schedule.empty() && schedule.back().FrameTick() == capture.FrameTick()) {
            const std::optional<CAMERA::ViewCameraOverride>& previous = schedule.back().camera;
            if (previous.has_value() != capture.camera.has_value() ||
                (previous && !CAMERA::SameViewpoint(*previous, *capture.camera)))
                return EDITOR::OperationFailure(
                    "INVALID_CAPTURE_CAMERA",
                    "captures at tick " + std::to_string(capture.FrameTick()) +
                        " ask for different cameras; one frame has one camera, use neighbouring ticks.");
            if (schedule.back().tick == capture.tick)
                continue;
        }
        schedule.push_back(std::move(capture));
    }
    run.captureSchedule = std::move(schedule);
    if (run.captureSchedule.size() > kMaximumRunCaptures)
        return EDITOR::OperationFailure("TOO_MANY_CAPTURES", "captureAt and captureEvery allow at most " +
                                                                 std::to_string(kMaximumRunCaptures) +
                                                                 " captures in total.");
    if (const auto sheet = parameters.find("contactSheet"); sheet != parameters.end()) {
        EDITOR::ContactSheetLayout layout{};
        std::string error;
        if (!EDITOR::ReadContactSheetLayout(*sheet, layout, error))
            return EDITOR::OperationFailure("INVALID_CONTACT_SHEET", std::move(error));
        run.contactSheet = layout;
    }
    for (const nlohmann::json& item : parameters.value("actions", nlohmann::json::array())) {
        const size_t index = run.actions.size();
        if (item.at("tick").get<uint64_t>() > run.ticks)
            return EDITOR::OperationFailure("INVALID_ACTION_TICK",
                                            "actions[" + std::to_string(index) + "].tick must be within ticks.");
        run.actions.push_back({index, item.at("tick").get<uint32_t>(), item.at("operation").get<std::string>(),
                               item.value("parameters", nlohmann::json::object())});
    }
    // 同じ tick の動作は依頼の順のまま。
    std::stable_sort(run.actions.begin(), run.actions.end(),
                     [](const EDITOR::AGENT::AgentPlayRun::Action& left,
                        const EDITOR::AGENT::AgentPlayRun::Action& right) { return left.tick < right.tick; });
    run.trackObjects = parameters.value("trackObjects", std::vector<uint64_t>{});
    if (run.trackObjects.size() > kMaximumTrackedObjects)
        return EDITOR::OperationFailure("TOO_MANY_TRACKED_OBJECTS", "trackObjects allows at most 16 objects.");
    if (const auto perf = parameters.find("perf"); perf != parameters.end()) {
        run.perfFrom = perf->is_object() ? perf->value("from", 0u) : 0u;
        run.perfTo = perf->is_object() ? perf->value("to", 0u) : 0u;
        if (run.perfFrom >= run.perfTo || run.perfTo > run.ticks)
            return EDITOR::OperationFailure("INVALID_PERF_RANGE", "perf needs {from, to} with from < to <= ticks.");
        // 指定機位の截图は、その前の截图の次のフレームから主ビューを置き換える。その区間が perf にかかると測れない。
        uint32_t previousFrame = 0u;
        for (const EDITOR::AGENT::AgentPlayRun::Capture& capture : run.captureSchedule) {
            if (capture.camera && capture.FrameTick() >= run.perfFrom && previousFrame < run.perfTo)
                return EDITOR::OperationFailure(
                    "INVALID_PERF_RANGE",
                    "perf measures the game camera, but a custom-camera capture holds the view from the frame after the "
                    "previous capture until its own tick; keep those frames out of the perf range, for example by adding "
                    "a {tick, camera: \"game\"} capture right after perf ends.");
            previousFrame = capture.FrameTick();
        }
    }
    return EDITOR::OperationOk("", {});
}

// 撮れた截图を tick の順に接触表へ並べて書く。結果は WriteContactSheet の data、書けなければ {error}。
nlohmann::json WriteRunContactSheet(const EDITOR::AGENT::AgentPlayRun& run, const std::filesystem::path& folder) {
    std::vector<EDITOR::ContactSheetCell> cells;
    for (const nlohmann::json& capture : run.captures) {
        if (capture.value("ok", false) && capture.contains("path") && capture["path"].is_string())
            cells.push_back({TEXT::PathFromUtf8(capture["path"].get<std::string>()),
                             "t=" + std::to_string(capture.value("simulatedTick", uint64_t{0}))});
    }
    const EDITOR::EditorOperationResult written =
        EDITOR::WriteContactSheet(cells, *run.contactSheet, folder / (GenerateAssetGuid().value + "_sheet.png"));
    if (!written.ok)
        return {{"error", written.code + ": " + written.message}};
    return written.data;
}

// 記録する物体の今の世界位置（無くなった物は null）。
nlohmann::json SampleTrackedObjects(World& world, const std::vector<uint64_t>& objects, uint64_t tick) {
    nlohmann::json positions = nlohmann::json::object();
    for (const uint64_t id : objects) {
        const GameObject* object = world.FindObject(SceneObjectId{id});
        if (object == nullptr) {
            positions[std::to_string(id)] = nullptr;
            continue;
        }
        const auto matrix = object->GetTransform().GetWorldMatrix();
        positions[std::to_string(id)] = {std::round(matrix.m[3][0] * 1000.0f) / 1000.0f,
                                         std::round(matrix.m[3][1] * 1000.0f) / 1000.0f,
                                         std::round(matrix.m[3][2] * 1000.0f) / 1000.0f};
    }
    return {{"tick", tick}, {"positions", std::move(positions)}};
}

// 記録を最大 kMaximumTrackSamples に間引く（最初と最後は残す）。
nlohmann::json ThinSamples(const nlohmann::json& samples) {
    if (samples.size() <= kMaximumTrackSamples)
        return samples;
    nlohmann::json thinned = nlohmann::json::array();
    for (size_t index = 0u; index < kMaximumTrackSamples; ++index)
        thinned.push_back(samples[index * (samples.size() - 1u) / (kMaximumTrackSamples - 1u)]);
    return thinned;
}

nlohmann::json DescribeLogRecord(const CORE::LogRecord& record) {
    nlohmann::json entry{{"sequence", record.sequence},
                         {"level", TEXT::EnumToName(kLogLevelNames, record.level, "info")},
                         {"time", record.timestamp},
                         {"message", record.message}};
    if (!record.source.empty())
        entry["source"] = record.source;
    if (!record.resource.empty())
        entry["resource"] = record.resource;
    return entry;
}

bool PassesLogFilter(const CORE::LogRecord& record, CORE::LogLevel minimum, std::string_view contains) {
    // D3D12 の記録は初期化の経過（デバイスや堆の作成）で、警告でも错误でもない。
    const bool passes = minimum == CORE::LogLevel::Info ||
                        (minimum == CORE::LogLevel::Warn &&
                         (record.level == CORE::LogLevel::Warn || record.level == CORE::LogLevel::Error)) ||
                        (minimum == CORE::LogLevel::Error && record.level == CORE::LogLevel::Error);
    return passes && (contains.empty() || record.message.find(contains) != std::string::npos ||
                      record.source.find(contains) != std::string::npos);
}

nlohmann::json ReadLogs(uint64_t afterSequence, CORE::LogLevel minimum, size_t limit, std::string_view contains) {
    nlohmann::json records = nlohmann::json::array();
    for (const CORE::LogRecord& record : CORE::ReadLogHistory(afterSequence)) {
        if (records.size() >= limit)
            break;
        if (PassesLogFilter(record, minimum, contains))
            records.push_back(DescribeLogRecord(record));
    }
    return records;
}

// 失敗した動作は警告を 2 件残す：登録表の「[EditorOperation][n] end id=<操作> ok=false …」と、続く「[PlayRun] actions[i]
// <操作> at tick …」。前者は後者と同じ事実なので、後者がすぐ後ろに続く前者は problems から省く。
bool IsActionFailureEcho(const CORE::LogRecord& registry, const CORE::LogRecord& playRun) {
    constexpr std::string_view kRegistryPrefix = "[EditorOperation][";
    constexpr std::string_view kPlayRunPrefix = "[PlayRun] actions[";
    if (!registry.message.starts_with(kRegistryPrefix) || !playRun.message.starts_with(kPlayRunPrefix))
        return false;
    const size_t operationStart = playRun.message.find("] ", kPlayRunPrefix.size());
    const size_t operationEnd =
        operationStart == std::string::npos ? std::string::npos : playRun.message.find(" at tick ", operationStart);
    if (operationEnd == std::string::npos)
        return false;
    const std::string operation = playRun.message.substr(operationStart + 2u, operationEnd - operationStart - 2u);
    return registry.message.find("] end id=" + operation + " ok=false ") != std::string::npos;
}

// 結果の problems の一段：afterSequence 以降の警告とエラーを limit 件まで（動作の失敗の重複は省く）。入りきらずに
// 省いた件数は omitted に数える。
struct ProblemRecords {
    nlohmann::json records = nlohmann::json::array();
    size_t omitted = 0u;
};

ProblemRecords ReadProblems(uint64_t afterSequence, size_t limit) {
    std::vector<CORE::LogRecord> problems = CORE::ReadLogHistory(afterSequence);
    std::erase_if(problems,
                  [](const CORE::LogRecord& record) { return !PassesLogFilter(record, CORE::LogLevel::Warn, {}); });
    ProblemRecords result;
    for (size_t index = 0u; index < problems.size(); ++index) {
        if (index + 1u < problems.size() && IsActionFailureEcho(problems[index], problems[index + 1u]))
            continue;
        if (result.records.size() < limit)
            result.records.push_back(DescribeLogRecord(problems[index]));
        else
            ++result.omitted;
    }
    return result;
}

// perf の区間の性能捕獲を始める（熱身なし）。摘要は内部の捕獲として run.perfReport に受け取る。
void StartRunPerf(EDITOR::AGENT::AgentPlayRun& run) {
    run.perfReport = std::make_shared<nlohmann::json>(nullptr);
    RUNTIME::PERFORMANCE_CAPTURE::Request request;
    request.warmupFrames = 0u;
    request.sampleFrames = run.perfTo - run.perfFrom;
    // 特効ごとの耗時（資産・流体域ごとの表）も採る。
    request.perEffect = true;
    // 捕獲は Play や場面控制器より長く続きうるので、受け取り先は共有で持たせる。
    request.onFinished = [report = run.perfReport](const nlohmann::json& captured, const std::string& message) {
        *report = captured;
        if (!message.empty())
            (*report)["message"] = message;
    };
    std::string error;
    if (!RUNTIME::PERFORMANCE_CAPTURE::Start(std::move(request), error))
        *run.perfReport = {{"error", error}};
}

// 結果の perf：性能捕獲の摘要（perf.capture と同じ形）から区間の時間・長いフレーム・内存の項目と、終わった時の流体の
// 指標（fluid.*）だけを載せる（context や指標の全体は大きい）。
nlohmann::json DescribeRunPerf(const EDITOR::AGENT::AgentPlayRun& run) {
    constexpr const char* kFields[] = {"captureComplete",
                                       "sampleFramesObserved",
                                       "gpuFramesObserved",
                                       "gpuCoverageComplete",
                                       "invalidIntervals",
                                       "configurationStable",
                                       "frameInterval",
                                       "renderedFps",
                                       "longFrames",
                                       "gpuPasses",
                                       "cpuPasses",
                                       "modules",
                                       "effects",
                                       "memory",
                                       "gpuUnavailableReasonAtFinish",
                                       "timingSemantics",
                                       "message",
                                       "error"};
    const nlohmann::json& report = *run.perfReport;
    nlohmann::json perf{{"fromTick", run.perfFrom}, {"toTick", run.perfTo}};
    for (const char* field : kFields) {
        if (const auto value = report.find(field); value != report.end())
            perf[field] = *value;
    }
    if (const auto metrics = report.find("metricsAtFinish"); metrics != report.end() && metrics->is_object()) {
        nlohmann::json fluid = nlohmann::json::object();
        for (const auto& metric : metrics->items()) {
            if (metric.key().starts_with("fluid."))
                fluid[metric.key()] = metric.value();
        }
        perf["fluidAtFinish"] = std::move(fluid);
    }
    return perf;
}

} // namespace

void DocumentSceneEditorController::RegisterPlayOperations() {
    const auto add = [this](EDITOR::EditorOperationDefinition definition, EDITOR::EditorOperationKind kind,
                            EDITOR::EditorOperationPermission permission, std::vector<std::string> terms) {
        definition.permission = permission;
        definition.searchTerms = std::move(terms);
        operationRegistry_.Register(std::move(definition), kind, false);
    };
    const auto modify = EDITOR::EditorOperationPermission::ModifyEditorState;
    const auto read = EDITOR::EditorOperationPermission::ReadEditorState;

    // 項目の制作 UI から、保存せず現在の Scene を試す入口。AI の保存確認経路とは公開対象を分ける。
    EDITOR::EditorOperationDefinition preview{
        "play.preview",
        "Preview the current scene with an optional one-shot scene entry.",
        "runtime",
        {{"spawnPointId", EditorOperationParameterType::String, false, "Optional scene entry identifier"},
         {"userData", EditorOperationParameterType::Int, false, "Project-owned scene entry data", {{"minimum", 0}}}},
        [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
            if (!aiPlaySession_ || !aiOperationScene_)
                return EDITOR::OperationFailure("NO_SCENE", "No scene is open.");
            if (aiPlaySession_->IsRunning() || aiPlaySession_->IsTransitioning() || aiPlaySession_->HasPendingStart())
                return EDITOR::OperationFailure("PLAY_BUSY", "Stop the current Play session before choosing an entry.");
            if (!aiOperationScene_->GetCurrentSceneAssetGuid().IsValid())
                return EDITOR::OperationFailure("SCENE_NOT_SAVED", "Save the scene as an asset before previewing.");
            const auto spawnPointId = parameters.value("spawnPointId", std::string{});
            if (spawnPointId.size() >= 64 || spawnPointId.find('\0') != std::string::npos)
                return EDITOR::OperationFailure("INVALID_ENTRY", "Scene entry must fit in 63 UTF-8 bytes.");
            // 地図などの制作画面から試遊したら、実行画面まで一続きで案内する。
            // Workspace の切替は Draw の外で適用し、項目 UI の callback を再入させない。
            EDITOR::EditorWorkspaceOpenRequest sceneWorkspace{};
            sceneWorkspace.workspaceId = EDITOR::EditorWorkspaceId::Scene;
            if (!workspaceHost_.RequestOpen(std::move(sceneWorkspace)))
                return EDITOR::OperationFailure("WORKSPACE_UNAVAILABLE", "Could not open the Scene workspace.");
            context_.windows.viewport.showGameView = true;
            focusGameViewportAfterPreview_ = true;
            CinematicsWorkspace().PrepareForRuntimePlay(*aiOperationScene_);
            aiPlaySession_->RequestEmbeddedStart(spawnPointId, parameters.value("userData", uint64_t{0}));
            return DescribePlayState();
        }};
    preview.exposureMask = EDITOR::EditorOperationExposureMask::Human;
    add(std::move(preview), EDITOR::EditorOperationKind::Session, modify, {"play", "preview", "scene entry"});

    add({"play.status",
         "Play state, simulation tick, remaining lockstep ticks and input-track playback. pending is true while Play is "
         "starting, stopping or stepping.",
         "runtime",
         {},
         [this](const nlohmann::json&) { return DescribePlayState(); }},
        EDITOR::EditorOperationKind::Query, read, {"play", "status", "running", "Play 状态"});
    add({"play.start",
         "Start Play in the editor's game view. Requires a saved scene and no unsaved documents (save first; saving "
         "needs the user's approval). Poll play.status until running.",
         "runtime",
         {},
         [this](const nlohmann::json&) { return StartAgentPlay(); }},
        EDITOR::EditorOperationKind::Session, modify, {"play", "start", "run game", "开始 Play", "运行游戏"});
    add({"play.stop",
         "Stop Play and restore the editor scene. Poll play.status until stopped.",
         "runtime",
         {},
         [this](const nlohmann::json&) -> EDITOR::EditorOperationResult {
             if (aiPlaySession_ == nullptr || !aiPlaySession_->IsRunning())
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Play is not running.");
             if (SERVICES::GetInputService().GetPlaybackStatus().active)
                 SERVICES::GetInputService().StopPlayback();
             TIME::SetLockstepFrames(0u);
             aiPlaySession_->RequestStop();
             return DescribePlayState();
         }},
        EDITOR::EditorOperationKind::Session, modify, {"play", "stop", "停止 Play"});
    add({"play.pause",
         "Pause or resume Play. While paused, play.step advances exact fixed ticks.",
         "runtime",
         {{"paused", EditorOperationParameterType::Bool, true, "true to pause, false to resume"}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             if (aiPlaySession_ == nullptr || !aiPlaySession_->IsRunning())
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Start Play first.");
             if (parameters.at("paused").get<bool>() != aiPlaySession_->IsPaused())
                 aiPlaySession_->TogglePause();
             return DescribePlayState();
         }},
        EDITOR::EditorOperationKind::Session, modify, {"pause", "resume", "暂停", "继续"});
    add({"play.step",
         "Advance Play by an exact number of fixed simulation ticks, one tick per frame regardless of wall time and "
         "pause. Poll play.status until pending is false.",
         "runtime",
         {{"ticks",
           EditorOperationParameterType::Int,
           true,
           "1 to 3600 fixed ticks",
           {{"minimum", 1}, {"maximum", kMaximumStepTicks}}}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             if (aiPlaySession_ == nullptr || !aiPlaySession_->IsRunning())
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Start Play first.");
             TIME::SetLockstepFrames(parameters.at("ticks").get<uint32_t>());
             return DescribePlayState();
         }},
        EDITOR::EditorOperationKind::Session, modify, {"step", "frame", "tick", "单步", "逐帧"});
    add({"play.input",
         "Play an input track (action values by fixed tick, InputTrack format) into the running game, or stop it. The "
         "values add to real input like another device.",
         "runtime",
         {{"track", EditorOperationParameterType::Json, false, "InputTrack object"},
          {"path", EditorOperationParameterType::String, false, ".hinputtrack file, absolute or project-relative"},
          {"stop", EditorOperationParameterType::Bool, false, "true to stop the current track"}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             INPUT::InputService& input = SERVICES::GetInputService();
             if (parameters.value("stop", false)) {
                 input.StopPlayback();
                 return DescribePlayState();
             }
             if (aiPlaySession_ == nullptr || !aiPlaySession_->IsRunning() || aiOperationScene_ == nullptr)
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Start Play first.");
             INPUT::InputTrack track;
             std::string error;
             if (!ReadTrackParameter(parameters, aiOperationScene_->GetAssetDatabase().GetProjectRoot(), track,
                                     error) ||
                 !input.BeginPlayback(std::move(track), error))
                 return EDITOR::OperationFailure("INVALID_INPUT_TRACK", std::move(error));
             return DescribePlayState();
         }},
        EDITOR::EditorOperationKind::Session, modify,
        {"input", "replay", "keys", "simulate input", "输入", "模拟操作"});

    EDITOR::EditorOperationDefinition run{
        "play.run",
        "One call for a gameplay check: start Play if needed, play an optional input track, advance exactly ticks fixed "
        "ticks (lockstep), run actions (play a VFX or a Sequence) at given ticks, capture the game view at captureAt "
        "ticks, then pause. Poll play.run.status for captures, action results, warnings and errors.",
        "runtime",
        AgentRunParameters({"ticks",
                            EditorOperationParameterType::Int,
                            true,
                            "1 to 36000 fixed ticks",
                            {{"minimum", 1}, {"maximum", kMaximumRunTicks}}}),
        [this](const nlohmann::json& parameters) { return StartAgentPlayRun(parameters); }};
    run.parameters.push_back(
        {"pauseAfter", EditorOperationParameterType::Bool, false, "Pause when done (default true)"});
    run.entryPoint = true;
    add(std::move(run), EDITOR::EditorOperationKind::Session, modify,
        {"run", "test gameplay", "playtest", "跑一遍", "试玩", "自测"});
    add({"play.run.status",
         "Result of a play.run: pending until done, then captures, final Play state, warnings and errors.",
         "runtime",
         {{"runId", EditorOperationParameterType::Int, true, "Id returned by play.run"}},
         [this](const nlohmann::json& parameters) { return PollAgentPlayRun(parameters.at("runId").get<uint64_t>()); }},
        EDITOR::EditorOperationKind::Query, read, {});

    EDITOR::EditorOperationDefinition background{
        "play.background",
        "Play the current scene once in a separate headless editor, without saving it and without touching the "
        "user's editor, view or Play: the same run as play.run (optional input track, exactly ticks fixed ticks, "
        "actions at given ticks, game view captures at captureAt ticks, positions of trackObjects every 30 ticks), "
        "then captures, action results, positions and log warnings and errors. Poll play.background.status. Prefer "
        "this to play.run for gameplay checks while the user is working. Only the current scene's unsaved changes "
        "are carried over; other assets (materials, VFX, cameras) are read from disk, so save them first. After C++ "
        "changes, a successful project.build is used directly (module: projectBuild), so no project.reload is needed to "
        "test rules.",
        "runtime",
        AgentRunParameters({"ticks",
                            EditorOperationParameterType::Int,
                            false,
                            "Fixed ticks after Play starts, 1 to 7200 (default 600; 60 ticks per second of game time)",
                            {{"minimum", 1}, {"maximum", EDITOR::AGENT::kMaximumHeadlessTicks}}}),
        [this](const nlohmann::json& parameters) { return StartBackgroundPlay(parameters); }};
    background.parameters.push_back(
        {"quality",
         EditorOperationParameterType::String,
         false,
         "light (default: 1280x720, low GI and volumetrics, so it shares the GPU with the user) or project "
         "(1920x1080 at the project's render quality, when the captures must match the game's look)",
         {{"enum", nlohmann::json::array({"light", "project"})}}});
    background.entryPoint = true;
    add(std::move(background), EDITOR::EditorOperationKind::Session,
        EDITOR::EditorOperationPermission::ExecuteExternalProcess,
        {"background play", "test gameplay", "headless", "playtest", "后台试玩", "自测"});
    add({"play.background.status",
         "Result of play.background: pending while the engine runs, then captures, positions, log warnings and "
         "errors.",
         "runtime",
         {{"runId", EditorOperationParameterType::Int, false,
           "Optional id from play.background; only the latest run is "
           "kept"}},
         [this](const nlohmann::json& parameters) {
             if (parameters.contains("runId") && parameters["runId"].get<uint64_t>() != backgroundPlay_.RunId())
                 return EDITOR::OperationFailure("UNKNOWN_RUN", "Only the latest background run is kept.");
             return backgroundPlay_.Status();
         }},
        EDITOR::EditorOperationKind::Query, read, {});

    add({"runtime.objects.query",
         "Live runtime objects (the playing world during Play): world position and bounds, components and resolved "
         "collider shapes.",
         "runtime",
         {{"objectIds",
           EditorOperationParameterType::Json,
           false,
           "Scene object ids",
           {{"type", "array"}, {"items", {{"type", "integer"}}}}},
          {"keyword", EditorOperationParameterType::String, false, "Optional name substring."},
          {"limit",
           EditorOperationParameterType::Int,
           false,
           "1 to 64, default 32",
           {{"minimum", 1}, {"maximum", kMaximumRuntimeObjects}}}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             if (aiOperationScene_ == nullptr)
                 return EDITOR::OperationFailure("NO_SCENE", "No scene is open.");
             std::vector<uint64_t> ids;
             for (const nlohmann::json& id : parameters.value("objectIds", nlohmann::json::array()))
                 ids.push_back(id.get<uint64_t>());
             const std::string contains = parameters.value("keyword", std::string{});
             const size_t limit = parameters.value("limit", size_t{32});
             nlohmann::json objects = nlohmann::json::array();
             bool truncated = false;
             for (const auto& object : aiOperationScene_->GetWorld().GetObjects()) {
                 const SceneObjectId id = object->GetDocumentId();
                 if ((!ids.empty() && std::find(ids.begin(), ids.end(), id.value) == ids.end()) ||
                     (!contains.empty() && object->GetName().find(contains) == std::string::npos))
                     continue;
                 if (objects.size() >= limit) {
                     truncated = true;
                     break;
                 }
                 const auto world = object->GetTransform().GetWorldMatrix();
                 nlohmann::json entry{
                     {"objectId", id.value},
                     {"name", object->GetName()},
                     {"worldPosition", JsonMath::ToJsonArray(MATH::Vec3{world.m[3][0], world.m[3][1], world.m[3][2]})}};
                 if (const Bounds bounds = EDITOR::ObserveSceneObjectBounds(*aiOperationScene_, id);
                     BOUNDS::IsUsable(bounds))
                     entry["worldBounds"] = {{"min", JsonMath::ToJsonArray(bounds.min)},
                                             {"max", JsonMath::ToJsonArray(bounds.max)}};
                 nlohmann::json components = nlohmann::json::array();
                 nlohmann::json projectFields = nlohmann::json::object();
                 for (const auto& component : object->GetComponents()) {
                     components.push_back(std::string(component->GetTypeName()));
                     // ゲームの部品は今の値（Play 中の世界の FIELD）も返す。
                     const ComponentTypeInfo* info =
                         aiOperationScene_->GetComponentRegistry().Find(component->GetTypeName());
                     if (info != nullptr && info->registrationSource == ComponentRegistrationSource::GameProject) {
                         nlohmann::json fields = nlohmann::json::object();
                         component->Serialize(fields);
                         projectFields[std::string(component->GetTypeName())] = std::move(fields);
                     }
                 }
                 entry["components"] = std::move(components);
                 if (!projectFields.empty())
                     entry["fields"] = std::move(projectFields);
                 if (const auto* collider = object->GetComponent<ColliderComponent>()) {
                     nlohmann::json shapes = nlohmann::json::array();
                     for (const ResolvedColliderShape& shape : collider->ResolveShapes())
                         shapes.push_back({{"shape", TEXT::EnumToName(kColliderShapeTypeNames, shape.type, "Box")},
                                           {"center", JsonMath::ToJsonArray(shape.center)},
                                           {"size", JsonMath::ToJsonArray(shape.size)},
                                           {"radius", shape.radius},
                                           {"height", shape.height}});
                     entry["colliderShapes"] = std::move(shapes);
                 }
                 objects.push_back(std::move(entry));
             }
             return EDITOR::OperationOk("Runtime objects.", {{"play", aiOperationScene_->IsRuntimePlayActive()},
                                                             {"objects", std::move(objects)},
                                                             {"truncated", truncated}});
         }},
        EDITOR::EditorOperationKind::Query, read, {"runtime", "position", "collider", "运行时", "位置", "碰撞"});
    add({"runtime.physics.raycast",
         "Cast a ray into the playing world's physics and return the first hit object, point, normal and distance.",
         "runtime",
         {{"origin", EditorOperationParameterType::Json, true, "World [x, y, z]"},
          {"direction", EditorOperationParameterType::Json, true, "World [x, y, z]; normalized here"},
          {"maxDistance",
           EditorOperationParameterType::Float,
           false,
           "Default 1000 m",
           {{"minimum", 0.001}, {"maximum", 100000.0}}}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             if (aiOperationScene_ == nullptr || !aiOperationScene_->IsRuntimePlayActive())
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Physics queries need a running Play session.");
             World& world = aiOperationScene_->GetWorld();
             const PHYSICS::PhysicsWorldService* physics = world.Services().Find<PHYSICS::PhysicsWorldService>();
             if (physics == nullptr)
                 return EDITOR::OperationFailure("PHYSICS_UNAVAILABLE", "This world has no physics.");
             PHYSICS::PhysicsRaycastQuery query{};
             MATH::Vec3 direction{};
             if (!ReadVec3Parameter(parameters, "origin", query.origin) ||
                 !ReadVec3Parameter(parameters, "direction", direction))
                 return EDITOR::OperationFailure("INVALID_RAY", "origin and direction must be [x, y, z].");
             const float length =
                 std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
             if (!(length > 1e-6f))
                 return EDITOR::OperationFailure("INVALID_RAY", "direction must not be zero.");
             query.direction = {direction.x / length, direction.y / length, direction.z / length};
             query.maxDistance = parameters.value("maxDistance", 1000.0f);
             PHYSICS::PhysicsHit hit{};
             if (!physics->Raycast(query, hit))
                 return EDITOR::OperationOk("No hit.", {{"hit", false}});
             nlohmann::json data{{"hit", true},
                                 {"position", JsonMath::ToJsonArray(hit.position)},
                                 {"normal", JsonMath::ToJsonArray(hit.normal)},
                                 {"distance", hit.distance},
                                 {"isTrigger", hit.isTrigger}};
             if (const GameObject* object = world.FindObject(hit.object)) {
                 data["objectId"] = object->GetDocumentId().value;
                 data["name"] = object->GetName();
             }
             return EDITOR::OperationOk("Hit.", std::move(data));
         }},
        EDITOR::EditorOperationKind::Query, read, {"raycast", "hit test", "collision check", "射线", "碰撞检测"});
    add({"runtime.navigation.path",
         "Find a path on the playing world's navigation mesh and return its points, length and status.",
         "runtime",
         {{"start", EditorOperationParameterType::Json, true, "World [x, y, z]"},
          {"end", EditorOperationParameterType::Json, true, "World [x, y, z]"},
          {"halfExtents", EditorOperationParameterType::Json, false, "Search box [x, y, z]; default [4, 8, 4]"}},
         [this](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             if (aiOperationScene_ == nullptr || !aiOperationScene_->IsRuntimePlayActive())
                 return EDITOR::OperationFailure("PLAY_NOT_RUNNING", "Navigation queries need a running Play session.");
             World& world = aiOperationScene_->GetWorld();
             NAVIGATION::NavigationWorldService* navigation =
                 world.Services().Find<NAVIGATION::NavigationWorldService>();
             if (navigation == nullptr)
                 return EDITOR::OperationFailure("NAVIGATION_UNAVAILABLE", "This world has no navigation.");
             MATH::Vec3 start{};
             MATH::Vec3 end{};
             MATH::Vec3 halfExtents{4.0f, 8.0f, 4.0f};
             if (!ReadVec3Parameter(parameters, "start", start) || !ReadVec3Parameter(parameters, "end", end) ||
                 (parameters.contains("halfExtents") && !ReadVec3Parameter(parameters, "halfExtents", halfExtents)))
                 return EDITOR::OperationFailure("INVALID_POINT", "start, end and halfExtents must be [x, y, z].");
             constexpr uint32_t kCapacity = 256u;
             std::vector<MATH::Vec3> points(kCapacity);
             std::vector<uint8_t> flags(kCapacity);
             const NAVIGATION::PathResult path =
                 navigation->FindPath(world, start, end, halfExtents, points.data(), flags.data(), kCapacity);
             nlohmann::json pointsJson = nlohmann::json::array();
             for (uint32_t point = 0u; point < (std::min)(path.pointCount, kCapacity); ++point)
                 pointsJson.push_back(JsonMath::ToJsonArray(points[point]));
             return EDITOR::OperationOk("Path query done.", {{"status", static_cast<int>(path.status)},
                                                             {"partial", path.partial},
                                                             {"pathLength", path.pathLength},
                                                             {"points", std::move(pointsJson)}});
         }},
        EDITOR::EditorOperationKind::Query, read, {"navigation", "path", "pathfinding", "寻路", "导航"});
    add({"log.read",
         "Editor and game log records after a sequence number. Use nextSince for the following call.",
         "runtime",
         {{"since",
           EditorOperationParameterType::Int,
           false,
           "Return records after this sequence (default 0)",
           {{"minimum", 0}}},
          {"minLevel",
           EditorOperationParameterType::String,
           false,
           "info (default), warning or error",
           {{"enum", {"info", "warning", "error"}}}},
          {"contains", EditorOperationParameterType::String, false, "Text in the message or source"},
          {"limit",
           EditorOperationParameterType::Int,
           false,
           "1 to 500, default 100",
           {{"minimum", 1}, {"maximum", kMaximumLogRecords}}}},
         [](const nlohmann::json& parameters) -> EDITOR::EditorOperationResult {
             const std::string level = parameters.value("minLevel", std::string("info"));
             const CORE::LogLevel minimum = level == "error"     ? CORE::LogLevel::Error
                                            : level == "warning" ? CORE::LogLevel::Warn
                                                                 : CORE::LogLevel::Info;
             const CORE::LogHistoryInfo info = CORE::GetLogHistoryInfo();
             return EDITOR::OperationOk("Log records.",
                                        {{"records", ReadLogs(parameters.value("since", uint64_t{0}), minimum,
                                                              parameters.value("limit", size_t{100}),
                                                              parameters.value("contains", std::string{}))},
                                         {"nextSince", info.latestSequence},
                                         {"warnings", info.warnings},
                                         {"errors", info.errors},
                                         {"logFile", TEXT::PathToUtf8(CORE::GetLogFilePath())}});
         }},
        EDITOR::EditorOperationKind::Query, read, {"log", "errors", "warnings", "console", "日志", "报错"});
}

EDITOR::EditorOperationResult DocumentSceneEditorController::DescribePlayState() const {
    nlohmann::json data{{"state", "stopped"}, {"pending", false}};
    if (aiPlaySession_ != nullptr) {
        const EDITOR::EditorPlayState state = aiPlaySession_->GetState();
        data["state"] = TEXT::EnumToName(kPlayStateNames, state, "stopped");
        data["pending"] = aiPlaySession_->HasPendingStart() || aiPlaySession_->IsTransitioning();
        if (!aiPlaySession_->GetStatusMessage().empty())
            data["message"] = aiPlaySession_->GetStatusMessage();
    }
    const uint32_t lockstep = TIME::GetLockstepFramesRemaining();
    data["tick"] = TIME::GetFrameContext().fixedTickIndex;
    data["lockstepTicksRemaining"] = lockstep;
    if (lockstep > 0u)
        data["pending"] = true;
    const INPUT::InputService::PlaybackStatus playback = SERVICES::GetInputService().GetPlaybackStatus();
    if (playback.active)
        data["inputTrack"] = {{"tick", playback.tick}, {"length", playback.length}};
    if (data["pending"].get<bool>())
        data["poll"] = {{"operation", "play.status"}, {"parameters", nlohmann::json::object()}};
    return EDITOR::OperationOk("Play state.", std::move(data));
}

EDITOR::EditorOperationResult DocumentSceneEditorController::StartAgentPlay() {
    if (aiPlaySession_ == nullptr || aiOperationScene_ == nullptr)
        return EDITOR::OperationFailure("NO_SCENE", "No scene is open.");
    if (aiPlaySession_->IsRunning() || aiPlaySession_->IsTransitioning() || aiPlaySession_->HasPendingStart())
        return DescribePlayState();
    DocumentSceneBase& scene = *aiOperationScene_;
    if (!scene.GetCurrentSceneAssetGuid().IsValid())
        return EDITOR::OperationFailure("SCENE_NOT_SAVED", "Play needs the scene saved as an asset first.");
    // 編集器の Play ボタンは開始前に保存する。智能体からは保存（利用者の承認が要る）と開始を分ける。
    if (HasKnownUnsavedProjectChanges(scene) || renderQualitySavePending_) {
        EDITOR::EditorOperationResult result = EDITOR::OperationFailure(
            "UNSAVED_CHANGES", "Save the open documents before Play; editor.save_all asks the user for approval.");
        result.hints.push_back("Call editor.save_all, wait for approval, then play.start again.");
        return result;
    }
    CinematicsWorkspace().PrepareForRuntimePlay(scene);
    aiPlaySession_->RequestEmbeddedStart();
    return DescribePlayState();
}

EDITOR::EditorOperationResult DocumentSceneEditorController::StartAgentPlayRun(const nlohmann::json& parameters) {
    if (agentPlayRun_ && agentPlayRun_->phase != EDITOR::AGENT::AgentPlayRun::Phase::Done &&
        agentPlayRun_->phase != EDITOR::AGENT::AgentPlayRun::Phase::Failed)
        return EDITOR::OperationFailure("RUN_IN_PROGRESS", "Another play.run is still in progress.");
    if (aiOperationScene_ == nullptr)
        return EDITOR::OperationFailure("NO_SCENE", "No scene is open.");
    EDITOR::AGENT::AgentPlayRun run{};
    if (EDITOR::EditorOperationResult read =
            ReadAgentPlayRun(parameters, aiOperationScene_->GetAssetDatabase().GetProjectRoot(), run);
        !read.ok)
        return read;
    if (aiPlaySession_ == nullptr || !aiPlaySession_->IsRunning()) {
        const EDITOR::EditorOperationResult started = StartAgentPlay();
        if (!started.ok)
            return started;
    }
    run.id = nextAgentPlayRunId_++;
    run.logSequenceAtStart = CORE::GetLogHistoryInfo().latestSequence;
    agentPlayRun_ = std::move(run);
    return PollAgentPlayRun(agentPlayRun_->id);
}

void DocumentSceneEditorController::TickAgentPlayRun() {
    INPUT::InputService& input = SERVICES::GetInputService();
    // --agent-play-run（後台試玩・hikari headless の無頭の编辑器）：場面が開いたら依頼の play.run を一回走らせ、
    // 終わったら同じ目录の result.json に play.run.status と同じ結果を書く（起動した側が読んで引擎を止める）。
    if (pendingBackgroundRun_ && aiOperationScene_ != nullptr && aiPlaySession_ != nullptr) {
        const std::filesystem::path request = *std::exchange(pendingBackgroundRun_, std::nullopt);
        nlohmann::json parameters;
        (void)SERIALIZATION::JSON::ReadJsonFile(request,
                                                parameters); // 読めない依頼は null のまま下で INVALID_REQUEST にする。
        // 起動の間の警告とエラーも結果に入れる。長い回では日志の履歴から押し出されるので、始める前に取っておく。
        // この回の分を食わないよう、起動の分は kMaximumStartupLogRecords 件まで（省いた件数は problemsTruncated）。
        ProblemRecords startupProblems = ReadProblems(0u, kMaximumStartupLogRecords);
        // 依頼は登録操作を通らないので、play.run の引数宣言で検証してから始める。
        const EDITOR::EditorOperationDefinition* definition = operationRegistry_.Find("play.run");
        EDITOR::EditorOperationResult started =
            !parameters.is_object() || definition == nullptr
                ? EDITOR::OperationFailure("INVALID_REQUEST", "The run request is not JSON.")
                : operationRegistry_.Validate(*definition, parameters);
        if (started.ok)
            started = StartAgentPlayRun(parameters);
        backgroundResult_ = request.parent_path() / "result.json";
        if (started.ok) {
            agentPlayRun_->startupProblems = std::move(startupProblems.records);
            agentPlayRun_->startupProblemsOmitted = startupProblems.omitted;
        } else {
            started.data["problems"] = std::move(startupProblems.records);
            if (startupProblems.omitted != 0u)
                started.data["problemsTruncated"] = {{"startup", startupProblems.omitted}, {"run", 0u}};
            WriteBackgroundResult(started);
        }
    }
    if (backgroundResult_ && agentPlayRun_ &&
        (agentPlayRun_->phase == EDITOR::AGENT::AgentPlayRun::Phase::Done ||
         agentPlayRun_->phase == EDITOR::AGENT::AgentPlayRun::Phase::Failed))
        WriteBackgroundResult(PollAgentPlayRun(agentPlayRun_->id));
    if (!agentPlayRun_)
        return;
    using Phase = EDITOR::AGENT::AgentPlayRun::Phase;
    EDITOR::AGENT::AgentPlayRun& run = *agentPlayRun_;
    const auto fail = [this, &run](std::string message) {
        run.phase = Phase::Failed;
        run.error = std::move(message);
        TIME::SetLockstepFrames(0u);
        if (aiOperationScene_ != nullptr)
            aiOperationScene_->SetViewCameraOverride(std::nullopt);
    };
    // 動作表：elapsed に達した動作を順に実行する。失敗しても運行は続け、結果の actions と日志（problems）に残す。
    const auto runDueActions = [this, &run](uint64_t elapsed) {
        while (run.nextAction < run.actions.size() && elapsed >= run.actions[run.nextAction].tick) {
            const EDITOR::AGENT::AgentPlayRun::Action& action = run.actions[run.nextAction++];
            const EDITOR::EditorOperationResult result =
                operationRegistry_.Execute(action.operation, action.parameters);
            nlohmann::json entry{{"index", action.index},         {"tick", action.tick}, {"executedTick", elapsed},
                                 {"operation", action.operation}, {"ok", result.ok},     {"code", result.code},
                                 {"message", result.message}};
            if (!result.details.empty())
                entry["details"] = result.details;
            if (!result.ok)
                HIKARI_LOG_WARN("[PlayRun] actions[" + std::to_string(action.index) + "] " + action.operation +
                                " at tick " + std::to_string(action.tick) + " failed: " + result.code + " " +
                                result.message);
            run.actionResults.push_back(std::move(entry));
        }
    };
    // 時刻に達した截图を頼み、次のフレームの主ビューの機位を決める。tick N の截图は N − 1 の時に頼む：頼んだ截图は次の
    // フレームの呈現が記録するので、そのフレームがちょうど N tick 目になる（tick 0 は tick 1 と同じフレーム）。前の分が
    // 撮れるのを待たず、同時に何枚でも在途にできる。
    const auto requestDueCaptures = [this, &run](uint64_t elapsed) {
        const World& world = aiOperationScene_->GetWorld();
        while (run.nextCapture < run.captureSchedule.size() &&
               elapsed + 1u >= run.captureSchedule[run.nextCapture].tick) {
            const EDITOR::AGENT::AgentPlayRun::Capture& scheduled = run.captureSchedule[run.nextCapture++];
            if (!SERVICES::IsEditorGameViewportVisible()) {
                nlohmann::json entry{{"requestedTick", scheduled.tick},
                                     {"ok", false},
                                     {"message", "Show the Game View / output monitor before capturing game output."}};
                run.captures.push_back(std::move(entry));
                continue;
            }
            if (scheduled.camera && scheduled.camera->orbit &&
                world.FindObject(scheduled.camera->objectId) == nullptr) {
                run.captures.push_back(
                    {{"requestedTick", scheduled.tick},
                     {"ok", false},
                     {"code", "OBJECT_NOT_FOUND"},
                     {"message", "The capture camera's objectId " + std::to_string(scheduled.camera->objectId.value) +
                                     " is not in the running scene."}});
                continue;
            }
            const EDITOR::EditorOperationResult capture = EDITOR::StartEditorPreviewCapture(
                RENDER3D::kPrimaryRenderViewId,
                aiOperationScene_->GetAssetDatabase().GetLibraryRoot() / "EditorAI" / "Captures");
            if (capture.ok && capture.data.contains("poll")) {
                run.pendingCaptures.push_back({capture.data["poll"]["parameters"].value("captureId", uint64_t{0}),
                                               scheduled.tick, scheduled.camera.has_value()});
            } else {
                nlohmann::json entry{
                    {"requestedTick", scheduled.tick}, {"ok", capture.ok}, {"message", capture.message}};
                if (capture.ok && capture.data.contains("images") && !capture.data["images"].empty())
                    entry["path"] = capture.data["images"][0].value("path", std::string{});
                run.captures.push_back(std::move(entry));
            }
        }
        // 次のフレームの主ビューの機位：まだ記録していない最初の截图（記録するフレームが elapsed + 1 以後）の機位。
        // 物体の周りで物体が無い時と、ゲームの相机の截图・後ろに截图が無い時はゲームの相机。
        std::optional<CAMERA::ViewCameraOverride> wanted{};
        for (const EDITOR::AGENT::AgentPlayRun::Capture& capture : run.captureSchedule) {
            if (capture.FrameTick() < elapsed + 1u)
                continue;
            if (capture.camera && (!capture.camera->orbit || world.FindObject(capture.camera->objectId) != nullptr))
                wanted = capture.camera;
            break;
        }
        if (wanted.has_value() == run.appliedCamera.has_value() &&
            (!wanted || CAMERA::SameViewpoint(*wanted, *run.appliedCamera)))
            return;
        if (wanted)
            wanted->revision = ++run.viewOverrideRevision;
        run.appliedCamera = wanted;
        aiOperationScene_->SetViewCameraOverride(wanted);
        // 変えた機位は次のフレームから効く。その番号を残して、截图が切り替えから何フレーム目かを結果に書く。
        run.cameraCutFrames.push_back(TIME::GetFrameContext().frameIndex + 1u);
    };
    if (run.phase == Phase::Done || run.phase == Phase::Failed)
        return;
    const bool starting =
        aiPlaySession_ != nullptr &&
        (aiPlaySession_->HasPendingStart() || aiPlaySession_->GetState() == EDITOR::EditorPlayState::Starting);
    if (aiPlaySession_ == nullptr || (!aiPlaySession_->IsRunning() && !starting)) {
        fail(aiPlaySession_ != nullptr && !aiPlaySession_->GetStatusMessage().empty()
                 ? aiPlaySession_->GetStatusMessage()
                 : "Play stopped before the run finished.");
        return;
    }
    const uint64_t now = TIME::GetFrameContext().fixedTickIndex;
    if (run.phase == Phase::WaitingForPlay) {
        if (!aiPlaySession_->IsRunning())
            return;
        if (aiPlaySession_->IsPaused())
            aiPlaySession_->TogglePause();
        std::string error;
        if (run.input && !input.BeginPlayback(*run.input, error)) {
            fail(std::move(error));
            return;
        }
        run.startTick = now;
        run.startFrame = TIME::GetFrameContext().frameIndex;
        TIME::SetLockstepFrames(run.ticks);
        run.phase = Phase::Running;
        // tick 0 の動作は最初の前進の前に実行する。tick 0 と tick 1 の截图は、その最初の前進のフレームが記録する。
        runDueActions(0u);
        requestDueCaptures(0u);
        return;
    }
    const uint64_t elapsed = now - run.startTick;
    // 同じ tick の動作は、その tick の截图の依頼より先に実行する。
    runDueActions(elapsed);
    if (run.perfTo != 0u && !run.perfReport && elapsed >= run.perfFrom)
        StartRunPerf(run);
    if (!run.trackObjects.empty() && elapsed >= run.nextSampleTick && elapsed <= run.ticks) {
        run.samples.push_back(SampleTrackedObjects(aiOperationScene_->GetWorld(), run.trackObjects, elapsed));
        run.nextSampleTick = elapsed + kTrackSampleTicks;
    }
    // 撮れた截图を受け取る。
    for (auto pending = run.pendingCaptures.begin(); pending != run.pendingCaptures.end();) {
        const EDITOR::EditorOperationResult capture = EDITOR::PollEditorPreviewCapture(pending->captureId);
        if (capture.ok && capture.data.value("pending", false)) {
            ++pending;
            continue;
        }
        nlohmann::json entry{{"requestedTick", pending->tick}, {"ok", capture.ok}};
        if (capture.ok && capture.data.contains("images") && !capture.data["images"].empty())
            entry["path"] = capture.data["images"][0].value("path", std::string{});
        else if (!capture.ok)
            entry["message"] = capture.message;
        const uint64_t frameIndex = capture.data.value("frameIndex", uint64_t{0});
        entry["frameIndex"] = frameIndex;
        if (capture.ok) {
            // 実際に撮れたフレームの tick（運行の始まりから数える simulatedTick と、ゲームのコードが数える絶対の
            // fixedTickIndex）、実際に描いた相机、機位が切り替わってから何フレーム目か。
            const uint64_t fixedTick = capture.data.value("fixedTickIndex", uint64_t{0});
            entry["simulatedTick"] = fixedTick >= run.startTick ? fixedTick - run.startTick : uint64_t{0};
            entry["fixedTickIndex"] = fixedTick;
            nlohmann::json camera{{"source", pending->customCamera ? "custom" : "game"}};
            if (const auto rendered = capture.data.find("camera");
                rendered != capture.data.end() && rendered->value("valid", false)) {
                camera["position"] = (*rendered)["position"];
                camera["target"] = (*rendered)["target"];
                camera["fovDegrees"] = rendered->value("verticalFovRadians", 0.0f) * 180.0f / std::numbers::pi_v<float>;
            }
            entry["camera"] = std::move(camera);
            uint64_t lastCutFrame = run.startFrame;
            for (const uint64_t cutFrame : run.cameraCutFrames) {
                if (cutFrame <= frameIndex)
                    lastCutFrame = (std::max)(lastCutFrame, cutFrame);
            }
            entry["framesSinceCut"] = frameIndex >= lastCutFrame ? frameIndex - lastCutFrame : uint64_t{0};
        }
        run.captures.push_back(std::move(entry));
        pending = run.pendingCaptures.erase(pending);
    }
    requestDueCaptures(elapsed);
    if (run.phase == Phase::Running && TIME::GetLockstepFramesRemaining() == 0u && elapsed >= run.ticks) {
        run.phase = Phase::Finishing;
        // 終点の位置は锁歩が終わったこのフレームで取る（Finishing の間、世界は実時間で進み続ける）。
        if (!run.trackObjects.empty() && (run.samples.empty() || run.samples.back()["tick"] != run.ticks))
            run.samples.push_back(SampleTrackedObjects(aiOperationScene_->GetWorld(), run.trackObjects, run.ticks));
    }
    // perf の捕獲は最後の標本の GPU 時間を数フレーム後に回収するので、それも待つ。
    const bool perfPending = run.perfReport && run.perfReport->is_null();
    if (run.phase == Phase::Finishing && run.pendingCaptures.empty() && run.nextCapture >= run.captureSchedule.size() &&
        !perfPending) {
        // 撮れた順は頼んだ順と限らない（失敗した分は先に入る）ので、tick の順に並べる。
        std::stable_sort(run.captures.begin(), run.captures.end(),
                         [](const nlohmann::json& left, const nlohmann::json& right) {
                             return left.value("requestedTick", 0u) < right.value("requestedTick", 0u);
                         });
        if (run.contactSheet)
            run.contactSheetResult = WriteRunContactSheet(run, aiOperationScene_->GetAssetDatabase().GetLibraryRoot() /
                                                                   "EditorAI" / "Captures");
        aiOperationScene_->SetViewCameraOverride(std::nullopt);
        run.gameRuntime = GAME::DescribeGameRuntime(aiOperationScene_->GetWorld());
        if (run.pauseAfter && aiPlaySession_->IsRunning() && !aiPlaySession_->IsPaused())
            aiPlaySession_->TogglePause();
        run.phase = Phase::Done;
    }
}

void DocumentSceneEditorController::WriteBackgroundResult(const EDITOR::EditorOperationResult& result) {
    const std::filesystem::path path = *std::exchange(backgroundResult_, std::nullopt);
    const nlohmann::json written{
        {"ok", result.ok}, {"code", result.code}, {"message", result.message}, {"data", result.data}};
    // 読む側が書きかけを読まないよう、別名で書いてから置き換える。
    const std::filesystem::path temporary = path.parent_path() / "result.json.tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << written.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error)
        HIKARI_LOG_ERROR("[BackgroundPlay] Could not write " + TEXT::PathToUtf8(path) + ": " + error.message());
}

EDITOR::EditorOperationResult DocumentSceneEditorController::PollAgentPlayRun(uint64_t runId) const {
    if (!agentPlayRun_ || agentPlayRun_->id != runId)
        return EDITOR::OperationFailure("UNKNOWN_RUN", "No play.run with this id; only the latest run is kept.");
    using Phase = EDITOR::AGENT::AgentPlayRun::Phase;
    const EDITOR::AGENT::AgentPlayRun& run = *agentPlayRun_;
    const bool pending = run.phase != Phase::Done && run.phase != Phase::Failed;
    const uint64_t now = TIME::GetFrameContext().fixedTickIndex;
    nlohmann::json data{{"runId", run.id},
                        {"pending", pending},
                        {"ticks", run.ticks},
                        {"startTick", run.startTick},
                        {"completedTicks", run.phase == Phase::WaitingForPlay
                                               ? 0u
                                               : (std::min)(now - run.startTick, uint64_t{run.ticks})},
                        {"captures", run.captures}};
    if (!run.contactSheetResult.is_null())
        data["contactSheet"] = run.contactSheetResult;
    if (!run.actions.empty())
        data["actions"] = run.actionResults;
    if (pending) {
        data["poll"] = {{"operation", "play.run.status"}, {"parameters", {{"runId", run.id}}}};
        return EDITOR::OperationOk("Run in progress.", std::move(data));
    }
    nlohmann::json problems = run.startupProblems;
    ProblemRecords runProblems = ReadProblems(run.logSequenceAtStart, kMaximumRunLogRecords - problems.size());
    for (nlohmann::json& record : runProblems.records)
        problems.push_back(std::move(record));
    data["problems"] = std::move(problems);
    if (run.startupProblemsOmitted != 0u || runProblems.omitted != 0u)
        data["problemsTruncated"] = {{"startup", run.startupProblemsOmitted}, {"run", runProblems.omitted}};
    if (!run.samples.empty())
        data["tracked"] = ThinSamples(run.samples);
    if (run.perfReport)
        data["perf"] = DescribeRunPerf(run);
    if (!run.gameRuntime.is_null()) {
        // ゲームの代码：出錯で止まった物と、型ごとの時間（perf の区間に限らず Play の間の平均）。
        data["game"] = run.gameRuntime;
        if (run.perfReport && data.contains("perf"))
            data["perf"]["gameCode"] = run.gameRuntime.value("timings", nlohmann::json::array());
    }
    data["play"] = DescribePlayState().data;
    if (run.phase == Phase::Failed) {
        EDITOR::EditorOperationResult result = EDITOR::OperationFailure("RUN_FAILED", run.error);
        result.data = std::move(data);
        return result;
    }
    return EDITOR::OperationOk("Run finished.", std::move(data));
}

EDITOR::EditorOperationResult DocumentSceneEditorController::StartBackgroundPlay(const nlohmann::json& parameters) {
    if (aiOperationScene_ == nullptr)
        return EDITOR::OperationFailure("NO_SCENE", "No scene is open.");
    DocumentSceneBase& scene = *aiOperationScene_;
    const AssetDatabase& assets = scene.GetAssetDatabase();
    EDITOR::BackgroundPlayRun::Request request;
    request.engine = PLATFORM::GetExecutablePath();
    request.descriptor = EDITOR::AGENT::FindProjectDescriptor(assets.GetProjectRoot());
    request.libraryRoot = assets.GetLibraryRoot();
    request.runRoot =
        (headlessSession_.empty() ? assets.GetLibraryRoot() / "EditorAI"
                                  : EDITOR::AGENT::HeadlessSessionFolder(assets.GetLibraryRoot(), headlessSession_)) /
        "BackgroundPlay";
    // 编辑器と同じ项目模块で遊ばせる。project.build がそれより新しい模块を作っていればそれを使う
    // （C++ の规则を直すたびに编辑器を重载しなくても試せる）。
    request.projectModule = ReadRuntimeCommandLinePath(L"--project-module").value_or(std::filesystem::path{});
    request.moduleSource = "loaded";
    if (const std::filesystem::path built = projectCodeJob_.BuiltModule(); !built.empty()) {
        std::error_code error;
        const bool newer =
            request.projectModule.empty() || std::filesystem::last_write_time(built, error) >
                                                 std::filesystem::last_write_time(request.projectModule, error);
        if (!error && newer) {
            request.projectModule = built;
            request.moduleSource = "projectBuild";
        }
    }
    request.sceneGuid = scene.GetCurrentSceneAssetGuid().value;
    request.scene = &scene.GetSceneDocument();
    EDITOR::AGENT::AgentPlayRun checked{};
    if (EDITOR::EditorOperationResult read = ReadAgentPlayRun(parameters, assets.GetProjectRoot(), checked); !read.ok)
        return read;
    request.run = parameters;
    request.run.erase("quality");
    request.run["ticks"] = checked.ticks;
    request.run["pauseAfter"] = false;
    // 相対の path は依頼を読む後ろの编辑器でも项目根から解ける。
    request.projectQuality = parameters.value("quality", std::string("light")) == "project";
    return backgroundPlay_.Start(request);
}

} // namespace HIKARI
