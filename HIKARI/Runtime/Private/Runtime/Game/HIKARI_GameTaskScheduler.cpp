// ゲーム層の協程（Task）の予定表：待つ物ごとの続ける条件、持ち主と一緒の取り消し、動画の印（AnimEvent / Anim::OnEvent）。
// 協程の枠は DLL の記憶にあり、引擎は番地だけを持つ。続ける（resume）のも壊す（destroy）のもここだけで、
// 必ず持ち主の場（GameCallScope）を設定してから呼ぶ。走っている協程は壊さない（止まった所で壊す）。
#include "Runtime/Game/HIKARI_GameHost.h"

#include <algorithm>
#include <cmath>
#include <coroutine>
#include <string>

#include "Core/HIKARI_Logger.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI::GAME {
namespace {

// 持ち主の居ない協程（回呼の外で作られた物）の枠。止めたまま、DLL を外す前（ResetGame）に壊す。
std::vector<void*>& OrphanFrames() noexcept {
    static std::vector<void*> frames{};
    return frames;
}

void KeepOrphan(void* frame) noexcept {
    if (frame == nullptr) {
        return;
    }
    try {
        OrphanFrames().push_back(frame);
        static bool reported = false;
        if (!reported) {
            reported = true;
            HIKARI_LOG_WARN("[Game] a Task was started outside a component/system callback; it stays suspended "
                            "until the module is unloaded (this warning is shown once)");
        }
    } catch (...) {
    }
}

AnimCursor ToCursor(const PROJECT::GameAnimationSample& sample) noexcept {
    AnimCursor cursor{};
    cursor.valid = true;
    cursor.clipId = sample.clipId;
    cursor.time = sample.timeSeconds;
    cursor.duration = sample.durationSeconds;
    cursor.loop = sample.loop;
    return cursor;
}

bool AnyMarkerCrossed(const PROJECT::GameAnimationSample& sample, std::string_view name, const AnimCursor& previous,
                      const AnimCursor& current) noexcept {
    for (const auto& [markerName, markerTime] : sample.markers) {
        if (markerName == name && CrossedAnimMarker(previous, current, markerTime)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool CrossedAnimMarker(const AnimCursor& previous, const AnimCursor& current, float markerTime) noexcept {
    if (!current.valid || !std::isfinite(markerTime) || markerTime < 0.0f ||
        (current.duration > 0.0f && markerTime > current.duration)) {
        return false;
    }
    if (!previous.valid || previous.clipId != current.clipId) {
        return markerTime <= current.time; // 片が替わった：頭から今まで
    }
    if (current.time >= previous.time) {
        return markerTime > previous.time && markerTime <= current.time;
    }
    // 戻った：輪の片は終わりを越えて頭へ、一回きりの片は始め直し。
    if (current.loop) {
        return markerTime > previous.time || markerTime <= current.time;
    }
    return markerTime <= current.time;
}

// ------------------------------------------------------------------------------------------------
// 記録
// ------------------------------------------------------------------------------------------------
GameHost::TaskRecord* GameHost::FindTask(uint64_t task) const noexcept {
    const auto found = taskById_.find(task);
    return found != taskById_.end() ? found->second : nullptr;
}

bool GameHost::IsOwnerRunnable(detail::OwnerKind kind, void* owner) const noexcept {
    if (owner == nullptr) {
        return false;
    }
    if (kind == detail::OwnerKind::Component) {
        return IsComponentRunnable(*static_cast<const GameComponentAdapter*>(owner));
    }
    if (kind == detail::OwnerKind::System) {
        return IsSystemRunnable(*static_cast<const GameSystemAdapter*>(owner));
    }
    return false;
}

size_t GameHost::GetLiveTaskCount() const noexcept {
    return static_cast<size_t>(std::count_if(tasks_.begin(), tasks_.end(), [](const std::unique_ptr<TaskRecord>& task) {
        return !task->finished && !task->cancelled;
    }));
}

uint64_t GameHost::StartTask(void* frame, detail::OwnerKind kind, void* owner) {
    if (owner == nullptr || kind == detail::OwnerKind::None) {
        // 引数に持ち主が無い：呼んでいる回呼の持ち主。
        kind = detail::OwnerKind::None;
        owner = nullptr;
        if (const GameCallScope* scope = CurrentCallScope(); scope != nullptr && scope->host == this) {
            if (scope->component != nullptr) {
                kind = detail::OwnerKind::Component;
                owner = scope->component;
            } else if (scope->system != nullptr) {
                kind = detail::OwnerKind::System;
                owner = scope->system;
            }
        }
    }
    if ((kind == detail::OwnerKind::Component && static_cast<GameComponentAdapter*>(owner)->host != this) ||
        (kind == detail::OwnerKind::System && static_cast<GameSystemAdapter*>(owner)->host != this)) {
        owner = nullptr;
    }
    if (frame == nullptr || owner == nullptr) {
        return 0u;
    }
    auto record = std::make_unique<TaskRecord>();
    record->id = nextTaskId_++;
    record->frame = frame;
    record->ownerKind = kind;
    record->owner = owner;
    record->running = true; // 最初の co_await まではこの場でそのまま走る
    TaskRecord* raw = record.get();
    tasks_.push_back(std::move(record));
    try {
        taskById_.emplace(raw->id, raw);
    } catch (...) {
        tasks_.pop_back();
        throw;
    }
    return raw->id;
}

void GameHost::SuspendTask(uint64_t task, void* frame, const detail::WaitDesc& wait) {
    TaskRecord* record = FindTask(task);
    if (record == nullptr || record->frame != frame) {
        KeepOrphan(frame);
        return;
    }
    record->running = false;
    record->wait = detail::WaitKind::None;
    record->eventReceived = false;
    record->childEnded = false;
    record->child = 0u;
    if (record->cancelled) {
        return; // 走っている間に取り消された：ここで止まったので、次の片付けで壊す
    }
    record->wait = wait.kind;
    switch (wait.kind) {
    case detail::WaitKind::Seconds: record->wakeTime = playSeconds_ + (std::max)(wait.seconds, 0.0); break;
    case detail::WaitKind::RealSeconds: record->wakeTime = realSeconds_ + (std::max)(wait.seconds, 0.0); break;
    case detail::WaitKind::Frames: record->wakeFrame = frame_.frameIndex + (std::max)(wait.count, uint64_t{1u}); break;
    case detail::WaitKind::Fixed: record->fixedRemaining = (std::max)(wait.count, uint64_t{1u}); break;
    case detail::WaitKind::Until:
        record->deadline = wait.seconds >= 0.0 ? playSeconds_ + wait.seconds : -1.0;
        record->context = wait.context;
        record->predicate = wait.predicate;
        record->result = wait.result;
        break;
    case detail::WaitKind::Event: {
        // その型の全部のイベントを受ける一回きりの購読。about の絞り込みは届いた時（DeliverToTask）。
        record->animEntity = wait.entity != 0u ? ResolveEntity(wait.entity) : 0u;
        detail::GameCallback callback{};
        callback.context = wait.context;
        callback.invoke = wait.receive;
        record->subscription =
            wait.eventType != nullptr && wait.receive != nullptr
                ? events_.Subscribe(*wait.eventType, detail::OwnerKind::Task, record, record->id, 0, callback)
                : 0u;
        break;
    }
    case detail::WaitKind::AnimEvent:
        record->animEntity =
            wait.entity != 0u ? ResolveEntity(wait.entity) : EntityOf(record->ownerKind, record->owner);
        record->markerName.assign(wait.name.data(), wait.name.size());
        record->cursor = CursorOf(record->animEntity);
        break;
    case detail::WaitKind::AnimDone:
        record->animEntity =
            wait.entity != 0u ? ResolveEntity(wait.entity) : EntityOf(record->ownerKind, record->owner);
        record->suspendFrame = frame_.frameIndex;
        break;
    case detail::WaitKind::Task: {
        record->child = wait.task;
        TaskRecord* child = FindTask(wait.task);
        if (child != nullptr && !child->finished && !child->cancelled) {
            child->parent = record->id;
        } else {
            record->childEnded = true;
        }
        break;
    }
    default: break;
    }
}

void* GameHost::FinishTask(uint64_t task) noexcept {
    TaskRecord* record = FindTask(task);
    if (record == nullptr) {
        return nullptr;
    }
    record->running = false;
    record->finished = true;
    record->wait = detail::WaitKind::None;
    if (record->subscription != 0u) {
        events_.Cancel(record->subscription);
        record->subscription = 0u;
    }
    TaskRecord* parent = FindTask(record->parent);
    if (parent == nullptr || parent->cancelled || parent->finished || parent->wait != detail::WaitKind::Task ||
        parent->child != record->id) {
        return nullptr;
    }
    if (record->cancelled || parent->running) {
        parent->childEnded = true; // 失敗で終わった子：親は次の決まった所で続く
        return nullptr;
    }
    // 子が終わった：親をそのまま続ける（同じ持ち主の場の中）。
    parent->wait = detail::WaitKind::None;
    parent->child = 0u;
    parent->running = true;
    parent->resumedPass = taskPass_;
    return parent->frame;
}

void GameHost::FailTask(uint64_t task, const GameFault& fault) noexcept {
    TaskRecord* record = FindTask(task);
    if (record == nullptr) {
        try {
            HIKARI_LOG_ERROR("[Game] a Task without an owner failed: " + DescribeFault(fault));
        } catch (...) {
        }
        return;
    }
    // 協程はこの後 final_suspend へ進む（FinishTask）。持ち主を止め、持ち主の他の協程も取り消す。
    record->cancelled = true;
    if (record->ownerKind == detail::OwnerKind::Component) {
        StopComponent(*static_cast<GameComponentAdapter*>(record->owner), "Task", fault);
    } else if (record->ownerKind == detail::OwnerKind::System) {
        StopSystem(*static_cast<GameSystemAdapter*>(record->owner), "Task", fault);
    }
}

bool GameHost::IsTaskRunning(uint64_t task) const noexcept {
    const TaskRecord* record = FindTask(task);
    return record != nullptr && !record->finished && !record->cancelled;
}

void GameHost::CancelTask(uint64_t task) noexcept {
    if (TaskRecord* record = FindTask(task)) {
        CancelRecord(*record);
        CollectTasks();
    }
}

void GameHost::CancelRecord(TaskRecord& record) noexcept {
    if (record.cancelled) {
        return;
    }
    record.cancelled = true;
    if (record.subscription != 0u) {
        events_.Cancel(record.subscription);
        record.subscription = 0u;
    }
    if (TaskRecord* parent = FindTask(record.parent);
        parent != nullptr && parent->wait == detail::WaitKind::Task && parent->child == record.id) {
        parent->childEnded = true; // 取り消された子を待つ親は、次の決まった所で続く
    }
    if (!record.running && !record.finished) {
        DestroyTaskFrame(record);
    }
}

void GameHost::DestroyTaskFrame(TaskRecord& record) noexcept {
    void* frame = record.frame;
    record.frame = nullptr;
    if (frame == nullptr) {
        return;
    }
    ++taskIterating_;
    try {
        // 局所変数の後片付けもゲームの代码：持ち主の場で走らせる。
        GameCallScope scope{this, nullptr, nullptr, "Task (cancel)"};
        if (record.ownerKind == detail::OwnerKind::Component) {
            scope.component = static_cast<GameComponentAdapter*>(record.owner);
        } else if (record.ownerKind == detail::OwnerKind::System) {
            scope.system = static_cast<GameSystemAdapter*>(record.owner);
        }
        GameCallScopeGuard guard(scope);
        std::coroutine_handle<>::from_address(frame).destroy();
    } catch (...) {
    }
    --taskIterating_;
}

void GameHost::CancelTasksOf(const void* owner) noexcept {
    if (owner == nullptr || tasks_.empty()) {
        return;
    }
    std::vector<uint64_t> ids{};
    try {
        for (const std::unique_ptr<TaskRecord>& task : tasks_) {
            if (task->owner == owner && !task->cancelled) {
                ids.push_back(task->id);
            }
        }
    } catch (...) {
        return;
    }
    // 後から始めた物（子）から壊す。
    for (auto id = ids.rbegin(); id != ids.rend(); ++id) {
        if (TaskRecord* record = FindTask(*id)) {
            CancelRecord(*record);
        }
    }
    CollectTasks();
}

void GameHost::CollectTasks() noexcept {
    if (taskIterating_ != 0u || tasks_.empty()) {
        return;
    }
    ++taskIterating_;
    for (size_t index = 0u; index < tasks_.size(); ++index) {
        TaskRecord& record = *tasks_[index];
        if (!record.running && (record.finished || record.cancelled) && record.frame != nullptr) {
            DestroyTaskFrame(record);
        }
    }
    --taskIterating_;
    if (taskIterating_ != 0u) {
        return;
    }
    for (const std::unique_ptr<TaskRecord>& record : tasks_) {
        if (!record->running && record->frame == nullptr) {
            taskById_.erase(record->id);
        }
    }
    std::erase_if(
        tasks_, [](const std::unique_ptr<TaskRecord>& record) { return !record->running && record->frame == nullptr; });
}

void GameHost::ResetTasks(bool keepSessionSystems) noexcept {
    // 世界が空になった後（持ち主はもう外れている）：残っている枠を壊す。持ち主の器はもう無いので場は世界だけ。
    // keepSessionSystems：場面をまたぐシステムの協程（と動画の印の購読）は残す（枠は DLL の物で、DLL は替わらない）。
    const auto kept = [this, keepSessionSystems](const TaskRecord& record) {
        return keepSessionSystems && record.ownerKind == detail::OwnerKind::System && IsSessionOwner(record.owner);
    };
    for (auto task = tasks_.rbegin(); task != tasks_.rend(); ++task) {
        TaskRecord& record = **task;
        if (kept(record)) {
            continue;
        }
        record.cancelled = true;
        if (record.subscription != 0u) {
            events_.Cancel(record.subscription);
            record.subscription = 0u;
        }
        record.ownerKind = detail::OwnerKind::None;
        record.owner = nullptr;
        if (!record.running) {
            DestroyTaskFrame(record);
        }
    }
    std::erase_if(tasks_, [&kept](const std::unique_ptr<TaskRecord>& record) { return !kept(*record); });
    taskById_.clear();
    for (const std::unique_ptr<TaskRecord>& record : tasks_) {
        taskById_.emplace(record->id, record.get());
    }
    taskIterating_ = 0u;
    for (const std::unique_ptr<AnimListener>& listener : animListeners_) {
        if (keepSessionSystems && listener->active && listener->ownerKind == detail::OwnerKind::System &&
            IsSessionOwner(listener->owner)) {
            continue;
        }
        if (listener->callback.destroy != nullptr) {
            listener->callback.destroy(listener->callback.context);
        }
        listener->callback = {};
        listener->active = false;
    }
    std::erase_if(animListeners_, [](const std::unique_ptr<AnimListener>& listener) { return !listener->active; });
    for (void* frame : OrphanFrames()) {
        try {
            std::coroutine_handle<>::from_address(frame).destroy();
        } catch (...) {
        }
    }
    OrphanFrames().clear();
}

// ------------------------------------------------------------------------------------------------
// 続ける
// ------------------------------------------------------------------------------------------------
void GameHost::ResumeTasks(bool fixedPoint) {
    if (tasks_.empty()) {
        return;
    }
    ++taskPass_;
    ++taskIterating_;
    // この回の始めに居た物だけ（続けた先で始めた協程は次の回）。番号順＝始めた順。
    const size_t count = tasks_.size();
    for (size_t index = 0u; index < count; ++index) {
        TaskRecord& record = *tasks_[index];
        if (record.running || record.finished || record.cancelled || record.frame == nullptr ||
            record.resumedPass == taskPass_ || record.wait == detail::WaitKind::None ||
            (record.wait == detail::WaitKind::Fixed) != fixedPoint ||
            !IsOwnerRunnable(record.ownerKind, record.owner)) {
            continue;
        }
        if (fixedPoint) {
            if (record.fixedRemaining > 1u) {
                --record.fixedRemaining;
                continue;
            }
            record.fixedRemaining = 0u;
            ResumeTask(record);
        } else if (IsTaskReady(record) && !record.cancelled) {
            ResumeTask(record);
        }
    }
    --taskIterating_;
    CollectTasks();
}

void GameHost::ResumeTask(TaskRecord& record) {
    record.wait = detail::WaitKind::None;
    record.child = 0u;
    record.childEnded = false;
    record.eventReceived = false;
    record.resumedPass = taskPass_;
    record.running = true;
    void* frame = record.frame;
    bool entered = false;
    auto resume = [frame, &entered]() {
        entered = true;
        std::coroutine_handle<>::from_address(frame).resume();
    };
    (void)InvokeOwner(record.ownerKind, record.owner, "Task", resume);
    if (!entered && record.running) {
        // 持ち主が止まっていて呼べなかった：この協程はもう続かない。
        record.running = false;
        CancelRecord(record);
    } else if (entered && record.running) {
        // 走っている途中で SEH（アクセス違反など）に抜けられた：枠は待ち所に居ないので壊せない（壊すと未定義）。
        // 持ち主はもう止めてある。枠は手放して漏らす（記録だけ片付ける）。
        record.running = false;
        record.cancelled = true;
        record.frame = nullptr;
        if (record.subscription != 0u) {
            events_.Cancel(record.subscription);
            record.subscription = 0u;
        }
    }
}

bool GameHost::IsTaskReady(TaskRecord& record) {
    switch (record.wait) {
    case detail::WaitKind::Seconds: return playSeconds_ >= record.wakeTime;
    case detail::WaitKind::RealSeconds: return realSeconds_ >= record.wakeTime;
    case detail::WaitKind::Frames: return frame_.frameIndex >= record.wakeFrame;
    case detail::WaitKind::Until: {
        bool satisfied = false;
        auto evaluate = [&record, &satisfied]() {
            satisfied = record.predicate != nullptr && record.predicate(record.context);
        };
        if (!InvokeOwner(record.ownerKind, record.owner, "WaitUntil", evaluate) || record.cancelled) {
            return false;
        }
        if (satisfied || (record.deadline >= 0.0 && playSeconds_ >= record.deadline)) {
            if (record.result != nullptr) {
                *record.result = satisfied;
            }
            return true;
        }
        return false;
    }
    case detail::WaitKind::Event: return record.eventReceived;
    case detail::WaitKind::AnimEvent: {
        PROJECT::GameAnimationSample sample{};
        if (!SampleAnimation(record.animEntity, sample)) {
            record.cursor = {};
            return false;
        }
        const AnimCursor current = ToCursor(sample);
        const bool crossed = AnyMarkerCrossed(sample, record.markerName, record.cursor, current);
        record.cursor = current;
        return crossed;
    }
    case detail::WaitKind::AnimDone: {
        if (frame_.frameIndex <= record.suspendFrame) {
            return false; // PlayOnce を呼んだフレームの古い状態で終わったことにしない
        }
        PROJECT::GameAnimationSample sample{};
        return !SampleAnimation(record.animEntity, sample) || sample.finished || !sample.playing;
    }
    case detail::WaitKind::Task: return record.childEnded;
    default: return false;
    }
}

void GameHost::DeliverToTask(const GameEventBus::Subscriber& subscriber, const void* payload, const EventInfo& info) {
    TaskRecord* record = FindTask(subscriber.entity);
    if (record == nullptr || record->cancelled || record->wait != detail::WaitKind::Event || record->eventReceived ||
        record->subscription != subscriber.id || subscriber.callback.invoke == nullptr ||
        !IsOwnerRunnable(record->ownerKind, record->owner)) {
        return;
    }
    const uint64_t about = record->animEntity;
    if (about != 0u && SdkAccess::Handle(info.from) != about && SdkAccess::Handle(info.to) != about) {
        return;
    }
    // 中身を協程の枠へ写すだけ（続けるのは次の決まった所。送達の途中で協程を走らせない）。
    auto receive = [&subscriber, payload, &info]() {
        subscriber.callback.invoke(subscriber.callback.context, payload, &info);
    };
    if (!InvokeOwner(record->ownerKind, record->owner, "WaitEvent", receive) || record->cancelled) {
        return;
    }
    record->eventReceived = true;
    events_.Cancel(record->subscription);
    record->subscription = 0u;
}

// ------------------------------------------------------------------------------------------------
// 動画の印
// ------------------------------------------------------------------------------------------------
bool GameHost::SampleAnimation(uint64_t entity, PROJECT::GameAnimationSample& out) {
    out = {};
    if (entity == 0u) {
        return false;
    }
    if (animationSampler_) {
        return animationSampler_(entity, out);
    }
    const uint64_t resolved = ResolveEntity(entity);
    return world_ != nullptr && resolved != 0u &&
           PROJECT::SampleGameAnimation(*world_, RuntimeObjectHandle::FromValue(resolved), out);
}

AnimCursor GameHost::CursorOf(uint64_t entity) {
    PROJECT::GameAnimationSample sample{};
    return SampleAnimation(entity, sample) ? ToCursor(sample) : AnimCursor{};
}

uint64_t GameHost::SubscribeAnimEvent(uint64_t entity, std::string_view name, const detail::GameCallback& callback) {
    const GameCallScope* scope = CurrentCallScope();
    detail::OwnerKind kind = detail::OwnerKind::None;
    void* owner = nullptr;
    if (scope != nullptr && scope->host == this) {
        if (scope->component != nullptr) {
            kind = detail::OwnerKind::Component;
            owner = scope->component;
        } else if (scope->system != nullptr) {
            kind = detail::OwnerKind::System;
            owner = scope->system;
        }
    }
    const uint64_t target = entity != 0u ? ResolveEntity(entity) : EntityOf(kind, owner);
    if (owner == nullptr || target == 0u || name.empty() || callback.invoke == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    auto listener = std::make_unique<AnimListener>();
    listener->id = kAnimSubscriptionTag | nextAnimListenerId_++;
    listener->ownerKind = kind;
    listener->owner = owner;
    listener->entity = target;
    listener->name.assign(name.data(), name.size());
    listener->cursor = CursorOf(target);
    listener->callback = callback;
    const uint64_t id = listener->id;
    try {
        animListeners_.push_back(std::move(listener));
    } catch (...) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        throw;
    }
    return id;
}

void GameHost::CancelAnimEvent(uint64_t subscription) noexcept {
    for (const std::unique_ptr<AnimListener>& listener : animListeners_) {
        if (listener->id == subscription) {
            listener->active = false; // 呼び返しは次の UpdateAnimListeners の終わりに返す（走っている最中かもしれない）
        }
    }
}

void GameHost::UpdateAnimListeners() {
    if (animListeners_.empty()) {
        return;
    }
    const size_t count = animListeners_.size();
    for (size_t index = 0u; index < count; ++index) {
        AnimListener* listener = animListeners_[index].get();
        if (!listener->active || !IsOwnerRunnable(listener->ownerKind, listener->owner)) {
            continue;
        }
        PROJECT::GameAnimationSample sample{};
        if (!SampleAnimation(listener->entity, sample)) {
            listener->cursor = {};
            continue;
        }
        const AnimCursor current = ToCursor(sample);
        const bool crossed = AnyMarkerCrossed(sample, listener->name, listener->cursor, current);
        listener->cursor = current;
        if (crossed) {
            const detail::GameCallback callback = listener->callback;
            auto invoke = [callback]() { callback.invoke(callback.context, nullptr, nullptr); };
            (void)InvokeOwner(listener->ownerKind, listener->owner, "Anim::OnEvent", invoke);
        }
    }
    for (const std::unique_ptr<AnimListener>& listener : animListeners_) {
        if (!listener->active && listener->callback.destroy != nullptr) {
            listener->callback.destroy(listener->callback.context);
            listener->callback = {};
        }
    }
    std::erase_if(animListeners_, [](const std::unique_ptr<AnimListener>& listener) { return !listener->active; });
}

} // namespace HIKARI::GAME

// ------------------------------------------------------------------------------------------------
// SDK の入口
// ------------------------------------------------------------------------------------------------
namespace HIKARI {

using GAME::CurrentCallScope;
using GAME::GameHost;

namespace {

// 協程の中から呼ばれる入口は、回呼の場の世界を使う（外なら何もしない）。
GameHost* ScopeHost() noexcept {
    const GAME::GameCallScope* scope = CurrentCallScope();
    return scope != nullptr ? scope->host : nullptr;
}

} // namespace

bool Task::IsRunning() const { return id_ != 0u && detail::IsTaskRunningRaw(id_); }

void Task::Cancel() const {
    if (id_ != 0u) {
        detail::CancelTaskRaw(id_);
    }
}

namespace detail {

uint64_t StartTaskRaw(void* frame, OwnerKind ownerKind, void* owner) {
    GameHost* host = GAME::CurrentHost("Task");
    if (host == nullptr) {
        return 0u;
    }
    try {
        return host->StartTask(frame, ownerKind, owner);
    } catch (...) {
        return 0u;
    }
}

void SuspendTaskRaw(uint64_t task, void* frame, const WaitDesc& wait) {
    GameHost* host = task != 0u ? ScopeHost() : nullptr;
    if (host == nullptr) {
        GAME::KeepOrphan(frame);
        return;
    }
    host->SuspendTask(task, frame, wait);
}

void* FinishTaskRaw(uint64_t task) noexcept {
    GameHost* host = ScopeHost();
    return host != nullptr ? host->FinishTask(task) : nullptr;
}

void FailTaskRaw(uint64_t task, const char* file, uint32_t line, const char* expression, const char* message) noexcept {
    try {
        GAME::GameFault fault{};
        if (expression != nullptr) {
            fault = GAME::MakeCheckFault(file, line, expression, message);
        } else {
            fault.kind = GAME::GameFault::Kind::Exception;
            fault.message = std::string("exception in Task: ") + (message != nullptr ? message : "");
        }
        if (GameHost* host = ScopeHost()) {
            host->FailTask(task, fault);
        } else {
            HIKARI_LOG_ERROR("[Game] Task failed outside a game callback: " + GAME::DescribeFault(fault));
        }
    } catch (...) {
    }
}

bool IsTaskRunningRaw(uint64_t task) {
    GameHost* host = ScopeHost();
    return host != nullptr && host->IsTaskRunning(task);
}

void CancelTaskRaw(uint64_t task) {
    if (GameHost* host = ScopeHost()) {
        host->CancelTask(task);
    }
}

uint64_t SubscribeAnimEventRaw(uint64_t entity, std::string_view name, GameCallback callback) {
    GameHost* host = GAME::CurrentHost("Anim::OnEvent");
    if (host == nullptr) {
        if (callback.destroy != nullptr) {
            callback.destroy(callback.context);
        }
        return 0u;
    }
    return host->SubscribeAnimEvent(entity, name, callback);
}

} // namespace detail

} // namespace HIKARI
