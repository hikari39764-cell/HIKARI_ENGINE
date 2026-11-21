#pragma once

#include <memory>

#include "Assets/Importers/HIKARI_AssetImporter.h"
#include "Assets/Importers/HIKARI_TextureImportBackend.h"

namespace HIKARI {

class ModelImporter final : public IAssetImporter {
public:
    // GLB/VRM の埋め込み画像は、貼り絵の取り込みと同じ backend で HTEX へ焼く。
    explicit ModelImporter(std::unique_ptr<ITextureImportBackend> textureBackend);

    ASSETS::SEMANTICS::AssetImporterKind GetImporterKind() const noexcept override;

    AssetMeta CreateDefaultMeta(const std::filesystem::path& sourcePath, const AssetGuid& guid) const override;

    AssetImportResult Import(const AssetRecord& record, const AssetImportContext& context) override;

private:
    std::unique_ptr<ITextureImportBackend> textureBackend_;
};

} // namespace HIKARI
