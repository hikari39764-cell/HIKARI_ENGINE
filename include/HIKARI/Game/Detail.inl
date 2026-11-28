// HIKARI/Game/Detail.inl —— HIKARI/Game.h の実装の詳細（マクロの展開、登録の節、イベントの型 ID、テンプレートの定義）。
// ゲームを書く時は読まなくてよい。Game.h の最後から読み込まれる。
#pragma once

#include <array>
#include <concepts>
#include <exception>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include "HIKARI/Project/GameProjectModule.h"
#include "HIKARI/Project/PropertyFields.h"
#include "HIKARI/Project/RuntimeFeatureRegistration.h"

namespace HIKARI {

// 引擎と DLL の両方が同じ定義で使う、非公開メンバーへの入口。
struct SdkAccess {
    static Entity MakeEntity(uint64_t handle) noexcept {
        Entity entity{};
        entity.handle_ = handle;
        return entity;
    }
    static uint64_t Handle(const Entity& entity) noexcept { return entity.handle_; }
    static Entity& SelfOf(Component& component) noexcept { return component.self_; }
    static void*& HostOf(Component& component) noexcept { return component.host_; }
    static void* HostOf(const Component& component) noexcept { return component.host_; }
    static bool& StoppedOf(Component& component) noexcept { return component.stopped_; }
    static void*& HostOf(System& system) noexcept { return system.host_; }
    static void* HostOf(const System& system) noexcept { return system.host_; }
    static bool& StoppedOf(System& system) noexcept { return system.stopped_; }
    static uint64_t& IdOf(Subscription& subscription) noexcept { return subscription.id_; }
    static uint64_t IdOf(const Subscription& subscription) noexcept { return subscription.id_; }
    static uint64_t& IdOf(Timer& timer) noexcept { return timer.id_; }
    static uint64_t IdOf(const Timer& timer) noexcept { return timer.id_; }
    static uint64_t& IdOf(Vfx::Handle& handle) noexcept { return handle.id_; }
    static uint64_t IdOf(const Vfx::Handle& handle) noexcept { return handle.id_; }
    static uint64_t& IdOf(Audio::Handle& handle) noexcept { return handle.id_; }
    static uint64_t IdOf(const Audio::Handle& handle) noexcept { return handle.id_; }
    static uint64_t IdOf(const Task& task) noexcept { return task.id_; }
    static Task MakeTask(uint64_t id) noexcept {
        Task task{};
        task.id_ = id;
        return task;
    }
};

namespace detail {

// --------------------------------------------------------------------------------------------
// 型の印：型ごとに DLL の中で一意な番地。Get<T>() と登録が同じ印を使う。
// --------------------------------------------------------------------------------------------
template <class T>
struct TypeToken {
    static constexpr char value = 0;
};
template <class T>
constexpr const void* TokenOf() noexcept {
    return &TypeToken<T>::value;
}

// Task はイベントの購読だけで使う（WaitEvent の一回きりの購読。持ち主の部品・システムとは別に外す）。
enum class OwnerKind : uint32_t { None = 0u, Component = 1u, System = 2u, Task = 3u };

// DLL が確保した呼び返し。引擎は invoke で呼び、要らなくなったら destroy で DLL に返す（CRT をまたいで解放しない）。
struct GameCallback {
    void* context = nullptr;
    void (*invoke)(void* context, const void* payload, const EventInfo* info) = nullptr;
    void (*destroy)(void* context) noexcept = nullptr;
};

// --------------------------------------------------------------------------------------------
// イベントの型：名前（__FUNCSIG__ のテンプレート実引数の部分）の FNV-1a 64 bit。
// --------------------------------------------------------------------------------------------
constexpr uint64_t Fnv1a64(std::string_view text) noexcept {
    uint64_t hash = 0xCBF29CE484222325ull;
    for (const char c : text) {
        hash ^= static_cast<uint8_t>(c);
        hash *= 0x100000001B3ull;
    }
    return hash;
}

template <class T>
constexpr std::string_view RawTypeSignature() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return __FUNCSIG__;
#else
    return __PRETTY_FUNCTION__;
#endif
}

// "...RawTypeSignature<struct NS::Damage>(void) noexcept" から "NS::Damage" を取り出す。
// struct / class / enum の前置きは落とす（struct を class に書き換えても ID が変わらない）。
template <class T>
constexpr std::string_view TypeNameOf() noexcept {
    std::string_view signature = RawTypeSignature<T>();
#if defined(_MSC_VER) && !defined(__clang__)
    constexpr std::string_view open = "RawTypeSignature<";
    const size_t first = signature.find(open);
    const size_t last = signature.rfind(">(void)");
    if (first == std::string_view::npos || last == std::string_view::npos || last <= first + open.size()) {
        return signature;
    }
    signature = signature.substr(first + open.size(), last - first - open.size());
#else
    constexpr std::string_view open = "T = ";
    const size_t first = signature.find(open);
    if (first != std::string_view::npos) {
        signature = signature.substr(first + open.size());
        const size_t end = signature.find_first_of(";]");
        signature = signature.substr(0, end);
    }
#endif
    for (const std::string_view prefix :
         {std::string_view("struct "), std::string_view("class "), std::string_view("enum ")}) {
        if (signature.starts_with(prefix)) {
            signature.remove_prefix(prefix.size());
        }
    }
    return signature;
}

struct EventTypeDesc {
    uint64_t id = 0u;
    std::string_view name{};
    uint32_t size = 0u;
    uint32_t align = 0u;
    void (*copy)(void* destination, const void* source) = nullptr; // placement copy（DLL の中で）
    void (*destroy)(void* event) noexcept = nullptr;
};

inline constexpr uint32_t kMaxEventBytes = 1024u;

template <class E>
void CopyEventValue(void* destination, const void* source) {
    ::new (destination) E(*static_cast<const E*>(source));
}
template <class E>
void DestroyEventValue(void* event) noexcept {
    static_cast<E*>(event)->~E();
}

template <class E>
inline constexpr EventTypeDesc kEventTypeDesc{
    Fnv1a64(TypeNameOf<E>()),          TypeNameOf<E>(),    static_cast<uint32_t>(sizeof(E)),
    static_cast<uint32_t>(alignof(E)), &CopyEventValue<E>, &DestroyEventValue<E>};

template <class E>
constexpr void CheckEventType() {
    static_assert(std::is_class_v<E>, "イベントは構造体にする");
    static_assert(std::is_copy_constructible_v<E>, "イベントはコピーできる型にする");
    static_assert(sizeof(E) <= kMaxEventBytes,
                  "イベントは 1 KB 以下にする（大きなデータは部品に置き、Entity を入れる）");
}

// --------------------------------------------------------------------------------------------
// 引擎が実装する入口（ゲームの DLL は import する）
// --------------------------------------------------------------------------------------------
HIKARI_GAME_API void EmitEventRaw(const EventTypeDesc& type, const void* event, OwnerKind ownerKind, void* owner,
                                  uint64_t to, bool directed);
HIKARI_GAME_API uint64_t SubscribeRaw(const EventTypeDesc& type, OwnerKind ownerKind, void* owner,
                                      GameCallback callback);
HIKARI_GAME_API void CancelSubscriptionRaw(uint64_t subscription);
HIKARI_GAME_API uint64_t StartTimerRaw(OwnerKind ownerKind, void* owner, float seconds, bool repeat,
                                       GameCallback callback);
HIKARI_GAME_API void CancelTimerRaw(uint64_t timer);
HIKARI_GAME_API bool IsTimerActiveRaw(uint64_t timer);
HIKARI_GAME_API Component* FindComponentRaw(uint64_t entity, const void* typeToken);
HIKARI_GAME_API Component* AddComponentRaw(uint64_t entity, const void* typeToken);
HIKARI_GAME_API Component* FirstComponentRaw(const void* typeToken);
HIKARI_GAME_API uint32_t CountComponentsRaw(const void* typeToken);
using VisitComponentFn = bool (*)(void* context, uint64_t entity, Component* component);
HIKARI_GAME_API uint32_t VisitComponentsRaw(const void* typeToken, void* context, VisitComponentFn visit);
// FIELD の Entity：保存は場面の物体 ID、実行中は物体の手綱。
HIKARI_GAME_API uint64_t EntityToSceneObjectId(uint64_t entity);
HIKARI_GAME_API uint64_t EntityFromSceneObjectId(uint64_t sceneObjectId);

// --------------------------------------------------------------------------------------------
// 呼び返しの箱
// --------------------------------------------------------------------------------------------
template <class E, class F>
GameCallback MakeEventCallback(F&& function) {
    using Box = std::decay_t<F>;
    GameCallback callback{};
    callback.context = new Box(std::forward<F>(function));
    callback.invoke = [](void* context, const void* payload, const EventInfo* info) {
        Box& box = *static_cast<Box*>(context);
        const E& event = *static_cast<const E*>(payload);
        (void)info;
        if constexpr (std::is_invocable_v<Box&, const E&, const EventInfo&>) {
            box(event, *info);
        } else {
            static_assert(std::is_invocable_v<Box&, const E&>,
                          "On<E> の handler は void(const E&) か void(const E&, const EventInfo&)");
            box(event);
        }
    };
    callback.destroy = [](void* context) noexcept { delete static_cast<Box*>(context); };
    return callback;
}

template <class F>
GameCallback MakeTimerCallback(F&& function) {
    using Box = std::decay_t<F>;
    static_assert(std::is_invocable_v<Box&>, "After / Every の callback は引数なし");
    GameCallback callback{};
    callback.context = new Box(std::forward<F>(function));
    callback.invoke = [](void* context, const void*, const EventInfo*) { (*static_cast<Box*>(context))(); };
    callback.destroy = [](void* context) noexcept { delete static_cast<Box*>(context); };
    return callback;
}

template <class E>
void Emit(OwnerKind kind, void* owner, uint64_t to, bool directed, const E& event) {
    CheckEventType<E>();
    EmitEventRaw(kEventTypeDesc<E>, &event, kind, owner, to, directed);
}

template <class E, class Handler>
Subscription Subscribe(OwnerKind kind, void* owner, Handler&& handler) {
    CheckEventType<E>();
    Subscription subscription{};
    SdkAccess::IdOf(subscription) =
        SubscribeRaw(kEventTypeDesc<E>, kind, owner, MakeEventCallback<E>(std::forward<Handler>(handler)));
    return subscription;
}

template <class F>
Timer StartTimer(OwnerKind kind, void* owner, float seconds, bool repeat, F&& callback) {
    Timer timer{};
    SdkAccess::IdOf(timer) = StartTimerRaw(kind, owner, seconds, repeat, MakeTimerCallback(std::forward<F>(callback)));
    return timer;
}

template <class T, class Fn>
void VisitComponents(Fn& fn) {
    VisitComponentsRaw(TokenOf<T>(), const_cast<void*>(static_cast<const void*>(&fn)),
                       [](void* context, uint64_t entity, Component* component) -> bool {
                           Fn& visit = *static_cast<Fn*>(context);
                           T& typed = *static_cast<T*>(component);
                           if constexpr (std::is_invocable_v<Fn&, Entity, T&>) {
                               visit(SdkAccess::MakeEntity(entity), typed);
                           } else {
                               static_assert(std::is_invocable_v<Fn&, T&>, "Each の fn は fn(T&) か fn(Entity, T&)");
                               visit(typed);
                           }
                           return true;
                       });
}

// --------------------------------------------------------------------------------------------
// 確かめ（HIKARI_CHECK）。投げた CheckFailure は引擎の入口が受け、今の部品／システムを止める。
// --------------------------------------------------------------------------------------------
struct CheckFailure {
    const char* file = "";
    uint32_t line = 0u;
    const char* expression = "";
    const char* message = "";
};
inline const char* CheckMessage() noexcept { return ""; }
inline const char* CheckMessage(const char* message) noexcept { return message != nullptr ? message : ""; }
[[noreturn]] inline void CheckFailed(const char* file, uint32_t line, const char* expression, const char* message) {
    throw CheckFailure{file, line, expression, message};
}

// --------------------------------------------------------------------------------------------
// 協程（Task）。協程の枠は DLL の記憶にあり、引擎は番地だけを持って決まった所で resume / destroy する。
// --------------------------------------------------------------------------------------------
enum class WaitKind : uint32_t {
    None = 0u,
    Seconds,     // ゲーム時間
    RealSeconds, // 実時間
    Frames,
    Fixed,
    Until,
    Event,
    AnimEvent,
    AnimDone,
    Task, // 子の Task が終わるまで
};

struct WaitDesc {
    WaitKind kind = WaitKind::None;
    double seconds = 0.0;                       // Seconds / RealSeconds の長さ、Until の時間切れ（負なら無し）
    uint64_t count = 0u;                        // Frames / Fixed の数
    uint64_t entity = 0u;                       // AnimEvent / AnimDone の物体、Event の about
    uint64_t task = 0u;                         // Task：子の番号
    std::string_view name{};                    // AnimEvent の印の名前（引擎が写す）
    void* context = nullptr;                    // 待つ物（協程の枠の中）
    bool (*predicate)(void* context) = nullptr; // Until
    bool* result = nullptr;                     // Until：満ちたら true、時間切れなら false
    const EventTypeDesc* eventType = nullptr;   // Event
    void (*receive)(void* context, const void* payload, const EventInfo* info) = nullptr; // Event：枠へ写す
};

HIKARI_GAME_API uint64_t StartTaskRaw(void* frame, OwnerKind ownerKind, void* owner);
HIKARI_GAME_API void SuspendTaskRaw(uint64_t task, void* frame, const WaitDesc& wait);
// 終わった（final_suspend）。待っていた親がいればその枠の番地を返す（そのまま続ける）。
HIKARI_GAME_API void* FinishTaskRaw(uint64_t task) noexcept;
// 協程の中の例外：持ち主を止める（協程は final_suspend へ進み、引擎が片付ける）。
HIKARI_GAME_API void FailTaskRaw(uint64_t task, const char* file, uint32_t line, const char* expression,
                                 const char* message) noexcept;
HIKARI_GAME_API bool IsTaskRunningRaw(uint64_t task);
HIKARI_GAME_API void CancelTaskRaw(uint64_t task);

struct TaskPromise {
    uint64_t id = 0u;
    OwnerKind ownerKind = OwnerKind::None;
    void* owner = nullptr;

