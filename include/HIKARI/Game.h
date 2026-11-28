// HIKARI/Game.h —— ゲームを書く時に読むのはこのヘッダー一つ（ゲーム層 SDK、卡 2：部品・システム・イベントの核）。
//
// 三つの概念：
//   部品 Component —— 物体に付き、自分のデータと振る舞いを持つ（FIELD を一度書けば検査器と保存の両方に出る）。
//   システム System —— 多くの物体にまたがる規則（湧き、得点、範囲攻撃……）。
//   イベント Event  —— 普通の構造体。Emit/Send で出し、On<T> で受ける。フレーム内の決まった位置でまとめて届く。
// これに、どこからでも呼べるサービス（Input / Physics / Anim / Vfx / Audio / Params / Ui / Save / Scene / Time /
// Camera / Debug）と、時間を待つ協程（Task + co_await Wait{...}）が付く。
//
// 決まり：
//   * 名前空間は HIKARI。マクロは HIKARI_ 前置き。短い名前は FIELD・STATE・NOTE の三つだけ（HIKARI_NO_SHORT_MACROS で消せる）。
//   * 回呼は既定で Play 中だけ走る（編集中も Update させたい部品は HIKARI_COMPONENT_EDITOR）。
//   * サービスは引擎があなたの回呼を呼んでいる間だけ有効（引擎が入口で「今の世界」を設定する）。回呼の外で呼ぶと既定値を返す。
//   * HIKARI_CHECK が失敗した部品・システム、例外を投げた部品・システム、空ポインタ・零除算・スタック溢れを起こした
//     部品・システムは止まり、他は動き続ける（問題一覧に物体・部品・回呼・ファイル:行が出る。Play を始め直すと戻る）。
//     限度：メモリを壊した（他人の領域へ書いた）後は戻せない。SEH で抜けた所の局所変数の後片付けは走らない。
//   * 協程は持ち主（部品かシステム）に属し、持ち主が消える・止まる、Play を止める、場面を変える、DLL を差し替える時に
//     待っている所で壊される（局所変数は普通に片付き、続きは走らない）。co_await をまたいで部品のポインタを持たない
//     （Entity か Ref<T> を持つ）。
//
// まだ無いもの：予制体の実例の使い回し、データ資産の編集器の表（今は資産の JSON を直接書く）。
#pragma once

#include <cmath>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "HIKARI/Project/GameProjectSdk.h"

// 引擎（実行ファイル）が実装し、ゲームの DLL が import する関数の印。
#define HIKARI_GAME_API HIKARI_GAME_PROJECT_SDK_API

namespace HIKARI {

class Component;
class System;
class Entity;
class RuntimeFeatureCatalog;
struct SdkAccess;
struct Color;
namespace detail {
struct TaskPromise;
} // namespace detail

// ============================================================================================
// 1. 数学（値の型。全部 inline。引擎内部の HIKARI::MATH とは別で、橋で変換する）
// ============================================================================================
struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;

    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    static constexpr Vec3 Zero() { return {}; }
    static constexpr Vec3 One() { return {1.0f, 1.0f, 1.0f}; }
    static constexpr Vec3 Up() { return {0.0f, 1.0f, 0.0f}; }
    static constexpr Vec3 Forward() { return {0.0f, 0.0f, 1.0f}; } // +Z が前
    static constexpr Vec3 Right() { return {1.0f, 0.0f, 0.0f}; }

    constexpr Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator-() const { return {-x, -y, -z}; }
    constexpr Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    constexpr Vec3 operator/(float s) const { return {x / s, y / s, z / s}; }
    Vec3& operator+=(Vec3 o) { return *this = *this + o; }
    Vec3& operator-=(Vec3 o) { return *this = *this - o; }
    Vec3& operator*=(float s) { return *this = *this * s; }
    constexpr bool operator==(const Vec3&) const = default;

    float Length() const { return std::sqrt(LengthSq()); }
    constexpr float LengthSq() const { return x * x + y * y + z * z; }
    // 零ベクトルは零ベクトルを返す（NaN を出さない）。
    Vec3 Normalized() const {
        const float length = Length();
        return length > 1.0e-6f ? *this / length : Vec3{};
    }
    constexpr Vec3 Flat() const { return {x, 0.0f, z}; } // 高さを除く（見下ろし・地面のゲーム向け）
};
constexpr Vec3 operator*(float s, Vec3 v) { return v * s; }
constexpr float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Distance(Vec3 a, Vec3 b) { return (a - b).Length(); }
inline float DistanceFlat(Vec3 a, Vec3 b) { return (a - b).Flat().Length(); } // XZ だけ
constexpr Vec3 Lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
inline Vec3 MoveTowards(Vec3 from, Vec3 to, float maxStep) {
    const Vec3 delta = to - from;
    const float length = delta.Length();
    return length <= maxStep || length <= 1.0e-6f ? to : from + delta * (maxStep / length);
}
// 線分 a→b が半径 r の円（XZ）に掛かる最初の位置の割合。掛かれば [0,1]、掛からなければ 2。弾の判定用。
inline float SegmentCircleXZ(Vec3 a, Vec3 b, Vec3 center, float radius) {
    const float dx = b.x - a.x, dz = b.z - a.z, fx = a.x - center.x, fz = a.z - center.z;
    const float qa = dx * dx + dz * dz, qb = 2.0f * (fx * dx + fz * dz), qc = fx * fx + fz * fz - radius * radius;
    if (qc <= 0.0f) {
        return 0.0f;
    }
    if (qa <= 1.0e-12f) {
        return 2.0f;
    }
    const float disc = qb * qb - 4.0f * qa * qc;
    if (disc < 0.0f) {
        return 2.0f;
    }
    const float t = (-qb - std::sqrt(disc)) / (2.0f * qa);
    return t >= 0.0f && t <= 1.0f ? t : 2.0f;
}

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;

    constexpr bool operator==(const Quat&) const = default;
    static constexpr Quat Identity() { return {}; }
    static Quat AxisAngle(Vec3 axis, float radians) {
        const Vec3 n = axis.Normalized();
        const float s = std::sin(radians * 0.5f);
        return {n.x * s, n.y * s, n.z * s, std::cos(radians * 0.5f)};
    }
    static Quat Yaw(float radians) { return AxisAngle(Vec3::Up(), radians); } // Y 軸まわり
    static Quat Euler(float pitch, float yaw, float roll) {
        return Yaw(yaw) * AxisAngle(Vec3::Right(), pitch) * AxisAngle(Vec3::Forward(), roll);
    }
    // forward の方向を向く（水平の向きと上下の傾き）。forward が零なら Identity。
    static Quat LookAt(Vec3 forward) {
        const Vec3 f = forward.Normalized();
        if (f.LengthSq() <= 0.0f) {
            return Identity();
        }
        const float yaw = std::atan2(f.x, f.z);
        const float pitch = -std::asin(f.y < -1.0f ? -1.0f : (f.y > 1.0f ? 1.0f : f.y));
        return Yaw(yaw) * AxisAngle(Vec3::Right(), pitch);
    }
    static Quat Slerp(Quat a, Quat b, float t) {
        float cosTheta = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        if (cosTheta < 0.0f) {
            b = {-b.x, -b.y, -b.z, -b.w};
            cosTheta = -cosTheta;
        }
        float wa = 1.0f - t, wb = t;
        if (cosTheta < 0.9995f) {
            const float theta = std::acos(cosTheta), sinTheta = std::sin(theta);
            wa = std::sin((1.0f - t) * theta) / sinTheta;
            wb = std::sin(t * theta) / sinTheta;
        }
        return Quat{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb}.Normalized();
    }

    Quat Normalized() const {
        const float length = std::sqrt(x * x + y * y + z * z + w * w);
        return length > 1.0e-6f ? Quat{x / length, y / length, z / length, w / length} : Identity();
    }
    constexpr Quat operator*(Quat o) const {
        return {w * o.x + x * o.w + y * o.z - z * o.y, w * o.y - x * o.z + y * o.w + z * o.x,
                w * o.z + x * o.y - y * o.x + z * o.w, w * o.w - x * o.x - y * o.y - z * o.z};
    }
    // ベクトルを回す。
    constexpr Vec3 operator*(Vec3 v) const {
        const Vec3 u{x, y, z};
        const Vec3 t = Cross(u, v) * 2.0f;
        return v + t * w + Cross(u, t);
    }
    constexpr Vec3 Forward() const { return *this * Vec3::Forward(); }
    float YawAngle() const {
        const Vec3 f = Forward();
        return std::atan2(f.x, f.z);
    }
};

