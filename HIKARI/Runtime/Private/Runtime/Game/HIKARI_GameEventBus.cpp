// GameHost.h が引擎のヘッダーを Game.h より先に読む（HIKARI_GameEventBus.h もそこから入る）。
#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <string>
#include <utility>

#include "Core/HIKARI_Logger.h"

namespace HIKARI::GAME {

GameEventBus::~GameEventBus() { Clear(); }

const GameEventBus::TypeRecord* GameEventBus::RegisterType(const detail::EventTypeDesc& desc) {
    if (desc.id == 0u || desc.size == 0u || desc.size > detail::kMaxEventBytes || desc.align == 0u ||
        desc.copy == nullptr || desc.destroy == nullptr) {
        return nullptr;
    }
    const auto found = types_.find(desc.id);
    if (found != types_.end()) {
        TypeRecord& record = found->second;
        if (record.size != desc.size || record.align != desc.align || record.name != desc.name) {
            stats_.lastError = "[GameEvent] event type " + std::string(desc.name) + " (" + std::to_string(desc.size) +
                               " bytes) does not match the registered " + record.name + " (" +
                               std::to_string(record.size) +
                               " bytes); the event is rejected. Rebuild every source file that uses it.";
            HIKARI_LOG_ERROR(stats_.lastError);
            return nullptr;
        }
        return &record;
    }
    TypeRecord record{desc.id, std::string(desc.name), desc.size, desc.align};
    return &types_.emplace(desc.id, std::move(record)).first->second;
}

const GameEventBus::TypeRecord* GameEventBus::FindType(uint64_t id) const noexcept {
    const auto found = types_.find(id);
    return found != types_.end() ? &found->second : nullptr;
}

bool GameEventBus::Emit(const detail::EventTypeDesc& desc, const void* event, uint64_t from, uint64_t to, bool directed,
                        uint64_t frame, std::string_view senderSystem) {
    const TypeRecord* type = RegisterType(desc);
    if (type == nullptr || event == nullptr) {
        RecordDropped(desc, from, to, directed, frame, EventOutcome::DroppedBadType, senderSystem);
        return false;
    }
    if (emittedThisFrame_ >= kMaxEventsPerFrame) {
        ++stats_.droppedOverflow;
        RecordDropped(desc, from, to, directed, frame, EventOutcome::DroppedOverflow, senderSystem);
        if (!overflowReported_) {
            overflowReported_ = true;
            stats_.lastError = "[GameEvent] more than " + std::to_string(kMaxEventsPerFrame) +
                               " events in one frame; the rest of this frame is dropped (last type " + type->name + ")";
            HIKARI_LOG_ERROR(stats_.lastError);
        }
        return false;
    }
    QueuedEvent queued{};
    queued.type = type;
    queued.from = from;
    queued.to = to;
    queued.frame = frame;
    queued.depth = delivering_ ? currentDepth_ + 1u : 0u;
    queued.directed = directed;
    if (!senderSystem.empty()) {
        try {
            queued.senderSystem = InternName(detail::Fnv1a64(senderSystem), senderSystem);
        } catch (...) {
        }
    }
    // 写した側（この Emit の記述子：DLL か引擎）が壊す。同じ型 ID でも記述子は出した側ごとに違うので、型の記録に一つだけ
    // 持たせると、引擎が確保した Signal を DLL の関数で壊す（その逆も）ことになる。
    queued.data = ::operator new(type->size, std::align_val_t(type->align));
    try {
        desc.copy(queued.data, event);
    } catch (...) {
        ::operator delete(queued.data, std::align_val_t(type->align));
        throw;
    }
    queued.destroy = desc.destroy;
    try {
        queue_.push_back(queued);
    } catch (...) {
        DestroyEvent(queued);
        throw;
    }
    ++emittedThisFrame_;
    return true;
}

uint64_t GameEventBus::Subscribe(const detail::EventTypeDesc& desc, detail::OwnerKind kind, void* owner,
                                 uint64_t entity, int order, const detail::GameCallback& callback) {
    const TypeRecord* type = owner != nullptr ? RegisterType(desc) : nullptr;
    if (type == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    Subscriber subscriber{};
    subscriber.id = nextSubscriberId_++;
    subscriber.typeId = type->id;
    subscriber.kind = kind;
    subscriber.owner = owner;
    subscriber.entity = entity;
    subscriber.order = order;
    subscriber.callback = callback;
    try {
        subscribers_.push_back(subscriber);
    } catch (...) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        throw;
    }
    return subscriber.id;
}

void GameEventBus::Cancel(uint64_t subscription) noexcept {
    if (subscription == 0u) {
        return;
    }
    for (Subscriber& subscriber : subscribers_) {
        if (subscriber.id == subscription && subscriber.active) {
            subscriber.active = false;
            try {
                garbage_.push_back(std::exchange(subscriber.callback, {}));
            } catch (...) {
            }
            break;
        }
    }
    CollectGarbage();
}

void GameEventBus::CancelOwner(const void* owner) noexcept {
    if (owner == nullptr) {
        return;
    }
    for (Subscriber& subscriber : subscribers_) {
        if (subscriber.owner == owner && subscriber.active) {
            subscriber.active = false;
            try {
                garbage_.push_back(std::exchange(subscriber.callback, {}));
            } catch (...) {
            }
        }
    }
    CollectGarbage();
}

void GameEventBus::CollectGarbage() noexcept {
    if (delivering_) {
        return;
    }
    // 届けている最中の handler を壊さないよう、送達の外でまとめて DLL へ返す。
    std::vector<detail::GameCallback> garbage{};
    garbage.swap(garbage_);
    for (const detail::GameCallback& callback : garbage) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
    }
    std::erase_if(subscribers_, [](const Subscriber& subscriber) { return !subscriber.active; });
}

