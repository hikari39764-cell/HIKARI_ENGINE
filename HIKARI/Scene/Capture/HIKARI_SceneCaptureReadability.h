#pragma once

#include <algorithm>
#include <array>

#include "Render3D/ScreenSpace/HIKARI_ScreenReadability.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_ModelBounds.h"
#include "Scene/Capture/HIKARI_SceneCaptureService.h"
#include "Scene/Components/Rendering/Model/HIKARI_ModelComponent.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"
#include "Scene/HIKARI_PresentationTransformService.h"
#include "Scene/HIKARI_RuntimeObjectActivityService.h"

namespace HIKARI::SCENE_CAPTURE {

// 結び付けの面（モデルの静的な節点にある、薄く平らな四角のプリミティブ）一枚ぶん。四隅は世界座標で、並びは面の
// (s, t) が (0,0)、(1,0)、(1,1)、(0,1) の順。low / high / extent は bounds の各軸、u / v は面を張る二軸の番号。
struct CaptureSurfaceQuad {
    const SceneCaptureMaterialBinding& binding;
    const MeshPrimitive& primitive;
    float low[3]{};
    float high[3]{};
    float extent[3]{};
    int u = 0;
    int v = 0;
    std::array<MATH::Vec3, 4> corners{};
};

// 結び付けの面を一枚ずつ visit に渡す。accept は適用済みの結び付けのうち、集める対象を選ぶ。visit が false を返したら
// そこで終わる（上限に達した時など）。
template <class AcceptBinding, class Visit>
void ForEachCaptureSurfaceQuad(World& world, SceneCaptureService& captures, AcceptBinding&& accept, Visit&& visit) {
    const auto* presentation = world.Services().Find<PresentationTransformService>();
    const auto* activity = world.Services().Find<RuntimeObjectActivityService>();
    for (const auto& binding : captures.Bindings()) {
        if (!binding.applied || !accept(binding))
            continue;
        auto* object = world.FindObject(binding.modelObject);
        auto* model = object ? object->GetComponent<ModelComponent>() : nullptr;
        const auto* asset = model ? model->GetModelAsset() : nullptr;
        if (!model || !model->IsVisible() || !asset ||
            (activity && activity->Get(object->GetRuntimeHandle()) == GameProjectRuntimeActivity::SuspendedHidden))
            continue;
        Transform3D transform{};
        if (!world.TryGetWorldTransform(object->GetRuntimeHandle(), transform))
            continue;
        auto worldMatrix = transform.GetWorldMatrix();
        if (presentation)
            (void)presentation->TryGetWorldMatrix(object->GetRuntimeHandle(), worldMatrix);
        const auto visibility = model->ResolveRuntimeNodeVisibilityMask(*asset);
        // 節点の置き方は局所行列を親から積んで求める（globalBindMatrix は骨格用で静的な節点には入っておらず、
        // それを使うと四隅が原点へ潰れて投影で捨てられ、画面の保護が一枚も効かなかった）。
        const auto nodeGlobals = BOUNDS::BuildModelNodeGlobals(*asset);
        for (size_t nodeIndex = 0; nodeIndex < asset->nodes.size(); ++nodeIndex) {
            const auto& node = asset->nodes[nodeIndex];
            if (node.meshIndex < 0 || static_cast<size_t>(node.meshIndex) >= asset->meshes.size() ||
                node.skinIndex >= 0 || (!visibility.empty() && !visibility[nodeIndex]))
                continue;
            for (const auto& primitive : asset->meshes[node.meshIndex].primitives) {
                if (primitive.materialIndex != binding.resolvedMaterialIndex ||
                    primitive.layout != VertexLayoutKind::StaticPNTT)
                    continue;
                CaptureSurfaceQuad quad{binding, primitive};
                const auto& bounds = primitive.bounds;
                quad.low[0] = bounds.min.x, quad.low[1] = bounds.min.y, quad.low[2] = bounds.min.z;
                quad.high[0] = bounds.max.x, quad.high[1] = bounds.max.y, quad.high[2] = bounds.max.z;
                for (int axis = 0; axis < 3; ++axis)
                    quad.extent[axis] = quad.high[axis] - quad.low[axis];
                const int thin = static_cast<int>(std::min_element(quad.extent, quad.extent + 3) - quad.extent);
                quad.u = (thin + 1) % 3;
                quad.v = (thin + 2) % 3;
                if (quad.extent[quad.u] < .00001f || quad.extent[quad.v] < .00001f ||
                    quad.extent[thin] > (std::min)(quad.extent[quad.u], quad.extent[quad.v]) * .02f)
                    continue;
                const auto matrix = worldMatrix * nodeGlobals[nodeIndex];
                constexpr float signs[4][2]{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
                // 画面の四辺いっぱいを保護する（内側へ縮めると縁の帯に主画面の網点などが残る）。境は shader が 1.5 画素で均す。
                for (uint32_t corner = 0; corner < 4; ++corner) {
                    float p[]{(quad.low[0] + quad.high[0]) * .5f, (quad.low[1] + quad.high[1]) * .5f,
                              (quad.low[2] + quad.high[2]) * .5f};
                    p[quad.u] += quad.extent[quad.u] * .5f * signs[corner][0];
                    p[quad.v] += quad.extent[quad.v] * .5f * signs[corner][1];
                    const auto point = matrix.TransformPoint({p[0], p[1], p[2], 1});
                    quad.corners[corner] = {point.x, point.y, point.z};
                }
                if (!visit(quad))
                    return;
            }
        }
    }
}

// 場景キャプチャを映す平らな面の四隅を集める。requiredFlags が 0 でなければ、その印を全部持つ結び付けの面だけ
// （ProtectReadability は後処理の保護用、Unstyled はキャプチャの描き方を受けない面）、0 なら結んだ面全部（時間方向の
// upscaler に、面の動きと映る中身の動きが合わない画素を知らせる用）。
inline RENDER3D::ScreenReadabilityWorldFrame CollectCaptureSurfaces(World& world, SceneCaptureService& captures,
                                                                    uint32_t requiredFlags) {
    RENDER3D::ScreenReadabilityWorldFrame frame{};
    ForEachCaptureSurfaceQuad(
        world, captures,
        [requiredFlags](const SceneCaptureMaterialBinding& binding) {
            return (binding.flags & requiredFlags) == requiredFlags;
        },
        [&frame](const CaptureSurfaceQuad& quad) {
            if (frame.count == RENDER3D::kScreenReadabilityCandidateCount)
                return false;
            frame.regions[frame.count++] = quad.corners;
            return true;
        });
    return frame;
}

// protectedOnly なら ProtectReadability の面だけ、そうでなければ結んだ面全部。
inline RENDER3D::ScreenReadabilityWorldFrame CollectScreenReadability(World& world, SceneCaptureService& captures,
                                                                     bool protectedOnly = true) {
    return CollectCaptureSurfaces(world, captures,
                                  protectedOnly ? GameProjectSceneCaptureMaterialBindingFlags(
                                                      GameProjectSceneCaptureMaterialBindingFlag::ProtectReadability)
                                                : 0u);
}

} // namespace HIKARI::SCENE_CAPTURE
