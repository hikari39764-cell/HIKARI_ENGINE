#include "Core/Text/HIKARI_UtfPath.h"
#include "HIKARI_EditorAuthoringPreview.h"
#include "HIKARI_EditorAuthoringSessionHost.h"
#include "Core/HIKARI_AssetGuid.h"
#include "Core/Math/HIKARI_MathValidation.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"
#include <atomic>
#include <cstdio>
#include "Editor/Preview/HIKARI_EditorPreviewCapture.h"

namespace HIKARI::EDITOR {
namespace {
std::atomic<uint64_t> nextViewId{1024};
}
uint64_t AllocateAuthoringPreviewViewId() noexcept { return nextViewId.fetch_add(1); }

EditorOperationResult ReadPreviewTimes(const nlohmann::json& parameters, float fallbackSeconds,
                                       std::vector<float>& times) {
    times.clear();
    if (!parameters.contains("times")) {
        times.push_back(parameters.value("time", fallbackSeconds));
        return OperationOk(std::string{});
    }
    const nlohmann::json& list = parameters["times"];
    bool valid = list.is_array() && !list.empty() && list.size() <= kMaximumAuthoringPreviewTimes;
    for (size_t index = 0; valid && index < list.size(); ++index) {
        valid = list[index].is_number() && MATH::IsFinite(list[index].get<float>()) && list[index].get<float>() >= 0.0f;
        if (valid)
            times.push_back(list[index].get<float>());
    }
    if (!valid) {
        times.clear();
        return OperationFailure("INVALID_TIMES", "times must list 1 to " +
                                                     std::to_string(kMaximumAuthoringPreviewTimes) +
                                                     " non-negative seconds values.");
    }
    return OperationOk(std::string{});
}

EditorOperationResult ReadPreviewContactSheet(const nlohmann::json& parameters,
                                              std::optional<ContactSheetLayout>& layout, bool requireTimes) {
    layout.reset();
    const auto sheet = parameters.find("contactSheet");
    if (sheet == parameters.end())
        return OperationOk(std::string{});
    ContactSheetLayout parsed{};
    std::string error;
    if (requireTimes && !parameters.contains("times"))
        return OperationFailure("INVALID_CONTACT_SHEET", "contactSheet needs times.");
    if (!ReadContactSheetLayout(*sheet, parsed, error))
        return OperationFailure("INVALID_CONTACT_SHEET", std::move(error));
    layout = parsed;
    return OperationOk(std::string{});
}

nlohmann::json WriteLabelledContactSheet(const std::vector<ContactSheetCell>& cells, const ContactSheetLayout& layout) {
    // 出力は最初のコマと同じ場所に置く。
    const std::filesystem::path folder = cells.empty() ? std::filesystem::path{} : cells.front().image.parent_path();
    const EditorOperationResult written =
        WriteContactSheet(cells, layout, folder / (GenerateAssetGuid().value + "_sheet.png"));
    if (!written.ok)
        return {{"error", written.code + ": " + written.message}};
    return written.data;
}

nlohmann::json WriteTimelineContactSheet(const nlohmann::json& images, const std::vector<float>& times,
                                         const ContactSheetLayout& layout) {
    std::vector<ContactSheetCell> cells;
    for (size_t index = 0; index < images.size() && index < times.size(); ++index) {
        if (!images[index].contains("path") || !images[index]["path"].is_string())
            continue;
        char label[32];
        std::snprintf(label, sizeof(label), "%.2fs", times[index]);
        cells.push_back({TEXT::PathFromUtf8(images[index]["path"].get<std::string>()), label});
    }
    return WriteLabelledContactSheet(cells, layout);
}
EditorAuthoringPreview::~EditorAuthoringPreview() { Cancel(); }

EditorOperationResult EditorAuthoringPreview::Start(const std::filesystem::path& libraryRoot, nlohmann::json metadata) {
    if (pending_)
        return {false, "CAPTURE_BUSY", "A capture is already pending for this document."};
    const auto folder = libraryRoot / "EditorAI" / "Captures";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error)
        return {false, "CAPTURE_DIRECTORY_FAILED", error.message()};
    path_ = TEXT::PathToUtf8(folder / (GenerateAssetGuid().value + ".png"));
    metadata_ = std::move(metadata);
    pending_ = true;
    captureId_ = 0;
    error_.clear();
    return Pending();
}
EditorOperationResult EditorAuthoringPreview::Pending() const {
    auto data = metadata_;
    data["pending"] = true;
    data["stage"] = captureId_ ? "readback" : "render";
    data["poll"] = {{"operation", "authoring.capture_status"}, {"parameters", nlohmann::json::object()}};
    const auto output = RENDER3D::EDITORVIEW::GetOutput(viewId_);
    if (output.failure != RENDER3D::EDITORVIEW::EditorInteractiveViewFailure::None)
        data["renderFailure"] = RENDER3D::EDITORVIEW::GetEditorInteractiveViewFailureMessage(output.failure);
    return {true, "PENDING", captureId_ ? "正在读取预览图片" : "正在准备并渲染文档", std::move(data)};
}
void EditorAuthoringPreview::Tick(bool documentReady, nlohmann::json diagnostics) {
    if (pending_ && diagnostics.is_object())
        metadata_.update(diagnostics);
    if (pending_ && !captureId_ && error_.empty() && documentReady) {
        captureId_ = RENDER3D::EDITORVIEW::RequestViewCapture(viewId_, path_);
        if (!captureId_)
            error_ = "The capture queue could not accept this preview.";
    }
}
EditorOperationResult EditorAuthoringPreview::Poll(bool keepView) {
    if (!pending_)
        return {false, "NO_CAPTURE", "No capture is pending."};
    if (!error_.empty()) {
        Cancel();
        return {false, "CAPTURE_FAILED", error_, metadata_};
    }
    if (!captureId_)
        return Pending();
    auto result = PollEditorPreviewCapture(captureId_);
    if (result.ok && result.data.value("pending", false))
        return Pending();
    pending_ = false;
    if (!keepView)
        RENDER3D::EDITORVIEW::ClearRequest(viewId_);
    if (!result.ok)
        return result;
    result.data.update(metadata_);
    result.data["images"][0]["label"] = metadata_.value("label", std::string("Preview"));
    return result;
}
void EditorAuthoringPreview::Cancel() {
    if (captureId_ && pending_)
        RENDER3D::EDITORVIEW::CancelViewCapture(captureId_);
    pending_ = false;
    RENDER3D::EDITORVIEW::ClearRequest(viewId_);
}
} // namespace HIKARI::EDITOR
