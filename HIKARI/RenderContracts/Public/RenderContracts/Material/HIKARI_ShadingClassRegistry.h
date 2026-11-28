#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <string>
#include <vector>

#include "Core/Math/HIKARI_Math3D.h"
#include "RenderContracts/Material/HIKARI_MaterialGraphData.h"
#include "RenderContracts/Material/HIKARI_MaterialNodeDefinition.h"
#include "RenderContracts/Material/HIKARI_MaterialProgramFormat.h"

namespace HIKARI {

// 模块の着色の類（HIKARI/ShadingClass.hlsli で書いた前向き不透明の光の応答）の登記。進程に一つだけ持てる。
// 材質の図では、登記した名前の節点（MaterialNodeKind::ModuleShading）が類を選び、その入力の針脚が類の引数になる。
// 引数は材質 program の引数の塊の応答区（槽 0〜37）へ、資源は応答の資源の槽へ置かれ、類の HLSL は
// HikariShadingParameter / HikariShadingTextureWrap・Clamp で同じ槽を読む。

// 応答区の槽の数（Render3D の kGpuMaterialProgramResponseSlotCount と同じ）と、応答の資源の槽の数。
inline constexpr uint32_t kShadingClassParameterSlotCount = 38u;
inline constexpr uint32_t kShadingClassResourceSlotCount = 10u;
// 錨点（頭の中心など）を置く槽。xyz を網格着色器が頂点の関節で蒙皮して類へ渡す（HikariShadingAnchor）。
inline constexpr uint32_t kShadingClassAnchorSlot = 36u;

// 引数の一つ。節点の入力の針脚と、材質の引数（同じ値を図の引数や実行時の変更で与える）を兼ねる。
struct ShadingClassParameter {
    std::string pin;                                    // 節点の入力の針脚（例 "Threshold"）
    std::string parameterId;                            // 材質の引数の ID（例 "parameter.toonThreshold"）
    std::string displayName;                            // 編集器での名前（例 "Threshold"）
    MaterialValueType type = MaterialValueType::Float1; // Float1〜Float4
    MATH::Vec4 defaultValue{};
    uint32_t slot = 0u;                  // 応答区の槽（10 と 19 は引擎の描線と顔に落ちる髪の影が読むので使えない）
    uint32_t component = 0u;             // 槽の中の最初の成分（x = 0）
    std::string normalizedParameterId{}; // 登記が埋める（parameterId の大文字小文字と区切りを除いたもの）
};

// 資源の一つ（材質の資源 ID で引き、応答の資源の槽へ置く）。
struct ShadingClassResource {
    std::string resourceId; // 例 "resource.faceSdf"
    std::string displayName;
    MaterialResourceType type = MaterialResourceType::Texture2D;
    MaterialResourceSemantic semantic = MaterialResourceSemantic::Custom;
    uint32_t slot = 0u;
    bool srgb = false; // 色の貼り図（材質の資源の意味に依らず、この読み方で読む）
};

// 材質が引擎の節点（例 FresnelRim）も持つ時に立てる類の位（材質の shadingFeatures）。類はその節点の値を読める。
struct ShadingClassFeature {
    MaterialProgramCapability capability = MaterialProgramCapability::FresnelRim;
    uint32_t bit = 0u;
};

struct ShadingClassDescription {
    std::string moduleId;
    std::string nodeType;    // 材質の節点の安定名（資産に保存される）
    std::string displayName; // 編集器での節点の名前
    std::string summary;     // 節点の説明（一行）
    std::vector<ShadingClassParameter> parameters;
    std::vector<ShadingClassResource> resources;
    std::vector<ShadingClassFeature> features;
    std::filesystem::path shaderSource; // 類の HLSL（模块の中の絶対パス）
    bool vertexAmbient = false;         // 環境の拡散光を頂点ごとに読む（前向きの VertexGi の分割で描く）
    bool anchor = false;                // 槽 36 の xyz を錨点として使う（Float3 の引数を槽 36 の x に置く）
    bool screenLayers = false;          // 類が屏幕深度层を書く（HLSL に HikariShadeClassScreenLayers がある）
    bool overlay = false;               // 類が重ねを描く（HLSL に HikariShadeClassOverlay がある）
    bool outline = false;               // 類が描線の色を決める（HLSL に HikariShadeClassOutline がある）
    std::string version;                // 中身を変えたら上げる（その類の材質を編訳し直す）
};

// 登記する。同じ模块の登記し直しは置き換え、別の類が既にあれば断る。
bool RegisterShadingClass(ShadingClassDescription description, std::string& outError);
// 模块を外す時：その模块の類を外す（他の模块の類なら何もしない）。外した類の節点の定義は進程の間残る。
void UnregisterShadingClass(std::string_view moduleId) noexcept;
// 今の類（無ければ空）。
std::shared_ptr<const ShadingClassDescription> FindShadingClass() noexcept;
// 類の身元（"節点の名前@版@模块 ID"）。類の材質の program の同一性と、烹饪した材質を取り込み直すかの判定に使う。
std::string ShadingClassIdentity(const ShadingClassDescription& shadingClass);
// 身元の節点の名前（最初の @ の前。節点の名前に @ は使えない）。
std::string_view ShadingClassIdentityNode(std::string_view identity) noexcept;
// 類の引数と資源は材質の引数と資源を兼ねる。並びに無い類の引数（大文字小文字と区切りを無視して同じ ID が無いもの）と
// 資源を類の既定値で末尾に足す（類が後の版で足したものは前の版で作った図に無い）。材質 program は足した後で ID 順に並べる。
void AppendMissingShadingClassBindings(const ShadingClassDescription& shadingClass,
                                       std::vector<MaterialGraphParameterData>& parameters,
                                       std::vector<MaterialGraphResourceData>& resources);
// 類の節点の定義（MaterialNodeKind::ModuleShading。類が無ければ nullptr）。進程の間は消えない。
const MaterialNodeDefinition* FindShadingClassNodeDefinition() noexcept;
// 類の引数 ID と資源 ID の並び（類が無ければ空。進程の間は消えない）。
std::span<const std::string_view> GetShadingClassParameterIds() noexcept;
std::span<const std::string_view> GetShadingClassResourceIds() noexcept;
// 材質の引数 ID（大文字小文字と区切りを無視）から類の引数を引く。
const ShadingClassParameter* FindShadingClassParameter(const ShadingClassDescription& shadingClass,
                                                       std::string_view parameterId);

} // namespace HIKARI
