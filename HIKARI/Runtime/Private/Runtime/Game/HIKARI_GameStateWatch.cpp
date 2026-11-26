// ゲーム層の部品の STATE（動いている間の値）を、読むだけの文字の行にする（編集器の検査器の「実行中の値」）。
// 引擎のヘッダーを HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Authoring/HIKARI_IInspectorBuilder.h"
#include "Scene/HIKARI_GameObject.h"
#include "Scene/HIKARI_World.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include "Runtime/Game/HIKARI_GameDiagnostics.h"

namespace HIKARI::GAME {
namespace {

// 検査器への呼び出しのうち、STATE の行（Text）だけを集める。値を持つ項目は描かず、値も変えない。節は開いたまま
// 何も描かない（STATE が組の中にあっても届くように）。
class StateLineCollector final : public IInspectorBuilder {
public:
    void SetContext(const InspectorContext& context) override { context_ = context; }
    const InspectorContext& GetContext() const noexcept override { return context_; }
    void Text(std::string_view text) override { lines.emplace_back(text); }
    bool Section(std::string_view, bool) override { return true; }
    bool Button(std::string_view) override { return false; }
    bool Bool(const AuthoringFieldDescriptor&, bool&) override { return false; }
    bool Int(const AuthoringFieldDescriptor&, int&) override { return false; }
    bool Float(const AuthoringFieldDescriptor&, float&) override { return false; }
    bool FloatRange(const AuthoringFieldDescriptor&, float&, float, float, float) override { return false; }
    bool TypedValue(const AuthoringFieldDescriptor&, BINDING::Value&, bool, float, float, float) override {
        return false;
    }
    bool Color3(const AuthoringFieldDescriptor&, float&, float&, float&) override { return false; }
    bool Vec2(const AuthoringFieldDescriptor&, float&, float&) override { return false; }
    bool Vec3(const AuthoringFieldDescriptor&, float&, float&, float&) override { return false; }
    bool String(const AuthoringFieldDescriptor&, std::string&) override { return false; }
    bool InputActionIdPicker(const AuthoringFieldDescriptor&, INPUT::InputActionValueType, std::string&) override {
        return false;
    }
    bool RuntimeVariableIdPicker(const AuthoringFieldDescriptor&, std::span<const BINDING::ValueType>,
                                 std::string&) override {
        return false;
    }
    bool RuntimeEventIdPicker(const AuthoringFieldDescriptor&, bool, BINDING::ValueType, std::string&) override {
        return false;
    }
    bool RuntimeEventIdPicker(const AuthoringFieldDescriptor&, AuthoringEventPayloadPolicy, BINDING::ValueType,
                              std::string&) override {
        return false;
    }
    bool Choice(const AuthoringFieldDescriptor&, int&, std::span<const AuthoringChoice>) override { return false; }
    bool AssetIdPicker(const AuthoringFieldDescriptor&, AssetType, std::string&) override { return false; }
    bool SceneIdPicker(const AuthoringFieldDescriptor&, std::string&) override { return false; }
    bool SceneObjectIdPicker(const AuthoringFieldDescriptor&, SceneObjectId&) override { return false; }

    std::vector<std::string> lines{};

private:
    InspectorContext context_{};
};

} // namespace

std::vector<std::string> DescribeGameComponentState(World& world, uint64_t runtimeObject,
                                                    std::string_view componentType) {
    GameHost* host = FindGameHost(world);
    GameObject* object = host != nullptr && host->IsPlayActive()
                             ? world.FindObject(RuntimeObjectHandle::FromValue(runtimeObject))
                             : nullptr;
    if (object == nullptr) {
        return {};
    }
    for (const auto& component : object->GetComponents()) {
        const auto* adapter = dynamic_cast<const GameComponentAdapter*>(component.get());
        if (adapter != nullptr && adapter->host == host && adapter->GetType().typeName == componentType) {
            StateLineCollector collector{};
            (void)adapter->DescribeState(collector);
            return std::move(collector.lines);
        }
    }
    return {};
}

} // namespace HIKARI::GAME
