#pragma once

#include <cstdint>
#include <string_view>

#include "HIKARI/Project/GameProjectSdk.h"
#include "HIKARI/Project/ModelImportExtension.h"
#include "HIKARI/Project/ValueTypes.h"

namespace HIKARI {

// 模块の着色の類：前向き不透明の面の光の応答を、模块の HLSL（HIKARI/ShadingClass.hlsli で書く）で決める。
// 進程に一つだけ持てる（別の模块が先に登記していれば断られる）。材質の図では nodeType の名前の節点がこの類を選び、
// その入力の針脚が類の引数になる（取り込みの拡張は SetMaterialResponse の node にこの名前を渡す）。
// 類の HLSL は引擎が実行時に編む（前向きの光の分割と反射の捕获の変体ごと）。出来るまでと編めなかった時、類の面は
// 引擎の風格化の既定の応答で描かれる（面は消えない）。

// 引数の型（成分の数）。
enum class GameProjectShadingValueType : uint32_t {
    Float1 = 1,
    Float2 = 2,
    Float3 = 3,
    Float4 = 4,
};

// 引数の一つ。節点の入力の針脚と材質の引数を兼ねる。値は材質の引数の塊の応答区（槽 0〜37、各 float4）に置かれ、
// 類の HLSL は HikariShadingParameter(槽) で読む。槽 10 と 19 は引擎（描線と顔に落ちる髪の影）が使うので置けない。
// 類が受ける引擎の節点（GameProjectShadingClassFeature）の槽にも置けない。類の材質では、引擎の引数と同じ ID でも
// 類の引数として扱う。
struct GameProjectShadingClassParameter {
    std::string_view pin{};         // 節点の入力の針脚（例 "Threshold"）
    std::string_view parameterId{}; // 材質の引数 ID。"parameter." で始める（例 "parameter.toonThreshold"）
    std::string_view displayName{}; // 編集器での名前
    GameProjectShadingValueType type = GameProjectShadingValueType::Float1;
    GameProjectFloat4 defaultValue{};
    uint32_t slot = 0u;
    uint32_t component = 0u; // 槽の中の最初の成分（x = 0）
};

// 貼り図の読み方。
enum class GameProjectShadingTextureEncoding : uint32_t {
    Linear = 0, // 数値（SDF・遮罩など）
    Srgb = 1,   // 色（MatCap、色の Ramp など）
};

// 資源（2D の貼り図）の一つ。材質の資源 ID で引き、応答の資源の槽（0〜9）に置かれる。類の HLSL は
// HikariShadingTextureWrap / HikariShadingTextureClamp(槽, …) で読む（標本の仕方と mip は HLSL で決める）。
// 槽 4（材質の遮罩。類も読める）と 7（顔に落ちる髪の影の見え方）は引擎が置くので使えない。ID は重ねない。
struct GameProjectShadingClassResource {
    std::string_view resourceId{}; // "resource." で始める（例 "resource.faceSdf"）
    std::string_view displayName{};
    GameProjectShadingTextureEncoding encoding = GameProjectShadingTextureEncoding::Linear;
    uint32_t slot = 0u;
};

// 類と同じ材質に置ける引擎の節点。置かれた時、類は材質の shadingFeatures の bit 番目の位で知り
// （HikariShadingFeatures）、その節点の値を同じ引数の塊から読める。
enum class GameProjectShadingClassEngineNode : uint32_t {
    FresnelRim = 0, // 槽 6（色と強さ）と 7（Power・幅・光への揃え）
};

struct GameProjectShadingClassFeature {
    GameProjectShadingClassEngineNode node = GameProjectShadingClassEngineNode::FresnelRim;
    uint32_t bit = 0u; // 0〜31
};

struct GameProjectShadingClassDesc {
    uint32_t structSize = sizeof(GameProjectShadingClassDesc);
    // 2：outline を持つ（outline は構造体の末尾の詰め物に入るので、大きさでは見分けられない。1 の記述では読まない）。
    uint32_t version = 2u;
    // 材質の節点の安定名（資産に保存される）。英字で始め、英数字と . _ - : だけ。引擎の節点と同じ名前は使えない。
    std::string_view nodeType{};
    std::string_view displayName{}; // 編集器での節点の名前
    std::string_view summary{};     // 節点の説明（一行）
    // 類の HLSL（模块の包の中のファイルの絶対路径、UTF-8）。#include できるのは、そのファイルのフォルダの下と
    // 引擎の公开着色层（HIKARI/…）だけ。
    std::string_view shaderPathUtf8{};
    // 類の中身（HLSL・引数の並び）を変えたら上げる。材質の program の同一性に入り、以後その類の材質は別の program
    // として編訳される（引数の槽の並びは描く時に登記から取るので、烹饪済みの材質もそのまま新しい並びで読める）。
    std::string_view classVersion{};
    const GameProjectShadingClassParameter* parameters = nullptr;
    uint32_t parameterCount = 0u;
    const GameProjectShadingClassResource* resources = nullptr;
    uint32_t resourceCount = 0u;
    const GameProjectShadingClassFeature* features = nullptr;
    uint32_t featureCount = 0u;
    // 1：環境の拡散光を頂点ごとに読む（面の PS は探針を読まない）。
    uint32_t vertexAmbient = 0u;
    // 1：槽 36 の xyz を錨点（頭の中心など、束縛姿勢の位置）にする。網格着色器が頂点の関節で蒙皮し、類の HLSL は
    // HikariShadingAnchor で読む（槽 36 の x に Float3 の引数が要る）。
    uint32_t anchor = 0u;
    // 1：類が屏幕深度层（4 層。角色・頭髪・顔など、層の意味は類が決める）を書く。類の HLSL は
    //   uint HikariShadeClassScreenLayers(HikariShadingSurface surface)  // 第 i 位 = 第 i 層に入れる
    // を定義する。引擎は前向き不透明の前に類の面だけを描いて各層の最も近い面の深度を残し、前向きの類の HLSL は
    // HikariShadingScreenLayerDepth(層, uv) で読める（偏移した所の深度で縁の光・投影・内線を作る）。
    uint32_t screenLayers = 0u;
    // 1：類が重ねを描く。前向き不透明の後、引擎は類の面のうち手前の面に隠れた画素（深度が奥）だけをもう一度描き、
    // 類の HLSL の
    //   float4 HikariShadeClassOverlay(HikariShadingSurface surface)  // 表示参照の色と不透明度（0 で描かない）
    // で重ねる（眉眼を前髪に透かす、隠れた輪郭を薄く見せるなど）。屏幕深度层と場面の深度（HikariShadingSceneDepth）を
    // 読める。静止した網格が丸ごと隠れた時は前向きの可視の判定で外れ、重ねも描かれないことがある。
    // この構造体を変えた版の SDK では、模块を作り直す（大きさの合わない記述は断られる）。
    uint32_t overlay = 0u;
    // 1：類が描線の色を決める（version 2 から）。材質に描線の節点がある類の面（描くか・太さは節点の引数）で、引擎の
    // 幾何の描線の後に同じ殻をもう一度描き、類の HLSL の
    //   float4 HikariShadeClassOutline(HikariShadingSurface surface)  // 表示参照の色（a が 0 ならその画素は引擎の色のまま）
    // で塗り替える（貼り図の暗い色で描線を塗る、部位ごとに色を変えるなど）。前向き不透明の類の面だけ（深度を読む・半透明
    // の類の面と編集器の材質の見本は引擎の色）。二度目は深度を書かないので、背景の上で別の物の描線と重なる所では類の色が
    // 上に出ることがある。
    uint32_t outline = 0u;
};

// IGameProjectModule::RegisterImportExtensions の中で呼ぶ（模块を読むたびに、編集器・遊戯・無頭のどれでも呼ばれる）。
// 同じ模块が登記し直すと置き換え、模块を外すと類も外れる。形が違う・槽が重なる・別の模块が類を持っている時は
// false（理由は日志）。
HIKARI_GAME_PROJECT_SDK_API bool RegisterShadingClass(ImportExtensionCatalog& catalog,
                                                      const GameProjectShadingClassDesc& desc) noexcept;

} // namespace HIKARI
