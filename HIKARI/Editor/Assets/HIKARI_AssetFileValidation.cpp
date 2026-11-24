#include "Editor/Assets/HIKARI_AssetFileValidation.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/Importers/Policy/HIKARI_TextureImportPolicy.h"
#include "Assets/Vfx/Compiler/HIKARI_VfxCompiler.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJson.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "Scene/Sequencer/Assets/HIKARI_SequenceAsset.h"

namespace HIKARI::EDITOR {
namespace {

using Json = nlohmann::json;

constexpr std::string_view kVfxExtension = ".hvfx";
constexpr std::string_view kSequenceExtension = ".hsequence";

std::string LowerExtension(const std::filesystem::path& file) {
    std::string extension = TEXT::PathToUtf8(file.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

Json MakeDiagnostic(std::string_view severity, std::string_view code, std::string_view message,
                    std::string_view subjectId = {}, std::string_view path = {}) {
    Json diagnostic = Json::object();
    diagnostic["severity"] = severity;
    diagnostic["code"] = code;
    diagnostic["message"] = message;
    if (!subjectId.empty())
        diagnostic["subjectId"] = subjectId;
    if (!path.empty())
        diagnostic["path"] = path;
    return diagnostic;
}

std::string_view SeverityName(VFX::VfxDiagnosticSeverity severity) {
    switch (severity) {
    case VFX::VfxDiagnosticSeverity::Info: return "info";
    case VFX::VfxDiagnosticSeverity::Warning: return "warning";
    case VFX::VfxDiagnosticSeverity::Error: break;
    }
    return "error";
}

// 読み手の失敗文（"invalid VFX emitter document: emitters[1].modules.x.y has ..."）から欄のパスを取り出す。
std::string ExtractFieldPath(const std::string& message) {
    const size_t colon = message.find(": ");
    if (colon == std::string::npos)
        return {};
    const size_t start = colon + 2;
    const size_t end = message.find(' ', start);
    const std::string candidate = message.substr(start, end == std::string::npos ? end : end - start);
    static constexpr std::string_view kRootFields[]{"version", "name", "durationSeconds", "loop", "inputs", "emitters"};
    const bool pathLike = candidate.find_first_of(".[") != std::string::npos ||
                          std::find(std::begin(kRootFields), std::end(kRootFields), candidate) != std::end(kRootFields);
    return pathLike ? candidate : std::string{};
}

struct FileReport {
    std::string kind{};
    Json diagnostics = Json::array();
    bool unreadable = false;
};

void AddVfxDiagnostics(FileReport& report, const VFX::VfxAssetData& asset,
                       const std::vector<VFX::VfxDiagnostic>& diagnostics) {
    for (const VFX::VfxDiagnostic& diagnostic : diagnostics)
        report.diagnostics.push_back(MakeDiagnostic(SeverityName(diagnostic.severity), diagnostic.code,
                                                    diagnostic.message, diagnostic.subjectId,
                                                    VFX::LocateVfxSubject(asset, diagnostic.subjectId)));
}

FileReport ValidateVfxFile(const std::filesystem::path& file, const AssetDatabase* database, bool compile) {
    FileReport report{"vfx"};
    VFX::VfxAssetData asset{};
    std::string error{};
    if (!VFX::SERIALIZATION::LoadVfxSourceJsonUnvalidated(file, asset, error)) {
        report.diagnostics.push_back(
            MakeDiagnostic("error", "Vfx.InvalidDocument", error, {}, ExtractFieldPath(error)));
        return report;
    }
    // 既定は取り込みの最初の段（ValidateVfxAsset、全部の診断）。compile は続けて取り込みと同じ材質の組み立てまで行い、
    // 材質の命令・レジスタの予算超過（Vfx.MaterialBudget、使用量の情報も出る）をここで知らせる。
    std::vector<VFX::VfxDiagnostic> diagnostics =
        compile ? VFX::CompileVfxAsset(asset).diagnostics : VFX::ValidateVfxAsset(asset);
    if (database != nullptr) {
        VFX::AppendVfxTextureColorSpaceDiagnostics(
            asset,
            [database](const AssetGuid& guid) -> std::optional<TextureAssetColorSpace> {
                const AssetRecord* texture = database->FindByGuid(guid);
                if (texture == nullptr || texture->type != AssetType::Texture)
                    return std::nullopt;
                return ASSETS::IMPORT_POLICY::ResolveTextureImportSettings(texture->sourcePath,
                                                                           texture->meta.importSettingsJson)
                    .colorSpace;
            },
            diagnostics);
    }
    AddVfxDiagnostics(report, asset, diagnostics);
    return report;
}

FileReport ValidateSequenceFile(const std::filesystem::path& file) {
    FileReport report{"sequence"};
    SequenceAsset asset{};
    std::string error{};
    if (!LoadSequenceAsset(file, {}, asset, &error)) {
        report.diagnostics.push_back(MakeDiagnostic("error", "Sequence.InvalidDocument", error));
        return report;
    }
    for (const SequenceValidationIssue& issue : ValidateSequenceTracks(asset.sequence))
        report.diagnostics.push_back(
            MakeDiagnostic("error", "Sequence.InvalidTrack", issue.message, issue.track, "sequence." + issue.track));
    return report;
}

Json ToJson(const std::filesystem::path& file, const FileReport& report, size_t& errors, size_t& warnings) {
    size_t fileErrors = 0;
    size_t fileWarnings = 0;
    for (const Json& diagnostic : report.diagnostics) {
        const std::string severity = diagnostic.value("severity", std::string{});
        fileErrors += severity == "error" ? 1u : 0u;
        fileWarnings += severity == "warning" ? 1u : 0u;
    }
    errors += fileErrors;
    warnings += fileWarnings;
    Json entry = Json::object();
    entry["file"] = TEXT::PathToUtf8(file);
    entry["kind"] = report.kind;
    entry["ok"] = fileErrors == 0 && !report.unreadable;
    entry["errors"] = fileErrors;
    entry["warnings"] = fileWarnings;
    entry["diagnostics"] = report.diagnostics;
    return entry;
}

// フォルダの下の対応する資産。ライブラリ（取り込み結果）は見ない。
std::vector<std::filesystem::path> CollectAssets(const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> files{};
    std::error_code ec{};
    for (std::filesystem::recursive_directory_iterator
             it(directory, std::filesystem::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        if (it->is_directory(ec) && it->path().filename() == "Library") {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec))
            continue;
        const std::string extension = LowerExtension(it->path());
        if (extension == kVfxExtension || extension == kSequenceExtension)
            files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    return files;
}

} // namespace

AssetFileValidation ValidateAuthoredAssets(const std::filesystem::path& path, const AssetDatabase* database,
                                           bool compile) {
    AssetFileValidation result{};
    std::error_code ec{};
    std::vector<std::filesystem::path> files{};
    if (std::filesystem::is_directory(path, ec))
        files = CollectAssets(path);
    else
        files.push_back(path);

    Json entries = Json::array();
    size_t errors = 0;
    size_t warnings = 0;
    bool unreadable = false;
    for (const std::filesystem::path& file : files) {
        FileReport report{};
        const std::string extension = LowerExtension(file);
        std::ifstream probe(file, std::ios::binary);
        if (!probe) {
            report.kind = extension == kVfxExtension ? "vfx" : extension == kSequenceExtension ? "sequence" : "unknown";
            report.unreadable = true;
            report.diagnostics.push_back(MakeDiagnostic("error", "File.Unreadable", "The file cannot be opened."));
        } else if (extension == kVfxExtension) {
            probe.close();
            report = ValidateVfxFile(file, database, compile);
        } else if (extension == kSequenceExtension) {
            probe.close();
            report = ValidateSequenceFile(file);
        } else {
            report.kind = "unknown";
            report.unreadable = true;
            report.diagnostics.push_back(
                MakeDiagnostic("error", "File.UnsupportedExtension",
                               "Only .hvfx (effects) and .hsequence (sequences) files can be validated."));
        }
        unreadable = unreadable || report.unreadable;
        entries.push_back(ToJson(file, report, errors, warnings));
    }
    result.report["ok"] = errors == 0;
    result.report["errors"] = errors;
    result.report["warnings"] = warnings;
    result.report["checked"] = entries.size();
    result.report["files"] = std::move(entries);
    result.exitCode = unreadable ? 2 : errors > 0 ? 1 : 0;
    if (files.empty()) {
        result.report["ok"] = false;
        result.report["message"] = "No .hvfx or .hsequence files were found.";
        result.exitCode = 2;
    }
    return result;
}

} // namespace HIKARI::EDITOR