    TaskPromise() noexcept = default;
    // C++20 は協程の引数（メンバー関数なら先頭に *this）を promise の構築へ渡す。最初の部品・システムを持ち主にする。
    template <class First, class... Rest>
    explicit TaskPromise(First& first, Rest&... rest) noexcept {
        Consider(first);
        (Consider(rest), ...);
    }

    template <class T>
    void Consider(T& argument) noexcept {
        if (ownerKind != OwnerKind::None) {
            return;
        }
        using U = std::remove_cv_t<T>;
        if constexpr (std::is_pointer_v<U>) {
            using P = std::remove_cv_t<std::remove_pointer_t<U>>;
            if constexpr (std::is_class_v<P> && std::is_base_of_v<Component, P>) {
                if (argument != nullptr) {
                    ownerKind = OwnerKind::Component;
                    owner = SdkAccess::HostOf(static_cast<const Component&>(*argument));
                }
            } else if constexpr (std::is_class_v<P> && std::is_base_of_v<System, P>) {
                if (argument != nullptr) {
                    ownerKind = OwnerKind::System;
                    owner = SdkAccess::HostOf(static_cast<const System&>(*argument));
                }
            }
        } else if constexpr (std::is_class_v<U> && std::is_base_of_v<Component, U>) {
            ownerKind = OwnerKind::Component;
            owner = SdkAccess::HostOf(static_cast<const Component&>(argument));
        } else if constexpr (std::is_class_v<U> && std::is_base_of_v<System, U>) {
            ownerKind = OwnerKind::System;
            owner = SdkAccess::HostOf(static_cast<const System&>(argument));
        }
    }

