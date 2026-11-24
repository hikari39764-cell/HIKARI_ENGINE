#pragma once

#include <chrono>
#include <cstdint>
#include <span>
#include <string_view>

namespace HIKARI::EFFECT_PROFILE {

// 特効資産ごとの耗時の記録（性能捕獲の perEffect）。普段は無効で、有効でなければ呼び出し側は読み 1 回の分岐だけで抜ける。
// 実例（再生の namespace・slot・世代）を単位に、CPU（Update・Prepare・Record）と GPU（模擬・圧縮・描画・流体の解算）の時間と
// 生きている粒子数を溜め、採取フレームの分だけ資産ごとに畳み込んで摘要にする。
// GPU の時間は読み戻しで数フレーム遅れて届くので、フレーム番号で引ける 8 フレームの輪に置いて、遅れて届く値を同じ番号へ足す。
// 書き込みはどのスレッドからでもよい（有効な間だけ短いロックを取る）。

// 実例の鍵。ParticleEmitterInstanceKey から層の番号を除いたもの。
struct InstanceKey {
    uint64_t playbackNamespace = 0u;
    uint32_t playbackSlot = 0u;
    uint32_t playbackGeneration = 0u;

    bool operator==(const InstanceKey&) const noexcept = default;
};

// GPU の区間の種類。Compact の区間は 1 フレームに 1 つ以上あり、実例の容量の比で分けて数える。FluidSimulation の
// 区間の tag は流体域の行（BeginFluidDomain の戻り値）、ほかは実例の行（FindOrAddInstance の戻り値）。
enum class GpuKind : uint8_t { Simulation, Draw, Compact, FluidSimulation, Count };

enum class CpuKind : uint8_t { Update, Prepare, Record, Count };

// 通道の合計（GPU 計時の pass の合計）。実例ごとの合計との差が「どの実例にも付けられなかった分」になる。
enum class PassKind : uint8_t { ParticleSimulation, ParticleDraw, FluidSimulation, FluidRender, Count };

inline constexpr uint32_t kNoTag = UINT32_MAX;
// 1 フレームの記録に持つ実例と流体域の行の上限（溢れた分は捨てて数える）。
inline constexpr uint32_t kMaximumInstanceRows = 4096u;
inline constexpr uint32_t kMaximumFluidRows = 256u;
// フレーム番号で引ける記録の輪の長さ。GPU の読み戻しは数フレーム遅れるので、それより長く持つ。
inline constexpr uint32_t kRingFrames = 8u;

namespace detail {
inline bool gEnabled = false;
}

inline bool IsEnabled() noexcept { return detail::gEnabled; }

// 流体域 1 つの 1 フレームの様子（FluidDomainStats から写す）。
struct FluidDomainSample {
    uint32_t cells[3]{};
    uint32_t levels = 0u;
    uint64_t bytes = 0u;
    uint32_t activeBricks = 0u;
    uint32_t totalBricks = 0u;
    uint32_t stepsThisFrame = 0u;
    uint32_t lod = 0u;
    uint32_t budgetLevel = 0u;
    bool frozen = false;
    bool asleep = false;
    // FluidBudget の見積もり（このフレームに解いた域だけ。眠っている・止めた域は 0）。
    double estimatedSolveMs = 0.0;
};

// GPU の区間 1 つの結果（GPU_PROFILE の読み戻しが渡す）。
struct GpuSpanResult {
    GpuKind kind = GpuKind::Simulation;
    uint32_t tag = kNoTag;
    double ms = 0.0;
};

// 有効にして、溜めたものを捨てる。無効にする Stop も溜めたものを捨てる（摘要は Stop の前に作る）。
void Start();
void Stop();
// 採取するフレームに印を付ける（熱身のフレームと区間の外のフレームは畳み込まない）。
void MarkSampledFrame(uint64_t frame);

// 実例を登録して行の番号（tag）を返す。同じフレームの二度目は同じ番号を返し、層の数は上書きする。
uint32_t RegisterInstance(uint64_t frame, const InstanceKey& key, std::string_view assetGuid, uint32_t layers,
                          uint32_t fluidLayers);
// 登録の無い実例（遅れて届いた入力や直接再生）の行は、無ければ作る。資産は後から登録された鍵で引く。
uint32_t FindOrAddInstance(uint64_t frame, const InstanceKey& key);
void AddCpuMs(uint64_t frame, uint32_t tag, CpuKind kind, double ms);
// 圧縮の区間の按分の重み（実例の容量）。同じ実例の複数の層は足される。
void AddCompactWeight(uint64_t frame, uint32_t tag, uint32_t weight);
// 存活粒子数の回読（実例の合計）。frame は粒子が書かれたフレーム。
void SubmitAlive(uint64_t frame, uint32_t tag, uint32_t aliveParticles);

// 流体域の行を作って tag を返す。解算の区間の tag にそのまま使う。
uint32_t BeginFluidDomain(uint64_t frame, const InstanceKey& key, uint32_t layerIndex);
void SetFluidDomain(uint64_t frame, uint32_t tag, const FluidDomainSample& sample);
// この域を描いた（描画の合計の按分に入る）。weight は描画の費用の見込み（格の数 × 占有の割合）。
void MarkFluidDomainRendered(uint64_t frame, uint32_t tag, double weight);

// GPU の読み戻しが、frame のフレームの区間と通道の合計を渡す。passTotalMs は PassKind の並び。
void SubmitGpuFrame(uint64_t frame, std::span<const GpuSpanResult> spans, const double (&passTotalMs)[4],
                    uint32_t overflowSpans);

// 計測の道具が作った tag 付きの query heap の数（有効でなければ作らないことの確認用）。
void NoteTaggedHeapCreated() noexcept;
uint32_t TaggedHeapCount() noexcept;

// 生きている間だけ時間を測って実例の行へ足す。有効でなければ何もしない。
class ScopedCpuTime {
public:
    ScopedCpuTime(uint64_t frame, uint32_t tag, CpuKind kind) noexcept {
        if (tag != kNoTag && IsEnabled()) {
            frame_ = frame;
            tag_ = tag;
            kind_ = kind;
            begin_ = std::chrono::steady_clock::now();
            active_ = true;
        }
    }
    ~ScopedCpuTime() {
        if (active_) {
            AddCpuMs(frame_, tag_, kind_,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin_).count());
        }
    }
    ScopedCpuTime(const ScopedCpuTime&) = delete;
    ScopedCpuTime& operator=(const ScopedCpuTime&) = delete;

private:
    std::chrono::steady_clock::time_point begin_{};
    uint64_t frame_ = 0u;
    uint32_t tag_ = kNoTag;
    CpuKind kind_ = CpuKind::Update;
    bool active_ = false;
};

} // namespace HIKARI::EFFECT_PROFILE
