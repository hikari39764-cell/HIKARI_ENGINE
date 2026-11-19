#pragma once

#include <memory>

namespace HIKARI {

class IRuntimeFeature;

// 組み込み Feature の生成関数。カタログ構築と単体テストが個別に使う。
std::unique_ptr<IRuntimeFeature> CreateCameraRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateLightingRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateRenderingRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateSceneFlowRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateSequenceRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateVfxRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreateWaterRuntimeFeature();

} // namespace HIKARI
