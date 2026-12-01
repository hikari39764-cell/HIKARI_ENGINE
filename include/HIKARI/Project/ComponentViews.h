#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "HIKARI/Project/DecalTypes.h"
#include "HIKARI/Project/GameProjectSdk.h"
#include "HIKARI/Project/LightTypes.h"
#include "HIKARI/Project/ModelImportExtension.h"
#include "HIKARI/Project/PresentationTypes.h"
#include "HIKARI/Project/WorldSpriteTypes.h"
#include "HIKARI/Project/WorldTextTypes.h"
#include "HIKARI/Project/WorldTypes.h"

namespace HIKARI {

class ObjectView;

// ObjectView::GetLight/GetDecal/GetModel/GetWorldSprite/GetWorldText から取得する、
// 既存の組み込みコンポーネントへの非所有ビュー。World 所有スレッドでのみ有効。
// 変更は実行時のみで Scene 文書へは保存されない（World 再構築後は再適用する）。
// 変更系はすべて GameProjectWorldResult を返し、対象コンポーネントが無い場合は Unsupported。

class LightView {
public:
    LightView() = default;
    // outState の size/version を初期化してから呼ぶ。対応外のヘッダーは false で変更しない。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetState(GameProjectLightState& outState) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ApplyPatch(const GameProjectLightPatch& patch) const noexcept;

private:
    friend class ObjectView;
    explicit LightView(GameProjectObjectHandle object) noexcept : object_(object) {}
    GameProjectObjectHandle object_{};
};

class DecalView {
public:
    DecalView() = default;
    // outState の size/version を初期化してから呼ぶ。対応外のヘッダーは false で変更しない。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetState(GameProjectDecalState& outState) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ApplyPatch(const GameProjectDecalPatch& patch) const noexcept;

private:
    friend class ObjectView;
    explicit DecalView(GameProjectObjectHandle object) noexcept : object_(object) {}
    GameProjectObjectHandle object_{};
};

class ModelView {
public:
    ModelView() = default;
    // 今の模型（資産 ID）と、選んでいる材質集（選んでいなければ空）。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetAppearance(GameProjectModelAppearance& outAppearance) const noexcept;
    // 模型と材質集を実行時だけ替える（衣装の着せ替えなど）。替えた後は、その模型を場面に置いた時と同じ状態になる：
    // 網格・骨格・節点・揺れもの・取り込みの拡張・材質が全部新しい模型のものになり、同じ名前の片段は続けて再生する。
    // materialSetAssetGuid は、指定するならその模型の材質集（別の模型のものは InvalidAsset）。空は「名指ししない」：
    // 模型を替えた時は模型に付いた既定の材質集になり、模型を替えない時は名指しを外すだけ（名指しの無い今の状態は
    // そのまま）。初めて使う模型はこの呼び出しの中で同期で読む。模型・材質集が無い・読めない時は InvalidAsset で、
    // 何も変えない。形を自分で作る物体（ProceduralMesh）は Unsupported。
    // 模型を替えると、前の模型の番号・名前で指していた実行時の状態（SetMaterialColorOverride / SetMaterialParameter /
    // SetMaterialTexture、SetNodeVisibility、摆動骨の鎖の調整）は消えるので、要るものは呼び出した側が設定し直す。
    // 表情・形態目標の重みは名前で残る。同じ模型で材質集だけ替えた時は、SetMaterialParameter / SetMaterialTexture の
    // 値を新しい材質へ書き直す。今と同じ内容なら何もしない（毎フレーム呼んでよい）。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult
    ApplyAppearance(const GameProjectModelAppearance& appearance) const noexcept;
    // 材質槽 materialIndex の色を実行時だけ変える（受けた攻撃で一瞬光らせる等）。制作時の上書きが無い槽は、
    // 取り込んだ材質の写し（テクスチャはモデルのまま）を作ってから変える。資産と Scene 文書は変えない。
    // 発光は画面基準：emissiveColor × emissiveStrength の 1 が露出後の白で、昼でも夜でも同じ明るさに見える（周りは
    // 照らさない）。色は 0〜64、opacity は 0〜1 に丸める。槽が無い・モデルが読めていない時は InvalidRequest / Unsupported。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetMaterialColorOverride(uint32_t materialIndex,
                                                                                GameProjectFloat3 baseColor,
                                                                                float opacity,
                                                                                GameProjectFloat3 emissiveColor,
                                                                                float emissiveStrength) const noexcept;
    // 取り込んだ材質の名前から材質槽の番号を引く。無ければ false。
    HIKARI_GAME_PROJECT_SDK_API bool TryFindMaterialIndex(std::string_view materialName,
                                                          uint32_t& outMaterialIndex) const noexcept;
    // 節点の静止姿勢の位置（模型空間。蒙皮の関節は逆バインド行列から）。束縛姿勢の空間で与える材質の値
    // （例 parameter.toonFaceCenter）を骨から求める時に使う。節点が無ければ false。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetNodeRestPosition(std::string_view nodeName,
                                                            GameProjectFloat3& outPosition) const noexcept;
    // 材質槽が今描いている色を読む。outColor の size/version を初期化してから呼ぶ。槽が無ければ false。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetMaterialColor(uint32_t materialIndex,
                                                         GameProjectModelMaterialColor& outColor) const noexcept;
    // SetMaterialColorOverride の前の色へ戻す。上書きしていない槽は何もせず Success。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult
    ClearMaterialColorOverride(uint32_t materialIndex) const noexcept;
    // 材質槽 materialIndex の材質の引数を実行時だけ変える（材質グラフの引数 ID、例 "parameter.toonShadowColor"）。
    // 値は引数の型の成分だけ読む（Float1 は x、色は xyz）。資産と Scene 文書は変えない。引数を持つのは制作時に材質を
    // 上書きした槽だけで、取り込んだままの槽は Unsupported（色は SetMaterialColorOverride）。知らない ID・槽は
    // InvalidRequest。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetMaterialParameter(uint32_t materialIndex,
                                                                            std::string_view parameterId,
                                                                            GameProjectFloat4 value) const noexcept;
    // 材質槽 materialIndex の貼り図を実行時だけ差し替える（材質グラフの資源 ID、例 "resource.baseColor"、貼り図は
    // 貼り図資産の GUID）。制作時の上書きが無い槽は、初めて呼んだ時に取り込んだ材質の写しを作る。貼り図は一度読むと
    // 覚えるので、使ったことのある貼り図へ戻す時は読み直さない（切り替えを速くしたい貼り図は先に一度当てておく）。
    // 資源・貼り図・槽が無ければ InvalidRequest。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetMaterialTexture(
        uint32_t materialIndex, std::string_view resourceId, std::string_view textureAssetGuid) const noexcept;
    // 模型の取り込みで残った glTF の拡張（例 "VRMC_vrm"、ModelImportExtension.h）の原文か処理器の資料を buffer へ写す
    // （終わりの 0 は付けない）。戻り値は全体の長さで、capacity が足りなければ写さずに長さだけ返す。無ければ 0。
    HIKARI_GAME_PROJECT_SDK_API size_t CopyImportExtension(std::string_view extensionName,
                                                           GameProjectModelImportExtensionPart part, char* buffer,
                                                           size_t capacity) const noexcept;
    // 名前が完全一致する最初のノードの描画可否。アニメーション・衝突・変換は変えない。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult
    SetNodeVisibility(std::string_view nodeName, bool visible,
                      GameProjectModelNodeVisibilityScope scope =
                          GameProjectModelNodeVisibilityScope::NodeAndDescendants) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ClearNodeVisibility(std::string_view nodeName) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ClearAllNodeVisibility() const noexcept;
    // 表情（VRM の preset 名 happy・blink・aa など、または custom 名）の重みを実行時だけ設定する（描画では 0〜1）。
    // Scene 文書は変えない。作者が場面に保存した同じ表情より優先する。瞬き・視線・口は他の表情の override に従う。
    // 表情の無いモデル・名前は InvalidRequest、モデルが読めていない時は Unsupported。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetExpressionWeight(std::string_view expressionName,
                                                                           float weight) const noexcept;
    // 形態目標（blend shape）の重みを名前で実行時だけ設定する（その名前を持つ全ての網格）。表情の後に上書きする。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetMorphTargetWeight(std::string_view targetName,
                                                                            float weight) const noexcept;
    // 実行時の表情・形態目標の設定を全て外す（作者が場面に保存した設定に戻る）。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ClearMorphWeights() const noexcept;
    // 摆動骨の鎖（模型の鎖の名前）を実行時だけ調整する：止める、刚度・阻力・重力の倍率（0〜16）。Scene 文書は変えない。
    // 隠した節点（SetNodeVisibility）が根の鎖は設定に関わらず解かない。鎖の無い名前は InvalidRequest。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetSpringChain(std::string_view chainName, bool enabled,
                                                                      float stiffnessScale, float dragScale,
                                                                      float gravityScale) const noexcept;
    // 鎖の今の設定（実行時 → 作者 → 既定）。鎖が無ければ false。
    HIKARI_GAME_PROJECT_SDK_API bool TryGetSpringChain(std::string_view chainName, bool& outEnabled,
                                                       float& outStiffnessScale, float& outDragScale,
                                                       float& outGravityScale) const noexcept;
    // 実行時の鎖の調整を全て外す（作者の設定に戻る）。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ClearSpringChains() const noexcept;
    // 揺れを今の姿勢から始め直す（瞬間移動の直後など。前の位置へ引きずられない）。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ResetSpringBones() const noexcept;
    // Bits 0..30 はプロジェクト分類、bit 31 は予約。0 は自動分類。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetPostGroupMask(uint32_t mask) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult ClearPostGroupMask() const noexcept;

