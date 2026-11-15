#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace HIKARI::TEXT {

// 前後の空白（std::isspace）を除いた範囲。返す view は引数の文字列の寿命に従う。
inline std::string_view TrimView(std::string_view text) noexcept {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1u);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1u);
    }
    return text;
}

inline std::string TrimCopy(std::string_view value) { return std::string(TrimView(value)); }

} // namespace HIKARI::TEXT
