#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <json.hpp>

namespace HIKARI::AGENT_CLI {

// 画像の比較（hikari compare と MCP の hikari_compare）。a と b はどちらも PNG か、どちらもフォルダ（同じ名前の PNG を
// 組にする）。色差は CIEDE2000（sRGB を D65 の Lab へ）。
struct ImageCompareOptions {
    std::filesystem::path a{};
    std::filesystem::path b{};
    // 白い（明るさ 128 以上かつ不透明）画素だけを数える遮罩。a・b と同じ大きさ。
    std::filesystem::path mask{};
    // 熱図の出し先：組が 1 つならファイル、フォルダ同士ならフォルダ。空なら b の隣に「名前.diff.png」。
    std::filesystem::path out{};
    // これを超える色差の画素を「変わった」と数える。
    float threshold = 1.0f;
    // 比べる範囲（x, y, 幅, 高さ）。無ければ全体。
    std::optional<std::array<uint32_t, 4>> rect{};
};

// 命令行と MCP の引数（文字列のまま）から選択肢を作る。空の文字列は指定なし。おかしければ false と理由。
bool ParseImageCompareOptions(const std::string& a, const std::string& b, const std::string& mask,
                              const std::string& out, const std::string& threshold, const std::string& rect,
                              ImageCompareOptions& outOptions, std::string& outError);

// 結果の JSON（鍵の並びは固定）。熱図のパスを outHeatmaps に足す。
nlohmann::json CompareImages(const ImageCompareOptions& options, std::vector<std::filesystem::path>& outHeatmaps);

} // namespace HIKARI::AGENT_CLI
