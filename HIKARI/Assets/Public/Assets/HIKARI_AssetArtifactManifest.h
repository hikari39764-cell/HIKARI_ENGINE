#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Core/HIKARI_AssetGuid.h"

namespace HIKARI {

inline constexpr uint32_t kAssetArtifactManifestVersion = 2u;

struct AssetImportInputFile {
    std::string path;
    std::string digest;
};

// 取り込みで拡張を処理した者（glTF の拡張名と "モジュール ID@版"、処理器が無ければ空）。今の処理器と違えば取り込み直す。
struct AssetImportExtensionHandler {
    std::string extension;
    std::string handler;
};

struct AssetImportInputs {
    std::string settings;
    std::vector<AssetImportInputFile> files;
    std::vector<AssetImportExtensionHandler> extensionHandlers;
    // 模块の着色の類の材質：烹饪した時の類の身元（ShadingClassIdentity）。今の類と違えば取り込み直す（類が無い時は
    // 烹饪済みのまま）。類の材質でなければ空。
    std::string shadingClass;
};

struct AssetDependencyDesc {
    AssetGuid guid{};
    std::string path{};
    std::string role{};
};

struct AssetArtifactDesc {
    std::string role{};
    std::string path{};
    std::string format{};
};

struct AssetArtifactManifest {
    uint32_t manifestVersion = kAssetArtifactManifestVersion;

    AssetGuid guid{};
    std::string sourcePath{};
    std::string importerId{};
    uint32_t importerVersion = 1;
    AssetImportInputs inputs{};

    bool lastImportSucceeded = false;
    std::string lastImportMessage{};
    std::string diagnosticsJson{};

    std::vector<AssetDependencyDesc> dependencies{};
    std::vector<AssetArtifactDesc> artifacts{};
};

} // namespace HIKARI
