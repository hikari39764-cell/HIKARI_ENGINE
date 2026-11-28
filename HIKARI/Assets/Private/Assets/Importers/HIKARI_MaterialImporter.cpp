#include "Assets/Importers/HIKARI_MaterialImporter.h"

#include <algorithm>

#include "Assets/Formats/HIKARI_HmatFormat.h"
#include "Assets/HIKARI_AssetRegistryBuilder.h"
#include "Assets/Importers/Policy/HIKARI_MaterialImportPolicy.h"
#include "Assets/Material/Compiler/HIKARI_MaterialCompiler.h"
#include "Assets/Material/Compiler/HIKARI_MaterialProgramSerialization.h"
#include "RenderContracts/Material/HIKARI_MaterialAssetData.h"
#include "Assets/Material/HIKARI_MaterialAssetLookup.h"
#include "Assets/Material/HIKARI_MaterialDependencies.h"
#include "Assets/Semantics/HIKARI_AssetArtifactSemantics.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Project/Paths/HIKARI_ProjectPath.h"
#include "Assets/Material/Serialization/HIKARI_MaterialSourceJson.h"
#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"

namespace HIKARI {

ASSETS::SEMANTICS::AssetImporterKind MaterialImporter::GetImporterKind() const noexcept {
    return ASSETS::SEMANTICS::AssetImporterKind::Material;
}

AssetMeta MaterialImporter::CreateDefaultMeta(const std::filesystem::path& sourcePath, const AssetGuid& guid) const {
    AssetMeta meta = ASSETS::SEMANTICS::MakeBaseAssetMeta(sourcePath, guid, GetImporterKind());
    meta.displayName = sourcePath.stem().stem().string();
    meta.importSettingsJson = ASSETS::IMPORT_POLICY::MakeDefaultMaterialImportSettingsJson();
    return meta;
}

AssetImportResult MaterialImporter::Import(const AssetRecord& record, const AssetImportContext& context) {
    AssetImportResult result{};
    if (!ASSETS::SEMANTICS::IsAssetSourceForImporter(record.sourcePath, GetImporterKind())) {
        result.message = "[AssetImporter] unsupported material source: " + record.sourcePath.generic_string();
        HIKARI_LOG_WARN("[MaterialImporter] unsupported material source: " + record.sourcePath.generic_string());
        return result;
    }

    const std::filesystem::path sourcePath = (context.projectRoot / record.sourcePath).lexically_normal();

    MaterialAssetData data{};
    std::vector<std::string> migrationDiagnostics{};
    std::string error{};
    if (!MATERIAL_SERIALIZATION::LoadMaterialSourceJson(sourcePath, data, error, &migrationDiagnostics)) {
        result.message = "[MaterialImporter][ERROR] Material JSON validation failed. " + error;
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    const std::filesystem::path outputPath = (context.importedDirectory / "material.hmat").lexically_normal();
    // 模块の着色の類の材質は烹饪した類を記録する（類が変われば取り込み直す）。編訳の途中で類が登記し直されたら、どちらの
    // 版で編んだか決まらないので、この取り込みは捨てる（記録は古いままなので、次の取り込みでやり直す）。
    const auto shadingClass = FindShadingClass();
    const MaterialCompileResult compileResult =
        context.assetDatabase
            ? CompileMaterialAsset(data, ASSETS::MATERIAL::MakeMaterialCompileOptions(*context.assetDatabase))
            : CompileMaterialAsset(data);

    std::string compileJson{};
    std::string compileJsonError{};
    if (MATERIAL_SERIALIZATION::SerializeMaterialCompileResult(compileResult, compileJson, compileJsonError)) {
        result.diagnosticsJson = std::move(compileJson);
    }

    if (!compileResult.success) {
        // Never publish a new HMAT while the source graph is invalid.
        // v6 exposes the failure instead of rendering stale graph state.
        result.success = false;
        result.message = "[MaterialImporter][ERROR] Material v6 graph is invalid and no runtime HMAT was published: " +
                         record.sourcePath.generic_string();
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    if (FindShadingClass() != shadingClass) {
        result.message =
            "[MaterialImporter] shading class was re-registered during import: " + record.sourcePath.generic_string();
        HIKARI_LOG_WARN(result.message);
        return result;
    }
    if ((compileResult.program.capabilities & MaterialCapabilityBit(MaterialProgramCapability::ModuleShading)) != 0u &&
        shadingClass)
        result.inputs.shadingClass = ShadingClassIdentity(*shadingClass);

    const auto dependencies = CollectMaterialAssetDependencies(data);
    AssetRegistry engineTextures{};
    if (std::any_of(dependencies.begin(), dependencies.end(), [](const auto& dependency) {
            return dependency.kind == MaterialDependencyKind::Texture &&
                   dependency.assetGuid.value.starts_with("engine.");
        })) {
        (void)RegisterEngineContentTextures(CONTENT::GetEngineContentContext(), engineTextures);
    }
    for (const MaterialAssetDependency& dependency : dependencies) {
        const bool compiledDependency =
            data.kind != MaterialAssetKind::Material && data.kind != MaterialAssetKind::Function ||
            std::any_of(compileResult.program.dependencyGuids.begin(), compileResult.program.dependencyGuids.end(),
                        [&dependency](const AssetGuid& guid) { return guid == dependency.assetGuid; });
        if (compiledDependency) {
            if (dependency.kind == MaterialDependencyKind::Texture &&
                dependency.assetGuid.value.starts_with("engine.") &&
                !engineTextures.FindAs<TextureAssetDescriptor>(dependency.assetGuid)) {
                result.message =
                    "[MaterialImporter] engine texture is missing or invalid: " + dependency.assetGuid.value;
                return result;
            }
            result.dependencies.push_back(AssetDependencyDesc{dependency.assetGuid, {}, dependency.role});
        }
    }

    const ASSETS::IMPORT_POLICY::MaterialImportPolicy importPolicy =
        ASSETS::IMPORT_POLICY::ResolveMaterialImportPolicy(record.meta.importSettingsJson);
    if (!importPolicy.ShouldCookHmat()) {
        result.success = true;
        result.message = "[MaterialImporter] Material v6 validated without cook: " + record.sourcePath.generic_string();
        HIKARI_LOG_INFO("[MaterialImporter] validate only: " + record.sourcePath.generic_string());
        return result;
    }

    std::string writeMessage{};
    if (!WriteHmatFile(context.StageFile(outputPath), data, compileResult, writeMessage)) {
        result.message = "[MaterialImporter][ERROR] HMAT write failed: " + writeMessage;
        HIKARI_LOG_ERROR(result.message);
        return result;
    }

    const std::filesystem::path relativeOutput =
        PROJECT_PATHS::MakeProjectRelativePath(context.projectRoot, outputPath);
    result.artifacts.push_back(ASSETS::SEMANTICS::MakeAssetArtifact(ASSETS::SEMANTICS::AssetArtifactKind::Material,
                                                                    relativeOutput.generic_string()));

    result.success = true;
    result.message = "[MaterialImporter] Material v6 cooked HMAT: " + relativeOutput.generic_string();
    HIKARI_LOG_INFO("[MaterialImporter] cooked HMAT: " + relativeOutput.generic_string());
    return result;
}

} // namespace HIKARI
