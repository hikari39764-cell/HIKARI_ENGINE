#include "Assets/Importers/HIKARI_VfxAssetImporter.h"

#include <json.hpp>

#include "Assets/Formats/HIKARI_HvfxcFormat.h"
#include "Assets/HIKARI_AssetDatabase.h"
#include "Assets/Importers/Policy/HIKARI_TextureImportPolicy.h"
#include "Assets/Semantics/HIKARI_AssetArtifactSemantics.h"
#include "Assets/Vfx/HIKARI_VfxValidation.h"
#include "Assets/Vfx/Compiler/HIKARI_VfxCompiler.h"
#include "Assets/Vfx/Serialization/HIKARI_VfxSourceJson.h"
#include "Core/HIKARI_Logger.h"
#include "Project/Paths/HIKARI_ProjectPath.h"

namespace HIKARI {

ASSETS::SEMANTICS::AssetImporterKind VfxAssetImporter::GetImporterKind() const noexcept {
    return ASSETS::SEMANTICS::AssetImporterKind::VfxEffect;
}

AssetMeta VfxAssetImporter::CreateDefaultMeta(const std::filesystem::path& sourcePath, const AssetGuid& guid) const {
    AssetMeta meta = ASSETS::SEMANTICS::MakeBaseAssetMeta(sourcePath, guid, GetImporterKind());
    meta.importSettingsJson =
        nlohmann::json{
            {"sourceFormat", sourcePath.extension().string()},
            {"outputFormat", "HVFXC"},
            {"cookVfx", true},
        }
            .dump(2);
    return meta;
}

AssetImportResult VfxAssetImporter::Import(const AssetRecord& record, const AssetImportContext& context) {
    AssetImportResult result{};
    if (!ASSETS::SEMANTICS::IsAssetSourceForImporter(record.sourcePath, GetImporterKind())) {
        result.message = "[VfxAssetImporter][ERROR] unsupported source: " + record.sourcePath.generic_string();
        return result;
    }

    const std::filesystem::path sourcePath = PROJECT_PATHS::ResolveProjectPath(context.projectRoot, record.sourcePath);
    VFX::VfxAssetData source{};
    std::string error{};
    if (!VFX::SERIALIZATION::LoadVfxSourceJson(sourcePath, source, error)) {
        result.message = "[VfxAssetImporter][ERROR] source read failed: " + error;
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    const VFX::VfxCompileResult compileResult = VFX::CompileVfxAsset(source);
    std::vector<VFX::VfxDiagnostic> compileDiagnostics = compileResult.diagnostics;
    if (context.assetDatabase != nullptr) {
        // 内蔵の貼図はプロジェクトの資産データベースに無いので nullopt（色空間は内蔵目録で正してある）。
        VFX::AppendVfxTextureColorSpaceDiagnostics(
            source,
            [&context](const AssetGuid& guid) -> std::optional<TextureAssetColorSpace> {
                const AssetRecord* texture = context.assetDatabase->FindByGuid(guid);
                if (texture == nullptr || texture->type != AssetType::Texture)
                    return std::nullopt;
                return ASSETS::IMPORT_POLICY::ResolveTextureImportSettings(texture->sourcePath,
                                                                           texture->meta.importSettingsJson)
                    .colorSpace;
            },
            compileDiagnostics);
    }
    nlohmann::json diagnostics = nlohmann::json::array();
    for (const VFX::VfxDiagnostic& diagnostic : compileDiagnostics) {
        diagnostics.push_back({
            {"severity", static_cast<uint32_t>(diagnostic.severity)},
            {"code", diagnostic.code},
            {"message", diagnostic.message},
            {"subjectId", diagnostic.subjectId},
        });
        // 警告もログへ出す（play.run と無頭運行の problems は Logger の Warn 以上を集める）。
        if (diagnostic.severity == VFX::VfxDiagnosticSeverity::Warning) {
            HIKARI_LOG_WARN("[VfxAssetImporter][WARN] " + record.sourcePath.generic_string() + " " + diagnostic.code +
                            ": " + diagnostic.message);
        }
    }
    result.diagnosticsJson =
        nlohmann::json{
            {"success", compileResult.success},
            {"sourceHash", compileResult.program.sourceHash},
            {"diagnostics", std::move(diagnostics)},
        }
            .dump(2);
    if (!compileResult.success) {
        result.message = "[VfxAssetImporter][ERROR] .hvfx validation failed; "
                         "no runtime program was published: " +
                         record.sourcePath.generic_string();
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    const std::filesystem::path outputPath = (context.importedDirectory / "effect.hvfxc").lexically_normal();
    if (!VFX::WriteHvfxcFile(context.StageFile(outputPath), compileResult.program, error)) {
        result.message = "[VfxAssetImporter][ERROR] cooked program write failed: " + error;
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    for (const AssetGuid& dependency : compileResult.program.dependencyGuids) {
        result.dependencies.push_back({dependency, {}, "Vfx.RenderResource"});
    }
    result.artifacts.push_back(ASSETS::SEMANTICS::MakeAssetArtifact(
        ASSETS::SEMANTICS::AssetArtifactKind::VfxProgram,
        PROJECT_PATHS::MakeProjectRelativeString(context.projectRoot, outputPath)));
    result.success = true;
    result.message = "[VfxAssetImporter] cooked native GPU VFX program: " +
                     PROJECT_PATHS::MakeProjectRelativeString(context.projectRoot, outputPath);
    HIKARI_LOG_INFO(result.message);
    return result;
}

} // namespace HIKARI
