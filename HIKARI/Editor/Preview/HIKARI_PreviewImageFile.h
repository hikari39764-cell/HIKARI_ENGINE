#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace HIKARI::EDITOR {

// プレビュー分析が使う画像ファイルの読み書き（WIC）。
struct PreviewPixelImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> bgra; // width * height * 4。行の隙間なし、表示値（sRGB 符号化のまま）
};

// PNG などを BGRA8 に読む。色空間は変換しない（撮影した表示値をそのまま数える）。読めなければ false と理由。
bool ReadPreviewPixelImage(const std::filesystem::path& path, PreviewPixelImage& image, std::string& error);

// 8 ビット灰度（width * height）を、人が開ける不透明な灰色の PNG に書く。書けなければ false と理由。
bool WritePreviewGrayImage(const std::filesystem::path& path, uint32_t width, uint32_t height,
                           const std::vector<uint8_t>& gray, std::string& error);

} // namespace HIKARI::EDITOR
