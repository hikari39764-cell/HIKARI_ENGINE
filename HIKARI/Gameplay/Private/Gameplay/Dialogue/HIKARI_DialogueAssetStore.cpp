#include "Gameplay/Dialogue/HIKARI_DialogueAssetStore.h"

#include "Assets/HIKARI_SourceAssetLoad.h"
#include "Assets/Text/HIKARI_TextStyleAsset.h"

namespace HIKARI {

void DialogueAssetStore::SetAssetDatabase(const AssetDatabase* database) noexcept {
    if (database_ != database) {
        cache_.clear();
        projectStyle_.reset();
    }
    database_ = database;
}

std::shared_ptr<const DialogueAsset> DialogueAssetStore::Load(const AssetGuid& guid, std::string* outError) {
    return ASSETS::INTERNAL::LoadSourceAsset<false>(database_, guid, cache_, AssetType::Dialogue, LoadDialogueAsset,
                                                    outError);
}

std::shared_ptr<const DIALOGUE::DialogueProjectStyle> DialogueAssetStore::LoadProjectStyle(std::string* outError) {
    if (database_ == nullptr) {
        if (outError != nullptr) {
            *outError = "Dialogue project style store is not ready";
        }
        return {};
    }
    if (projectStyle_) {
        if (outError != nullptr)
            outError->clear();
        return projectStyle_;
    }
    auto loaded = std::make_shared<DIALOGUE::DialogueProjectStyle>();
    if (!DIALOGUE::LoadDialogueProjectStyle(database_->GetProjectRoot(), *loaded, outError)) {
        return {};
    }
    DIALOGUE::ResolveDialogueProjectStyleAssets(*loaded, *database_);
    TextAssetStore texts;
    texts.Configure(database_);
    for (const auto& guid :
         {loaded->theme.speakerTextStyle, loaded->theme.bodyTextStyle, loaded->theme.choiceTextStyle}) {
        std::string error;
        const auto style = texts.LoadStyle(guid, error);
        if (!style || texts.ResolveFont(style->font).empty()) {
            if (outError)
                *outError = "Dialogue typography is not ready: " +
                            (style ? "font asset is missing or has not imported" : error);
            return {};
        }
    }
    projectStyle_ = loaded;
    return projectStyle_;
}

void DialogueAssetStore::Invalidate(const AssetGuid& guid) { cache_.erase(guid.value); }

void DialogueAssetStore::InvalidateProjectStyle() noexcept { projectStyle_.reset(); }

void DialogueAssetStore::Clear() {
    cache_.clear();
    projectStyle_.reset();
}

} // namespace HIKARI