void GameEventBus::DestroyEvent(QueuedEvent& event) noexcept {
    if (event.data == nullptr || event.type == nullptr || event.destroy == nullptr) {
        return;
    }
    event.destroy(event.data);
    ::operator delete(event.data, std::align_val_t(event.type->align));
    event.data = nullptr;
}

void GameEventBus::DeliverOne(GameHost& host, const QueuedEvent& event) {
    if (event.directed && !host.IsEntityAlive(event.to)) {
        ++stats_.droppedDeadTarget;
        RecordQueued(event, EventOutcome::DroppedDeadTarget, 0u, 0u, 0u);
        return;
    }
    uint16_t componentHandlers = 0u;
    uint16_t systemHandlers = 0u;
    uint16_t taskHandlers = 0u;
    const EventInfo info{SdkAccess::MakeEntity(event.from), SdkAccess::MakeEntity(event.to), event.frame, event.depth};
    const uint64_t typeId = event.type->id;
    // 1. 定向（この物体への Send）か全体（Emit）の部品。購読の順。handler の中で購読が増えても今のイベントは届かない。
    const size_t count = subscribers_.size();
    for (size_t index = 0u; index < count; ++index) {
        const Subscriber subscriber = subscribers_[index];
        if (!subscriber.active || subscriber.typeId != typeId || subscriber.kind != detail::OwnerKind::Component ||
            (event.directed && subscriber.entity != event.to)) {
            continue;
        }
        host.InvokeSubscriber(subscriber, event.data, info);
        ++stats_.delivered;
        ++componentHandlers;
    }
    // 2. システムはその型の全部のイベント。システムの順。
    std::vector<size_t> systems{};
    for (size_t index = 0u; index < count; ++index) {
        const Subscriber& subscriber = subscribers_[index];
        if (subscriber.active && subscriber.typeId == typeId && subscriber.kind == detail::OwnerKind::System) {
            systems.push_back(index);
        }
    }
    std::stable_sort(systems.begin(), systems.end(),
                     [this](size_t lhs, size_t rhs) { return subscribers_[lhs].order < subscribers_[rhs].order; });
    for (const size_t index : systems) {
        const Subscriber subscriber = subscribers_[index];
        if (!subscriber.active) {
            continue;
        }
        host.InvokeSubscriber(subscriber, event.data, info);
        ++stats_.delivered;
        ++systemHandlers;
    }
    // 3. 協程の WaitEvent（一回きり）。中身を枠へ写すだけで、続けるのは次の決まった所（送達の途中では続けない）。
    for (size_t index = 0u; index < count; ++index) {
        const Subscriber subscriber = subscribers_[index];
        if (subscriber.active && subscriber.typeId == typeId && subscriber.kind == detail::OwnerKind::Task) {
            host.InvokeSubscriber(subscriber, event.data, info);
            ++taskHandlers;
        }
    }
    RecordQueued(event, EventOutcome::Delivered, componentHandlers, systemHandlers, taskHandlers);
}

