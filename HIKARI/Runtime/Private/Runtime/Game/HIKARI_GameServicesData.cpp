// ゲーム層のサービス：Params（ゲーム全体の値。UI の型紙・演出が読む結び付けの値へも書く）、データ資産（HIKARI_DATA を
// モジュール資産から読む）、Save（HIKARI_DATA を保存の枠へ JSON で）。
// 引擎の資産・結び付けのヘッダーは HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Assets/Module/HIKARI_ModuleAssetStore.h"
#include "Scene/Binding/HIKARI_RuntimeBindingStore.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include <string>
#include <unordered_map>
#include <unordered_set>

#include <json.hpp>

#include "Core/HIKARI_Logger.h"
#include "HIKARI/Project/GameFlowViews.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI::GAME {
namespace {

// 結び付けの値に書く時の書き手（編集器の下見・調試台など他の書き手と分ける）。
constexpr std::string_view kParamsWriter = "Game.Params";

// Params は場面をまたいで残る（引擎の中で一つ）。Play が終わる時に空にする。
struct ParamsStore {
    std::unordered_map<std::string, GameParamValue> values{};
    uint64_t revision = 1u;
    std::unordered_set<std::string> reported{};
};

ParamsStore& Params() noexcept {
    static ParamsStore store{};
    return store;
}

BINDING::RuntimeBindingStore* BindingsOf(World* world) noexcept {
    return world != nullptr ? world->Services().Find<BINDING::RuntimeBindingStore>() : nullptr;
}

void PushParam(BINDING::RuntimeBindingStore& bindings, const std::string& key, const GameParamValue& value) {
    if (value.kind == GameParamValue::Kind::Text) {
        return; // 文字は結び付けの値の型に無い（ゲームの中だけ）
    }
    BINDING::Value bound{};
    switch (value.kind) {
    case GameParamValue::Kind::Float:
        bound.type = BINDING::ValueType::Float;
        bound.numeric.x = value.number;
        break;
    case GameParamValue::Kind::Bool:
        bound.type = BINDING::ValueType::Bool;
        bound.boolean = value.flag;
        break;
    case GameParamValue::Kind::Vec3:
        bound.type = BINDING::ValueType::Float3;
        bound.numeric = {value.vector.x, value.vector.y, value.vector.z, 0.0f};
        break;
    default:
        bound.type = BINDING::ValueType::Int;
        bound.integer = value.integer;
        break;
    }
    const auto result = bindings.WriteGameParam(key, bound, kParamsWriter);
    if (result == BINDING::RuntimeBindingStore::GameParamWrite::Written) {
        return;
    }
    if (!Params().reported.insert(key).second) {
        return;
    }
    switch (result) {
    case BINDING::RuntimeBindingStore::GameParamWrite::TypeConflict:
        HIKARI_LOG_ERROR("[Game] Params '" + key +
                         "' is declared with another type in ProjectSettings/runtime_bindings.json; the Params type "
                         "is used and the declaration is ignored. Remove or fix the declaration.");
        break;
    case BINDING::RuntimeBindingStore::GameParamWrite::WriterConflict:
        HIKARI_LOG_WARN("[Game] Params '" + key + "' is already written by another component (" +
                        std::string(bindings.GetWriter(key)) + "); UI templates keep reading that value");
        break;
    default:
        HIKARI_LOG_WARN("[Game] Params '" + key + "' has a value that UI templates cannot read (not finite)");
        break;
    }
}

GameParamValue MakeNumber(float value) noexcept {
    GameParamValue result{};
    result.kind = GameParamValue::Kind::Float;
    result.number = value;
    return result;
}

GameParamValue MakeInteger(int value) noexcept {
    GameParamValue result{};
    result.kind = GameParamValue::Kind::Int;
    result.integer = value;
    return result;
}

GameParamValue MakeFlag(bool value) noexcept {
    GameParamValue result{};
    result.kind = GameParamValue::Kind::Bool;
    result.flag = value;
    return result;
}

GameParamValue MakeVector(Vec3 value) noexcept {
    GameParamValue result{};
    result.kind = GameParamValue::Kind::Vec3;
    result.vector = value;
    return result;
}

} // namespace

