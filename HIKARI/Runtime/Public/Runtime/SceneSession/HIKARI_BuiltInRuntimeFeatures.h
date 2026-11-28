#pragma once

#include <memory>

#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"

namespace HIKARI {

class IRuntimeFeature;

// 引擎自带の全 Feature を載せたカタログ。各 Feature の生成関数はそれぞれの機能のヘッダにある。
RuntimeFeatureCatalog CreateBuiltInRuntimeFeatureCatalog();

// 場面の切り替えの窓口（SceneTransitionBus）を使う Feature は Runtime が持つ。
std::unique_ptr<IRuntimeFeature> CreateSceneFlowRuntimeFeature();

} // namespace HIKARI
