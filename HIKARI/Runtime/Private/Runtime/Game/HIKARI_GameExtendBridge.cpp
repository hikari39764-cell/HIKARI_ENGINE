// HIKARI/Extend/World.h の入口：新しいゲーム層の回呼から下の層の世界のビューと物体の手綱を引く。
// 引擎のヘッダーを HIKARI/Game.h（GameHost.h が読む）より先に読む（項目表 JSONFIELDS と名前がぶつかる）。
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Scene/HIKARI_ProjectObjectHandle.h"
#include "Scene/HIKARI_World.h"

#include "Runtime/Game/HIKARI_GameHost.h"

#include "HIKARI/Extend/World.h"

namespace HIKARI::Extend {

using GAME::CurrentHost;
using GAME::GameHost;

WorldView CurrentWorld() {
    GameHost* host = CurrentHost("Extend::CurrentWorld");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr ? PROJECT::MakeGameWorldView(*world) : WorldView{};
}

const FrameContext& CurrentFrame() {
    static const FrameContext kOutside{};
    GameHost* host = CurrentHost("Extend::CurrentFrame");
    return host != nullptr ? host->CurrentFrame() : kOutside;
}

GameProjectObjectHandle HandleOf(Entity entity) {
    GameHost* host = CurrentHost("Extend::HandleOf");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    if (world == nullptr) {
        return {};
    }
    // FIELD から読んだ Entity（場面の物体 ID の印）も、実行中の手綱へ引いてから渡す。
    const uint64_t resolved = host->ResolveEntity(SdkAccess::Handle(entity));
    return resolved != 0u && host->ResolveObject(resolved) != nullptr
               ? PROJECT::INTERNAL::EncodeRuntimeHandle(*world, RuntimeObjectHandle::FromValue(resolved))
               : GameProjectObjectHandle{};
}

bool EmitSignal(std::string_view name, Entity source) {
    GameHost* host = CurrentHost("Extend::EmitSignal");
    if (host == nullptr || name.empty()) {
        return false;
    }
    // 消えた物体を来源にはしない（ゲーム層の from も結び付けの来源も空）。
    const uint64_t resolved = host->ResolveEntity(SdkAccess::Handle(source));
    const uint64_t from = resolved != 0u && host->ResolveObject(resolved) != nullptr ? resolved : 0u;
    const Signal signal{std::string(name)};
    const detail::EventTypeDesc& type = GAME::SignalEventType();
    if (!host->Events().Emit(type, &signal, from, 0u, false, host->Frame().frameIndex, {})) {
        return false;
    }
    GAME::ForwardSignal(*host, type, &signal, from);
    return true;
}

Entity EntityOf(GameProjectObjectHandle handle) {
    GameHost* host = CurrentHost("Extend::EntityOf");
    World* world = host != nullptr ? host->GetWorld() : nullptr;
    return world != nullptr && PROJECT::INTERNAL::IsObjectHandleForWorld(handle, *world) &&
                   host->ResolveObject(handle.value) != nullptr
               ? SdkAccess::MakeEntity(handle.value)
               : Entity{};
}

} // namespace HIKARI::Extend