    Task get_return_object() noexcept {
        id = StartTaskRaw(std::coroutine_handle<TaskPromise>::from_promise(*this).address(), ownerKind, owner);
        return SdkAccess::MakeTask(id);
    }
    std::suspend_never initial_suspend() const noexcept { return {}; }

    struct FinalAwaiter {
        // 持ち主の居ない協程（回呼の外で作った物）は止まらずに終わり、枠はその場で消える。
        bool await_ready() const noexcept { return id == 0u; }
        std::coroutine_handle<> await_suspend(std::coroutine_handle<TaskPromise>) const noexcept {
            void* next = FinishTaskRaw(id);
            return next != nullptr ? std::coroutine_handle<>::from_address(next)
                                   : static_cast<std::coroutine_handle<>>(std::noop_coroutine());
        }
        void await_resume() const noexcept {}
        uint64_t id = 0u;
    };
    FinalAwaiter final_suspend() const noexcept { return FinalAwaiter{id}; }
    void return_void() const noexcept {}
    void unhandled_exception() const noexcept {
        try {
            throw;
        } catch (const CheckFailure& failure) {
            FailTaskRaw(id, failure.file, failure.line, failure.expression, failure.message);
        } catch (const std::exception& exception) {
            FailTaskRaw(id, nullptr, 0u, nullptr, exception.what());
        } catch (...) {
            FailTaskRaw(id, nullptr, 0u, nullptr, "unknown exception");
        }
    }
};

inline void Suspend(std::coroutine_handle<TaskPromise> handle, const WaitDesc& wait) {
    SuspendTaskRaw(handle.promise().id, handle.address(), wait);
}

// --------------------------------------------------------------------------------------------
// 動画の印、データ資産、保存
// --------------------------------------------------------------------------------------------
HIKARI_GAME_API uint64_t SubscribeAnimEventRaw(uint64_t entity, std::string_view name, GameCallback callback);
using DescribeDataFn = void (*)(PropertyFields& fields, void* object);
template <class T>
void DescribeData(PropertyFields& fields, void* object) {
    static_cast<T*>(object)->HikariDescribe(fields);
}
// 資産が読めない・種類が違う → 0。中身が変わるたびに変わる。
HIKARI_GAME_API uint64_t DataAssetRevisionRaw(std::string_view guid, std::string_view typeName);
HIKARI_GAME_API bool LoadDataAssetRaw(std::string_view guid, std::string_view typeName, void* object,
                                      DescribeDataFn describe);
HIKARI_GAME_API bool SaveWriteRaw(std::string_view slot, void* object, DescribeDataFn describe);
HIKARI_GAME_API bool SaveReadRaw(std::string_view slot, void* object, DescribeDataFn describe);
// Params::Set(key, bool) の本体（重載の取り違えを避けるため、公開側は bool だけを受ける関数テンプレート）。
HIKARI_GAME_API void SetParamBoolRaw(std::string_view key, bool value);

inline std::string_view GuidOf(const char (&guid)[40]) noexcept {
    size_t length = 0u;
    while (length < sizeof(guid) && guid[length] != '\0') {
        ++length;
    }
    return std::string_view(guid, length);
}

template <class T>
concept DataType = requires(T& value, PropertyFields& fields) {
    { T::kHikariTypeName } -> std::convertible_to<std::string_view>;
    value.HikariDescribe(fields);
};

// --------------------------------------------------------------------------------------------
// 項目（FIELD / STATE）
// --------------------------------------------------------------------------------------------
struct FieldOptions {
    std::string_view label{};
    std::string_view tip{};
    // 組の名前（空 = 組なし）。Group を書かない項目は、FieldNode / NoteNode を作る時に直前の項目の組を引き継ぐ（InheritGroup）。
    std::string_view group{};
    std::string_view assetKind{}; // Kind（DataAsset の資産の種類 ID。空なら素の GUID の文字列）
    double lo = 0.0;
    double hi = 0.0;
    float step = 0.1f; // Step（float のドラッグの幅）
    bool hasRange = false;
    bool hasStep = false;
    bool hasGroup = false; // Group を書いた（Group("") も含む）。書かなかったと区別するため
    bool groupOpen = true; // 組を最初は開いておく
};
constexpr void ApplyFieldOption(FieldOptions& options, const char* label) noexcept {
    if (options.label.empty() && label != nullptr) {
        options.label = label;
    }
}
constexpr void ApplyFieldOption(FieldOptions& options, std::string_view label) noexcept {
    if (options.label.empty()) {
        options.label = label;
    }
}
constexpr void ApplyFieldOption(FieldOptions& options, const Range& range) noexcept {
    options.lo = range.lo;
    options.hi = range.hi;
    options.hasRange = range.lo <= range.hi;
}
constexpr void ApplyFieldOption(FieldOptions& options, const Tip& tip) noexcept { options.tip = tip.text; }
constexpr void ApplyFieldOption(FieldOptions& options, const Step& step) noexcept {
    if (step.value > 0.0f && step.value <= (std::numeric_limits<float>::max)()) {
        options.step = step.value;
        options.hasStep = true;
    }
}
constexpr void ApplyFieldOption(FieldOptions& options, const Group& group) noexcept {
    options.group = group.name;
    options.hasGroup = true;
    options.groupOpen = group.open;
}
constexpr void ApplyFieldOption(FieldOptions& options, const Kind& kind) noexcept { options.assetKind = kind.typeId; }
template <class... Options>
constexpr FieldOptions MakeFieldOptions(const Options&... options) noexcept {
    FieldOptions result{};
    (ApplyFieldOption(result, options), ...);
    return result;
}

struct FieldInfo;
struct FieldList;
using DescribeFieldFn = void (*)(PropertyFields& fields, const FieldInfo& info, std::string_view id, void* self);

struct FieldInfo {
    std::string_view id{};
    std::string_view oldId{};
    FieldOptions options{};
    bool isState = false;
    DescribeFieldFn describe = nullptr;
    mutable const FieldInfo* next = nullptr;
};

// 一つの型の項目の並び（宣言の順）。
struct FieldList {
    const FieldInfo* head = nullptr;
    const FieldInfo* tail = nullptr;
    uint32_t count = 0u;

