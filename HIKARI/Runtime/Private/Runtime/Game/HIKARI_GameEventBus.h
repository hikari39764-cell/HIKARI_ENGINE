#pragma once

#if !defined(HIKARI_NO_SHORT_MACROS)
#define HIKARI_NO_SHORT_MACROS
#endif

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "HIKARI/Game.h"

namespace HIKARI::GAME {

class GameHost;

// ゲーム層のイベント：型の登録表、届ける前の列、購読、送達点での巡（最大 kMaxDepth 巡）。
// 中身は DLL の copy で引擎の記憶へ写し、DLL の destroy で壊してから引擎が記憶を返す。
class GameEventBus {
public:
    static constexpr uint32_t kDefaultMaxDepth = 8u;
    static constexpr uint32_t kMaxEventsPerFrame = 16384u;

    struct TypeRecord {
        uint64_t id = 0u;
        std::string name{};
        uint32_t size = 0u;
        uint32_t align = 0u;
        void (*copy)(void* destination, const void* source) = nullptr;
        void (*destroy)(void* event) noexcept = nullptr;
    };

    struct Subscriber {
        uint64_t id = 0u;
        uint64_t typeId = 0u;
        detail::OwnerKind kind = detail::OwnerKind::None;
        void* owner = nullptr; // 器（GameComponentAdapter / GameSystemAdapter）
        uint64_t entity = 0u;  // 部品の物体（定向の受け先の判定）
        int order = 0;         // システムの順
        bool active = true;
        detail::GameCallback callback{};
    };

    struct Stats {
        uint64_t delivered = 0u;
        uint64_t droppedDeadTarget = 0u;
        uint64_t droppedDepth = 0u;
        uint64_t droppedOverflow = 0u;
        std::string lastError{};
    };

    GameEventBus() = default;
    ~GameEventBus();
    GameEventBus(const GameEventBus&) = delete;
    GameEventBus& operator=(const GameEventBus&) = delete;

    void SetMaxDepth(uint32_t depth) noexcept { maxDepth_ = depth < 1u ? 1u : (depth > 32u ? 32u : depth); }
    uint32_t GetMaxDepth() const noexcept { return maxDepth_; }

    // 型を登録する。同じ ID で大きさや並びや名前が違えば断る（片方の TU だけ構造体を変えた等）。
    const TypeRecord* RegisterType(const detail::EventTypeDesc& desc);
    const TypeRecord* FindType(uint64_t id) const noexcept;
    bool Emit(const detail::EventTypeDesc& desc, const void* event, uint64_t from, uint64_t to, bool directed,
              uint64_t frame);
    uint64_t Subscribe(const detail::EventTypeDesc& desc, detail::OwnerKind kind, void* owner, uint64_t entity,
                       int order, const detail::GameCallback& callback);
    void Cancel(uint64_t subscription) noexcept;
    void CancelOwner(const void* owner) noexcept;
    // 送達点：今の列を巡ごとに届ける。届ける途中で出たイベントは次の巡、最大の巡を超えたら残りを捨てて記録する。
    void Deliver(GameHost& host);
    // 列と購読を全部捨てる（DLL の destroy を呼ぶので、モジュールを外す前に呼ぶ）。
    void Clear() noexcept;
    // 場面の入れ替わり：届く前のイベントを捨て、keep が偽の購読を外す（型の登録は残す。DLL は替わらない）。
    void ClearExcept(const std::function<bool(const Subscriber&)>& keep) noexcept;

    size_t GetQueuedCount() const noexcept { return queue_.size(); }
    size_t GetSubscriberCount() const noexcept;
    const Stats& GetStats() const noexcept { return stats_; }

private:
    struct QueuedEvent {
        const TypeRecord* type = nullptr;
        uint64_t from = 0u;
        uint64_t to = 0u;
        uint64_t frame = 0u;
        uint32_t depth = 0u;
        bool directed = false;
        void* data = nullptr;
    };

    static void DestroyEvent(QueuedEvent& event) noexcept;
    void DeliverOne(GameHost& host, const QueuedEvent& event);
    void CollectGarbage() noexcept;

    std::unordered_map<uint64_t, TypeRecord> types_{};
    std::vector<QueuedEvent> queue_{};
    std::vector<Subscriber> subscribers_{};
    std::vector<detail::GameCallback> garbage_{};
    uint64_t nextSubscriberId_ = 1u;
    uint32_t maxDepth_ = kDefaultMaxDepth;
    uint32_t emittedThisFrame_ = 0u;
    uint32_t currentDepth_ = 0u;
    bool delivering_ = false;
    bool overflowReported_ = false;
    Stats stats_{};
};

} // namespace HIKARI::GAME