private:
    friend class ObjectView;
    explicit ModelView(GameProjectObjectHandle object) noexcept : object_(object) {}
    GameProjectObjectHandle object_{};
};

class WorldSpriteView {
public:
    WorldSpriteView() = default;
    HIKARI_GAME_PROJECT_SDK_API bool TryGetState(GameProjectWorldSpriteState& outState) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetTexture(std::string_view textureAssetGuid) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult
    ApplyPatch(const GameProjectWorldSpritePatch& patch) const noexcept;

private:
    friend class ObjectView;
    explicit WorldSpriteView(GameProjectObjectHandle object) noexcept : object_(object) {}
    GameProjectObjectHandle object_{};
};

class WorldTextView {
public:
    WorldTextView() = default;
    HIKARI_GAME_PROJECT_SDK_API bool TryGetState(GameProjectWorldTextState& outState) const noexcept;
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult
    ApplyPatch(const GameProjectWorldTextPatch& patch) const noexcept;
    // UTF-8 は呼び出し中にコピーされる。空のフォントは制作時のフォントを保つ。
    HIKARI_GAME_PROJECT_SDK_API GameProjectWorldResult SetContent(std::string_view text,
                                                                  std::string_view fontAssetPath = {}) const noexcept;

private:
    friend class ObjectView;
    explicit WorldTextView(GameProjectObjectHandle object) noexcept : object_(object) {}
    GameProjectObjectHandle object_{};
};

static_assert(std::is_trivially_copyable_v<LightView>);
static_assert(std::is_trivially_copyable_v<DecalView>);
static_assert(std::is_trivially_copyable_v<ModelView>);
static_assert(std::is_trivially_copyable_v<WorldSpriteView>);
static_assert(std::is_trivially_copyable_v<WorldTextView>);

} // namespace HIKARI