    void Append(const FieldInfo& field) noexcept {
        if (tail != nullptr) {
            tail->next = &field;
        } else {
            head = &field;
        }
        tail = &field;
        ++count;
    }
};

// Group を書かなかった項目は、直前の項目の組（と開き具合）を引き継ぐ。Group("") と書けば、そこから組なしに戻る。
inline void InheritGroup(const FieldList& list, FieldOptions& options) noexcept {
    if (!options.hasGroup && list.tail != nullptr) {
        options.group = list.tail->options.group;
        options.groupOpen = list.tail->options.groupOpen;
    }
}

// 列挙の保存名（HIKARI_ENUM が ADL で引ける HikariEnumNameList(Enum*) を定義する）。
template <class E>
concept NamedEnum = std::is_enum_v<E> && requires { HikariEnumNameList(static_cast<E*>(nullptr)); };

struct EnumNameTable {
    std::array<std::string_view, 128> names{};
    size_t count = 0u;
};
inline EnumNameTable ParseEnumNames(std::string_view list) noexcept {
    EnumNameTable table{};
    while (!list.empty() && table.count < table.names.size()) {
        const size_t comma = list.find(',');
        std::string_view item = list.substr(0, comma);
        const size_t equals = item.find('=');
        item = item.substr(0, equals);
        while (!item.empty() && (item.front() == ' ' || item.front() == '\t' || item.front() == '\n')) {
            item.remove_prefix(1);
        }
        while (!item.empty() && (item.back() == ' ' || item.back() == '\t' || item.back() == '\n')) {
            item.remove_suffix(1);
        }
        if (!item.empty()) {
            table.names[table.count++] = item;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        list.remove_prefix(comma + 1u);
    }
    return table;
}
template <NamedEnum E>
const EnumNameTable& EnumNames() {
    static const EnumNameTable table = ParseEnumNames(HikariEnumNameList(static_cast<E*>(nullptr)));
    return table;
}
template <NamedEnum E>
std::string_view EnumName(E value) {
    const EnumNameTable& table = EnumNames<E>();
    const auto index = static_cast<size_t>(value);
    return index < table.count ? table.names[index] : std::string_view("?");
}

template <class T>
struct IsStates : std::false_type {};
template <class E>
struct IsStates<States<E>> : std::true_type {};

inline bool DescribeAssetGuid(PropertyFields& fields, std::string_view id, std::string_view label,
                              GameProjectAssetKind kind, char (&guid)[40]) {
    return fields.Asset(id, label, kind, GameProjectTextBuffer(guid));
}

// double の範囲の端を、項目の型 T の範囲に収める（T の端より外はその端）。
template <class T>
T RangeBound(double bound) noexcept {
    constexpr double lowest = static_cast<double>((std::numeric_limits<T>::lowest)());
    constexpr double highest = static_cast<double>((std::numeric_limits<T>::max)());
    if (!(bound > lowest)) {
        return (std::numeric_limits<T>::lowest)();
    }
    if (!(bound < highest)) {
        return (std::numeric_limits<T>::max)();
    }
    return static_cast<T>(bound);
}

// 保存する項目：型ごとに PropertyFields の一つの呼び出しへ。
template <class T>
void DescribeValue(PropertyFields& fields, const FieldInfo& info, std::string_view id, T& value) {
    const std::string_view label = info.options.label.empty() ? id : info.options.label;
    if constexpr (std::is_same_v<T, bool>) {
        fields.Bool(id, label, value);
    } else if constexpr (std::is_same_v<T, int>) {
        if (info.options.hasRange) {
            // 両端は double：int の範囲に収めてから使う（int の上限 2147483647 が float の丸めで溢れない）。
            fields.Int(id, label, value, RangeBound<int>(std::ceil(info.options.lo)),
                       RangeBound<int>(std::floor(info.options.hi)));
        } else {
            fields.Int(id, label, value);
        }
    } else if constexpr (std::is_same_v<T, float>) {
        if (info.options.hasRange) {
            fields.Float(id, label, value, RangeBound<float>(info.options.lo), RangeBound<float>(info.options.hi),
                         info.options.step);
        } else if (info.options.hasStep) {
            // 範囲の無い float に Step だけ書いた：幅だけ渡すので、範囲は float の端（実際には収めない）にする。
            fields.Float(id, label, value, (std::numeric_limits<float>::lowest)(), (std::numeric_limits<float>::max)(),
                         info.options.step);
        } else {
            fields.Float(id, label, value);
        }
    } else if constexpr (std::is_same_v<T, Vec3>) {
        GameProjectFloat3 stored{value.x, value.y, value.z};
        fields.Float3(id, label, stored);
        value = {stored.x, stored.y, stored.z};
    } else if constexpr (std::is_same_v<T, Color>) {
        GameProjectFloat4 stored{value.r, value.g, value.b, value.a};
        fields.Color4(id, label, stored);
        value = {stored.x, stored.y, stored.z, stored.w};
    } else if constexpr (std::is_same_v<T, Color3>) {
        GameProjectFloat3 stored{value.r, value.g, value.b};
        fields.Color3(id, label, stored);
        value.r = stored.x;
        value.g = stored.y;
        value.b = stored.z;
    } else if constexpr (std::is_same_v<T, std::string>) {
        fields.Text(id, label, value);
    } else if constexpr (std::is_same_v<T, Entity>) {
        uint64_t sceneObjectId = EntityToSceneObjectId(SdkAccess::Handle(value));
        if (fields.SceneObject(id, label, sceneObjectId)) {
            value = SdkAccess::MakeEntity(EntityFromSceneObjectId(sceneObjectId));
        }
    } else if constexpr (std::is_same_v<T, Prefab>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::Prefab, value.guid);
    } else if constexpr (std::is_same_v<T, VfxAsset>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::VfxEffect, value.guid);
    } else if constexpr (std::is_same_v<T, Sound>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::Audio, value.guid);
    } else if constexpr (std::is_same_v<T, Texture>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::Texture, value.guid);
    } else if constexpr (std::is_same_v<T, PostProfile>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::PostProfile, value.guid);
    } else if constexpr (std::is_same_v<T, Sequence>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::Sequence, value.guid);
    } else if constexpr (std::is_same_v<T, SceneAsset>) {
        DescribeAssetGuid(fields, id, label, GameProjectAssetKind::Scene, value.guid);
    } else if constexpr (std::is_same_v<T, DataAsset>) {
        // Kind を書けばその種類のモジュール資産の選択（保存は {"$hikari.assetGuid": GUID}）、無ければ GUID の文字。
        if (info.options.assetKind.empty()) {
            fields.Text(id, label, GameProjectTextBuffer(value.guid));
        } else {
            fields.ModuleAsset(id, label, info.options.assetKind, GameProjectTextBuffer(value.guid));
        }
    } else if constexpr (std::is_same_v<T, Action>) {
        // 検査器は入力の動作（ボタン）の選択、保存は動作の名前の素の文字（"Gameplay.Jump"）。
        fields.InputAction(id, label, GameProjectInputValueType::Button, value.name);
    } else if constexpr (std::is_same_v<T, AnimClip>) {
        fields.Text(id, label, value.name); // PropertyFields に動画の片の選択は無い（文字の欄）
    } else if constexpr (NamedEnum<T>) {
        const EnumNameTable& table = EnumNames<T>();
        int index = static_cast<int>(value);
        if (fields.Choice(id, label, index, std::span<const std::string_view>(table.names.data(), table.count)) &&
            index >= 0 && static_cast<size_t>(index) < table.count) {
            value = static_cast<T>(index);
        }
    } else {
        static_assert(sizeof(T) == 0u, "FIELD に使えない型（bool int float Vec3 Color Color3 std::string Entity "
                                       "Prefab VfxAsset Sound Texture DataAsset PostProfile Sequence SceneAsset "
                                       "AnimClip Action、HIKARI_ENUM の列挙）");
    }
}

