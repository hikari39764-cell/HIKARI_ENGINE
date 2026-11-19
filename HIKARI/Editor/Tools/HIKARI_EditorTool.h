#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace HIKARI {

class DocumentSceneBase;
class DocumentSceneBakeCoordinator;
struct EditorContext;

namespace EDITOR {

class EditorOperationRegistry;

struct EditorToolOpenRequest {
    std::string toolId{};
};

struct EditorToolContext {
    DocumentSceneBase& scene;
    EditorContext& editorContext;
    EditorOperationRegistry& operations;
    // A pending open request asks the tool to focus/uncollapse this frame.
    const EditorToolOpenRequest* openRequest = nullptr;
    // 新窗口 Play のゲームの窓に重ねて描く（編集器の画面は無いので、ドッキングせず窓の中に置く）。
    bool playWindowOverlay = false;
    // 照明の焼き込みの持ち主（編集器の本体が渡す。焼き込みの面板が使う）。
    DocumentSceneBakeCoordinator* lightingBake = nullptr;
};

class IEditorTool {
public:
    virtual ~IEditorTool() = default;
    virtual void Draw(EditorToolContext& context, bool& open) = 0;
};

using EditorToolFactoryFn = std::unique_ptr<IEditorTool> (*)();

struct EditorToolDescriptor {
    std::string_view toolId{};
    std::string_view displayName{};
    std::string_view menuGroup{};
    bool defaultOpen = false;
    EditorToolFactoryFn factory = nullptr;
};

} // namespace EDITOR

} // namespace HIKARI