struct Transform {
    Vec3 position{};
    Quat rotation{};
    Vec3 scale = Vec3::One();
};

struct Color {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    constexpr bool operator==(const Color&) const = default;
};
// 三チャンネルの色（不透明度なし）。FIELD に使うと検査器の色の選択が出て、保存は [r, g, b]。
struct Color3 {
    float r = 1.0f, g = 1.0f, b = 1.0f;
    constexpr bool operator==(const Color3&) const = default;
};

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kDegToRad = kPi / 180.0f;
template <class T>
constexpr T Clamp(T v, T lo, T hi) {
    return v < lo ? lo : (hi < v ? hi : v);
}
constexpr float Approach(float from, float to, float step) {
    return from < to ? (from + step < to ? from + step : to) : (from - step > to ? from - step : to);
}
inline float SmoothDamp(float current, float target, float& velocity, float smoothSeconds, float dt) {
    const float omega = 2.0f / (smoothSeconds > 1.0e-4f ? smoothSeconds : 1.0e-4f);
    const float k = omega * dt;
    const float decay = 1.0f / (1.0f + k + 0.48f * k * k + 0.235f * k * k * k);
    const float change = current - target;
    const float temp = (velocity + omega * change) * dt;
    velocity = (velocity - omega * temp) * decay;
    return target + (change + temp) * decay;
}
// (-pi, pi] へ折り返す。
inline float WrapAngle(float radians) {
    const float wrapped = std::remainder(radians, 2.0f * kPi);
    return wrapped <= -kPi ? wrapped + 2.0f * kPi : wrapped;
}

// 決まった種からの乱数（世界ごとに一つ。Play を始め直すと同じ並びになる。自分で持っても良い）。
class Random {
public:
    explicit Random(uint64_t seed = 0x9E3779B97F4A7C15ull) : state_(seed != 0u ? seed : 0x9E3779B97F4A7C15ull) {}
    // xorshift64*
    uint32_t Next() {
        state_ ^= state_ >> 12u;
        state_ ^= state_ << 25u;
        state_ ^= state_ >> 27u;
        return static_cast<uint32_t>((state_ * 0x2545F4914F6CDD1Dull) >> 32u);
    }
    float Range(float lo, float hi) { return lo + (hi - lo) * (static_cast<float>(Next() >> 8u) / 16777216.0f); }
    int Range(int lo, int hiExclusive) {
        if (hiExclusive <= lo) {
            return lo;
        }
        return lo + static_cast<int>(Next() % static_cast<uint32_t>(hiExclusive - lo));
    }
    bool Chance(float probability) { return Range(0.0f, 1.0f) < probability; }
    // XZ 平面の円の中の一点（一様）。
    Vec3 InCircle(float radius) {
        const float angle = Range(0.0f, 2.0f * kPi);
        const float r = radius * std::sqrt(Range(0.0f, 1.0f));
        return {std::sin(angle) * r, 0.0f, std::cos(angle) * r};
    }
    template <class T, size_t N>
    const T& Pick(const T (&items)[N]) {
        return items[Range(0, static_cast<int>(N))];
    }

private:
    uint64_t state_;
};

// ============================================================================================
// 2. 物体の手綱 Entity —— 世代付きの値。物体が消えると自動で無効になり、宙ぶらりんにならない。
// ============================================================================================
class Entity {
public:
    constexpr Entity() = default;
    explicit operator bool() const { return IsAlive(); }
    constexpr bool operator==(const Entity&) const = default;

    HIKARI_GAME_API bool IsAlive() const; // 消えた／フレーム末に消える予定 → false
    HIKARI_GAME_API std::string_view Name() const;
    HIKARI_GAME_API bool HasTag(std::string_view tag) const;
    HIKARI_GAME_API Entity Parent() const;

    // 世界座標の変換。変えるとすぐ読めて、描画・物理は同じフレームの後の段で使う。
    HIKARI_GAME_API Vec3 Position() const;
    HIKARI_GAME_API void SetPosition(Vec3 position) const;
    HIKARI_GAME_API Quat Rotation() const;
    HIKARI_GAME_API void SetRotation(Quat rotation) const;
    HIKARI_GAME_API Transform GetTransform() const;
    HIKARI_GAME_API void SetTransform(const Transform& transform) const;
    Vec3 Forward() const { return Rotation().Forward(); }

    // 同じ物体の部品。無ければ nullptr。ポインタはこの回呼の中だけで使う（フレームをまたぐなら Entity か Ref<T>）。
    template <class T>
    T* Get() const;
    template <class T>
    bool Has() const {
        return Get<T>() != nullptr;
    }
    // 部品を足す：すぐ作られて値を設定でき、OnStart はフレーム末にまとめて呼ばれる。足せなければ nullptr。
    template <class T>
    T* Add() const;

    // フレーム末に消す（このフレームの間は読めるが、IsAlive() はすぐ false になる）。
    HIKARI_GAME_API void Destroy() const;
    HIKARI_GAME_API void DestroyAfter(float seconds) const;

    // 内蔵の部品への近道。表示の切り替え（模型の描画だけ。当たり・動きは変えない）と、受けた時の光り
    // （材質に色を足し、seconds で消える。続けて呼ぶと強い方が残る）。
    HIKARI_GAME_API void SetVisible(bool visible) const;
    HIKARI_GAME_API void Flash(const Color& color, float strength, float seconds) const;

    uint64_t Raw() const { return handle_; } // 調べ物・保存用。自分で組み立てない

private:
    friend struct SdkAccess;
    uint64_t handle_ = 0u;
};

// フレームをまたいで「ある物体のある部品」を持つ。使うたびに確かめ直す（物体か部品が無くなれば nullptr）。
template <class T>
class Ref {
public:
    Ref() = default;
    Ref(Entity entity) : entity_(entity) {}
    T* Get() const { return entity_.Get<T>(); }
    T* operator->() const { return Get(); }
    explicit operator bool() const { return Get() != nullptr; }
    Entity GetEntity() const { return entity_; }

private:
    Entity entity_{};
};

