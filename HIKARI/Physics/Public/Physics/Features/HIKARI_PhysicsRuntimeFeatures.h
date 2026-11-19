#pragma once

#include <memory>

namespace HIKARI {

class IRuntimeFeature;

// 組み込み Feature の生成関数。カタログ構築と単体テストが個別に使う。
std::unique_ptr<IRuntimeFeature> CreateBuoyancyRuntimeFeature();
std::unique_ptr<IRuntimeFeature> CreatePhysicsRuntimeFeature();

} // namespace HIKARI
