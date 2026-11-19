#pragma once

#include <memory>
#include <string>

#include "Animation/StateMachine/HIKARI_AnimationStateMachineAsset.h"
#include "Assets/HIKARI_SourceAssetCache.h"

namespace HIKARI {

class AssetDatabase;

class AnimationStateMachineAssetStore {
public:
    void SetAssetDatabase(const AssetDatabase* database) noexcept;
    std::shared_ptr<const AnimationStateMachineAsset> Load(const AssetGuid& guid, std::string* outError = nullptr);
    void Invalidate(const AssetGuid& guid);
    void Clear();

private:
    const AssetDatabase* database_ = nullptr;
    ASSETS::INTERNAL::SourceAssetCache<AnimationStateMachineAsset> cache_;
};

} // namespace HIKARI
