#include "Editor/Project/HIKARI_ProjectModuleList.h"

#include <algorithm>
#include <span>
#include <utility>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Core/HIKARI_Logger.h"
#include "Project/HIKARI_ProjectContext.h"
#include "Runtime/HIKARI_RuntimeLaunchConfig.h"
#include "Runtime/Project/HIKARI_GameProjectModuleLibrary.h"
#include "Runtime/SceneSession/HIKARI_DocumentSceneBase.h"

namespace HIKARI::EDITOR {

ProjectModuleList BuildProjectModuleList(const DocumentSceneBase& scene) {
    ProjectModuleList list{};
    const std::filesystem::path& projectRoot = scene.GetAssetDatabase().GetProjectRoot();
    ProjectDescriptor descriptor{};
    if (!LoadProjectDescriptor(projectRoot / kProjectDescriptorFilename, descriptor, &list.error)) {
        return list;
    }
    const std::span<const InstalledModuleStatus> installed = scene.GetInstalledModules();
    for (ProjectModuleOption& option : ListProjectModuleOptions(descriptor, projectRoot, GetEngineModulesDirectory())) {
        ProjectModuleRow row{};
        const auto status =
            std::find_if(installed.begin(), installed.end(), [&option](const InstalledModuleStatus& item) {
                return item.manifest.id == option.manifest.id;
            });
        row.installed = status != installed.end() ? &*status : nullptr;
        // 使えない包は開き直しても読み込まれないので、食い違いには数えない。
        const bool wanted = option.enabled || !option.requiredBy.empty();
        row.reopenPending = option.problem.empty() && wanted != (row.installed != nullptr);
        row.option = std::move(option);
        list.rows.push_back(std::move(row));
    }
    return list;
}

std::vector<std::unique_ptr<RUNTIME::GameProjectModuleLibrary>> LoadProjectImportExtensionModules() {
    std::vector<std::unique_ptr<RUNTIME::GameProjectModuleLibrary>> libraries{};
    const ProjectContext& project = GetProjectContext();
    std::vector<ModuleManifest> manifests{};
    std::string message{};
    if (project.IsDescriptorBacked() && !project.GetDescriptor().modules.empty() &&
        !ResolveProjectModules(project.GetDescriptor().modules, project.GetRoot(), GetEngineModulesDirectory(),
                               manifests, &message)) {
        HIKARI_LOG_WARN("[AssetImporter] project modules: " + message);
    }
    for (const ModuleManifest& manifest : manifests) {
        auto library = std::make_unique<RUNTIME::GameProjectModuleLibrary>();
        if (library->LoadInstalledModule(manifest, message)) {
            libraries.push_back(std::move(library));
        } else {
            HIKARI_LOG_WARN("[AssetImporter] " + manifest.id + ": " + message);
        }
    }
    if (ReadRuntimeCommandLinePath(L"--project-module")) {
        auto library = std::make_unique<RUNTIME::GameProjectModuleLibrary>();
        if (library->LoadForLaunch(false, message)) {
            libraries.push_back(std::move(library));
        } else {
            HIKARI_LOG_WARN("[AssetImporter] " + message);
        }
    }
    return libraries;
}

} // namespace HIKARI::EDITOR
