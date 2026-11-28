#include "Assets/Importers/Internal/HIKARI_ShaderImporterValidation.h"

#include "Assets/HIKARI_AssetImportInputs.h"
#include "Core/Hashing/HIKARI_Sha256.h"
#include "RenderContracts/Shader/HIKARI_ShaderSourceManifest.h"

namespace HIKARI::ASSETS::IMPORTERS::INTERNAL {

bool VerifyShaderImportSourceState(const GFX::ShaderCookRequest& request,
                                   const std::vector<GFX::ShaderCookDependency>& dependencies,
                                   const std::filesystem::path& manifestPath,
                                   const HASH::Sha256Digest& expectedManifestHash, std::string& outError) {
    if (!GFX::VerifyShaderCookDependencies(request, dependencies, outError)) {
        return false;
    }
    SHADER::ShaderSourceManifest manifest{};
    HASH::Sha256Digest manifestHash{};
    if (!SHADER::LoadShaderSourceManifest(manifestPath, manifest, outError) ||
        !SHADER::ComputeShaderSourceManifestHash(manifest, manifestHash, outError) ||
        manifestHash != expectedManifestHash) {
        if (outError.empty()) {
            outError = "shader manifest changed during cook";
        }
        return false;
    }
    outError.clear();
    return true;
}

void AppendShaderImportDependencies(const SHADER::ShaderCookedArtifact& artifact, const std::string& mainLogicalPath,
                                     AssetImportResult& result) {
    for (const SHADER::ShaderSourceDependency& dependency : artifact.dependencies) {
        // 引擎の頭は資産の依存ではなく取り込みの入力：引擎を更新して中身が変わると取り込み直す
        // （成果物の検証も同じ内容の一致を求める）。
        if (dependency.logicalPath.starts_with(kEngineShaderImportInputPrefix)) {
            result.inputs.files.push_back({dependency.logicalPath, HASH::ToHex(dependency.contentHash)});
            continue;
        }
        if (dependency.logicalPath.rfind("Project/", 0u) != 0u) {
            continue;
        }
        const std::string relative = dependency.logicalPath.substr(8u);
        result.dependencies.push_back(
            {{},
             (std::filesystem::path("Assets/Shaders") / relative).lexically_normal().generic_string(),
             dependency.logicalPath == mainLogicalPath ? "ShaderSource" : "ShaderInclude"});
    }
}

} // namespace HIKARI::ASSETS::IMPORTERS::INTERNAL
