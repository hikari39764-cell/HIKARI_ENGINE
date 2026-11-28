#pragma once

#if !defined(HIKARI_NO_SHORT_MACROS)
#define HIKARI_NO_SHORT_MACROS
#endif

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "HIKARI/Game.h"

namespace HIKARI::GAME {

class GameHost;

// イベント流水の一件の結果。
enum class EventOutcome : uint8_t {
    Delivered,         // 送達した（受けた数は EventLogEntry の components / systems / tasks）
    DroppedDeadTarget, // Send の宛先の物体がもう無い（出す時に無い・届ける時に消えていた）
    DroppedDepth,      // 巡の上限を超えて捨てた
    DroppedOverflow,   // 一フレームの数の上限を超えて受け付けなかった
    DroppedBadType,    // 同じ型 ID で大きさや名前が違い、型を登録できなかった
};

// イベント流水の一件（最近の送達と破棄を定長の輪に残す。一件ごとのヒープ確保はしない）。
// type と fromSystem は名前表（GameEventBus の中。プロセスの間残る）の中を指す。物体名は消えた後でも読めるよう、
// 記録の時に固定長の文字へ写す（長い名前は切る）。
struct EventLogEntry {
    static constexpr size_t kNameBytes = 24u;

    uint64_t frame = 0u;           // 出したフレーム
    uint64_t from = 0u;            // 出した物体の実行中の手綱（0 = 物体ではない）
    uint64_t to = 0u;              // Send の宛先の実行中の手綱（0 = Emit の全体）
    std::string_view type{};       // 型名
    std::string_view fromSystem{}; // 出したのがシステムならその型名（モジュール名.型名）
    uint32_t depth = 0u;           // 何巡目に届いたか
    uint16_t components = 0u;      // 受けた部品の数（定向なら宛先の物体の部品だけ）
    uint16_t systems = 0u;         // 受けたシステムの数
    uint16_t tasks = 0u;           // 受けた協程（WaitEvent）の数
    EventOutcome outcome = EventOutcome::Delivered;
    bool directed = false; // Send（宛先あり）なら真、Emit（全体）なら偽
    char fromName[kNameBytes]{};
    char toName[kNameBytes]{};
};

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

    // 流水に残す件数（古い物から上書き）。
    static constexpr size_t kLogCapacity = 256u;

    GameEventBus() = default;
    ~GameEventBus();
    GameEventBus(const GameEventBus&) = delete;
    GameEventBus& operator=(const GameEventBus&) = delete;

    void SetMaxDepth(uint32_t depth) noexcept { maxDepth_ = depth < 1u ? 1u : (depth > 32u ? 32u : depth); }
    uint32_t GetMaxDepth() const noexcept { return maxDepth_; }

    // 型を登録する。同じ ID で大きさや並びや名前が違えば断る（片方の TU だけ構造体を変えた等）。
    const TypeRecord* RegisterType(const detail::EventTypeDesc& desc);
    const TypeRecord* FindType(uint64_t id) const noexcept;
    // senderSystem：出したのがシステムなら、その型名（流水に出す。部品が出した時は空）。
    bool Emit(const detail::EventTypeDesc& desc, const void* event, uint64_t from, uint64_t to, bool directed,
              uint64_t frame, std::string_view senderSystem = {});
    // 受け付ける前に捨てたこと（宛先の物体がもう無い、など）を流水に残す。Emit が自分で捨てた時も同じ入口で残す。
    void RecordDropped(const detail::EventTypeDesc& desc, uint64_t from, uint64_t to, bool directed, uint64_t frame,
                       EventOutcome outcome, std::string_view senderSystem = {}) noexcept;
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

    // 流水の物体名を引く相手（GameHost の持ち物。GameHost が作る時に結ぶ）。
    void BindHost(GameHost* host) noexcept { host_ = host; }
    // 流水を古い順に out へ写す（out は先に空にする）。
    void CopyLog(std::vector<EventLogEntry>& out) const;
    // Play を始め直す時に流水を空にする（名前表は残す：実行中の記録が指す）。
    void ClearLog() noexcept;
    // 記録した総数（輪から落ちた分を含む）。
    uint64_t GetLoggedTotal() const noexcept { return logTotal_; }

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
        std::string_view senderSystem{}; // 出したシステムの型名（名前表の中。部品が出した時は空）
    };

    static void DestroyEvent(QueuedEvent& event) noexcept;
    void DeliverOne(GameHost& host, const QueuedEvent& event);
    void CollectGarbage() noexcept;
    // 名前表に入れて、その中を指す view を返す（同じ名前は一度だけ確保する）。key は名前の FNV-1a 64。
    std::string_view InternName(uint64_t key, std::string_view name);
    void CopyObjectName(char (&destination)[EventLogEntry::kNameBytes], uint64_t entity) const noexcept;
    void Record(const EventLogEntry& entry) noexcept;
    void RecordQueued(const QueuedEvent& event, EventOutcome outcome, uint16_t components, uint16_t systems,
                      uint16_t tasks) noexcept;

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

    // イベント流水：定長の輪（古い物から上書き）と、型名・システム名の名前表（node が動かないので view が使い続けられる）。
    GameHost* host_ = nullptr;
    std::array<EventLogEntry, kLogCapacity> log_{};
    size_t logNext_ = 0u;
    size_t logSize_ = 0u;
    uint64_t logTotal_ = 0u;
    std::unordered_map<uint64_t, std::string> names_{};
};

} // namespace HIKARI::GAME
