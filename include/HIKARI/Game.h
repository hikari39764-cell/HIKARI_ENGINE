// HIKARI/Game.h —— ゲームを書く時に読むのはこのヘッダー一つ（ゲーム層 SDK、卡 2：部品・システム・イベントの核）。
//
// 三つの概念：
//   部品 Component —— 物体に付き、自分のデータと振る舞いを持つ（FIELD を一度書けば検査器と保存の両方に出る）。
//   システム System —— 多くの物体にまたがる規則（湧き、得点、範囲攻撃……）。
//   イベント Event  —— 普通の構造体。Emit/Send で出し、On<T> で受ける。フレーム内の決まった位置でまとめて届く。
// これに、どこからでも呼べるサービス（Input / Physics / Vfx / Scene / Time / Debug）が付く。
//
// 決まり：
//   * 名前空間は HIKARI。マクロは HIKARI_ 前置き。短い名前は FIELD と STATE の二つだけ（HIKARI_NO_SHORT_MACROS で消せる）。
//   * 回呼は既定で Play 中だけ走る（編集中も Update させたい部品は HIKARI_COMPONENT_EDITOR）。
//   * サービスは引擎があなたの回呼を呼んでいる間だけ有効（引擎が入口で「今の世界」を設定する）。回呼の外で呼ぶと既定値を返す。
//   * HIKARI_CHECK が失敗した部品・システム、例外を投げた部品・システムは止まり、他は動き続ける。
//
// この版（卡 2）で使えるサービスは最小限：Input / Physics::Move・Teleport・OverlapCircleByTag / Vfx::Play /
// Scene::Spawn・Restart・IsPlaying・Quit / Time / Debug::Log。協程（Task）、Anim、Audio、Params、Ui、Save、Camera は次の卡。
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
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
struct SdkAccess;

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
// 動画の片と入力の動作の名前はただの文字列。FIELD で AnimClip / Action と書くのは検査器に選択肢を出すため。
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
// 9. サービス（名前空間 = サービス名。自由関数。回呼の中で）—— この版は最小限
// ============================================================================================
namespace Input {
// 動作の名前は ProjectSettings/Input（編集器で設定）。"Gameplay." を省いて "Move" と書いてもよい。
HIKARI_GAME_API bool Down(std::string_view action);       // 押している
HIKARI_GAME_API bool Pressed(std::string_view action);    // このフレームで押した
HIKARI_GAME_API bool Released(std::string_view action);   // このフレームで離した
HIKARI_GAME_API float Value(std::string_view action);     // 1D 軸
HIKARI_GAME_API Vec3 Move(std::string_view action);       // 2D 軸を XZ へ（x→X、y→Z）、長さ ≤ 1
HIKARI_GAME_API Vec3 MoveCamera(std::string_view action); // 同じだが今のカメラの水平の向きで回す（「前」= 画面の奥）
HIKARI_GAME_API float HeldSeconds(std::string_view action);
} // namespace Input

namespace Physics {
// 体の移動（運動学の体と当たり形があれば壁で滑り、地面に乗る。無ければ位置をそのまま動かす）。
// FixedUpdate で毎歩一回呼ぶ。Update で呼ぶと次の固定ステップで効く。
HIKARI_GAME_API void Move(Entity entity, Vec3 velocity);
HIKARI_GAME_API void Teleport(Entity entity, Vec3 position);
// 物理の体が無くても使える簡単な判定（見下ろしのゲーム向け：円と点、XZ）。札で半径の中の物体を探す。
HIKARI_GAME_API uint32_t OverlapCircleByTag(Vec3 center, float radius, std::string_view tag, std::span<Entity> out);
} // namespace Physics

namespace Vfx {
class Handle {
public:
    HIKARI_GAME_API void Stop() const;
    HIKARI_GAME_API bool IsActive() const;

private:
    friend struct ::HIKARI::SdkAccess;
    uint64_t id_ = 0u;
};
HIKARI_GAME_API Handle Play(const VfxAsset& asset, Vec3 position, Quat rotation = {});
} // namespace Vfx

namespace Scene {
// 湧かす：手綱をすぐ返し、フレーム末に場面へ入って OnStart が呼ばれる（この版では入るまで Get<T>() は nullptr）。
HIKARI_GAME_API Entity Spawn(const Prefab& prefab, Vec3 position, Quat rotation = {});
HIKARI_GAME_API void Restart();   // 今の場面を始め直す
HIKARI_GAME_API bool IsPlaying(); // Play 中か（編集中も動く部品が区別に使う）
HIKARI_GAME_API void Quit();      // ゲームを終える（編集器では Play を止める）
} // namespace Scene

namespace Time {
HIKARI_GAME_API float Delta(); // このフレームのゲーム時間
HIKARI_GAME_API float FixedDelta();
HIKARI_GAME_API float Unscaled(); // このフレームの実時間
HIKARI_GAME_API double Now();     // Play 開始からのゲーム時間
HIKARI_GAME_API uint64_t Frame();
HIKARI_GAME_API Random& Rand(); // 世界の決まった乱数（Play を始めるたび同じ種）
} // namespace Time

namespace Debug {
HIKARI_GAME_API void Log(std::string_view text);
HIKARI_GAME_API void Warn(std::string_view text);
HIKARI_GAME_API void Error(std::string_view text);
} // namespace Debug

