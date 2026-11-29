#include "HIKARI/Project/RuntimeRegistration.h"

#include <algorithm>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include "Assets/Importers/HIKARI_ModelImportExtensions.h"
#include "Assets/Semantics/HIKARI_AssetSourceSemantics.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Text/HIKARI_UtfPath.h"
#include "HIKARI/Project/ModelImportExtension.h"
#include "HIKARI/Project/ShadingClass.h"
#include "RenderContracts/Material/HIKARI_ShadingClassRegistry.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectImportExtensions.h"
#include "Runtime/Project/Internal/HIKARI_GameProjectAuthoringInternal.h"
#include "Scene/Features/HIKARI_RuntimeFeatureContextAccess.h"
#include "Scene/HIKARI_SystemTypeRegistry.h"
#include "Scene/HIKARI_World.h"
#include "Scene/HIKARI_WorldMassStore.h"

namespace HIKARI {
namespace {

template <class Callback>
bool InvokeProjectCallback(std::string_view owner, std::string_view callback, Callback&& value) noexcept {
    try {
        std::forward<Callback>(value)();
        return true;
    } catch (const std::exception& error) {
        HIKARI_LOG_ERROR("[GameProjectSdk] " + std::string(owner) + " " + std::string(callback) +
                         " failed: " + error.what());
    } catch (...) {
        HIKARI_LOG_ERROR("[GameProjectSdk] " + std::string(owner) + " " + std::string(callback) +
                         " failed with an unknown exception.");
    }
    return false;
}

} // namespace

ExtensionSystemAdapter::ExtensionSystemAdapter(std::string systemId, IExtensionSystem* system,
                                               DestroyExtensionSystemFn destroy, ExtensionSystemHooks hooks) noexcept
    : systemId_(std::move(systemId)), system_(system), destroy_(destroy), hooks_(hooks) {}

ExtensionSystemAdapter::~ExtensionSystemAdapter() {
    if (system_ != nullptr && destroy_ != nullptr) {
        destroy_(system_);
    }
    system_ = nullptr;
}

std::string_view ExtensionSystemAdapter::GetName() const { return systemId_; }

const GameProjectMassSystemScheduleDesc& ExtensionSystemAdapter::GetMassSystemSchedule() const noexcept {
    return hooks_.massSchedule;
}

bool ExtensionSystemAdapter::ExecuteMassPartition(const GameProjectMassPartitionInput& input,
                                                  GameProjectMassPartitionOutput& output,
                                                  const GameProjectMassCommandWriter& commands,
                                                  const FrameContext& frame) const noexcept {
    return system_ != nullptr && hooks_.executeMass != nullptr &&
           hooks_.executeMass(system_, &input, &output, &commands, &frame);
}

const GameProjectRenderObserverDesc& ExtensionSystemAdapter::GetRenderObserverDesc() const noexcept {
    return hooks_.renderObserver;
}

bool ExtensionSystemAdapter::ObserveRenderFrame(const GameProjectRenderFrameView& frame) const noexcept {
    return system_ != nullptr && hooks_.observeRender != nullptr && hooks_.observeRender(system_, &frame);
}

const GameProjectRenderPassDesc& ExtensionSystemAdapter::GetRenderPassDesc() const noexcept {
    return hooks_.renderPass;
}

bool ExtensionSystemAdapter::ExecuteRenderPass(const GameProjectRenderPassContext& context) const noexcept {
    return system_ != nullptr && hooks_.executeRenderPass != nullptr && hooks_.executeRenderPass(system_, &context);
}

#define HIKARI_INVOKE_EXTENSION_SYSTEM(Name)                                                                           \
    void ExtensionSystemAdapter::Name(World& world, const FrameContext& frame) {                                       \
        if (system_ == nullptr) {                                                                                      \
            return;                                                                                                    \
        }                                                                                                              \
        WorldView view = GameProjectSdkAccess::MakeWorldView(world);                                                   \
        InvokeProjectCallback(systemId_, #Name, [this, &view, &frame]() { system_->Name(view, frame); });              \
    }

void ExtensionSystemAdapter::OnWorldAttached(World& world) {
    if (system_ == nullptr) {
        return;
    }
    WorldView view = GameProjectSdkAccess::MakeWorldView(world);
    InvokeProjectCallback(systemId_, "OnWorldAttached", [this, &view]() { system_->OnWorldAttached(view); });
}

void ExtensionSystemAdapter::OnWorldDetached(World& world) {
    if (system_ == nullptr) {
        return;
    }
    WorldView view = GameProjectSdkAccess::MakeWorldView(world);
    InvokeProjectCallback(systemId_, "OnWorldDetached", [this, &view]() { system_->OnWorldDetached(view); });
}

HIKARI_INVOKE_EXTENSION_SYSTEM(PreUpdate)
HIKARI_INVOKE_EXTENSION_SYSTEM(PreFixedUpdate)
HIKARI_INVOKE_EXTENSION_SYSTEM(FixedUpdate)
HIKARI_INVOKE_EXTENSION_SYSTEM(PostFixedUpdate)
HIKARI_INVOKE_EXTENSION_SYSTEM(Update)
HIKARI_INVOKE_EXTENSION_SYSTEM(LateUpdate)
HIKARI_INVOKE_EXTENSION_SYSTEM(PreRender)
HIKARI_INVOKE_EXTENSION_SYSTEM(Render)
HIKARI_INVOKE_EXTENSION_SYSTEM(PostRender)

#undef HIKARI_INVOKE_EXTENSION_SYSTEM

namespace {

// 扩展系统の型を登録する。保存する設定は持たない（場面の系统の項目には有効・実行順だけが入る）。
bool RegisterExtensionSystemType(SystemTypeRegistry& registry, std::string_view featureId,
                                 const ExtensionSystemDescriptor& descriptor, const ExtensionSystemHooks& hooks) {
    if (descriptor.systemId.empty() || descriptor.create == nullptr || descriptor.destroy == nullptr) {
        return false;
    }

    const std::string systemId(descriptor.systemId);
    const CreateExtensionSystemFn create = descriptor.create;
    const DestroyExtensionSystemFn destroy = descriptor.destroy;

    SystemTypeInfo info{};
    info.systemId = systemId;
    info.factory = [systemId, create, destroy, hooks](const nlohmann::json&) -> std::unique_ptr<ISystem> {
        IExtensionSystem* system = create();
        if (system == nullptr) {
            return {};
        }
        try {
            return std::make_unique<ExtensionSystemAdapter>(systemId, system, destroy, hooks);
        } catch (...) {
            destroy(system);
            return {};
        }
    };
    info.displayName = descriptor.displayName.empty() ? systemId : std::string(descriptor.displayName);
    info.featureId = std::string(featureId);
    info.hasParallelMassSchedule = hooks.executeMass != nullptr;
    info.parallelMassSchedule = hooks.massSchedule;
    info.hasRenderObserver = hooks.observeRender != nullptr;
    info.renderObserver = hooks.renderObserver;
    info.hasRenderPass = hooks.executeRenderPass != nullptr;
    info.renderPass = hooks.renderPass;
    return registry.Register(std::move(info));
}

} // namespace

bool RuntimeFeatureContext::RegisterParallelMassSystemRaw(ExtensionSystemDescriptor descriptor,
                                                          const GameProjectMassSystemScheduleDesc& schedule,
                                                          ExecuteGameProjectMassPartitionFn execute) {
    ExtensionSystemHooks hooks{};
    hooks.massSchedule = schedule;
    hooks.executeMass = execute;
    return systemTypeRegistry_ != nullptr && massSchemaRegistry_ != nullptr && execute != nullptr &&
           IsValidParallelMassSystemSchedule(schedule) &&
           RuntimeFeatureContextAccess::MassSchemas(*this).Find(schedule.access.typeId) != nullptr &&
           RegisterExtensionSystemType(RuntimeFeatureContextAccess::Systems(*this), featureId_, descriptor, hooks);
}

bool RuntimeFeatureContext::RegisterRenderObserverSystemRaw(ExtensionSystemDescriptor descriptor,
                                                            const GameProjectRenderObserverDesc& observer,
                                                            ObserveGameProjectRenderFrameFn observe) {
    ExtensionSystemHooks hooks{};
    hooks.renderObserver = observer;
    hooks.observeRender = observe;
    return systemTypeRegistry_ != nullptr && observe != nullptr && IsValidRenderObserverDesc(observer) &&
           RegisterExtensionSystemType(RuntimeFeatureContextAccess::Systems(*this), featureId_, descriptor, hooks);
}

bool RuntimeFeatureContext::RegisterRenderPassSystemRaw(ExtensionSystemDescriptor descriptor,
                                                        const GameProjectRenderPassDesc& pass,
                                                        ExecuteGameProjectRenderPassFn execute) {
    ExtensionSystemHooks hooks{};
    hooks.renderPass = pass;
    hooks.executeRenderPass = execute;
    return systemTypeRegistry_ != nullptr && execute != nullptr && IsValidRenderPassDesc(pass) &&
           RegisterExtensionSystemType(RuntimeFeatureContextAccess::Systems(*this), featureId_, descriptor, hooks);
}

bool RuntimeFeatureContext::RegisterMassDataRaw(const GameProjectMassDataTypeDesc& descriptor) {
    if (massSchemaRegistry_ == nullptr || descriptor.structSize != kGameProjectMassDataTypeDescV1Size ||
        descriptor.version != kGameProjectWorldMassVersion || descriptor.reserved != 0u) {
        return false;
    }
    return RuntimeFeatureContextAccess::MassSchemas(*this).Register(
        WorldMassSchema{descriptor.typeId, descriptor.layoutHash, descriptor.schemaVersion, descriptor.dataSize,
                        descriptor.dataAlignment});
}

bool RuntimeFeatureContext::RegisterMassRenderProxy(const GameProjectWorldMassRenderProxyDesc& descriptor) {
    return massSchemaRegistry_ != nullptr &&
           RuntimeFeatureContextAccess::MassSchemas(*this).RegisterRenderProxy(descriptor);
}

} // namespace HIKARI

namespace HIKARI {

// SDK の取り込み拡張の窓口（コンストラクタは非公開）を引擎側で作る。
struct ModelImportExtensionAccess {
    static ImportExtensionCatalog MakeCatalog(std::string_view moduleId) noexcept {
        return ImportExtensionCatalog(moduleId);
    }
    static ModelImportExtensionOutput MakeOutput(ASSETS::MODELS::ModelImportExtensionResult& result) noexcept {
        return ModelImportExtensionOutput(&result);
    }
    static std::string_view ModuleId(const ImportExtensionCatalog& catalog) noexcept { return catalog.moduleId_; }
    static ASSETS::MODELS::ModelImportExtensionResult* Result(const ModelImportExtensionOutput& output) noexcept {
        return static_cast<ASSETS::MODELS::ModelImportExtensionResult*>(output.result_);
    }
};

namespace {

MATH::Vec3 ToVec3(const GameProjectFloat3& value) noexcept { return {value.x, value.y, value.z}; }

ExpressionOverrideMode ToOverride(GameProjectExpressionOverride value) noexcept {
    switch (value) {
    case GameProjectExpressionOverride::Block: return ExpressionOverrideMode::Block;
    case GameProjectExpressionOverride::Blend: return ExpressionOverrideMode::Blend;
    default: return ExpressionOverrideMode::None;
    }
}

} // namespace

void ModelImportExtensionOutput::SetModuleData(std::string_view data) noexcept {
    try {
        if (auto* result = ModelImportExtensionAccess::Result(*this)) {
            result->moduleData.assign(data);
        }
    } catch (...) {
    }
}

bool ModelImportExtensionOutput::AddExpression(const GameProjectModelExpression& source) noexcept {
    try {
        auto* result = ModelImportExtensionAccess::Result(*this);
        if (result == nullptr || source.structSize < sizeof(GameProjectModelExpression) || source.version != 1u ||
            source.name.empty() || (source.bindCount > 0u && source.binds == nullptr)) {
            return false;
        }
        ModelExpression expression{};
        expression.name = std::string(source.name);
        expression.isBinary = source.isBinary != 0u;
        expression.overrideBlink = ToOverride(source.overrideBlink);
        expression.overrideLookAt = ToOverride(source.overrideLookAt);
        expression.overrideMouth = ToOverride(source.overrideMouth);
        for (uint32_t index = 0u; index < source.bindCount; ++index) {
            const GameProjectModelExpressionBind& bind = source.binds[index];
            expression.morphTargetBinds.push_back({bind.meshIndex, bind.targetIndex, bind.weight});
        }
        result->expressions.push_back(std::move(expression));
        return true;
    } catch (...) {
        return false;
    }
}

bool ModelImportExtensionOutput::SetMaterialResponse(const GameProjectModelMaterialResponse& source) noexcept {
    try {
        auto* result = ModelImportExtensionAccess::Result(*this);
        if (result == nullptr || source.structSize < sizeof(GameProjectModelMaterialResponse) || source.version != 1u ||
            source.node.empty() || (source.parameterCount > 0u && source.parameters == nullptr)) {
            return false;
        }
        MaterialResponse response{std::string(source.node), {}};
        for (uint32_t index = 0u; index < source.parameterCount; ++index) {
            const GameProjectMaterialParameterValue& parameter = source.parameters[index];
            response.parameters.emplace_back(
                std::string(parameter.id),
                MATH::Vec4{parameter.value.x, parameter.value.y, parameter.value.z, parameter.value.w});
        }
        std::erase_if(result->materialResponses,
                      [&](const auto& entry) { return entry.first == source.materialIndex; });
        result->materialResponses.emplace_back(source.materialIndex, std::move(response));
        return true;
    } catch (...) {
        return false;
    }
}

bool ModelImportExtensionOutput::SetSpringBones(const GameProjectSpringBoneSetup& source) noexcept {
    try {
        auto* result = ModelImportExtensionAccess::Result(*this);
        if (result == nullptr || source.structSize < sizeof(GameProjectSpringBoneSetup) || source.version != 1u ||
            (source.colliderCount > 0u && source.colliders == nullptr) ||
            (source.colliderGroupCount > 0u && source.colliderGroups == nullptr) ||
            (source.chainCount > 0u && source.chains == nullptr)) {
            return false;
        }
        SpringBoneSetup setup{};
        for (uint32_t index = 0u; index < source.colliderCount; ++index) {
            const GameProjectSpringCollider& collider = source.colliders[index];
            setup.colliders.push_back({collider.node,
                                       collider.shape == GameProjectSpringColliderShape::Capsule
                                           ? SpringBoneColliderShape::Capsule
                                           : SpringBoneColliderShape::Sphere,
                                       ToVec3(collider.offset), collider.radius, ToVec3(collider.tail)});
        }
        for (uint32_t index = 0u; index < source.colliderGroupCount; ++index) {
            const GameProjectSpringColliderGroup& group = source.colliderGroups[index];
            if (group.colliderCount > 0u && group.colliders == nullptr) {
                return false;
            }
            setup.colliderGroups.push_back(
                {std::string(group.name), {group.colliders, group.colliders + group.colliderCount}});
        }
        for (uint32_t index = 0u; index < source.chainCount; ++index) {
            const GameProjectSpringChain& chain = source.chains[index];
            if ((chain.jointCount > 0u && chain.joints == nullptr) ||
                (chain.colliderGroupCount > 0u && chain.colliderGroups == nullptr)) {
                return false;
            }
            SpringBoneChain target{std::string(chain.name), {}, {}, chain.center};
            for (uint32_t joint = 0u; joint < chain.jointCount; ++joint) {
                const GameProjectSpringJoint& item = chain.joints[joint];
                target.joints.push_back({item.node, item.hitRadius, item.stiffness, item.gravityPower,
                                         ToVec3(item.gravityDir), item.dragForce});
            }
            target.colliderGroups.assign(chain.colliderGroups, chain.colliderGroups + chain.colliderGroupCount);
            setup.springs.push_back(std::move(target));
        }
        result->springBones = std::move(setup);
        return true;
    } catch (...) {
        return false;
    }
}

bool ImportExtensionCatalog::RegisterModelExtension(const GameProjectModelImportHandlerDesc& desc) noexcept {
    try {
        if (desc.structSize < sizeof(GameProjectModelImportHandlerDesc) || desc.handle == nullptr ||
            desc.extensionName.empty()) {
            return false;
        }
        ASSETS::MODELS::ModelImportExtensionHandlerDesc handler{};
        handler.extensionName = std::string(desc.extensionName);
        handler.moduleId = std::string(ModelImportExtensionAccess::ModuleId(*this));
        handler.handlerVersion = std::string(desc.handlerVersion);
        handler.handle = [function = desc.handle,
                          userData = desc.userData](const ModelAsset& model, const ModelImportExtension& extension,
                                                    ASSETS::MODELS::ModelImportExtensionResult& outResult) {
            std::vector<const char*> nodeNames{};
            std::vector<int32_t> nodeMeshes{};
            nodeNames.reserve(model.nodes.size());
            nodeMeshes.reserve(model.nodes.size());
            for (const ModelNode& node : model.nodes) {
                nodeNames.push_back(node.name.c_str());
                nodeMeshes.push_back(node.meshIndex);
            }
            GameProjectModelImportExtension view{};
            view.extensionName = extension.name;
            view.json = extension.json;
            view.sourcePath = model.sourcePath;
            view.nodeCount = static_cast<uint32_t>(model.nodes.size());
            view.nodeNames = nodeNames.data();
            view.nodeMeshes = nodeMeshes.data();
            view.materialCount = static_cast<uint32_t>(model.materials.size());
            ModelImportExtensionOutput output = ModelImportExtensionAccess::MakeOutput(outResult);
            return function(view, output, userData);
        };
        std::string error{};
        if (!ASSETS::MODELS::RegisterModelImportExtensionHandler(std::move(handler), error)) {
            HIKARI_LOG_ERROR("[ImportExtension] " + error);
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool RegisterShadingClass(ImportExtensionCatalog& catalog, const GameProjectShadingClassDesc& desc) noexcept {
    try {
        const std::string moduleId(ModelImportExtensionAccess::ModuleId(catalog));
        const auto reject = [&](std::string_view reason) {
            HIKARI_LOG_ERROR("[ShadingClass] " + moduleId + " " + std::string(desc.nodeType) + ": " +
                             std::string(reason));
            return false;
        };
        if (desc.structSize < sizeof(GameProjectShadingClassDesc) || desc.version < 1u)
            return reject("unsupported description version");
        if ((desc.parameterCount != 0u && desc.parameters == nullptr) ||
            (desc.resourceCount != 0u && desc.resources == nullptr) ||
            (desc.featureCount != 0u && desc.features == nullptr))
            return reject("an array has a count but no data");
        ShadingClassDescription description{};
        description.moduleId = moduleId;
        description.nodeType = std::string(desc.nodeType);
        description.displayName = std::string(desc.displayName);
        description.summary = std::string(desc.summary);
        description.shaderSource = TEXT::PathFromUtf8(desc.shaderPathUtf8);
        description.version = std::string(desc.classVersion);
        description.vertexAmbient = desc.vertexAmbient != 0u;
        description.anchor = desc.anchor != 0u;
        description.screenLayers = desc.screenLayers != 0u;
        description.overlay = desc.overlay != 0u;
        // outline は version 2 から（それより前の記述では末尾の詰め物）。
        description.outline = desc.version >= 2u && desc.outline != 0u;
        for (uint32_t i = 0u; i < desc.parameterCount; ++i) {
            const GameProjectShadingClassParameter& source = desc.parameters[i];
            ShadingClassParameter parameter{};
            switch (source.type) {
            case GameProjectShadingValueType::Float1: parameter.type = MaterialValueType::Float1; break;
            case GameProjectShadingValueType::Float2: parameter.type = MaterialValueType::Float2; break;
            case GameProjectShadingValueType::Float3: parameter.type = MaterialValueType::Float3; break;
            case GameProjectShadingValueType::Float4: parameter.type = MaterialValueType::Float4; break;
            default: return reject("parameter " + std::string(source.pin) + " has an unknown value type");
            }
            parameter.pin = std::string(source.pin);
            parameter.parameterId = std::string(source.parameterId);
            parameter.displayName = std::string(source.displayName);
            parameter.defaultValue = {source.defaultValue.x, source.defaultValue.y, source.defaultValue.z,
                                      source.defaultValue.w};
            parameter.slot = source.slot;
            parameter.component = source.component;
            description.parameters.push_back(std::move(parameter));
        }
        for (uint32_t i = 0u; i < desc.resourceCount; ++i) {
            const GameProjectShadingClassResource& source = desc.resources[i];
            if (source.encoding != GameProjectShadingTextureEncoding::Linear &&
                source.encoding != GameProjectShadingTextureEncoding::Srgb)
                return reject("resource " + std::string(source.resourceId) + " has an unknown encoding");
            ShadingClassResource resource{};
            resource.resourceId = std::string(source.resourceId);
            resource.displayName = std::string(source.displayName);
            resource.type = MaterialResourceType::Texture2D;
            resource.semantic = MaterialResourceSemantic::Custom;
            resource.slot = source.slot;
            resource.srgb = source.encoding == GameProjectShadingTextureEncoding::Srgb;
            description.resources.push_back(std::move(resource));
        }
        for (uint32_t i = 0u; i < desc.featureCount; ++i) {
            const GameProjectShadingClassFeature& source = desc.features[i];
            if (source.node != GameProjectShadingClassEngineNode::FresnelRim)
                return reject("feature names an engine node this engine does not offer");
            description.features.push_back({MaterialProgramCapability::FresnelRim, source.bit});
        }
        std::string error{};
        if (!::HIKARI::RegisterShadingClass(std::move(description), error)) {
            HIKARI_LOG_ERROR("[ShadingClass] " + moduleId + ": " + error);
            return false;
        }
        return true;
    } catch (...) {
        try {
            HIKARI_LOG_ERROR("[ShadingClass] shading class registration failed with an exception");
        } catch (...) {
        }
        return false;
    }
}

} // namespace HIKARI

namespace HIKARI::PROJECT::INTERNAL {

bool RegisterGameProjectImportExtensions(const RUNTIME::GameProjectModuleApi& api, void* instance,
                                         std::string_view moduleId) noexcept {
    ImportExtensionCatalog catalog = ModelImportExtensionAccess::MakeCatalog(moduleId);
    return api.registerImportExtensions(instance, &catalog);
}

} // namespace HIKARI::PROJECT::INTERNAL
