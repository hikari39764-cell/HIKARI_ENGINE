#pragma once

// Ui（HIKARI/Game.h）の見た目を細かく決める書き方。座標・大きさは 1920x1080 の論理ピクセル（画面に合わせて拡縮）。
// 文字：太らせ・縁取り・二重の縁取り・影・回転・字間・折り返し・切り抜き。量る（Measure）も描くときと同じ並べ方。
// 画像：回転・回す中心・描く範囲（UV）・切り抜き。
// 立即式（毎フレーム呼ぶと出て、呼ばなければ消える）で、重なりは呼んだ順（後が上）。字体は Ui::SetFont の物。
// 使う時だけこのヘッダーを読む（読んでいないモジュールは、この書き方が変わっても作り直さなくてよい）。

#include <string_view>

#include "HIKARI/Game.h"

namespace HIKARI::Ui {

// 画面の矩形。width か height が 0 以下なら切り抜かない。回転には付いて行かない（画面の縦横に沿った矩形）。
struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

struct TextStyle {
    float size = 32.0f;
    Color color{};
    Align align = Align::TopLeft; // (x, y) が文字の枠のどこに当たるか。回転の中心もここ
    float rotation = 0.0f;        // ラジアン
    float letterSpacing = 0.0f;   // 字と字の間に足す px
    float lineHeight = 1.15f;     // 行送り（字の大きさの倍率）
    float maxWidth = 0.0f;        // 0 より大きければ、この幅で折り返す
    float weight = 0.0f;          // 字を外へ太らせる px（細い字体を読ませる）
    float outline = 0.0f;         // 縁取りの px
    Color outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    float outerOutline = 0.0f; // 縁取りの外にもう一重の px
    Color outerOutlineColor{1.0f, 1.0f, 1.0f, 1.0f};
    float shadowX = 0.0f; // 影のずれ（px）。影は一番外の縁取りの形
    float shadowY = 0.0f;
    Color shadowColor{0.0f, 0.0f, 0.0f, 0.0f}; // a が 0 なら影を描かない
    Rect clip{};
};
// 太らせ・縁取り・二重の縁取りの合計は、字の大きさの約 25% まで（字の距離場が表せる範囲。超えた分は描かれない）。

struct TextSize {
    float width = 0.0f;
    float height = 0.0f;
};

HIKARI_GAME_API bool Text(std::string_view text, float x, float y, const TextStyle& style);
// 描くときと同じ行分け・送り幅で文字の外枠を量る（縁取り・影の太さは含まない）。字体が読めなければ false。
HIKARI_GAME_API bool Measure(std::string_view text, const TextStyle& style, TextSize& outSize);

struct ImageStyle {
    Color tint{};
    float rotation = 0.0f; // ラジアン
    float pivotX = 0.5f;   // 回す中心（画像の幅・高さに対する割合）
    float pivotY = 0.5f;
    float u0 = 0.0f; // 画像のどこを描くか（0..1）。u0 > u1 なら左右反転
    float v0 = 0.0f;
    float u1 = 1.0f;
    float v1 = 1.0f;
    Rect clip{};
};

// (x, y) は画像の左上、w・h は描く大きさ。
HIKARI_GAME_API bool Image(const Texture& texture, float x, float y, float w, float h, const ImageStyle& style);

} // namespace HIKARI::Ui
