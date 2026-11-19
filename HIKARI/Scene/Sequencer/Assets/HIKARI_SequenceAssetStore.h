#pragma once

#include <memory>
#include <string>

#include "Assets/HIKARI_SourceAssetCache.h"
#include "Scene/Sequencer/Assets/HIKARI_SequenceAsset.h"

namespace HIKARI {

class AssetDatabase;

class SequenceAssetStore {
public:
    void SetAssetDatabase(const AssetDatabase* assetDatabase) noexcept;
    std::shared_ptr<const SequenceAsset> Load(const AssetGuid& guid, std::string* outError = nullptr);
    void Invalidate(const AssetGuid& guid);
    void Clear();

private:
    const AssetDatabase* assetDatabase_ = nullptr;
    ASSETS::INTERNAL::SourceAssetCache<SequenceAsset> cache_;
};

} // namespace HIKARI