// 動いている間の状態（STATE）：検査器に読むだけで出す。
template <class T>
void WatchValue(PropertyFields& fields, std::string_view label, const T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        fields.WatchBool(label, value);
    } else if constexpr (std::is_integral_v<T>) {
        if constexpr (sizeof(T) > sizeof(int)) {
            fields.WatchText(label, std::to_string(value)); // uint64_t・int64_t は桁を落とさない
        } else {
            fields.WatchInt(label, static_cast<int>(value));
        }
    } else if constexpr (std::is_floating_point_v<T>) {
        fields.WatchFloat(label, static_cast<float>(value));
    } else if constexpr (std::is_same_v<T, Vec3>) {
        fields.WatchFloat3(label, GameProjectFloat3{value.x, value.y, value.z});
    } else if constexpr (std::is_same_v<T, Color3>) {
        fields.WatchFloat3(label, GameProjectFloat3{value.r, value.g, value.b});
    } else if constexpr (std::is_same_v<T, std::string>) {
        fields.WatchText(label, value);
    } else if constexpr (std::is_same_v<T, Entity>) {
        fields.WatchText(label, value.IsAlive() ? value.Name() : std::string_view("(none)"));
    } else if constexpr (NamedEnum<T>) {
        fields.WatchText(label, EnumName(value));
    } else if constexpr (IsStates<T>::value) {
        using E = decltype(value.Get());
        if constexpr (NamedEnum<E>) {
            const std::string text = std::string(EnumName(value.Get())) + "  " + std::to_string(value.Time()) + " s";
            fields.WatchText(label, text);
        } else {
            fields.WatchText(label, std::to_string(static_cast<int>(value.Get())) + "  " +
                                        std::to_string(value.Time()) + " s");
        }
    } else {
        fields.WatchText(label, "-");
    }
}

// State が真（STATE）の項目は保存しないので、保存に使えない型（uint64_t・double など）も置ける。
template <class Self, class T, bool State = false>
struct FieldNode : FieldInfo {
    T Self::* member = nullptr;

    FieldNode(FieldList& list, std::string_view fieldId, std::string_view fieldOldId, bool state, T Self::* pointer,
              const FieldOptions& fieldOptions) noexcept {
        id = fieldId;
        oldId = fieldOldId;
        options = fieldOptions;
        InheritGroup(list, options);
        isState = state;
        member = pointer;
        describe = &Describe;
        list.Append(*this);
    }

    static void Describe(PropertyFields& fields, const FieldInfo& info, std::string_view fieldId, void* self) {
        const auto& node = static_cast<const FieldNode&>(info);
        T& value = static_cast<Self*>(self)->*(node.member);
        if constexpr (State) {
            if (fields.IsWatching()) {
                WatchValue(fields, info.options.label.empty() ? fieldId : info.options.label, value);
            }
        } else {
            DescribeValue(fields, info, fieldId, value);
        }
    }
};

// 説明の一行（HIKARI_NOTE）。項目の並びの中の一つで、検査器にだけ読むだけで出す（保存も読込もしない）。
// 組は直前の項目と同じにして、書いた位置のまま組の中に出る。STATE の行だけを集める受け手（Play 中の「実行中の値」）には
// 出さない：その受け手は検査器の文字の行を全部 STATE として並べるため。
struct NoteNode : FieldInfo {
    std::string_view text{};

    NoteNode(FieldList& list, std::string_view noteText) noexcept {
        text = noteText;
        InheritGroup(list, options);
        describe = &Describe;
        list.Append(*this);
    }

    static void Describe(PropertyFields& fields, const FieldInfo& info, std::string_view, void*) {
        if (!fields.IsWatching()) {
            fields.Note(static_cast<const NoteNode&>(info).text);
        }
    }
};

// 型の全部の項目を、今の用途（読込・保存・検査器）で一度ずつ評価する。
inline void DescribeFields(PropertyFields& fields, const FieldList& list, void* self) {
    std::string_view group{};
    bool groupOpen = true;
    for (const FieldInfo* field = list.head; field != nullptr; field = field->next) {
        if (field->options.group != group) {
            group = field->options.group;
            groupOpen = group.empty() || fields.Section(group, field->options.groupOpen);
        }
        if (!groupOpen) {
            continue;
        }
        std::string_view id = field->id;
        if (fields.IsLoading() && !field->oldId.empty() && !fields.HasStoredValue(id) &&
            fields.HasStoredValue(field->oldId)) {
            id = field->oldId;
        }
        if (!field->options.tip.empty()) {
            fields.NextTip(field->options.tip);
        }
        field->describe(fields, *field, id, self);
    }
}

// --------------------------------------------------------------------------------------------
// 部品とシステムの型の登録
// --------------------------------------------------------------------------------------------
enum ComponentCallback : uint32_t {
    kComponentOnStart = 1u << 0u,
    kComponentUpdate = 1u << 1u,
    kComponentFixedUpdate = 1u << 2u,
    kComponentOnTrigger = 1u << 3u,
    kComponentOnDestroy = 1u << 4u,
};
enum SystemCallback : uint32_t {
    kSystemOnStart = 1u << 0u,
    kSystemPreUpdate = 1u << 1u,
    kSystemFixedUpdate = 1u << 2u,
    kSystemPostUpdate = 1u << 3u,
    kSystemOnDestroy = 1u << 4u,
    kSystemLateUpdate = 1u << 5u,
    kSystemPreRender = 1u << 6u,
};

// 引擎と DLL が同じ定義で読む記述子（ComponentTypeDesc・SystemTypeDesc・GameModuleDesc）の並びの版。これらの並びを
// 変えたら一つ上げる。DLL は自分が編訳された時の版を RegisterGameModuleRaw に渡し、引擎の版と違えば登録を断る。
// （GameModuleDesc の先頭の moduleId だけは、版が違っても読めるよう位置を動かさない。）
inline constexpr uint32_t kGameLayerLayoutVersion = 3u;

// HIKARI_LATE_ORDER を書かないシステムの、LateUpdate・PreRender の実行順（引擎のモデルの提出と同じ 100）。
inline constexpr int kDefaultLateOrder = 100;

