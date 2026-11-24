#include "Scene/Vfx/HIKARI_VfxLayerHistory.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace HIKARI::VFX::PLAYBACK {
using namespace RENDER3D::PARTICLES;

static_assert(kMaxVfxHistorySamples <= kMaximumParticleHistoryRibbonSegments,
              "履歴の帯の区間数は描画側の打包の上限に収まる");
static_assert(kMaxVfxAfterimageSamples <= kMaximumParticleShapePoses, "残像の数は描画側の打包の上限に収まる");

namespace {
// 残すキーの上限（2 秒の履歴を 120 fps で持てる数）。超えた分は古い方から捨てる
constexpr size_t kMaximumKeys = 256;

MATH::Vec4 LerpColor(const MATH::Vec4& a, const MATH::Vec4& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
}

// 3 次 Hermite（h00 p0 + h10 h m0 + h01 p1 + h11 h m1）の重み
struct HermiteWeights {
    float p0, m0, p1, m1;
};

HermiteWeights Hermite(float s, float h) {
    const float s2 = s * s, s3 = s2 * s;
    return {2 * s3 - 3 * s2 + 1, (s3 - 2 * s2 + s) * h, -2 * s3 + 3 * s2, (s3 - s2) * h};
}
} // namespace

ParticleShapePose LayerHistory::Evaluate(float time) const {
    const auto upper =
        std::upper_bound(keys_.begin(), keys_.end(), time, [](float t, const Key& key) { return t < key.time; });
    if (upper == keys_.begin())
        return keys_.front().pose;
    if (upper == keys_.end())
        return keys_.back().pose;
    const size_t k = static_cast<size_t>(upper - keys_.begin()) - 1;
    const Key& a = keys_[k];
    const Key& b = keys_[k + 1];
    const float h = b.time - a.time;
    const float s = std::clamp((time - a.time) / h, 0.0f, 1.0f);
    // キー i の傾き：両隣があれば中心差分、端は隣の区間の傾き（最新キーで行き過ぎない）
    const auto slope = [&](size_t i, auto value) {
        const size_t lo = i > 0 ? i - 1 : i;
        const size_t hi = i + 1 < keys_.size() ? i + 1 : i;
        const float span = keys_[hi].time - keys_[lo].time;
        return std::array<float, 4>{
            (value(keys_[hi])[0] - value(keys_[lo])[0]) / span, (value(keys_[hi])[1] - value(keys_[lo])[1]) / span,
            (value(keys_[hi])[2] - value(keys_[lo])[2]) / span, (value(keys_[hi])[3] - value(keys_[lo])[3]) / span};
    };
    const HermiteWeights w = Hermite(s, h);
    const auto curve = [&](auto value) {
        const auto m0 = slope(k, value), m1 = slope(k + 1, value);
        const auto p0 = value(a), p1 = value(b);
        std::array<float, 4> out{};
        for (size_t c = 0; c < 4; ++c)
            out[c] = w.p0 * p0[c] + w.m0 * m0[c] + w.p1 * p1[c] + w.m1 * m1[c];
        return out;
    };
    const auto position = curve([](const Key& key) {
        return std::array<float, 4>{key.pose.position.x, key.pose.position.y, key.pose.position.z, 0.0f};
    });
    // 回転は符号をそろえて（キーを入れる時に済み）成分ごとに曲線で結び、正規化する
    const auto rotation = curve([](const Key& key) {
        return std::array<float, 4>{key.pose.rotation.x, key.pose.rotation.y, key.pose.rotation.z, key.pose.rotation.w};
    });
    ParticleShapePose pose = b.pose;
    pose.position = {position[0], position[1], position[2]};
    pose.rotation = MATH::NormalizeQ({rotation[0], rotation[1], rotation[2], rotation[3]});
    pose.scale = a.pose.scale + (b.pose.scale - a.pose.scale) * s;
    pose.color = LerpColor(a.pose.color, b.pose.color, s);
    pose.age = a.pose.age + (b.pose.age - a.pose.age) * s;
    pose.duration = a.pose.duration + (b.pose.duration - a.pose.duration) * s;
    return pose;
}