void GameHost::SetParam(std::string_view key, const GameParamValue& value) {
    if (key.empty()) {
        return;
    }
    ParamsStore& store = Params();
    const std::string id(key);
    store.values[id] = value;
    ++store.revision;
    BINDING::RuntimeBindingStore* bindings = BindingsOf(world_);
    if (bindings == nullptr) {
        return;
    }
    const bool upToDate =
        paramsSyncedStore_ == bindings->GetInstanceId() && paramsSyncedRevision_ + 1u == store.revision;
    PushParam(*bindings, id, value);
    if (upToDate) {
        paramsSyncedRevision_ = store.revision;
    }
}

const GameParamValue* GameHost::FindParam(std::string_view key) const noexcept {
    const ParamsStore& store = Params();
    const auto found = store.values.find(std::string(key));
    return found != store.values.end() ? &found->second : nullptr;
}

// 場面が替わった（結び付けの値の置き場が新しい）・他の世界で書かれた時、全部を書き直す。
void GameHost::SyncParams() {
    BINDING::RuntimeBindingStore* bindings = BindingsOf(world_);
    const ParamsStore& store = Params();
    if (bindings == nullptr ||
        (paramsSyncedStore_ == bindings->GetInstanceId() && paramsSyncedRevision_ == store.revision)) {
        return;
    }
    for (const auto& [key, value] : store.values) {
        PushParam(*bindings, key, value);
    }
    paramsSyncedStore_ = bindings->GetInstanceId();
    paramsSyncedRevision_ = store.revision;
}

void ClearGameParams(World* world) noexcept {
    try {
        ParamsStore& store = Params();
        store.values.clear();
        store.reported.clear();
        ++store.revision;
        if (BINDING::RuntimeBindingStore* bindings = BindingsOf(world)) {
            bindings->ClearGameParams(kParamsWriter);
        }
    } catch (...) {
    }
}

void EmitBindingSignal(World* world, std::string_view name, uint64_t from) noexcept {
    try {
        if (BINDING::RuntimeBindingStore* bindings = BindingsOf(world); bindings != nullptr && !name.empty()) {
            (void)bindings->Emit(name, RuntimeObjectHandle::FromValue(from));
        }
    } catch (...) {
    }
}

namespace {

void CopySignal(void* destination, const void* source) { ::new (destination) Signal(*static_cast<const Signal*>(source)); }
void DestroySignal(void* event) noexcept { static_cast<Signal*>(event)->~Signal(); }

// DLL の detail::kEventTypeDesc<Signal> と同じ型 ID・名前・大きさ（型 ID は型名の FNV-1a）。引擎の中では型名を
// __FUNCSIG__ から取る記述子のテンプレートを実体化しない（全体最適化のリンクで c2 が内部エラーになるため）。
constexpr std::string_view kSignalTypeName = "HIKARI::Signal";
const detail::EventTypeDesc kSignalType{detail::Fnv1a64(kSignalTypeName),
                                        kSignalTypeName,
                                        static_cast<uint32_t>(sizeof(Signal)),
                                        static_cast<uint32_t>(alignof(Signal)),
                                        &CopySignal,
                                        &DestroySignal};

} // namespace

const detail::EventTypeDesc& SignalEventType() noexcept { return kSignalType; }

void ForwardSignal(GameHost& host, const detail::EventTypeDesc& type, const void* event, uint64_t from) noexcept {
    // 型 ID は型名から作るので、DLL の記述子でも引擎の記述子でも同じ。大きさも確かめてから読む。
    if (event == nullptr || type.id != kSignalType.id || type.size != kSignalType.size) {
        return;
    }
    EmitBindingSignal(host.GetWorld(), static_cast<const Signal*>(event)->name, from);
}

} // namespace HIKARI::GAME