// ============================================================================================
// 3. 資産の参照（FIELD で使う。GUID を持つ）
// ============================================================================================
struct Prefab {
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct VfxAsset {
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct Sound {
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct Texture {
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct DataAsset {
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct PostProfile { // 後処理の効果のプロファイル（検査器の選択は PostProfile の資産だけ）
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct Sequence { // 演出の資産（時計・カメラ・片段・部品・効果の拍。検査器の選択は Sequence の資産だけ）
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
struct SceneAsset { // 場面の資産（検査器の選択は場面だけ。Scene は引擎のサービスの名前空間なので、型は SceneAsset）
    char guid[40]{};
    bool IsSet() const { return guid[0] != 0; }
};
// 動画の片と入力の動作の名前はただの文字列（保存も素の文字）。FIELD の Action は検査器で入力の動作を選ばせる（ボタン・
// 1D・2D 軸のどれでも。"Jump" のように "Gameplay." を省いた名前も Input と同じく引ける）。AnimClip は今は文字の欄（片の
// 選択はまだ無い）。
struct AnimClip {
    std::string name;
};
struct Action {
    std::string name;
};

// ============================================================================================
// 4. 物理の触発体
// ============================================================================================
enum class TriggerPhase : uint8_t { Enter, Stay, Exit };
struct Trigger {
    Entity other; // 相手の物体
    TriggerPhase phase = TriggerPhase::Enter;
    Vec3 point{};
    Vec3 normal{};
};

// ============================================================================================
// 5. イベント —— 普通の構造体でよい。マクロも JSON も要らない。
//    条件：コピーできる、1 KB 以下（大きなデータは部品に置き、イベントには Entity を入れる）。
//    型 ID は型名（MSVC の __FUNCSIG__）からコンパイル時に作る。熱い再読込の後も変わらない。
// ============================================================================================
struct EventInfo {
    Entity from;        // 出した部品の物体（システムが出した時は空）
    Entity to;          // Send の相手。Emit の時は空
    uint64_t frame = 0; // 出したフレーム
    uint32_t depth = 0; // 何巡目に届いたか（0 = そのフレームの最初の巡）
};

// 名前だけのイベント（引擎が持つ型）。Emit(Signal{"door.open"}) / On<Signal>(...) は普通のイベントと同じに使う。
// 引擎は出された Signal を結び付けの事件の流れ（ProjectSettings/runtime_bindings.json の events[] に同じ名前・載荷なしで
// 宣言した物）へも出す（来源の物体は出した部品の物体）。特效の triggerEventId や調試台の events / trace が同じ名前で拾う。
//   * 目録に宣言の無い名前は、ゲーム層のイベント（On<Signal>）にだけ届き、結び付けの事件の流れには入らない。
//   * 目録で載荷ありと宣言した名前は、結び付けの事件の流れには入らない（Signal は載荷を持たない）。On<Signal> には届く。
// 部品・システムの外（行為木の節など）から出す時は HIKARI/Extend/World.h の EmitSignal（戻り値はゲーム層のイベントへ
// 入ったかどうか。結び付けの事件の流れへ入らなかった時も true）。
struct Signal {
    std::string name;
};

using EventTypeId = uint64_t;
template <class E>
constexpr EventTypeId EventType();
template <class E>
constexpr std::string_view EventName();

// 購読の控え。部品・システムの On<> は持ち主に結ばれ、持ち主が消える・止まる・再読込で自動で外れる。手で Cancel もできる。
class Subscription {
public:
    HIKARI_GAME_API void Cancel();
    bool IsActive() const { return id_ != 0u; }

private:
    friend struct SdkAccess;
    uint64_t id_ = 0u;
};

// 時間の予約（After / Every の戻り値）。持ち主が消えると自動で取り消される。
class Timer {
public:
    HIKARI_GAME_API void Cancel();
    HIKARI_GAME_API bool IsActive() const;

private:
    friend struct SdkAccess;
    uint64_t id_ = 0u;
};

// 協程。Task を返す関数の中で co_await Wait{...} 等を書くと、そこで止まって後のフレームで続く。
//   持ち主の決まり方（作った時に決まり、変わらない）：
//     ① 部品・システムのメンバー関数 → その this
//     ② 引数に部品・システム（ポインタか参照）がある関数・ラムダ → 最初のそれ
//     ③ それ以外 → 呼んだ回呼の持ち主
//   最初の co_await までは呼んだ場でそのまま走る。続きは決まった所で走る：Wait / WaitFrames / WaitUntil / WaitEvent /
//   AnimEvent / AnimDone は部品の Update の後、WaitFixed は固定ステップで物理を進めた後。
//   協程の中の例外・CHECK 失敗は持ち主を止める（他の回呼と同じ）。
class Task {
public:
    using promise_type = detail::TaskPromise;

    Task() = default;
    HIKARI_GAME_API bool IsRunning() const; // 終わった・取り消された → false
    HIKARI_GAME_API void Cancel() const;    // 待っている所ですぐ壊す（局所変数は片付く）
    // 別の Task を co_await すると、それが終わる（取り消しも含む）まで待つ。
    bool await_ready() const { return !IsRunning(); }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> awaiting) const;
    void await_resume() const noexcept {}

private:
    friend struct SdkAccess;
    uint64_t id_ = 0u;
};

// 待つ物（Task の中で co_await する）。
struct Wait { // co_await Wait{0.5f};  realtime = true でスロー・一時停止に関係なく実時間で数える
    float seconds = 0.0f;
    bool realtime = false;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const;
    void await_resume() const noexcept {}
};
struct WaitFrames { // co_await WaitFrames{1};  次のフレームの Update の後
    uint32_t frames = 1u;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const;
    void await_resume() const noexcept {}
};
struct WaitFixed { // co_await WaitFixed{};  ticks 回の固定ステップ（物理を進めた後）まで
    uint32_t ticks = 1u;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const;
    void await_resume() const noexcept {}
};
// 条件が真になるまで（毎フレーム Update の後に確かめる）。timeout 秒（ゲーム時間、負なら無し）で諦める。
// 結果は bool：条件が満ちた → true、時間切れ → false。  if (!co_await WaitUntil{[&] { return ready; }, 3.0f}) ...
template <class Pred>
struct WaitUntil {
    Pred pred;
    float timeout = -1.0f;
    bool satisfied = false; // 引擎が書く（自分で設定しない）

    bool await_ready() {
        satisfied = static_cast<bool>(pred());
        return satisfied;
    }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle);
    bool await_resume() const noexcept { return satisfied; }
};
template <class Pred>
WaitUntil(Pred) -> WaitUntil<Pred>;
template <class Pred>
WaitUntil(Pred, float) -> WaitUntil<Pred>;
// その型のイベントが届くまで。about を入れると、その物体が出した（from）かその物体宛て（to）のものだけ。結果はイベント。
//   const Died died = co_await WaitEvent<Died>{boss};
// 届いたフレームの送達の途中では続かず、次のフレームの Update の後で続く。
template <class E>
struct WaitEvent {
    Entity about{};
    std::optional<E> received{}; // 引擎が書く

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle);
    E await_resume() { return std::move(*received); }
};
// 動画の片に付けた印（模型の資産の animationMarkers）を、再生がまたぐまで。target が空なら持ち主の物体。
//   Anim::Play(Self(), "Slam"); co_await AnimEvent{"Impact"};
struct AnimEvent {
    std::string_view name{};
    Entity target{};
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const;
    void await_resume() const noexcept {}
};
// 今の一回きりの再生（Anim::PlayOnce）が終わるまで。target が空なら持ち主の物体。
struct AnimDone {
    Entity target{};
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<detail::TaskPromise> handle) const;
    void await_resume() const noexcept {}
};

// 列挙の状態機械の小道具：今の状態・その状態に居る時間・入った/出た瞬間。
//   States<Phase> phase{Phase::Idle};
//   phase.Tick(dt);                                  // FixedUpdate の頭で毎回
//   if (phase.Entered(Phase::Attack)) { ... }
//   if (phase.Is(Phase::Attack) && phase.Time() > 0.4f) phase.Go(Phase::Idle);
template <class E>
class States {
public:
    constexpr States(E initial = {}) : current_(initial), previous_(initial) {}
    void Go(E next) {
        if (next != current_) {
            pending_ = next;
            hasPending_ = true;
        }
    }
    void Tick(float dt) {
        enteredFrame_ = false;
        if (hasPending_) {
            previous_ = current_;
            current_ = pending_;
            hasPending_ = false;
            time_ = 0.0f;
            enteredFrame_ = true;
        } else {
            time_ += dt;
        }
    }
    bool Is(E s) const { return current_ == s; }
    bool Entered(E s) const { return enteredFrame_ && current_ == s; }
    bool Left(E s) const { return enteredFrame_ && previous_ == s; }
    E Get() const { return current_; }
    E Previous() const { return previous_; }
    float Time() const { return time_; }

private:
    E current_, previous_, pending_{};
    float time_ = 0.0f;
    bool hasPending_ = false, enteredFrame_ = true;
};

// ============================================================================================
// 6. 部品
// ============================================================================================
class Component {
public:
    virtual ~Component() = default;

    // --- 生命（全部任意。既定では Play 中だけ呼ばれる）---
    virtual void OnStart() {} // 物体が場面に入った・湧いた・足された後、最初の Update の前（フレーム末か Play 開始時）
    virtual void Update(float /*dt*/) {} // 毎フレーム。dt はゲーム時間（スロー・一時停止が効く）
    virtual void FixedUpdate(float /*dt*/) {
    } // 固定ステップごと。物理を進める直前（ここで Physics::Move するとその歩で効く）
    virtual void OnTrigger(const Trigger&) {} // この物体の触発体に入った・居る・出た。物理を進めた直後
    virtual void OnDestroy() {}               // フレーム末に消える前 / Play を止める時 / 場面を変える時

    // --- よく使う近道 ---
    Entity Self() const { return self_; }
    Vec3 Position() const { return self_.Position(); }
    void SetPosition(Vec3 p) const { self_.SetPosition(p); }
    template <class T>
    T* Get() const {
        return self_.Get<T>();
    }

    // --- イベント ---
    template <class E>
    void Emit(const E& event) const; // 全体へ。from = Self()
    template <class E>
    void Send(Entity to, const E& event) const; // その物体の On<E> と、システムの On<E> が受ける
    // 受ける：この物体への Send と、全部の Emit。handler は void(const E&) か void(const E&, const EventInfo&)。
    template <class E, class Handler>
    Subscription On(Handler&& handler);

    // --- 時間（この部品のもの。部品が無くなれば取り消される）---
    template <class F>
    Timer After(float seconds, F&& callback);
    template <class F>
    Timer Every(float seconds, F&& callback);

    // --- 止められたか ---
    bool IsStopped() const { return stopped_; } // 例外や CHECK 失敗で止まると true。Play を始め直すまで

private:
    friend struct SdkAccess;
    Entity self_{};
    void* host_ = nullptr; // 引擎側の記録（付いている間だけ）
    bool stopped_ = false;
};

// ============================================================================================
// 7. システム（一つの世界に一つ。場面にその部品があるか（HIKARI_USES）、書かなければ常に使う）
// ============================================================================================
class System {
public:
    virtual ~System() = default;

    virtual void OnStart() {}                 // Play 開始（またはシステムが使われ始めた）時
    virtual void PreUpdate(float /*dt*/) {}   // 入力を読んだ後、固定ステップの前
    virtual void FixedUpdate(float /*dt*/) {} // 固定ステップごと：全部品の FixedUpdate の後、物理の前
    virtual void PostUpdate(float /*dt*/) {}  // イベントが届いた後、フレーム末の生成・消去の前
    virtual void OnDestroy() {}
    // 後から足した二つの段（System だけ。Component には無い）。引擎のシステムの同名の段と同じ呼ばれ方で、引擎の予定表の
    // 実行順の位置に入り、引擎のシステムと実行順の順に交ざって呼ばれる。位置は HIKARI_LATE_ORDER(n)（既定 100）で決め、
    // 同じ実行順なら先に入った引擎の側が先（旧い予定表と同じ）。同じ実行順の新しい層のシステムどうしは HIKARI_AFTER の順。
    // dt はゲーム時間。この二つの段の位置だけに効き、FixedUpdate・PostUpdate などは変わらない。
    //   LateUpdate：引擎の LateUpdate の段。動画（150）・演出（170）などの Update が全部済んだ後で、動画が計算した骨の姿勢や
    //               演出の結果を読める。この段の引擎のシステム：台詞 85、物理 120（物理体の表示の姿勢を補間して書く）、
    //               カメラの流れ 180、カメラの追従 190、カメラの範囲 200。
    //   PreRender ：描画の入力を集める段（DocumentSceneBase::RunSystemsPreRender）。この段の引擎のシステム：水 95、特効 98、
    //               モデルの提出 100、流体の障害物 185。提出済みのモデルの姿勢を変えても、そのフレームの絵には効かない。
    virtual void LateUpdate(float /*dt*/) {}
    virtual void PreRender(float /*dt*/) {}

    // T 部品を持つ全部の物体を回る。fn(T&) か fn(Entity, T&)。回っている間の生成・消去はフレーム末なので崩れない。
    template <class T, class Fn>
    void Each(Fn&& fn) const;
    template <class T>
    T* First() const; // 場面で最初の T（プレイヤー、湧きの設定などの一つだけの部品）
    template <class T>
    uint32_t Count() const;

    template <class E>
    void Emit(const E& event) const;
    template <class E>
    void Send(Entity to, const E& event) const;
    // システムの On<E> はその型の全部のイベント（どの物体への Send も含む）を受ける。
    template <class E, class Handler>
    Subscription On(Handler&& handler);

    template <class F>
    Timer After(float seconds, F&& callback);
    template <class F>
    Timer Every(float seconds, F&& callback);

    bool IsStopped() const { return stopped_; }

private:
    friend struct SdkAccess;
    void* host_ = nullptr;
    bool stopped_ = false;
};

// ============================================================================================
// 8. 探す（どこからでも。回呼の中で）
// ============================================================================================
HIKARI_GAME_API Entity Find(std::string_view name);                                 // 名前で最初の一つ
HIKARI_GAME_API Entity FindByTag(std::string_view tag);                             // 札で最初の一つ
HIKARI_GAME_API uint32_t FindAllByTag(std::string_view tag, std::span<Entity> out); // 書いた数
template <class T>
T* FindComponent(); // 場面で最初の T
template <class T, class Fn>
void ForEach(Fn&& fn); // System::Each と同じ。部品から使う

// ============================================================================================
// 9. サービス（名前空間 = サービス名。自由関数。回呼の中で）
// ============================================================================================
namespace Input {
// 動作の名前は ProjectSettings/Input（編集器で設定）。"Gameplay." を省いて "Move" と書いてもよい。
HIKARI_GAME_API bool Down(std::string_view action); // 押している
// このフレームで押した。FixedUpdate の中では「前の固定ステップから今までに押した」（固定ステップの無いフレームの
// 押しを落とさない。同じフレームに固定ステップが二つあっても一度だけ）。
HIKARI_GAME_API bool Pressed(std::string_view action);
HIKARI_GAME_API bool Released(std::string_view action);   // 離した（FixedUpdate の中では Pressed と同じく溜める）
HIKARI_GAME_API float Value(std::string_view action);     // 1D 軸
HIKARI_GAME_API Vec3 Move(std::string_view action);       // 2D 軸を XZ へ（x→X、y→Z）、長さ ≤ 1
HIKARI_GAME_API Vec3 MoveCamera(std::string_view action); // 同じだが今のカメラの水平の向きで回す（「前」= 画面の奥）
HIKARI_GAME_API float HeldSeconds(std::string_view action);
HIKARI_GAME_API void Rumble(float low, float high, float seconds);      // ゲームパッドの振動
HIKARI_GAME_API void SetContext(std::string_view context, bool active); // 入力の文脈（"Gameplay"、"Menu" など）の入切
} // namespace Input

namespace Physics {
struct Hit {
    Entity entity;
    Vec3 point{};
    Vec3 normal{};
    float distance = 0.0f;
};
// 当たり形への問い合わせ（触発体も当たる）。layerMask は物理の層の印。
HIKARI_GAME_API bool Raycast(Vec3 from, Vec3 direction, float maxDistance, Hit& out, uint32_t layerMask = ~0u);
HIKARI_GAME_API bool SphereCast(Vec3 from, float radius, Vec3 direction, float maxDistance, Hit& out,
                                uint32_t layerMask = ~0u);
HIKARI_GAME_API uint32_t OverlapSphere(Vec3 center, float radius, std::span<Entity> out, uint32_t layerMask = ~0u);
// 体の移動（運動学の体と当たり形があれば壁で滑り、地面に乗る。無ければ位置をそのまま動かす）。
// FixedUpdate で毎歩一回呼ぶ。Update で呼ぶと次の固定ステップで効く。
HIKARI_GAME_API void Move(Entity entity, Vec3 velocity);
HIKARI_GAME_API void Teleport(Entity entity, Vec3 position);
HIKARI_GAME_API bool IsGrounded(Entity entity); // 運動学の体が地面に乗っている（体が無ければ false）
// 物理の体が無くても使える簡単な判定（見下ろしのゲーム向け：円と点、XZ）。札で半径の中の物体を探す。
HIKARI_GAME_API uint32_t OverlapCircleByTag(Vec3 center, float radius, std::string_view tag, std::span<Entity> out);
} // namespace Physics

namespace Anim {
// 動画の片の名前は模型の資産のまま。blendSeconds で今の片から混ぜて移る。
HIKARI_GAME_API bool Play(Entity entity, std::string_view clip, float blendSeconds = 0.15f, bool loop = true);
HIKARI_GAME_API bool PlayOnce(Entity entity, std::string_view clip); // 一回だけ。終わりは AnimDone で待てる
HIKARI_GAME_API void SetSpeed(Entity entity, float speed);
HIKARI_GAME_API bool IsPlaying(Entity entity, std::string_view clip);     // その片を再生している
HIKARI_GAME_API float Progress(Entity entity);                            // 今の片の 0..1
HIKARI_GAME_API Transform Socket(Entity entity, std::string_view socket); // 差し込み口（骨）の世界の変換
// 片の印（模型の資産の animationMarkers）を再生がまたいだ時。handler は引数なし。持ち主が消えると外れる。
template <class Handler>
Subscription OnEvent(Entity entity, std::string_view name, Handler&& handler);
} // namespace Anim

namespace Vfx {
class Handle {
public:
    HIKARI_GAME_API void Stop() const;
    HIKARI_GAME_API bool IsActive() const;
    HIKARI_GAME_API void Move(Vec3 position, Quat rotation = {}) const;
    HIKARI_GAME_API void SetVelocity(Vec3 velocity) const;                   // 弾のように流す（0 で止まる）
    HIKARI_GAME_API void SetParam(std::string_view name, float value) const; // 特效の入力（資産の inputs の ID）

private:
    friend struct ::HIKARI::SdkAccess;
    uint64_t id_ = 0u;
};
HIKARI_GAME_API Handle Play(const VfxAsset& asset, Vec3 position, Quat rotation = {});
// 物体に付けて出す（物体と一緒に動く層は物体に付いて行く）。socket を入れるとその差し込み口の所から。
HIKARI_GAME_API Handle PlayOn(const VfxAsset& asset, Entity attachTo, std::string_view socket = {});
} // namespace Vfx

namespace Audio {
class Handle {
public:
    HIKARI_GAME_API void Stop() const;
    HIKARI_GAME_API void SetVolume(float volume) const;
    HIKARI_GAME_API bool IsPlaying() const;

private:
    friend struct ::HIKARI::SdkAccess;
    uint64_t id_ = 0u;
};
HIKARI_GAME_API Handle Play(const Sound& sound, float volume = 1.0f);                  // 2D
HIKARI_GAME_API Handle PlayAt(const Sound& sound, Vec3 position, float volume = 1.0f); // 3D（点の音源）
// 音楽は同時に一つ。前の曲は fadeSeconds で消え、新しい曲は同じ時間で上がる。
HIKARI_GAME_API Handle PlayMusic(const Sound& sound, float fadeSeconds = 1.0f);
HIKARI_GAME_API void StopMusic(float fadeSeconds = 1.0f);
HIKARI_GAME_API void SetBusVolume(std::string_view bus, float volume); // "Master" "Music" "Sfx" "Voice"
} // namespace Audio

// ゲーム全体の値（UI の型紙・演出・材質の結び付けが読む）と、データ資産。
namespace Params {
// 前もって宣言しなくてよい（最初に書いた型で決まる）。Play が終わると消える。保存したい物は Save で。
// 名前は UI の型紙の変数名と同じ（"Player.Health" など）。ProjectSettings/runtime_bindings.json に同じ名前で別の型の
// 宣言があれば、Params の型を使い、宣言は使わない（一度だけ報告する）。
HIKARI_GAME_API void Set(std::string_view key, float value);
HIKARI_GAME_API void Set(std::string_view key, int value);
HIKARI_GAME_API void Set(std::string_view key,
                         std::string_view text); // 文字は UI の型紙からは読めない（ゲームの中だけ）
HIKARI_GAME_API void Set(std::string_view key, Vec3 value); // 結び付けの値では Float3
inline void Set(std::string_view key, double value) { Set(key, static_cast<float>(value)); }
inline void Set(std::string_view key, const char* text) { Set(key, std::string_view(text != nullptr ? text : "")); }
// bool は型がちょうど bool の時だけ（int の重載へ昇格させない。ポインタ・数値は bool にならない）。結び付けの値では Bool。
template <std::same_as<bool> B>
void Set(std::string_view key, B value);
// 読む時は型をまたいで変換する：GetFloat / GetInt は int・float・bool（0 / 1）を、GetBool は int・float（0 でなければ true）を
// 読む。文字・Vec3 など読めない型、無い鍵は fallback。
HIKARI_GAME_API float GetFloat(std::string_view key, float fallback = 0.0f);
HIKARI_GAME_API int GetInt(std::string_view key, int fallback = 0);
HIKARI_GAME_API bool GetBool(std::string_view key, bool fallback = false);
HIKARI_GAME_API bool Has(std::string_view key); // この鍵で何か（型は問わない）が Set されている
HIKARI_GAME_API Vec3 GetVec3(std::string_view key, Vec3 fallback = {});
HIKARI_GAME_API std::string GetText(std::string_view key);
// データ資産：HIKARI_DATA(T) の構造体を、その型の資産（モジュール資産、種類 ID は "モジュール名.T"）から読む。
// 読めなければ既定値。Play 中に資産を保存し直すと次の呼び出しで読み直す。返す参照は次の呼び出しまで有効。
template <class T>
const T& Load(const DataAsset& asset);
} // namespace Params

namespace Ui {
enum class Align : uint8_t { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
// 立即式：毎フレーム呼ぶと出て、呼ばなければ消える。座標は 1920x1080 の論理ピクセル（画面に合わせて拡縮）。
// 字体は SetFont の物、無ければ項目の最初の字体資産。
HIKARI_GAME_API bool Text(std::string_view text, float x, float y, float size = 32.0f, Color color = {},
                          Align align = Align::TopLeft);
HIKARI_GAME_API bool Image(const Texture& texture, float x, float y, float w, float h, Color tint = {});
// 横の量の帯（体力など）。image の絵を fill01 の所まで fill の色で、残りを back の色で描く。
HIKARI_GAME_API bool Bar(const Texture& image, float x, float y, float w, float h, float fill01, Color fill,
                         Color back = {0.0f, 0.0f, 0.0f, 0.5f});
HIKARI_GAME_API bool TextAt(Entity entity, Vec3 offset, std::string_view text, float size = 24.0f, Color color = {});
HIKARI_GAME_API bool WorldToScreen(Vec3 world, float& x, float& y); // 1920x1080 の論理ピクセル。カメラの後ろなら false
HIKARI_GAME_API bool Button(std::string_view text, float x, float y, float w, float h); // このフレームで押された
HIKARI_GAME_API void SetFont(std::string_view fontPathBelowAssets);                     // 例 "Fonts/Main.ttf"
} // namespace Ui

namespace Save {
// 枠（slot）に HIKARI_DATA の構造体を一つ保存する（FIELD が JSON になる。読む時に無い項目は既定値のまま）。
template <class T>
bool Write(std::string_view slot, const T& data);
template <class T>
bool Read(std::string_view slot, T& out);
HIKARI_GAME_API bool Exists(std::string_view slot);
HIKARI_GAME_API bool Delete(std::string_view slot);
} // namespace Save

namespace Scene {
// 湧かす：手綱をすぐ返し、その場で部品を作るので Get<T>() で値を変えられる。OnStart はフレーム末。
// 予制体が読めていない・場面がその時動かせない時は、フレーム末に入る（それまで Get<T>() は nullptr）。
HIKARI_GAME_API Entity Spawn(const Prefab& prefab, Vec3 position, Quat rotation = {});
HIKARI_GAME_API Entity SpawnEmpty(std::string_view name, Vec3 position); // 空の物体（Add<T>() で部品を付ける）
// 場面を変える（名前か GUID）。フレーム末から切り替わり、今の場面の部品は OnDestroy、協程は取り消し。
HIKARI_GAME_API void Load(std::string_view sceneNameOrGuid, std::string_view spawnPoint = {});
HIKARI_GAME_API void Restart();        // 今の場面を始め直す
HIKARI_GAME_API std::string Current(); // 今の場面の GUID
HIKARI_GAME_API bool IsPlaying();      // Play 中か（編集中も動く部品が区別に使う）
HIKARI_GAME_API void Quit();           // ゲームを終える（編集器では Play を止める）
} // namespace Scene

namespace Time {
HIKARI_GAME_API float Delta(); // このフレームのゲーム時間
HIKARI_GAME_API float FixedDelta();
HIKARI_GAME_API float Unscaled(); // このフレームの実時間
HIKARI_GAME_API double Now();     // Play 開始からのゲーム時間
HIKARI_GAME_API uint64_t Frame();
HIKARI_GAME_API void SetScale(float scale); // 全体のスロー 0..1（1 で戻す）。HitStop・Pause の方が強い
// 顿帧：seconds（実時間）の間ゲーム時間を scale にする。重なると一番強い（遅い）物が効き、切れると自動で戻る。
HIKARI_GAME_API void HitStop(float seconds, float scale = 0.0f);
// 顿帧が引擎の時間の伸縮（TimeDilation）に出す優先度。既定 200（SetScale は 100、Pause は 300。大きい物が勝つ）。
// 古い IGameProjectModule の代码が令牌で別の伸縮（TD2_2 は 300–330）を出している時、顿帧をそれより強くしたければ
// 331 以上にする。Play が終わると既定へ戻る（場面を変えても残る）。
HIKARI_GAME_API void SetHitStopPriority(int priority);
HIKARI_GAME_API void Pause(bool paused);
HIKARI_GAME_API Random& Rand(); // 世界の決まった乱数（Play を始めるたび同じ種）
} // namespace Time

namespace Camera {
// 一跳ねして戻る揺れ・押し・画角（毎フレーム出し直さなくてよい。重なると足し合う）。
HIKARI_GAME_API void Shake(float amplitude, float seconds, float frequency = 24.0f);
HIKARI_GAME_API void Kick(Vec3 worldDirection, float distance, float seconds);
HIKARI_GAME_API void Fov(float degreesOffset, float seconds);
// 後処理の引数の一跳ね。postParam は効果の引数の名前（"chromaticPixels"、"chroma.pixels" のように「効果か引数の一部.引数の一部」
// でもよい。今効いている全体の後処理から探す）か、"効果ID#引数の番号"（例 "engine.post.effect.chromatic#0"）。
HIKARI_GAME_API void PostPulse(std::string_view postParam, float value, float seconds);
// 簡単な追いかけカメラ（毎フレーム呼ぶ。target の位置 + offset から target を見る）。凝ったカメラは部品を書く。
HIKARI_GAME_API void Follow(Entity target, Vec3 offset, float smoothSeconds = 0.1f);
HIKARI_GAME_API Vec3 Forward(); // 今描いているカメラの向き
} // namespace Camera

namespace Debug {
HIKARI_GAME_API void Log(std::string_view text);
HIKARI_GAME_API void Warn(std::string_view text);
HIKARI_GAME_API void Error(std::string_view text);

// 世界へ線・球・箱・文字を重ねて描く（開発の確かめ用）。seconds が 0 ならこの一フレームだけ、正ならその実時間の間
// （スロー・一時停止・顿帧に関係なく）出して消える。持続の計時はゲーム層が持つので、物体や部品が消えても残って時間で消える。
//   * 線・球・箱は引擎のデバッグ線の描き手（編集器の補助線と同じ）で、常に手前に透けて出る。画面の最後に重ねるので、
//     開発版（編集器の Play・無頭実行。スクリーンショットにも写る）で出る。出荷版（Shipping）では四つとも空操作で、
//     何も覚えず何も描かない。
//   * 文字は Ui の字体で、位置を画面へ写して出す（Ui::SetFont か項目の字体資産が要る。カメラの後ろは出ない）。
//   * 一度に覚える数は 16384 まで。超えた分は捨てる（一度だけ警告）。
HIKARI_GAME_API void Line(Vec3 a, Vec3 b, Color c, float seconds = 0.0f);
HIKARI_GAME_API void Sphere(Vec3 center, float radius, Color c, float seconds = 0.0f);
HIKARI_GAME_API void Box(Vec3 center, Vec3 halfExtents, Color c,
                         float seconds = 0.0f); // 軸に沿った箱。halfExtents は半分の大きさ
HIKARI_GAME_API void Text(Vec3 position, std::string_view text, Color c, float seconds = 0.0f);
} // namespace Debug

// ============================================================================================
// 10. 登録と項目のマクロ
// ============================================================================================
// HIKARI_COMPONENT(Name)        部品の class の最初の行に書く。型を登録（型名 = モジュール名.Name）。
// HIKARI_COMPONENT_EDITOR(Name) 同じだが編集中も OnStart / Update を呼ぶ（編集器の下見用）。
// HIKARI_SYSTEM(Name)           システムの class の最初の行に書く。
// HIKARI_DATA(Name)             FIELD だけの構造体（設定・保存のデータ）。
// どれもモジュールの入口で登録を書かなくてよい：DLL を読んだ時に集まり、モジュールごとに登録・撤去される。
// 部品とデータは第二引数に表示名を書ける：HIKARI_COMPONENT(Health, "体力")。検査器の見出しと「部品を足す」の一覧が
// この名前で出る（型 ID の「モジュール名.Health」と保存の形は変わらない）。書かなければ型名のまま。
// データの表示名は今は読む所が無い（データ資産の一覧ができた時に使う）。
//
// FIELD(type, name, default, options...)   メンバー + 保存 + 検査器。options：
//     "表示名"        検査器の名前（最初の文字列）
//     Range(lo, hi)   数値の範囲（読む時も収める）。両端は double で持つので、int の上限 2147483647 もそのまま書ける
//                     （int・float の項目は、それぞれの型の範囲に収めて使う）
//     Step(s)         float の項目をドラッグする時の一回の幅（書かなければ 0.1）。float だけに効く
//     Tip("説明")     ポインタを置いた時の説明
//     Group("組")     折り畳みの組。書いた項目から、次に Group を書く項目の手前まで同じ組が続く（組の中の二つ目以降の
//                     項目には書かなくてよい。旧い Section と同じ）。Group("") でそこから組なしに戻る。
//     Group("組", false)  同じだが、検査器で最初は閉じておく（既定は開く）
//     Kind("種類ID")  DataAsset だけに効く：検査器の選択をその種類（モジュールが清単の assetTypes に登記した typeId。
//                     例 "BehaviorKit.Tree"）の資産だけに絞る。書かない DataAsset はモジュールの資産すべてから選ぶ。
//                     保存はどちらも他の資産の型と同じ {"$hikari.assetGuid": GUID}
// FIELD_AS("旧ID", type, name, default, options...)  名前を変えた項目：保存に無ければ旧 ID から読む。
// STATE(type, name, default)               動いている間の状態：保存しない。Play 中は検査器に読むだけで出る。
//                                          FIELD の型に加え、uint64_t・int64_t・double なども使える（保存しないので）。
// NOTE("説明")                             検査器のその位置（直前の項目と同じ組の中）に読むだけの説明を一行出す。保存しない。
//                                          部品とデータの class の中、FIELD と同じ並びに書く。
// 既定値に , を含む時は括弧で包む：FIELD(Vec3, offset, (Vec3{0, 1, 0}), "ずれ")
// FIELD の型：bool int float Vec3 Color Color3 std::string Entity Prefab VfxAsset Sound Texture DataAsset PostProfile Sequence
//            SceneAsset AnimClip Action、HIKARI_ENUM で名前を付けた列挙。資産の型は検査器の選択をその種類の資産だけに絞り
//            （DataAsset は Kind を書いた時）、保存は同じ形（{"$hikari.assetGuid": GUID}）。Color は [r, g, b, a]、Color3 は [r, g, b]。
//
// 例：
//   struct Enemy : Component {
//       HIKARI_COMPONENT(Enemy, "敵")
//       NOTE("hp が 0 になると deathFx を出して消える")
//       FIELD(float, hp, 30.0f, "体力", Range(1, 9999))
//       FIELD(VfxAsset, deathFx, {}, "倒れた時の効果")
//       STATE(float, stun, 0.0f)
//       void Update(float dt) override { ... }
//   };
// 表示名は省ける：`"" __VA_ARGS__` は省いた時は ""、書いた時は隣り合う文字列の連結で "表示名" になる。
#define HIKARI_COMPONENT(Name, ...) HIKARI_DETAIL_COMPONENT(Name, ::HIKARI::RunIn::Play, "" __VA_ARGS__)
#define HIKARI_COMPONENT_EDITOR(Name, ...) HIKARI_DETAIL_COMPONENT(Name, ::HIKARI::RunIn::PlayAndEditor, "" __VA_ARGS__)
#define HIKARI_SYSTEM(Name) HIKARI_DETAIL_SYSTEM(Name, ::HIKARI::RunIn::Play)
#define HIKARI_SYSTEM_EDITOR(Name) HIKARI_DETAIL_SYSTEM(Name, ::HIKARI::RunIn::PlayAndEditor)
#define HIKARI_DATA(Name, ...) HIKARI_DETAIL_DATA(Name, "" __VA_ARGS__)
#define HIKARI_FIELD(type, name, init, ...) HIKARI_DETAIL_FIELD(type, name, init, "", false, __VA_ARGS__)
#define HIKARI_FIELD_AS(oldId, type, name, init, ...) HIKARI_DETAIL_FIELD(type, name, init, oldId, false, __VA_ARGS__)
#define HIKARI_STATE(type, name, init) HIKARI_DETAIL_FIELD(type, name, init, "", true, #name)
#define HIKARI_NOTE(text) HIKARI_DETAIL_NOTE(text)
// 列挙の保存名（名前で保存するので、並べ替えても壊れない）。値は 0 から順に並ぶ列挙に限る：HIKARI_ENUM(EnemyKind, Melee, Ranged, Boss)
#define HIKARI_ENUM(Enum, ...) HIKARI_DETAIL_ENUM(Enum, __VA_ARGS__)

// システムを使う条件（任意。HIKARI_SYSTEM の後に書く）：場面にこれらの部品のどれかがあれば使う。書かなければ常に使う。
//   HIKARI_USES(Enemy, Spawner)
#define HIKARI_USES(...) HIKARI_DETAIL_USES(__VA_ARGS__)
// 同じ段の中で、このシステムをどのシステムの後に回すか（任意）。既定は登録の順。
//   HIKARI_AFTER(WaveSystem)
#define HIKARI_AFTER(...) HIKARI_DETAIL_AFTER(__VA_ARGS__)
// このシステムの LateUpdate・PreRender を、引擎の予定表のどの実行順に入れるか（任意。HIKARI_SYSTEM の後に書く。既定 100）。
// 引擎のシステムの executionOrder と同じ物差しで、引擎のシステムとの前後が決まる：80 なら台詞（85）の前、100 なら水・特効の
// 後（モデルの提出と同じ 100 は引擎が先）、125 なら物理（120）の後でカメラの流れ（180）の前。この二つの段の位置だけに効く。
// 引擎の LateUpdate の段：台詞 85、物理 120、カメラの流れ 180、カメラの追従 190、カメラの範囲 200。
// 引擎の PreRender の段：水 95、特効 98、モデルの提出 100、流体の障害物 185。
//   HIKARI_LATE_ORDER(125)
#define HIKARI_LATE_ORDER(n) HIKARI_DETAIL_LATE_ORDER(n)

// 場面をまたぐシステム（任意。HIKARI_SYSTEM の後に書く）。Play の間ずっと持つ状態（得点・進行など）はここに置く。
//   * 実例は Play（ゲーム）の始まりに一つだけ作られ、場面を変えても壊れず、Play の終わり・DLL の差し替えで壊れる。
//     場面の中の物体・部品は場面ごとに作り直されるので、場面をまたいで Entity・Ref<T>・T* を持ち越さない（毎回探し直す）。
//   * 持ち物（On<E> の購読・After/Every・協程）も場面をまたいで続く。届く前のイベントは場面の入れ替わりで捨てられる。
//   * HIKARI_USES は無視される（場面に依らず常に在る）。編集中（Play でない時）は作られない。
//   * OnStart は Play の最初のフレーム（一度だけ）。場面の切り替えを知りたければ Scene::Current() を見る。
//   HIKARI_SYSTEM(SessionState)
//   HIKARI_PERSIST
#define HIKARI_PERSIST HIKARI_DETAIL_PERSIST

// 確かめ：失敗するとファイル:行・物体・部品を記録し、今の部品／システムを止め、今の回呼から抜ける。
//   HIKARI_CHECK(target, "プレイヤーが見つからない");
#define HIKARI_CHECK(cond, ...) HIKARI_DETAIL_CHECK(cond, __VA_ARGS__)

// 短い名前（既定で有効。他のライブラリとぶつかる時は HIKARI_NO_SHORT_MACROS を定義して HIKARI_ 付きを使う）。
#if !defined(HIKARI_NO_SHORT_MACROS)
// 旧来の MSVC の前処理器は __VA_ARGS__ を一つの引数のまま次のマクロへ渡すので、一度展開し直す。
#define HIKARI_DETAIL_EXPAND(x) x
#define FIELD(...) HIKARI_DETAIL_EXPAND(HIKARI_FIELD(__VA_ARGS__))
#define FIELD_AS(...) HIKARI_DETAIL_EXPAND(HIKARI_FIELD_AS(__VA_ARGS__))
#define STATE(...) HIKARI_DETAIL_EXPAND(HIKARI_STATE(__VA_ARGS__))
#define NOTE(...) HIKARI_DETAIL_EXPAND(HIKARI_NOTE(__VA_ARGS__))
#endif

// 項目の選択肢の型（マクロの引数で使う）。
struct Range {
    template <class Lo, class Hi>
        requires std::is_arithmetic_v<Lo> && std::is_arithmetic_v<Hi>
    constexpr Range(Lo lo_, Hi hi_) : lo(static_cast<double>(lo_)), hi(static_cast<double>(hi_)) {}
    double lo, hi; // double なので int の上限（2147483647）も float の丸めで溢れない
};
struct Step {
    constexpr explicit Step(float value_) : value(value_) {}
    float value;
};
struct Tip {
    constexpr explicit Tip(std::string_view text_) : text(text_) {}
    std::string_view text;
};
struct Group {
    constexpr explicit Group(std::string_view name_, bool open_ = true) : name(name_), open(open_) {}
    std::string_view name;
    bool open; // 検査器で最初に開いておく
};
struct Kind { // DataAsset の資産の種類 ID（モジュールの清単の assetTypes の typeId）
    constexpr explicit Kind(std::string_view typeId_) : typeId(typeId_) {}
    std::string_view typeId;
};
enum class RunIn : uint8_t { Play, PlayAndEditor };

} // namespace HIKARI

// ============================================================================================
// 11. モジュールの入口：一行。
//   HIKARI_GAME("TD2_2")   —— どれか一つの .cpp に、名前空間の外で書く。DLL の入口とモジュール ID を作る。
//                             この DLL の HIKARI_COMPONENT / SYSTEM は全部このモジュールに属する（型名 TD2_2.Player）。
//                             機能の ID は "TD2_2.Game"。HIKARI_GAME のモジュールでは自動で有効になるので、項目設定の
//                             enabledRuntimeFeatures に書かなくてよい。
// ============================================================================================
#define HIKARI_GAME(ModuleId) HIKARI_DETAIL_GAME(ModuleId)

// 入口を自分で書くモジュール（模型の取り込みの拡張・引擎を広げる Feature を持つ物。HIKARI/Project/GameProjectModule.h）が、
// 同じ DLL の HIKARI_COMPONENT / HIKARI_SYSTEM もこの機能で登録する。HIKARI_GAME は DLL の入口そのものを作るので、
// 入口を自分で書く時は代わりに RegisterGameLayer を自分の RegisterRuntimeFeatures から呼ぶ（HIKARI_GAME とは同時に
// 書かない）。型名と機能の ID は HIKARI_GAME と同じ（"<ModuleId>.<型名>"、"<ModuleId>.Game"）。
// 自動で有効になるのは "<GetModuleId() の値>.Game" だけ。RegisterGameLayer に渡す ID が GetModuleId() と違う時は、
// "<その ID>.Game" を項目設定の enabledRuntimeFeatures に書く（項目の Plugins から入れたモジュールは登録した機能が全部有効）。
//   bool RegisterRuntimeFeatures(HIKARI::RuntimeFeatureCatalog& catalog) override {
//       return HIKARI::RegisterRuntimeFeature<RenderFeature>(catalog) && HIKARI::RegisterGameLayer(catalog, "TerrainKit");
//   }
namespace HIKARI {
bool RegisterGameLayer(RuntimeFeatureCatalog& catalog, std::string_view moduleId);
} // namespace HIKARI

// ここから下は実装の詳細（detail 名前空間、HIKARI_DETAIL_* マクロ、テンプレートの定義）。ゲームを書く時は読まなくてよい。
#include "HIKARI/Game/Detail.inl"