void LayerHistory::Project(const VfxHistoryData& settings, float time, ParticleEmitterSubmission& submission) {
    if (settings.mode == VfxHistoryMode::None) {
        Clear();
        return;
    }
    const auto current = CurrentShapePose(submission);
    const float interval = settings.duration / float(settings.samples - 1);
    if (live_ && (time < keys_.back().time || time - keys_.back().time > settings.duration ||
                  std::abs(interval - sampleInterval_) > 0.000001f ||
                  MATH::Length(current.position - keys_.back().pose.position) > settings.breakDistance))
        Clear();
    if (submission.overrides.enabled) {
        if (!live_) {
            keys_.clear();
            anchor_ = time;
            sampleInterval_ = interval;
        }
        Key key{time, current};
        if (!keys_.empty()) {
            const auto& q = keys_.back().pose.rotation;
            auto& r = key.pose.rotation;
            if (q.x * r.x + q.y * r.y + q.z * r.z + q.w * r.w < 0)
                r = {-r.x, -r.y, -r.z, -r.w};
        }
        if (!keys_.empty() && time <= keys_.back().time)
            keys_.back() = key;
        else
            keys_.push_back(key);
        live_ = true;
    } else
        live_ = false;
    // 窓（time - duration 以降）の補間に要るキーだけ残す。窓の始まりを含む区間の始点と、その接線の分の 1 つ前まで
    const float windowStart = time - settings.duration;
    while (keys_.size() > 2 && keys_[2].time <= windowStart)
        keys_.erase(keys_.begin());
    if (keys_.size() > kMaximumKeys)
        keys_.erase(keys_.begin(), keys_.end() - kMaximumKeys);

    // 固定間隔の格子（anchor_ + j * interval）で、窓の中かつ最新キーまでのサンプルを曲線から作る
    samples_.clear();
    if (!keys_.empty()) {
        const float first = (std::max)(windowStart, keys_.front().time);
        long long j = static_cast<long long>(std::ceil((first - anchor_) / interval - 0.0001f));
        long long last = static_cast<long long>(std::floor((keys_.back().time - anchor_) / interval + 0.0001f));
        j = (std::max)(j, last - static_cast<long long>(settings.samples) + 1);
        for (; j <= last; ++j) {
            const float t = anchor_ + static_cast<float>(j) * interval;
            if (time - t <= settings.duration + 0.000001f)
                samples_.push_back({t, Evaluate(t)});
        }
    }

    const bool trail = settings.mode == VfxHistoryMode::Trail;
    // 帯の辺の端（層の局所 X の ±ribbonWidth/2）
    const auto edge = [&](const ParticleShapePose& pose, float side) {
        const auto matrix = MATH::Mat4::TRS(pose.position, pose.rotation, pose.scale);
        const auto point = matrix.TransformPoint({side * submission.render.ribbonWidth * 0.5f, 0, 0, 1});
        return MATH::Vec3{point.x, point.y, point.z};
    };
    auto head = current;
    if (settings.speedFadeEnd > 0 && !samples_.empty()) {
        // 速さで見せる：前の点からの動き（帯は両端の速い方、残像は位置）が遅い所を消す。最初の点は次の点への動き
        const auto speedFade = [&](const ParticleShapePose& from, const ParticleShapePose& to, float seconds) {
            const float moved = trail ? (std::max)(MATH::Length(edge(to, -1) - edge(from, -1)),
                                                   MATH::Length(edge(to, 1) - edge(from, 1)))
                                      : MATH::Length(to.position - from.position);
            const float t = std::clamp((moved / seconds - settings.speedFadeStart) /
                                           (settings.speedFadeEnd - settings.speedFadeStart),
                                       0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        };
        const bool headMoves = live_ && time - samples_.back().time > 0.0001f;
        std::vector<float>& weights = speedWeights_;
        weights.assign(samples_.size(), 1.0f);
        for (size_t i = 0; i < samples_.size(); ++i) {
            if (i > 0)
                weights[i] = speedFade(samples_[i - 1].pose, samples_[i].pose, samples_[i].time - samples_[i - 1].time);
            else if (samples_.size() > 1)
                weights[i] = speedFade(samples_[0].pose, samples_[1].pose, samples_[1].time - samples_[0].time);
            else if (headMoves)
                weights[i] = speedFade(samples_[0].pose, current, time - samples_[0].time);
        }
        head.color.w *=
            headMoves ? speedFade(samples_.back().pose, current, time - samples_.back().time) : weights.back();
        for (size_t i = 0; i < samples_.size(); ++i)
            samples_[i].pose.color.w *= weights[i];
    }

    submission.shapePoses.reserve(settings.samples);
    const auto fade = [&](const Key& sample) {
        auto pose = sample.pose;
        const float t = std::clamp(1.0f - (time - sample.time) / settings.duration, 0.0f, 1.0f);
        pose.scale = pose.scale * (settings.tailWidth + (1 - settings.tailWidth) * t);
        pose.color.x *= settings.tailColor.x + (1 - settings.tailColor.x) * t;
        pose.color.y *= settings.tailColor.y + (1 - settings.tailColor.y) * t;
        pose.color.z *= settings.tailColor.z + (1 - settings.tailColor.z) * t;
        pose.color.w *=
            std::pow(t * t * (3 - 2 * t), settings.fadePower) * (settings.tailColor.w + (1 - settings.tailColor.w) * t);
        return pose;
    };
    if (settings.mode == VfxHistoryMode::Afterimage) {
        for (const auto& sample : samples_) {
            if (submission.shapePoses.size() + 1 >= settings.samples || time - sample.time < interval * 0.5f)
                continue;
            submission.shapePoses.push_back(fade(sample));
        }
        if (live_)
            submission.shapePoses.push_back(head);
    } else {
        submission.render.shape = ParticleRenderShape::HistoryRibbon;
        for (size_t i = 0; i < samples_.size(); ++i) {
            const auto from = fade(samples_[i]);
            const auto to = i + 1 < samples_.size() ? fade(samples_[i + 1]) : head;
            if (i + 1 == samples_.size() && !live_)
                break;
            const auto a = edge(from, -1), b = edge(from, 1), c = edge(to, 1), d = edge(to, -1);
            if (MATH::Length(a - d) + MATH::Length(b - c) < 0.00001f)
                continue;
            auto segment = to;
            segment.corners = {a, b, c, d};
            segment.position = (a + b + c + d) * 0.25f;
            float radius = 0;
            for (const auto& p : segment.corners)
                radius = (std::max)(radius, MATH::Length(p - segment.position));
            segment.scale = {radius * 2, 0, 0}; // AS の球境界は全四隅を包含する。
            segment.startColor = from.color;
            segment.color.w = 1;
            segment.edgeAlpha = {from.color.w, to.color.w};
            segment.uvRange = {1.0f - (time - samples_[i].time) / settings.duration,
                               i + 1 < samples_.size() ? 1.0f - (time - samples_[i + 1].time) / settings.duration
                                                       : 1.0f};
            submission.shapePoses.push_back(segment);
            if (submission.shapePoses.size() >= settings.samples)
                break;
        }
    }
    submission.overrides.enabled = submission.shapePoses.empty() ? 0u : 1u;
}
} // namespace HIKARI::VFX::PLAYBACK