namespace HIKARI {
namespace {

using GAME::CurrentHost;
using GAME::GameHost;

bool TypeMatches(std::string_view typeId, std::string_view typeName) noexcept {
    // データ資産の種類 ID は "モジュール名.型名"。型名だけ、または末尾が ".型名" なら同じ型。
    return typeId == typeName || (typeId.size() > typeName.size() && typeId.ends_with(typeName) &&
                                  typeId[typeId.size() - typeName.size() - 1u] == '.');
}

std::shared_ptr<const ModuleAssetText> LoadDataAsset(GameHost* host, std::string_view guid, std::string_view typeName) {
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    const ModuleAssetStore* store = world != nullptr ? world->Services().Find<ModuleAssetStore>() : nullptr;
    if (store == nullptr || guid.empty()) {
        return {};
    }
    std::string error{};
    std::shared_ptr<const ModuleAssetText> asset = store->LoadAnyType(AssetGuid{std::string(guid)}, error);
    if (asset == nullptr || !TypeMatches(asset->typeId, typeName)) {
        static std::unordered_set<std::string> reported{};
        if (reported.insert(std::string(guid)).second) {
            HIKARI_LOG_WARN("[Game] Params::Load: data asset " + std::string(guid) + " is not a " +
                            std::string(typeName) + " asset" + (error.empty() ? std::string{} : " (" + error + ")"));
        }
        return {};
    }
    return asset;
}

bool DescribeWith(PropertyFieldsMode mode, const nlohmann::json* load, nlohmann::json* save, void* object,
                  detail::DescribeDataFn describe, const char* what) noexcept {
    try {
        PropertyFields fields = PROJECT::MakeGamePropertyFields(mode, load, save, nullptr, false);
        describe(fields, object);
        return true;
    } catch (const std::exception& exception) {
        HIKARI_LOG_ERROR(std::string("[Game] ") + what + " failed: " + exception.what());
    } catch (...) {
        HIKARI_LOG_ERROR(std::string("[Game] ") + what + " failed");
    }
    return false;
}

} // namespace

namespace Params {

void Set(std::string_view key, float value) {
    if (GameHost* host = CurrentHost("Params::Set")) {
        host->SetParam(key, GAME::MakeNumber(value));
    }
}

void Set(std::string_view key, int value) {
    if (GameHost* host = CurrentHost("Params::Set")) {
        host->SetParam(key, GAME::MakeInteger(value));
    }
}

void Set(std::string_view key, std::string_view text) {
    if (GameHost* host = CurrentHost("Params::Set")) {
        GAME::GameParamValue value{};
        value.kind = GAME::GameParamValue::Kind::Text;
        value.text.assign(text.data(), text.size());
        host->SetParam(key, value);
    }
}

void Set(std::string_view key, Vec3 value) {
    if (GameHost* host = CurrentHost("Params::Set")) {
        host->SetParam(key, GAME::MakeVector(value));
    }
}

bool GetBool(std::string_view key, bool fallback) {
    GameHost* host = CurrentHost("Params::GetBool");
    const GAME::GameParamValue* value = host != nullptr ? host->FindParam(key) : nullptr;
    if (value == nullptr) {
        return fallback;
    }
    switch (value->kind) {
    case GAME::GameParamValue::Kind::Bool: return value->flag;
    case GAME::GameParamValue::Kind::Int: return value->integer != 0;
    case GAME::GameParamValue::Kind::Float: return value->number != 0.0f;
    default: return fallback;
    }
}

Vec3 GetVec3(std::string_view key, Vec3 fallback) {
    GameHost* host = CurrentHost("Params::GetVec3");
    const GAME::GameParamValue* value = host != nullptr ? host->FindParam(key) : nullptr;
    return value != nullptr && value->kind == GAME::GameParamValue::Kind::Vec3 ? value->vector : fallback;
}

float GetFloat(std::string_view key, float fallback) {
    GameHost* host = CurrentHost("Params::GetFloat");
    const GAME::GameParamValue* value = host != nullptr ? host->FindParam(key) : nullptr;
    if (value == nullptr) {
        return fallback;
    }
    switch (value->kind) {
    case GAME::GameParamValue::Kind::Float: return value->number;
    case GAME::GameParamValue::Kind::Int: return static_cast<float>(value->integer);
    case GAME::GameParamValue::Kind::Bool: return value->flag ? 1.0f : 0.0f;
    default: return fallback;
    }
}

int GetInt(std::string_view key, int fallback) {
    GameHost* host = CurrentHost("Params::GetInt");
    const GAME::GameParamValue* value = host != nullptr ? host->FindParam(key) : nullptr;
    if (value == nullptr) {
        return fallback;
    }
    switch (value->kind) {
    case GAME::GameParamValue::Kind::Int: return value->integer;
    case GAME::GameParamValue::Kind::Float: return static_cast<int>(value->number);
    case GAME::GameParamValue::Kind::Bool: return value->flag ? 1 : 0;
    default: return fallback;
    }
}

bool Has(std::string_view key) {
    GameHost* host = CurrentHost("Params::Has");
    return host != nullptr && host->FindParam(key) != nullptr;
}

std::string GetText(std::string_view key) {
    GameHost* host = CurrentHost("Params::GetText");
    const GAME::GameParamValue* value = host != nullptr ? host->FindParam(key) : nullptr;
    if (value == nullptr) {
        return {};
    }
    switch (value->kind) {
    case GAME::GameParamValue::Kind::Text: return value->text;
    case GAME::GameParamValue::Kind::Int: return std::to_string(value->integer);
    case GAME::GameParamValue::Kind::Bool: return value->flag ? "true" : "false";
    case GAME::GameParamValue::Kind::Vec3:
        return std::to_string(value->vector.x) + ", " + std::to_string(value->vector.y) + ", " +
               std::to_string(value->vector.z);
    default: return std::to_string(value->number);
    }
}

} // namespace Params

namespace detail {

void SetParamBoolRaw(std::string_view key, bool value) {
    if (GameHost* host = CurrentHost("Params::Set")) {
        host->SetParam(key, GAME::MakeFlag(value));
    }
}

} // namespace detail

namespace Save {

bool Exists(std::string_view slot) {
    GameHost* host = CurrentHost("Save::Exists");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr && PROJECT::MakeGameWorldView(*world).GetSaveGame().Exists(slot);
}

bool Delete(std::string_view slot) {
    GameHost* host = CurrentHost("Save::Delete");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr && PROJECT::MakeGameWorldView(*world).GetSaveGame().Delete(slot);
}

} // namespace Save

namespace detail {

uint64_t DataAssetRevisionRaw(std::string_view guid, std::string_view typeName) {
    const std::shared_ptr<const ModuleAssetText> asset = LoadDataAsset(CurrentHost("Params::Load"), guid, typeName);
    return asset != nullptr ? asset->revision : 0u;
}

bool LoadDataAssetRaw(std::string_view guid, std::string_view typeName, void* object, DescribeDataFn describe) {
    if (object == nullptr || describe == nullptr) {
        return false;
    }
    const std::shared_ptr<const ModuleAssetText> asset = LoadDataAsset(CurrentHost("Params::Load"), guid, typeName);
    if (asset == nullptr) {
        return false;
    }
    const nlohmann::json json = nlohmann::json::parse(asset->text, nullptr, false);
    if (!json.is_object()) {
        HIKARI_LOG_WARN("[Game] Params::Load: data asset " + std::string(guid) + " is not a JSON object");
        return false;
    }
    return DescribeWith(PropertyFieldsMode::Load, &json, nullptr, object, describe, "Params::Load");
}

bool SaveWriteRaw(std::string_view slot, void* object, DescribeDataFn describe) {
    GameHost* host = CurrentHost("Save::Write");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || object == nullptr || describe == nullptr) {
        return false;
    }
    nlohmann::json saved = nlohmann::json::object();
    if (!DescribeWith(PropertyFieldsMode::Save, nullptr, &saved, object, describe, "Save::Write")) {
        return false;
    }
    const std::string text = saved.dump(2);
    return PROJECT::MakeGameWorldView(*world).GetSaveGame().WriteAtomic(slot, text.data(), text.size());
}

bool SaveReadRaw(std::string_view slot, void* object, DescribeDataFn describe) {
    GameHost* host = CurrentHost("Save::Read");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr || object == nullptr || describe == nullptr) {
        return false;
    }
    const SaveGameView save = PROJECT::MakeGameWorldView(*world).GetSaveGame();
    const uint64_t size = save.GetSize(slot);
    if (size == 0u || size > 64u * 1024u * 1024u) {
        return false;
    }
    std::string text(static_cast<size_t>(size), '\0');
    uint64_t read = 0u;
    if (!save.Read(slot, text.data(), size, read)) {
        return false;
    }
    text.resize(static_cast<size_t>(read));
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    return json.is_object() && DescribeWith(PropertyFieldsMode::Load, &json, nullptr, object, describe, "Save::Read");
}

} // namespace detail

} // namespace HIKARI
