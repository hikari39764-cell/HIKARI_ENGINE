#pragma once

#include <atomic>
#include <type_traits>

namespace HIKARI::NUMERIC {

// 0 を「無効」に予約した世代・連番の払い出し。一周して 0 が出ても飛ばす。
// スレッド間で共有する atomic の払い出し。払い出した値を返し、カウンタを進める。
template <class T>
T AllocateNonZero(std::atomic<T>& counter) noexcept {
    static_assert(std::is_unsigned_v<T>);
    T value{};
    do {
        value = counter.fetch_add(1u, std::memory_order_relaxed);
    } while (value == T{0});
    return value;
}

// 単一スレッドが持つカウンタの払い出し。払い出した値を返し、カウンタを進める。
template <class T>
constexpr T TakeNonZero(T& counter) noexcept {
    static_assert(std::is_unsigned_v<T>);
    const T value = counter++;
    return value != T{0} ? value : counter++;
}

} // namespace HIKARI::NUMERIC