void GameEventBus::Deliver(GameHost& host) {
    if (delivering_) {
        return;
    }
    delivering_ = true;
    std::vector<QueuedEvent> current{};
    current.swap(queue_);
    std::vector<std::string> chain{};
    const auto describeRound = [](uint32_t depth, const std::vector<QueuedEvent>& events) {
        std::vector<std::string_view> names{};
        for (const QueuedEvent& event : events) {
            if (std::find(names.begin(), names.end(), event.type->name) == names.end()) {
                names.push_back(event.type->name);
            }
        }
        std::string text = "round " + std::to_string(depth) + ": ";
        for (size_t index = 0u; index < names.size(); ++index) {
            text += (index == 0u ? "" : ", ") + std::string(names[index]);
        }
        return text + " (" + std::to_string(events.size()) + ")";
    };
    uint32_t depth = 0u;
    for (; depth < maxDepth_ && !current.empty(); ++depth) {
        currentDepth_ = depth;
        chain.push_back(describeRound(depth, current));
        for (QueuedEvent& event : current) {
            try {
                DeliverOne(host, event);
            } catch (...) {
            }
            DestroyEvent(event);
        }
        current.clear();
        current.swap(queue_);
    }
    if (!current.empty()) {
        stats_.droppedDepth += current.size();
        std::string message = "[GameEvent] events were still being emitted after " + std::to_string(maxDepth_) +
                              " delivery rounds (likely a loop); " + std::to_string(current.size()) +
                              " events were dropped this frame. ";
        for (const std::string& round : chain) {
            message += round + " -> ";
        }
        message += describeRound(depth, current);
        stats_.lastError = message;
        HIKARI_LOG_ERROR(message);
        for (QueuedEvent& event : current) {
            RecordQueued(event, EventOutcome::DroppedDepth, 0u, 0u, 0u);
            DestroyEvent(event);
        }
    }
    delivering_ = false;
    currentDepth_ = 0u;
    emittedThisFrame_ = static_cast<uint32_t>(queue_.size());
    overflowReported_ = false;
    CollectGarbage();
}

void GameEventBus::Clear() noexcept {
    for (QueuedEvent& event : queue_) {
        DestroyEvent(event);
    }
    queue_.clear();
    for (Subscriber& subscriber : subscribers_) {
        if (subscriber.active && subscriber.callback.destroy != nullptr) {
            subscriber.callback.destroy(subscriber.callback.context);
        }
    }
    subscribers_.clear();
    const bool wasDelivering = delivering_;
    delivering_ = false;
    CollectGarbage();
    delivering_ = wasDelivering;
    types_.clear();
    emittedThisFrame_ = 0u;
    overflowReported_ = false;
}

void GameEventBus::ClearExcept(const std::function<bool(const Subscriber&)>& keep) noexcept {
    for (QueuedEvent& event : queue_) {
        DestroyEvent(event);
    }
    queue_.clear();
    for (Subscriber& subscriber : subscribers_) {
        if (subscriber.active && !keep(subscriber)) {
            subscriber.active = false;
            if (subscriber.callback.destroy != nullptr) {
                subscriber.callback.destroy(subscriber.callback.context);
            }
            subscriber.callback = {};
        }
    }
    const bool wasDelivering = delivering_;
    delivering_ = false;
    CollectGarbage();
    delivering_ = wasDelivering;
    emittedThisFrame_ = 0u;
    overflowReported_ = false;
}

