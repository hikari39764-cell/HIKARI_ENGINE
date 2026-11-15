#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

#include <json.hpp>

#include "Editor/Commands/HIKARI_EditorOperationRegistry.h"

namespace HIKARI::EDITOR {

// 接触表の並べ方。play.run の連写と特效预览の複数時刻で共用する。
struct ContactSheetLayout {
    uint32_t columns = 0;                              // 0 は枚数から決める（ceil(sqrt(枚数))）
    std::array<float, 4> crop{0.0f, 0.0f, 1.0f, 1.0f}; // 元画像に対する割合：x, y, 幅, 高さ
    uint32_t cellWidth = 384u;                         // 一コマの幅（画素）。高さは切り出しの縦横比から
};

struct ContactSheetCell {
    std::filesystem::path image;
    std::string label; // ASCII 推奨（"t=120"、"0.25s" など）
};

// contactSheet 引数の schema（columns 1–16、crop [x,y,w,h] 各 0–1、cellWidth 64–1920、追加のキーなし）。
nlohmann::json ContactSheetSchema();

// contactSheet 引数を読む（形は schema が確かめた後）。crop の幅か高さが 0、または x+w / y+h が 1 を超えたら false と理由。
bool ReadContactSheetLayout(const nlohmann::json& value, ContactSheetLayout& layout, std::string& error);

// cells を一枚の PNG に並べ、各コマの左上に label を書く。読めない画像のコマは暗い灰色で埋め、label の後ろに " (missing)"。
// 成功：OperationOk、data = {path, width, height, columns, rows, cells}。cells が空・全部読めない・出力が 8192 画素を超える
// ・書き込み失敗は OperationFailure（コード CONTACT_SHEET_EMPTY / CONTACT_SHEET_TOO_LARGE / CONTACT_SHEET_FAILED）。
EditorOperationResult WriteContactSheet(std::span<const ContactSheetCell> cells, const ContactSheetLayout& layout,
                                        const std::filesystem::path& output);

} // namespace HIKARI::EDITOR