struct ComponentTypeDesc {
    std::string_view name{};
    std::string_view displayName{}; // 検査器・部品を足す一覧に出す名前（HIKARI_COMPONENT の第二引数）。空なら型名
    const void* token = nullptr;
    RunIn runIn = RunIn::Play;
    Component* (*create)() noexcept = nullptr;
    void (*destroy)(Component* component) noexcept = nullptr;
    void (*describe)(PropertyFields& fields, Component* component) = nullptr;
    uint32_t (*callbacks)() noexcept = nullptr;
    const ComponentTypeDesc* next = nullptr;
};

struct SystemTypeDesc {
    std::string_view name{};
    const void* token = nullptr;
    RunIn runIn = RunIn::Play;
    System* (*create)() noexcept = nullptr;
    void (*destroy)(System* system) noexcept = nullptr;
    uint32_t (*callbacks)() noexcept = nullptr;
    std::string_view (*uses)() noexcept = nullptr;  // "A, B"（HIKARI_USES の中身）。空 = 常に使う
    std::string_view (*after)() noexcept = nullptr; // "X, Y"（HIKARI_AFTER の中身）
    bool (*persistent)() noexcept = nullptr;        // HIKARI_PERSIST：Play の間、場面をまたいで一つなら真
    int (*lateOrder)() noexcept = nullptr;          // HIKARI_LATE_ORDER：LateUpdate・PreRender の実行順（既定 100）
    const SystemTypeDesc* next = nullptr;
};

// この DLL の型の一覧（静的初期化で節が繋がる）。
struct ModuleTypes {
    const ComponentTypeDesc* components = nullptr;
    ComponentTypeDesc* lastComponent = nullptr;
    const SystemTypeDesc* systems = nullptr;
    SystemTypeDesc* lastSystem = nullptr;
};
inline ModuleTypes& Types() noexcept {
    static ModuleTypes types{};
    return types;
}

struct GameModuleDesc {
    std::string_view moduleId{};
    const ComponentTypeDesc* components = nullptr;
    const SystemTypeDesc* systems = nullptr;
};

// 引擎の登録表へ一つのモジュールの型を全部入れる（HIKARI_GAME の機能の Register から）。layoutVersion には
// kGameLayerLayoutVersion を渡す。旧い Game.h で編訳した DLL は、この引数の無い旧い関数を import するので、読み込みの時に
// 失敗する（記述子の並びが違う DLL を引擎が読んで壊れるのを防ぐ）。版が違えば引擎が理由を記録して false を返す。
HIKARI_GAME_API bool RegisterGameModuleRaw(RuntimeFeatureContext& context, const GameModuleDesc& desc,
                                           uint32_t layoutVersion);

template <class T>
struct ComponentNode {
    ComponentTypeDesc desc{};

    explicit ComponentNode(RunIn runIn) noexcept {
        desc.name = T::kHikariTypeName;
        desc.displayName = T::kHikariDisplayName;
        desc.token = TokenOf<T>();
        desc.runIn = runIn;
        desc.create = &Create;
        desc.destroy = &Destroy;
        desc.describe = &Describe;
        desc.callbacks = &Callbacks;
        ModuleTypes& types = Types();
        if (types.lastComponent != nullptr) {
            types.lastComponent->next = &desc;
        } else {
            types.components = &desc;
        }
        types.lastComponent = &desc;
    }

    static Component* Create() noexcept {
        try {
            return new T();
        } catch (...) {
            return nullptr;
        }
    }
    static void Destroy(Component* component) noexcept { delete static_cast<T*>(component); }
    static void Describe(PropertyFields& fields, Component* component) {
        DescribeFields(fields, T::HikariFieldList(), static_cast<T*>(component));
    }
    static uint32_t Callbacks() noexcept {
        static_assert(std::is_base_of_v<Component, T>, "HIKARI_COMPONENT は Component を継いだ型に書く");
        static_assert(std::is_default_constructible_v<T>, "部品は引数なしで作れる型にする");
        uint32_t mask = 0u;
        mask |= std::is_same_v<decltype(&T::OnStart), decltype(&Component::OnStart)> ? 0u : kComponentOnStart;
        mask |= std::is_same_v<decltype(&T::Update), decltype(&Component::Update)> ? 0u : kComponentUpdate;
        mask |=
            std::is_same_v<decltype(&T::FixedUpdate), decltype(&Component::FixedUpdate)> ? 0u : kComponentFixedUpdate;
        mask |= std::is_same_v<decltype(&T::OnTrigger), decltype(&Component::OnTrigger)> ? 0u : kComponentOnTrigger;
        mask |= std::is_same_v<decltype(&T::OnDestroy), decltype(&Component::OnDestroy)> ? 0u : kComponentOnDestroy;
        return mask;
    }
};

template <class T>
struct SystemNode {
    SystemTypeDesc desc{};

    explicit SystemNode(RunIn runIn) noexcept {
        desc.name = T::kHikariTypeName;
        desc.token = TokenOf<T>();
        desc.runIn = runIn;
        desc.create = &Create;
        desc.destroy = &Destroy;
        desc.callbacks = &Callbacks;
        desc.uses = &Uses;
        desc.after = &After;
        desc.persistent = &Persistent;
        desc.lateOrder = &LateOrder;
        ModuleTypes& types = Types();
        if (types.lastSystem != nullptr) {
            types.lastSystem->next = &desc;
        } else {
            types.systems = &desc;
        }
        types.lastSystem = &desc;
    }

    static System* Create() noexcept {
        try {
            return new T();
        } catch (...) {
            return nullptr;
        }
    }
    static void Destroy(System* system) noexcept { delete static_cast<T*>(system); }
    static uint32_t Callbacks() noexcept {
        static_assert(std::is_base_of_v<System, T>, "HIKARI_SYSTEM は System を継いだ型に書く");
        static_assert(std::is_default_constructible_v<T>, "システムは引数なしで作れる型にする");
        uint32_t mask = 0u;
        mask |= std::is_same_v<decltype(&T::OnStart), decltype(&System::OnStart)> ? 0u : kSystemOnStart;
        mask |= std::is_same_v<decltype(&T::PreUpdate), decltype(&System::PreUpdate)> ? 0u : kSystemPreUpdate;
        mask |= std::is_same_v<decltype(&T::FixedUpdate), decltype(&System::FixedUpdate)> ? 0u : kSystemFixedUpdate;
        mask |= std::is_same_v<decltype(&T::PostUpdate), decltype(&System::PostUpdate)> ? 0u : kSystemPostUpdate;
        mask |= std::is_same_v<decltype(&T::OnDestroy), decltype(&System::OnDestroy)> ? 0u : kSystemOnDestroy;
        mask |= std::is_same_v<decltype(&T::LateUpdate), decltype(&System::LateUpdate)> ? 0u : kSystemLateUpdate;
        mask |= std::is_same_v<decltype(&T::PreRender), decltype(&System::PreRender)> ? 0u : kSystemPreRender;
        return mask;
    }
    static std::string_view Uses() noexcept {
        if constexpr (requires { T::kHikariUses; }) {
            return T::kHikariUses;
        } else {
            return {};
        }
    }
    static std::string_view After() noexcept {
        if constexpr (requires { T::kHikariAfter; }) {
            return T::kHikariAfter;
        } else {
            return {};
        }
    }
    static bool Persistent() noexcept {
        if constexpr (requires { T::kHikariPersist; }) {
            return T::kHikariPersist;
        } else {
            return false;
        }
    }
    static int LateOrder() noexcept {
        if constexpr (requires { T::kHikariLateOrder; }) {
            return T::kHikariLateOrder;
        } else {
            return kDefaultLateOrder;
        }
    }
};

