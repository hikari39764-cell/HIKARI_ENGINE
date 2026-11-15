#pragma once

#include <cstdint>

namespace HIKARI::HASH {

// 既存の哈希 seed に value を混ぜた新しい seed（boost の hash_combine を 64 bit 定数にしたもの）。
// unordered_map の鍵や「前回と同じか」の比較に使う。値は保存せず、プロセスをまたいで比べない。
inline constexpr uint64_t Combine(uint64_t seed, uint64_t value) noexcept {
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6u) + (seed >> 2u));
}

} // namespace HIKARI::HASH
