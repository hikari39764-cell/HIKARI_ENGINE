#pragma once

#include "Scene/Features/HIKARI_RuntimeFeatureCatalog.h"

namespace HIKARI {

// 引擎自带の全 Feature を載せたカタログ。各 Feature の生成関数はそれぞれの機能のヘッダにある。
RuntimeFeatureCatalog CreateBuiltInRuntimeFeatureCatalog();

} // namespace HIKARI