// HIKARI_GAME が作るモジュールと機能。
class GameFeature final : public IRuntimeFeature {
public:
    explicit GameFeature(std::string moduleId) : moduleId_(std::move(moduleId)), featureId_(moduleId_ + ".Game") {
        for (const SystemTypeDesc* system = Types().systems; system != nullptr; system = system->next) {
            // 場面をまたぐシステムは場面の予定表に入れず、Play の始まりに引擎が一つ作る。
            if (!(system->persistent != nullptr && system->persistent()) &&
                (system->uses == nullptr || system->uses().empty())) {
                defaultSystemIds_.push_back(moduleId_ + "." + std::string(system->name));
            }
        }
        for (const std::string& id : defaultSystemIds_) {
            defaultSystems_.push_back(RuntimeSystemDefault{id, true, 0});
        }
    }

    std::string_view GetFeatureId() const noexcept override { return featureId_; }
    std::string_view GetDisplayName() const noexcept override { return moduleId_; }
    std::string_view GetDescription() const noexcept override { return "Game layer components and systems"; }
    std::span<const RuntimeSystemDefault> GetDefaultSystems() const noexcept override { return defaultSystems_; }
    bool Register(RuntimeFeatureContext& context) override {
        const ModuleTypes& types = Types();
        return RegisterGameModuleRaw(context, GameModuleDesc{moduleId_, types.components, types.systems},
                                     kGameLayerLayoutVersion);
    }

private:
    std::string moduleId_;
    std::string featureId_;
    std::vector<std::string> defaultSystemIds_{};
    std::vector<RuntimeSystemDefault> defaultSystems_{};
};

} // namespace detail

inline bool RegisterGameLayer(RuntimeFeatureCatalog& catalog, std::string_view moduleId) {
    return RegisterRuntimeFeature<detail::GameFeature>(catalog, std::string(moduleId));
}

namespace detail {

class GameModule final : public RUNTIME::IGameProjectModule {
public:
    explicit GameModule(std::string_view moduleId) : moduleId_(moduleId) {}
    std::string_view GetModuleId() const noexcept override { return moduleId_; }
    bool RegisterRuntimeFeatures(RuntimeFeatureCatalog& catalog) override {
        return RegisterRuntimeFeature<GameFeature>(catalog, moduleId_);
    }

private:
    std::string moduleId_;
};

} // namespace detail

// --------------------------------------------------------------------------------------------
// テンプレートの定義
// --------------------------------------------------------------------------------------------
template <class E>
constexpr EventTypeId EventType() {
    return detail::kEventTypeDesc<E>.id;
}
template <class E>
constexpr std::string_view EventName() {
    return detail::kEventTypeDesc<E>.name;
}

template <class T>
T* Entity::Get() const {
    static_assert(std::is_base_of_v<Component, T>, "Get<T> の T は部品");
    return static_cast<T*>(detail::FindComponentRaw(handle_, detail::TokenOf<T>()));
}
template <class T>
T* Entity::Add() const {
    static_assert(std::is_base_of_v<Component, T>, "Add<T> の T は部品");
    return static_cast<T*>(detail::AddComponentRaw(handle_, detail::TokenOf<T>()));
}

template <class E>
void Component::Emit(const E& event) const {
    detail::Emit(detail::OwnerKind::Component, host_, 0u, false, event);
}
template <class E>
void Component::Send(Entity to, const E& event) const {
    detail::Emit(detail::OwnerKind::Component, host_, SdkAccess::Handle(to), true, event);
}
template <class E, class Handler>
Subscription Component::On(Handler&& handler) {
    return detail::Subscribe<E>(detail::OwnerKind::Component, host_, std::forward<Handler>(handler));
}
template <class F>
Timer Component::After(float seconds, F&& callback) {
    return detail::StartTimer(detail::OwnerKind::Component, host_, seconds, false, std::forward<F>(callback));
}
template <class F>
Timer Component::Every(float seconds, F&& callback) {
    return detail::StartTimer(detail::OwnerKind::Component, host_, seconds, true, std::forward<F>(callback));
}

template <class T, class Fn>
void System::Each(Fn&& fn) const {
    detail::VisitComponents<T>(fn);
}
template <class T>
T* System::First() const {
    return static_cast<T*>(detail::FirstComponentRaw(detail::TokenOf<T>()));
}
template <class T>
uint32_t System::Count() const {
    return detail::CountComponentsRaw(detail::TokenOf<T>());
}
template <class E>
void System::Emit(const E& event) const {
    detail::Emit(detail::OwnerKind::System, host_, 0u, false, event);
}
template <class E>
void System::Send(Entity to, const E& event) const {
    detail::Emit(detail::OwnerKind::System, host_, SdkAccess::Handle(to), true, event);
}
template <class E, class Handler>
Subscription System::On(Handler&& handler) {
    return detail::Subscribe<E>(detail::OwnerKind::System, host_, std::forward<Handler>(handler));
}
template <class F>
Timer System::After(float seconds, F&& callback) {
    return detail::StartTimer(detail::OwnerKind::System, host_, seconds, false, std::forward<F>(callback));
}
template <class F>
Timer System::Every(float seconds, F&& callback) {
    return detail::StartTimer(detail::OwnerKind::System, host_, seconds, true, std::forward<F>(callback));
}

template <class T>
T* FindComponent() {
    return static_cast<T*>(detail::FirstComponentRaw(detail::TokenOf<T>()));
}
template <class T, class Fn>
void ForEach(Fn&& fn) {
    detail::VisitComponents<T>(fn);
}

// 協程の待つ物
inline void Task::await_suspend(std::coroutine_handle<detail::TaskPromise> awaiting) const {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::Task;
    wait.task = id_;
    detail::Suspend(awaiting, wait);
}
inline void Wait::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const {
    detail::WaitDesc wait{};
    wait.kind = realtime ? detail::WaitKind::RealSeconds : detail::WaitKind::Seconds;
    wait.seconds = static_cast<double>(seconds);
    detail::Suspend(handle, wait);
}
inline void WaitFrames::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::Frames;
    wait.count = frames;
    detail::Suspend(handle, wait);
}
inline void WaitFixed::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::Fixed;
    wait.count = ticks;
    detail::Suspend(handle, wait);
}
template <class Pred>
void WaitUntil<Pred>::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::Until;
    wait.seconds = static_cast<double>(timeout);
    wait.context = this;
    wait.predicate = [](void* context) -> bool { return static_cast<bool>(static_cast<WaitUntil*>(context)->pred()); };
    wait.result = &satisfied;
    detail::Suspend(handle, wait);
}
template <class E>
void WaitEvent<E>::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) {
    detail::CheckEventType<E>();
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::Event;
    wait.entity = SdkAccess::Handle(about);
    wait.context = this;
    wait.eventType = &detail::kEventTypeDesc<E>;
    wait.receive = [](void* context, const void* payload, const EventInfo*) {
        static_cast<WaitEvent*>(context)->received.emplace(*static_cast<const E*>(payload));
    };
    detail::Suspend(handle, wait);
}
inline void AnimEvent::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::AnimEvent;
    wait.entity = SdkAccess::Handle(target);
    wait.name = name;
    detail::Suspend(handle, wait);
}
inline void AnimDone::await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const {
    detail::WaitDesc wait{};
    wait.kind = detail::WaitKind::AnimDone;
    wait.entity = SdkAccess::Handle(target);
    detail::Suspend(handle, wait);
}

