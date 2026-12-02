#pragma once

#include <filesystem>
#include <string>

#include "Core/HIKARI_AssetGuid.h"
#include "Assets/HIKARI_AssetArtifactManifest.h"
#include "Scene/HIKARI_CinematicSequence.h"

namespace HIKARI {

struct SequenceAsset {
    static constexpr uint32_t kFormatVersion = 5;

    AssetGuid guid{};
    std::string displayName{};
    CinematicSequence sequence{};
};

std::vector<AssetDependencyDesc> CollectSequenceDependencies(const CinematicSequence& sequence);

struct SequenceValidationIssue {
    // 問題のあったトラック名（保存形式の sequence 以下のキー）。
    std::string track{};
    std::string message{};
};
// 保存前の検査（演出キュー・イベント・文字・动画轨・变速）。保存と校验コマンドが同じ検査を使う。問題が無ければ空。
std::vector<SequenceValidationIssue> ValidateSequenceTracks(const CinematicSequence& sequence);

bool LoadSequenceAsset(const std::filesystem::path& path, const AssetGuid& authoritativeGuid, SequenceAsset& outAsset,
                       std::string* outError = nullptr);
bool SaveSequenceAsset(const std::filesystem::path& path, const SequenceAsset& asset, std::string* outError = nullptr);

} // namespace HIKARI
