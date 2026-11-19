#include "Animation/StateMachine/HIKARI_AnimationStateMachineAssetStore.h"

#include "Assets/HIKARI_SourceAssetLoad.h"

namespace HIKARI {

void AnimationStateMachineAssetStore::SetAssetDatabase(const AssetDatabase* database) noexcept {
    if (database_ != database)
        cache_.clear();
    database_ = database;
}

std::shared_ptr<const AnimationStateMachineAsset> AnimationStateMachineAssetStore::Load(const AssetGuid& guid,
                                                                                        std::string* outError) {
    return ASSETS::INTERNAL::LoadSourceAsset<false>(database_, guid, cache_, AssetType::AnimationStateMachine,
                                                    LoadAnimationStateMachineAsset, outError);
}

void AnimationStateMachineAssetStore::Invalidate(const AssetGuid& guid) { cache_.erase(guid.value); }

void AnimationStateMachineAssetStore::Clear() { cache_.clear(); }

} // namespace HIKARI