namespace Anim {
template <class Handler>
Subscription OnEvent(Entity entity, std::string_view name, Handler&& handler) {
    Subscription subscription{};
    SdkAccess::IdOf(subscription) = detail::SubscribeAnimEventRaw(
        SdkAccess::Handle(entity), name, detail::MakeTimerCallback(std::forward<Handler>(handler)));
    return subscription;
}
} // namespace Anim

namespace Params {
template <std::same_as<bool> B>
void Set(std::string_view key, B value) {
    detail::SetParamBoolRaw(key, value);
}

template <class T>
const T& Load(const DataAsset& asset) {
    static_assert(detail::DataType<T>, "Params::Load<T> の T は HIKARI_DATA を書いた構造体");
    struct Entry {
        T value{};
        uint64_t revision = 0u;
    };
    static std::unordered_map<std::string, Entry> cache{};
    const std::string_view guid = detail::GuidOf(asset.guid);
    Entry& entry = cache[std::string(guid)];
    const uint64_t revision = guid.empty() ? 0u : detail::DataAssetRevisionRaw(guid, T::kHikariTypeName);
    if (revision != entry.revision) {
        T fresh{};
        if (revision == 0u || detail::LoadDataAssetRaw(guid, T::kHikariTypeName, &fresh, &detail::DescribeData<T>)) {
            entry.value = std::move(fresh);
        }
        entry.revision = revision;
    }
    return entry.value;
}
} // namespace Params

namespace Save {
template <class T>
bool Write(std::string_view slot, const T& data) {
    static_assert(detail::DataType<T>, "Save::Write<T> の T は HIKARI_DATA を書いた構造体");
    T copy = data;
    return detail::SaveWriteRaw(slot, &copy, &detail::DescribeData<T>);
}
template <class T>
bool Read(std::string_view slot, T& out) {
    static_assert(detail::DataType<T>, "Save::Read<T> の T は HIKARI_DATA を書いた構造体");
    T loaded{};
    if (!detail::SaveReadRaw(slot, &loaded, &detail::DescribeData<T>)) {
        return false;
    }
    out = std::move(loaded);
    return true;
}
} // namespace Save

} // namespace HIKARI

// --------------------------------------------------------------------------------------------
// マクロの展開
// --------------------------------------------------------------------------------------------
#define HIKARI_DETAIL_FIELD_LIST                                                                                       \
    static ::HIKARI::detail::FieldList& HikariFieldList() noexcept {                                                   \
        static ::HIKARI::detail::FieldList list{};                                                                     \
        return list;                                                                                                   \
    }

#define HIKARI_DETAIL_COMPONENT(Name, RunInValue, DisplayName)                                                         \
public:                                                                                                                \
    using HikariSelf = Name;                                                                                           \
    static constexpr ::std::string_view kHikariTypeName = #Name;                                                       \
    static constexpr ::std::string_view kHikariDisplayName = DisplayName;                                              \
    HIKARI_DETAIL_FIELD_LIST                                                                                           \
    static inline ::HIKARI::detail::ComponentNode<Name> hikariComponentNode{RunInValue};

#define HIKARI_DETAIL_SYSTEM(Name, RunInValue)                                                                         \
public:                                                                                                                \
    using HikariSelf = Name;                                                                                           \
    static constexpr ::std::string_view kHikariTypeName = #Name;                                                       \
    HIKARI_DETAIL_FIELD_LIST                                                                                           \
    static inline ::HIKARI::detail::SystemNode<Name> hikariSystemNode{RunInValue};

#define HIKARI_DETAIL_DATA(Name, DisplayName)                                                                          \
public:                                                                                                                \
    using HikariSelf = Name;                                                                                           \
    static constexpr ::std::string_view kHikariTypeName = #Name;                                                       \
    static constexpr ::std::string_view kHikariDisplayName = DisplayName;                                              \
    HIKARI_DETAIL_FIELD_LIST                                                                                           \
    void HikariDescribe(::HIKARI::PropertyFields& fields) {                                                            \
        ::HIKARI::detail::DescribeFields(fields, HikariFieldList(), this);                                             \
    }

#define HIKARI_DETAIL_FIELD(Type, Name, Init, OldId, IsState, ...)                                                     \
    Type Name = Init;                                                                                                  \
    static inline const ::HIKARI::detail::FieldNode<HikariSelf, Type, IsState> hikariField_##Name{                     \
        HikariSelf::HikariFieldList(),                                                                                 \
        #Name,                                                                                                         \
        OldId,                                                                                                         \
        IsState,                                                                                                       \
        &HikariSelf::Name,                                                                                             \
        ::HIKARI::detail::MakeFieldOptions(__VA_ARGS__)};

// 同じ class に何度も書けるよう、メンバーの名前に __COUNTER__ を付ける（__LINE__ は /ZI で貼り付けに使えない）。
#define HIKARI_DETAIL_CAT2(a, b) a##b
#define HIKARI_DETAIL_CAT(a, b) HIKARI_DETAIL_CAT2(a, b)
#define HIKARI_DETAIL_NOTE(Text)                                                                                       \
    static inline const ::HIKARI::detail::NoteNode HIKARI_DETAIL_CAT(hikariNote_, __COUNTER__){                        \
        HikariSelf::HikariFieldList(), Text};

#define HIKARI_DETAIL_ENUM(Enum, ...)                                                                                  \
    [[maybe_unused]] inline ::std::string_view HikariEnumNameList(Enum*) noexcept { return #__VA_ARGS__; }

#define HIKARI_DETAIL_USES(...) static constexpr ::std::string_view kHikariUses = #__VA_ARGS__;
#define HIKARI_DETAIL_AFTER(...) static constexpr ::std::string_view kHikariAfter = #__VA_ARGS__;
#define HIKARI_DETAIL_PERSIST static constexpr bool kHikariPersist = true;
#define HIKARI_DETAIL_LATE_ORDER(n) static constexpr int kHikariLateOrder = n;

#define HIKARI_DETAIL_CHECK(cond, ...)                                                                                 \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            ::HIKARI::detail::CheckFailed(__FILE__, static_cast<uint32_t>(__LINE__), #cond,                            \
                                          ::HIKARI::detail::CheckMessage(__VA_ARGS__));                                \
        }                                                                                                              \
    } while (false)

#define HIKARI_DETAIL_GAME(ModuleId)                                                                                   \
    namespace HIKARI::RUNTIME {                                                                                        \
    std::unique_ptr<IGameProjectModule> CreateGameProjectModule() {                                                    \
        return std::make_unique<::HIKARI::detail::GameModule>(ModuleId);                                               \
    }                                                                                                                  \
    }
