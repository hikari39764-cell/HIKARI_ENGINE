#include "Scene/Sequencer/Assets/HIKARI_SequenceAssetStore.h"

#include "Assets/HIKARI_SourceAssetLoad.h"

namespace HIKARI {

void SequenceAssetStore::SetAssetDatabase(const AssetDatabase* assetDatabase) noexcept {
    if (assetDatabase_ != assetDatabase) {
        cache_.clear();
    }
    assetDatabase_ = assetDatabase;
}

std::shared_ptr<const SequenceAsset> SequenceAssetStore::Load(const AssetGuid& guid, std::string* outError) {
    return ASSETS::INTERNAL::LoadSourceAsset<true>(assetDatabase_, guid, cache_, AssetType::Sequence, LoadSequenceAsset,
                                                   outError);
}

void SequenceAssetStore::Invalidate(const AssetGuid& guid) { cache_.erase(guid.value); }

void SequenceAssetStore::Clear() { cache_.clear(); }

} // namespace HIKARI
