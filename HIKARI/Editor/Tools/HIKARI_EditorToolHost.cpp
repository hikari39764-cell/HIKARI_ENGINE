#include "HIKARI_EditorToolHost.h"

#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_Localization.h"

#include <algorithm>
#include <utility>

#include "imgui.h"

namespace HIKARI::EDITOR {

bool EditorToolHost::Register(EditorToolDescriptor descriptor) {
    if (descriptor.toolId.empty() || descriptor.displayName.empty() || descriptor.factory == nullptr ||
        Find(descriptor.toolId) != nullptr) {
        return false;
    }

    ToolEntry entry{};
    entry.toolId = descriptor.toolId;
    entry.displayName = descriptor.displayName;
    entry.menuGroup = descriptor.menuGroup;
    entry.open = descriptor.defaultOpen;
    entry.factory = descriptor.factory;
    tools_.push_back(std::move(entry));
    return true;
}

bool EditorToolHost::RequestOpen(EditorToolOpenRequest request) {
    ToolEntry* entry = Find(request.toolId);
    if (!entry) {
        return false;
    }
    entry->open = true;
    entry->pendingOpenRequest = std::move(request);
    return true;
}

bool EditorToolHost::Toggle(std::string_view toolId) {
    ToolEntry* entry = Find(toolId);
    if (!entry) {
        return false;
    }
    if (!entry->open) {
        return RequestOpen({entry->toolId});
    }
    entry->open = false;
    entry->pendingOpenRequest.reset();
    return true;
}

bool EditorToolHost::IsOpen(std::string_view toolId) const {
    const ToolEntry* entry = Find(toolId);
    return entry != nullptr && entry->open;
}

void EditorToolHost::DrawMenuItem(std::string_view toolId) {
    ToolEntry* entry = Find(toolId);
    if (!entry) {
        return;
    }
    if (ImGui::MenuItem(TEXT::Localize(entry->displayName).c_str(), nullptr, entry->open))
        RequestOpen({entry->toolId});
}

void EditorToolHost::DrawMenuContents() {
    for (size_t i = 0; i < tools_.size(); ++i) {
        ToolEntry& entry = tools_[i];
        if (entry.menuGroup.empty()) {
            DrawMenuItem(entry.toolId);
            continue;
        }

        const bool groupAlreadyDrawn =
            std::any_of(tools_.begin(), tools_.begin() + static_cast<std::ptrdiff_t>(i),
                        [&entry](const ToolEntry& candidate) { return candidate.menuGroup == entry.menuGroup; });
        if (groupAlreadyDrawn || !ImGui::BeginMenu(entry.menuGroup.c_str())) {
            continue;
        }

        for (ToolEntry& groupedEntry : tools_) {
            if (groupedEntry.menuGroup == entry.menuGroup) {
                DrawMenuItem(groupedEntry.toolId);
            }
        }
        ImGui::EndMenu();
    }
}

bool EditorToolHost::EnsureInstance(ToolEntry& entry) {
    if (entry.instance) {
        return true;
    }
    entry.instance = entry.factory();
    if (entry.instance) {
        return true;
    }
    entry.open = false;
    entry.pendingOpenRequest.reset();
    HIKARI_LOG_ERROR("[EditorTool] factory failed: " + entry.toolId);
    return false;
}

void EditorToolHost::Draw(EditorToolContext& context) {
    for (ToolEntry& entry : tools_) {
        if (!entry.open || !EnsureInstance(entry)) {
            continue;
        }
        EditorToolContext toolContext{context.scene,
                                      context.editorContext,
                                      context.operations,
                                      entry.pendingOpenRequest ? &*entry.pendingOpenRequest : nullptr,
                                      context.playWindowOverlay,
                                      context.lightingBake};
        entry.instance->Draw(toolContext, entry.open);
        entry.pendingOpenRequest.reset();
    }
}

void EditorToolHost::DrawDetached(std::string_view toolId, EditorToolContext& context, bool& open, bool opened) {
    ToolEntry* entry = Find(toolId);
    if (entry == nullptr || !open || !EnsureInstance(*entry)) {
        return;
    }
    const EditorToolOpenRequest request{entry->toolId};
    EditorToolContext toolContext{context.scene,
                                  context.editorContext,
                                  context.operations,
                                  opened ? &request : nullptr,
                                  context.playWindowOverlay,
                                  context.lightingBake};
    entry->instance->Draw(toolContext, open);
}

EditorToolHost::ToolEntry* EditorToolHost::Find(std::string_view toolId) {
    const auto it =
        std::find_if(tools_.begin(), tools_.end(), [toolId](const ToolEntry& entry) { return entry.toolId == toolId; });
    return it == tools_.end() ? nullptr : &*it;
}

const EditorToolHost::ToolEntry* EditorToolHost::Find(std::string_view toolId) const {
    const auto it =
        std::find_if(tools_.begin(), tools_.end(), [toolId](const ToolEntry& entry) { return entry.toolId == toolId; });
    return it == tools_.end() ? nullptr : &*it;
}

} // namespace HIKARI::EDITOR
