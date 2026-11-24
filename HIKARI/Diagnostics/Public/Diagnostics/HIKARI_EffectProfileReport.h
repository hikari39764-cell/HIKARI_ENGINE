#pragma once

#include <functional>
#include <string>
#include <string_view>

#include <json.hpp>

namespace HIKARI::EFFECT_PROFILE {

// 資産の GUID から、人が読める名前（資産のパスなど）を引く。分からなければ空文字を返す。
using AssetNameResolver = std::function<std::string(std::string_view assetGuid)>;

// 溜めた記録のうち採取フレームの分を、資産ごとの表（assets）と流体域ごとの表（fluidDomains）にして返す。数はすべて
// 1 フレームあたりの平均で、実測・近似・按分・見積もりの別は semantics と各区間の名前に書く。まだ畳み込んでいない記録を
// 先に畳み込むので、Stop の前に 1 回呼ぶ。有効でなければ null を返す。
nlohmann::json BuildReport(const AssetNameResolver& nameOf);

} // namespace HIKARI::EFFECT_PROFILE
