#include "Editor/Assets/HIKARI_AssetFileValidation.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/Vfx/Compiler/HIKARI_VfxCompiler.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJson.h"
#include "Core/Serialization/Json/HIKARI_JsonFile.h"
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

struct FileReport {
    std::string kind{};
    Json diagnostics = Json::array();
    bool unreadable = false;
};

FileReport ValidateVfxFile(const std::filesystem::path& file, const AssetDatabase* database, bool compile) {
    FileReport report{"vfx"};
    Json source{};
    std::string error{};
    if (!::HIKARI::SERIALIZATION::JSON::ReadJsonFile(file, source, &error)) {
        report.diagnostics.push_back(MakeDiagnostic("error", "Vfx.InvalidDocument", error));
        return report;
    }
    report.diagnostics = CheckVfxSource(source, database, compile).diagnostics;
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

VfxSourceCheck CheckVfxSource(const nlohmann::json& source, const AssetDatabase* database, bool compile) {
    VfxSourceCheck check{};
    std::string error{};
    if (!VFX::SERIALIZATION::ParseVfxSourceJsonUnvalidated(source, check.asset, error)) {
        check.diagnostics.push_back(MakeDiagnostic("error", "Vfx.InvalidDocument", error, {},
                                                   VFX::SERIALIZATION::ExtractVfxSourceFieldPath(error)));
        check.errors = 1;
        return check;
    }
    check.parsed = true;
    // 既定は取り込みの最初の段（ValidateVfxAsset、全部の診断）。compile は続けて取り込みと同じ材質の組み立てまで行い、
    // 材質の命令・レジスタの予算超過（Vfx.MaterialBudget、使用量の情報も出る）をここで知らせる。
    std::vector<VFX::VfxDiagnostic> diagnostics =
        compile ? VFX::CompileVfxAsset(check.asset).diagnostics : VFX::ValidateVfxAsset(check.asset);
    if (database != nullptr)
        VFX::AppendVfxTextureColorSpaceDiagnostics(check.asset, *database, diagnostics);
    for (const VFX::VfxDiagnostic& diagnostic : diagnostics) {
        check.errors += diagnostic.severity == VFX::VfxDiagnosticSeverity::Error ? 1u : 0u;
        check.warnings += diagnostic.severity == VFX::VfxDiagnosticSeverity::Warning ? 1u : 0u;
        check.diagnostics.push_back(MakeDiagnostic(SeverityName(diagnostic.severity), diagnostic.code,
                                                   diagnostic.message, diagnostic.subjectId,
                                                   VFX::LocateVfxSubject(check.asset, diagnostic.subjectId)));
    }
    // 読み手が黙って捨てた欄（綴り違いなど）は、値は正しくても効かないので警告で知らせる。
    for (const VFX::SERIALIZATION::VfxUnknownSourceField& field :
         VFX::SERIALIZATION::FindUnknownVfxSourceFields(source, check.asset)) {
        ++check.warnings;
        check.diagnostics.push_back(
            MakeDiagnostic("warning", "Vfx.UnknownField", field.message, field.subjectId, field.path));
    }
    return check;
}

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