// ------------------------------------------------------------------------------------------------
// イベント流水
// ------------------------------------------------------------------------------------------------
std::string_view GameEventBus::InternName(uint64_t key, std::string_view name) {
    auto found = names_.find(key);
    if (found == names_.end()) {
        found = names_.try_emplace(key, name).first; // 新しい名前だけ確保する（型とシステムの数だけ）
    }
    return found->second;
}

void GameEventBus::CopyObjectName(char (&destination)[EventLogEntry::kNameBytes], uint64_t entity) const noexcept {
    destination[0] = '\0';
    if (entity == 0u || host_ == nullptr) {
        return;
    }
    const GameObject* object = host_->ResolveObject(entity);
    if (object == nullptr) {
        return;
    }
    const std::string& name = object->GetName();
    const size_t length = (std::min)(name.size(), EventLogEntry::kNameBytes - 1u);
    std::memcpy(destination, name.data(), length);
    destination[length] = '\0';
}

void GameEventBus::Record(const EventLogEntry& entry) noexcept {
    log_[logNext_] = entry;
    logNext_ = (logNext_ + 1u) % kLogCapacity;
    logSize_ = (std::min)(logSize_ + 1u, kLogCapacity);
    ++logTotal_;
}

void GameEventBus::RecordQueued(const QueuedEvent& event, EventOutcome outcome, uint16_t components, uint16_t systems,
                                uint16_t tasks) noexcept {
    try {
        EventLogEntry entry{};
        entry.frame = event.frame;
        entry.from = event.from;
        entry.to = event.directed ? event.to : 0u;
        entry.type = InternName(event.type->id, event.type->name);
        entry.fromSystem = event.senderSystem;
        entry.depth = event.depth;
        entry.components = components;
        entry.systems = systems;
        entry.tasks = tasks;
        entry.outcome = outcome;
        entry.directed = event.directed;
        CopyObjectName(entry.fromName, event.from);
        if (event.directed) {
            CopyObjectName(entry.toName, event.to);
        }
        Record(entry);
    } catch (...) {
    }
}

void GameEventBus::RecordDropped(const detail::EventTypeDesc& desc, uint64_t from, uint64_t to, bool directed,
                                 uint64_t frame, EventOutcome outcome, std::string_view senderSystem) noexcept {
    try {
        EventLogEntry entry{};
        entry.frame = frame;
        entry.from = from;
        entry.to = directed ? to : 0u;
        entry.type = InternName(desc.id, desc.name);
        if (!senderSystem.empty()) {
            entry.fromSystem = InternName(detail::Fnv1a64(senderSystem), senderSystem);
        }
        entry.outcome = outcome;
        entry.directed = directed;
        CopyObjectName(entry.fromName, from);
        if (directed) {
            CopyObjectName(entry.toName, to);
        }
        Record(entry);
    } catch (...) {
    }
}

void GameEventBus::CopyLog(std::vector<EventLogEntry>& out) const {
    out.clear();
    out.reserve(logSize_);
    const size_t first = (logNext_ + kLogCapacity - logSize_) % kLogCapacity;
    for (size_t index = 0u; index < logSize_; ++index) {
        out.push_back(log_[(first + index) % kLogCapacity]);
    }
}

void GameEventBus::ClearLog() noexcept {
    logNext_ = 0u;
    logSize_ = 0u;
    logTotal_ = 0u;
}

size_t GameEventBus::GetSubscriberCount() const noexcept {
    return static_cast<size_t>(std::count_if(subscribers_.begin(), subscribers_.end(),
                                             [](const Subscriber& subscriber) { return subscriber.active; }));
}

} // namespace HIKARI::GAME
