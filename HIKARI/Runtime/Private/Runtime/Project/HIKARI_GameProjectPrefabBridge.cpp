#include "HIKARI/Project/WorldView.h"

#include "HIKARI/Project/PrefabView.h"
#include "Runtime/Project/HIKARI_GameProjectBridgeAccess.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectServiceBridgeInternal.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectWorldBridgeInternal.h"
#include "Scene/HIKARI_World.h"

namespace HIKARI {

PrefabView GameProjectSdkAccess::MakePrefabView(World& world) noexcept {
    return PrefabView(GameProjectWorldHandle{world.GetRuntimeIdentity()});
}

RuntimeObjectHandle GameProjectSdkAccess::RequestPrefabSpawnRoot(World& world, std::string_view prefabAssetGuid,
                                                                 const GameProjectPrefabInstantiateOptions& options,
                                                                 uint64_t& outRequest) noexcept {
    outRequest = 0u;
    const GameProjectPrefabSubmission submission = world.RequestPrefabInstantiate(prefabAssetGuid, options);
    if (!submission.Accepted()) {
        return {};
    }
    const auto request = world.prefabRequests_.find(submission.request.value);
    if (request == world.prefabRequests_.end() || request->second.payload == nullptr ||
        request->second.payload->objects.empty()) {
        return {};
    }
    outRequest = submission.request.value;
    return request->second.payload->objects.front().object;
}

bool GameProjectSdkAccess::ReleaseFinishedPrefabRequest(World& world, uint64_t request) noexcept {
    const GameProjectPrefabRequestHandle handle{GameProjectWorldHandle{world.GetRuntimeIdentity()}, request};
    GameProjectPrefabRequestResult result{};
    if (!world.ReadPrefabRequestResult(handle, result)) {
        return true;
    }
    if (result.state == GameProjectPrefabRequestState::Pending) {
        return false;
    }
    (void)world.ReleasePrefabRequest(handle);
    return true;
}

namespace PROJECT {

GamePrefabSpawn RequestGamePrefabSpawn(World& world, std::string_view prefabAssetGuid,
                                       const Transform3D& rootTransform) noexcept {
    GameProjectPrefabInstantiateOptions options{};
    options.overrideRootTransform = 1u;
    options.rootLocalTransform.position = {rootTransform.position.x, rootTransform.position.y,
                                           rootTransform.position.z};
    options.rootLocalTransform.rotation = {rootTransform.rotation.x, rootTransform.rotation.y, rootTransform.rotation.z,
                                           rootTransform.rotation.w};
    options.rootLocalTransform.scale = {rootTransform.scale.x, rootTransform.scale.y, rootTransform.scale.z};
    GamePrefabSpawn spawn{};
    spawn.root = GameProjectSdkAccess::RequestPrefabSpawnRoot(world, prefabAssetGuid, options, spawn.request);
    return spawn;
}

bool ReleaseFinishedGamePrefabRequest(World& world, uint64_t request) noexcept {
    return GameProjectSdkAccess::ReleaseFinishedPrefabRequest(world, request);
}

} // namespace PROJECT

PrefabView WorldView::GetPrefabs() const noexcept {
    World* world = GameProjectSdkAccess::GetWorld(*this);
    return world != nullptr ? GameProjectSdkAccess::MakePrefabView(*world) : PrefabView{};
}

bool PrefabView::IsValid() const noexcept { return PROJECT::INTERNAL::ResolveServiceWorld(world_) != nullptr; }

GameProjectPrefabSubmission PrefabView::RequestInstantiate(
    std::string_view prefabAssetGuid, const GameProjectPrefabInstantiateOptions& options) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    if (world == nullptr) {
        return GameProjectPrefabSubmission{{}, GameProjectPrefabError::InvalidRequest};
    }
    return world->RequestPrefabInstantiate(prefabAssetGuid, options);
}

bool PrefabView::ReadRequestResult(GameProjectPrefabRequestHandle request,
                                   GameProjectPrefabRequestResult& outResult) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    return world != nullptr && world->ReadPrefabRequestResult(request, outResult);
}

bool PrefabView::CancelRequest(GameProjectPrefabRequestHandle request) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    return world != nullptr && world->CancelPrefabRequest(request);
}

bool PrefabView::ReleaseRequest(GameProjectPrefabRequestHandle request) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    return world != nullptr && world->ReleasePrefabRequest(request);
}

ObjectView PrefabView::FindInstanceObject(GameProjectPrefabInstanceHandle instance,
                                          uint64_t prefabLocalObjectId) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    if (world == nullptr) {
        return {};
    }
    const RuntimeObjectHandle object = world->FindPrefabInstanceObject(instance, prefabLocalObjectId);
    GameObject* resolved = object.IsValid() ? world->FindObject(object) : nullptr;
    return resolved != nullptr ? GameProjectSdkAccess::MakeObjectView(*resolved) : ObjectView{};
}

GameProjectWorldResult PrefabView::DestroyInstance(GameProjectPrefabInstanceHandle instance) const noexcept {
    World* world = PROJECT::INTERNAL::ResolveServiceWorld(world_);
    if (world == nullptr) {
        RuntimeWorldAccessResult access{};
        (void)World::ResolveRuntimeWorld(world_.value, &access);
        return PROJECT::INTERNAL::MakeWorldAccessFailure(access);
    }
    if (!instance.IsValid() || instance.world != world_) {
        return PROJECT::INTERNAL::MakeWorldResult(GameProjectWorldResultCode::InvalidObject);
    }
    try {
        return PROJECT::INTERNAL::ToProjectCommandSubmission(*world,
                                                             world->SubmitDestroyPrefabInstance(instance.value));
    } catch (...) {
        return PROJECT::INTERNAL::MakeWorldResult(GameProjectWorldResultCode::InternalError);
    }
}

} // namespace HIKARI