// ============================================================================================
// 10. 登録と項目のマクロ
// ============================================================================================
// HIKARI_COMPONENT(Name)        部品の class の最初の行に書く。型を登録（型名 = モジュール名.Name）。
// HIKARI_COMPONENT_EDITOR(Name) 同じだが編集中も OnStart / Update を呼ぶ（編集器の下見用）。
// HIKARI_SYSTEM(Name)           システムの class の最初の行に書く。
// HIKARI_DATA(Name)             FIELD だけの構造体（設定・保存のデータ）。
// どれもモジュールの入口で登録を書かなくてよい：DLL を読んだ時に集まり、モジュールごとに登録・撤去される。
//
// FIELD(type, name, default, options...)   メンバー + 保存 + 検査器。options：
//     "表示名"        検査器の名前（最初の文字列）
//     Range(lo, hi)   数値の範囲（読む時も収める）
//     Tip("説明")     ポインタを置いた時の説明
//     Group("組")     折り畳みの組
// FIELD_AS("旧ID", type, name, default, options...)  名前を変えた項目：保存に無ければ旧 ID から読む。
// STATE(type, name, default)               動いている間の状態：保存しない。Play 中は検査器に読むだけで出る。
// 既定値に , を含む時は括弧で包む：FIELD(Vec3, offset, (Vec3{0, 1, 0}), "ずれ")
// FIELD の型：bool int float Vec3 Color std::string Entity Prefab VfxAsset Sound Texture DataAsset AnimClip Action、
//            HIKARI_ENUM で名前を付けた列挙。
//
// 例：
//   struct Enemy : Component {
//       HIKARI_COMPONENT(Enemy)
//       FIELD(float, hp, 30.0f, "体力", Range(1, 9999))
//       FIELD(VfxAsset, deathFx, {}, "倒れた時の効果")
//       STATE(float, stun, 0.0f)
//       void Update(float dt) override { ... }
//   };
#define HIKARI_COMPONENT(Name) HIKARI_DETAIL_COMPONENT(Name, ::HIKARI::RunIn::Play)
#define HIKARI_COMPONENT_EDITOR(Name) HIKARI_DETAIL_COMPONENT(Name, ::HIKARI::RunIn::PlayAndEditor)
#define HIKARI_SYSTEM(Name) HIKARI_DETAIL_SYSTEM(Name, ::HIKARI::RunIn::Play)
#define HIKARI_SYSTEM_EDITOR(Name) HIKARI_DETAIL_SYSTEM(Name, ::HIKARI::RunIn::PlayAndEditor)
#define HIKARI_DATA(Name) HIKARI_DETAIL_DATA(Name)
#define HIKARI_FIELD(type, name, init, ...) HIKARI_DETAIL_FIELD(type, name, init, "", false, __VA_ARGS__)
#define HIKARI_FIELD_AS(oldId, type, name, init, ...) HIKARI_DETAIL_FIELD(type, name, init, oldId, false, __VA_ARGS__)
#define HIKARI_STATE(type, name, init) HIKARI_DETAIL_FIELD(type, name, init, "", true, #name)
// 列挙の保存名（名前で保存するので、並べ替えても壊れない）。値は 0 から順に並ぶ列挙に限る：HIKARI_ENUM(EnemyKind, Melee, Ranged, Boss)
#define HIKARI_ENUM(Enum, ...) HIKARI_DETAIL_ENUM(Enum, __VA_ARGS__)

// システムを使う条件（任意。HIKARI_SYSTEM の後に書く）：場面にこれらの部品のどれかがあれば使う。書かなければ常に使う。
//   HIKARI_USES(Enemy, Spawner)
#define HIKARI_USES(...) HIKARI_DETAIL_USES(__VA_ARGS__)
// 同じ段の中で、このシステムをどのシステムの後に回すか（任意）。既定は登録の順。
//   HIKARI_AFTER(WaveSystem)
#define HIKARI_AFTER(...) HIKARI_DETAIL_AFTER(__VA_ARGS__)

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
#endif

// 項目の選択肢の型（マクロの引数で使う）。
struct Range {
    template <class Lo, class Hi>
        requires std::is_arithmetic_v<Lo> && std::is_arithmetic_v<Hi>
    constexpr Range(Lo lo_, Hi hi_) : lo(static_cast<float>(lo_)), hi(static_cast<float>(hi_)) {}
    float lo, hi;
};
struct Tip {
    constexpr explicit Tip(std::string_view text_) : text(text_) {}
    std::string_view text;
};
struct Group {
    constexpr explicit Group(std::string_view name_) : name(name_) {}
    std::string_view name;
};
enum class RunIn : uint8_t { Play, PlayAndEditor };

} // namespace HIKARI

// ============================================================================================
// 11. モジュールの入口：一行。
//   HIKARI_GAME("TD2_2")   —— どれか一つの .cpp に、名前空間の外で書く。DLL の入口とモジュール ID を作る。
//                             この DLL の HIKARI_COMPONENT / SYSTEM は全部このモジュールに属する（型名 TD2_2.Player）。
//                             機能の ID は "TD2_2.Game"（項目設定の enabledRuntimeFeatures に入れる）。
// ============================================================================================
#define HIKARI_GAME(ModuleId) HIKARI_DETAIL_GAME(ModuleId)

// ここから下は実装の詳細（detail 名前空間、HIKARI_DETAIL_* マクロ、テンプレートの定義）。ゲームを書く時は読まなくてよい。
#include "HIKARI/Game/Detail.inl"
