#include "Editor/Style/HIKARI_EditorWidgets.h"
#include "Editor/Workspaces/Cinematics/HIKARI_CinematicsWorkspaceController.h"

#include <algorithm>

#if defined(HIKARI_WITH_EDITOR)
#include "imgui.h"
#include "imgui_internal.h"
#endif

namespace HIKARI::EDITOR {
namespace {
// 窓の ID は「###」の後ろだけで決まるので、DrawDockSpace が使う名前と同じ文字列で引ける。
constexpr const char* kStageWindow = "###Cinematics/Space";
constexpr const char* kMonitorWindow = "###Cinematics/Monitor";
} // namespace

CinematicsWorkspaceController::ViewLayout CinematicsWorkspaceController::CurrentViewLayout() const {
#if defined(HIKARI_WITH_EDITOR)
    const ImGuiWindow* stage = ImGui::FindWindowByName(kStageWindow);
    const ImGuiWindow* monitor = ImGui::FindWindowByName(kMonitorWindow);
    // 空間视图が閉じている間は画面だけ。同じ節にまとまっていれば前面にある方、別々の節なら並べて見ている。
    if (!spaceView_)
        return ViewLayout::Monitor;
    if (stage != nullptr && monitor != nullptr && stage->DockNode != nullptr && stage->DockNode == monitor->DockNode)
        return stage->DockTabIsVisible && !monitor->DockTabIsVisible ? ViewLayout::Stage : ViewLayout::Monitor;
#endif
    return ViewLayout::SideBySide;
}

void CinematicsWorkspaceController::ApplyRequestedViewLayout() {
#if defined(HIKARI_WITH_EDITOR)
    // 停靠布局を作り直した（DrawDockSpace）後、窓が節の分頁に入るまで待ってから、前面にする頁を選ぶ
    // （SetWindowFocus は分頁を選ばないので、分頁の選択を直接書く）。
    if (viewFocusLayout_ && --viewFocusFrames_ <= 0) {
        ImGuiWindow* target = *viewFocusLayout_ == ViewLayout::SideBySide
                                  ? nullptr
                                  : ImGui::FindWindowByName(*viewFocusLayout_ == ViewLayout::Stage ? kStageWindow
                                                                                                  : kMonitorWindow);
        if (target != nullptr && target->DockNode != nullptr && target->DockNode->TabBar != nullptr) {
            target->DockNode->TabBar->SelectedTabId = target->TabId;
            target->DockNode->TabBar->NextSelectedTabId = target->TabId;
            ImGui::SetWindowFocus(*viewFocusLayout_ == ViewLayout::Stage ? kStageWindow : kMonitorWindow);
            viewFocusLayout_.reset();
        } else if (target == nullptr || viewFocusFrames_ < -60)
            viewFocusLayout_.reset();
    }
#endif
}

void CinematicsWorkspaceController::DrawViewLayoutSwitch() {
#if defined(HIKARI_WITH_EDITOR)
    const ViewLayout current = CurrentViewLayout();
    const auto item = [&](const char* label, const char* id, ViewLayout value, const char* tip) {
        NextToolbarItem(ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f + 6.0f);
        if (ToggleButton(label, id, current == value, {}, tip))
            RequestViewLayout(value);
    };
    item("镜头", "viewLayoutMonitor", ViewLayout::Monitor,
         "视图：镜头。只看监视器（实际输出画面），舞台视图在同一位置的另一页。");
    item("舞台", "viewLayoutStage", ViewLayout::Stage,
         "视图：舞台。舞台视图占满这块区域，监视器在同一位置的另一页。");
    item("并排", "viewLayoutSideBySide", ViewLayout::SideBySide,
         "视图：并排。舞台视图与监视器左右（或上下）各占一半。\n切换会重建停靠布局，其他面板的大小也回到默认。");
#endif
}

} // namespace HIKARI::EDITOR
