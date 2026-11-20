#pragma once

namespace HIKARI {

class DocumentSceneBase;

// 場面の通常描画の前に呼ばれる差し込み口。true を返すと、そのフレームは呼ばれた側が使い切ったものとして場面は描かない。
class IDocumentSceneRenderHook {
public:
    virtual ~IDocumentSceneRenderHook() = default;
    virtual bool OnBeforeSceneRender(DocumentSceneBase& scene) = 0;
};

} // namespace HIKARI
