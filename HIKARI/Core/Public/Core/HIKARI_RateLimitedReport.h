#pragma once

#include <chrono>
#include <cstdint>

namespace HIKARI::CORE {

// 同じ種類の警告を間引く。最初の 1 回はすぐ書き、その後は interval に 1 回まで書き、間に抑えた回数を添える。
// スレッド安全ではない（呼ぶ側の鍵の中か、描画スレッドだけで使う）。
class RateLimitedReport {
public:
    explicit RateLimitedReport(std::chrono::steady_clock::duration interval = std::chrono::seconds(2)) noexcept
        : interval_(interval) {}

    // 今書いてよければ true。outSuppressed は前に書いてから抑えた回数。
    bool Allow(uint32_t& outSuppressed) noexcept {
        const auto now = std::chrono::steady_clock::now();
        if (reported_ && now - last_ < interval_) {
            ++suppressed_;
            return false;
        }
        outSuppressed = suppressed_;
        suppressed_ = 0u;
        last_ = now;
        reported_ = true;
        return true;
    }

private:
    std::chrono::steady_clock::duration interval_{};
    std::chrono::steady_clock::time_point last_{};
    uint32_t suppressed_ = 0u;
    bool reported_ = false;
};

} // namespace HIKARI::CORE
