#include "Core/Text/HIKARI_Localization.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxWorkspaceController.h"
#include "Assets/Vfx/HIKARI_VfxEnumNames.h"

#include <array>
#include <string_view>

#include "Assets/HIKARI_AssetDatabase.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxInspectorControls.h"
#include "Editor/Workspaces/Vfx/HIKARI_VfxParticleMaterialField.h"
#include "Render3D/Vfx/HIKARI_ParticleRenderInput.h"

#include "imgui.h"

namespace HIKARI::EDITOR {
void VfxWorkspaceController::DrawEmitterAdvanced(AssetDatabase& database, const VFX::VfxEmitterData& emitter) {
    ImGui::TextWrapped(TEXT::Localize("editor.ui.layer.id.s.e916c5").c_str(), emitter.id.c_str());
    VfxInspectorPropertyEditor orderEditor(*this, database, emitter.id, statusMessage_);
    orderEditor.Unsigned(VfxUiText("Sibling order").c_str(), "order", emitter.order);
    ImGui::SeparatorText(VfxUiText("Attachment / Follow").c_str());
    VfxInspectorPropertyEditor attachmentEditor(*this, database, emitter.attachment.id, statusMessage_);
    attachmentEditor.Choice(VfxUiText("Attachment Mode").c_str(), "mode", VFX::ToString(emitter.attachment.mode),
                            VFX::kVfxAttachmentModeChoices.data(), VFX::kVfxAttachmentModeChoices.size());
    attachmentEditor.Choice(VfxUiText("Follow").c_str(), "follow", VFX::ToString(emitter.attachment.follow),
                            VFX::kVfxFollowModeChoices.data(), VFX::kVfxFollowModeChoices.size());
    if (emitter.attachment.mode == VFX::VfxAttachmentMode::OwnerSocket) {
        attachmentEditor.Text(VfxUiText("Socket Name").c_str(), "socketName", emitter.attachment.socketName);
    }
    attachmentEditor.Vec3(VfxUiText("Local Offset").c_str(), "offset.position", emitter.attachment.offset.position);
    attachmentEditor.Vec3(VfxUiText("Local Rotation (degrees)").c_str(), "offset.rotationEulerDegrees",
                          emitter.attachment.offset.rotationEulerDegrees, 0.1f);
    attachmentEditor.Vec3(VfxUiText("Local Scale").c_str(), "offset.scale", emitter.attachment.offset.scale);

    ImGui::SeparatorText(VfxUiText("Typed Special Outputs").c_str());
    if (emitter.specialOutputs.empty()) {
        ImGui::TextDisabled(
            VfxUiText("No special output profiles. Add one to expose the typed renderer profile.").c_str());
    } else if (selection_.kind == VfxWorkspaceSelectionKind::SpecialOutput) {
        ImGui::TextDisabled(TEXT::Localize("editor.ui.editing.selected.special.output.profile.s.008a05").c_str(),
                            selection_.targetId.c_str());
    }
    bool removeOutput = false;
    std::string removeOutputId{};
    for (const VFX::VfxSpecialOutputData& output : emitter.specialOutputs) {
        if (selection_.kind == VfxWorkspaceSelectionKind::SpecialOutput && selection_.targetId != output.id) {
            continue;
        }
        ImGui::PushID(output.id.c_str());
        ImGui::Separator();
        if (ImGui::Selectable(output.id.c_str(), selection_.kind == VfxWorkspaceSelectionKind::SpecialOutput &&
                                                     selection_.targetId == output.id)) {
            Select({VfxWorkspaceSelectionKind::SpecialOutput, output.id, emitter.id});
        }
        if (VFX::IsRetiredVfxSpecialOutputType(output.type)) {
            // 廃止した出力（武器路径扭曲・屏幕冲击）：パラメータは編集できず、削除だけできる。資産には残るが画面には出ない。
            ImGui::TextDisabled("%s", std::string(VFX::ToString(output.type)).c_str());
            ImGui::TextWrapped("%s", VfxUiText("Retired, not rendered: weapon paths use trails now; screen impulse "
                                               "will be replaced once Screen Effects ship.")
                                         .c_str());
            if (ImGui::SmallButton(VfxUiText("Remove Output").c_str())) {
                removeOutput = true;
                removeOutputId = output.id;
            }
            ImGui::PopID();
            continue;
        }
        VfxInspectorPropertyEditor outputEditor(*this, database, output.id, statusMessage_);
        outputEditor.Bool(VfxUiText("Enabled").c_str(), "enabled", output.enabled);
        outputEditor.Choice(VfxUiText("Profile").c_str(), "type", VFX::ToString(output.type),
                            VFX::kVfxSpecialOutputTypeChoices.data(), VFX::kVfxSpecialOutputTypeChoices.size());
        switch (output.type) {
        case VFX::VfxSpecialOutputType::SkinnedAfterimage:
            outputEditor.Unsigned(VfxUiText("Sample Count").c_str(), "skinnedAfterimage.sampleCount",
                                  output.skinnedAfterimage.sampleCount, VFX::kVfxAfterimageSampleCountMin,
                                  VFX::kVfxAfterimageSampleCountMax);
            outputEditor.Float(VfxUiText("Lifetime").c_str(), "skinnedAfterimage.lifetimeSeconds",
                               output.skinnedAfterimage.lifetimeSeconds, 0.01f, VFX::kVfxAfterimageLifetimeMin,
                               VFX::kVfxAfterimageLifetimeMax);
            outputEditor.Float(VfxUiText("Opacity").c_str(), "skinnedAfterimage.opacity",
                               output.skinnedAfterimage.opacity, 0.01f, VFX::kVfxAfterimageOpacityMin,
                               VFX::kVfxAfterimageOpacityMax);
            outputEditor.Float(VfxUiText("Fresnel").c_str(), "skinnedAfterimage.fresnel",
                               output.skinnedAfterimage.fresnel, 0.01f, VFX::kVfxAfterimageFresnelMin,
                               VFX::kVfxAfterimageFresnelMax);
            outputEditor.Float(VfxUiText("Dissolve").c_str(), "skinnedAfterimage.dissolve",
                               output.skinnedAfterimage.dissolve, 0.01f, VFX::kVfxAfterimageDissolveMin,
                               VFX::kVfxAfterimageDissolveMax);
            outputEditor.Float(VfxUiText("Shell Offset").c_str(), "skinnedAfterimage.shellOffset",
                               output.skinnedAfterimage.shellOffset, 0.001f, VFX::kVfxAfterimageShellOffsetMin,
                               VFX::kVfxAfterimageShellOffsetMax);
            outputEditor.Color("Color", "skinnedAfterimage.color", output.skinnedAfterimage.color);
            outputEditor.Float(VfxUiText("Intensity").c_str(), "skinnedAfterimage.intensity",
                               output.skinnedAfterimage.intensity, 0.01f, VFX::kVfxAfterimageIntensityMin,
                               VFX::kVfxAfterimageIntensityMax);
            break;
        case VFX::VfxSpecialOutputType::Light:
            outputEditor.Color("Color", "light.color", output.light.color);
            if (emitter.kind == VFX::VfxLayerKind::Fluid || output.light.followFluidGlow) {
                outputEditor.Bool(VfxUiText("Follow Fluid Glow").c_str(), "light.followFluidGlow",
                                  output.light.followFluidGlow);
                if (output.light.followFluidGlow) {
                    ImGui::TextDisabled("%s",
                                        VfxUiText("The light sits at the fluid's glow centre; its flux grows with "
                                                  "the glowing smoke and takes the glow colour.")
                                            .c_str());
                    outputEditor.Float(VfxUiText("Glow Light Share").c_str(), "light.glowShare", output.light.glowShare,
                                       0.01f, VFX::kVfxLightGlowShareMin, VFX::kVfxLightGlowShareMax);
                }
            }
            outputEditor.Float(
                VfxUiText(output.light.followFluidGlow ? "Maximum Flux (lm)" : "Luminous Flux (lm)").c_str(),
                "light.luminousFlux", output.light.luminousFlux, 100.0f, VFX::kVfxLightFluxMin, VFX::kVfxLightFluxMax);
            outputEditor.Float(VfxUiText("Range").c_str(), "light.range", output.light.range, 0.05f,
                               VFX::kVfxLightRangeMin, VFX::kVfxLightRangeMax);
            outputEditor.Float(VfxUiText("Source Radius").c_str(), "light.sourceRadius", output.light.sourceRadius,
                               0.01f, VFX::kVfxLightSourceRadiusMin, VFX::kVfxLightSourceRadiusMax);
            outputEditor.Float(VfxUiText("Flicker Frequency").c_str(), "light.flickerFrequency",
                               output.light.flickerFrequency, 0.1f, VFX::kVfxLightFlickerFrequencyMin,
                               VFX::kVfxLightFlickerFrequencyMax);
            outputEditor.Float(VfxUiText("Flicker Amplitude").c_str(), "light.flickerAmplitude",
                               output.light.flickerAmplitude, 0.01f, VFX::kVfxLightFlickerAmplitudeMin,
                               VFX::kVfxLightFlickerAmplitudeMax);
            outputEditor.Unsigned(VfxUiText("Priority").c_str(), "light.priority", output.light.priority,
                                  VFX::kVfxLightPriorityMin, VFX::kVfxLightPriorityMax);
            outputEditor.Bool(VfxUiText("Casts Shadows").c_str(), "light.castsShadows", output.light.castsShadows);
            break;
        default: break;
        }
        if (ImGui::SmallButton(VfxUiText("Remove Output").c_str())) {
            removeOutput = true;
            removeOutputId = output.id;
        }
        ImGui::PopID();
    }
    const auto addOutput = [this, &emitter](VFX::VfxSpecialOutputType type) {
        std::string outputId{};
        std::string message{};
        if (!AddSpecialOutput(emitter.id, type, {}, outputId, message)) {
            statusMessage_ = message;
        }
    };
    // 流体域の層は Light 出力だけ、流体源の層は何も持てない（Vfx.FluidLayerFeature）。
    const bool fluidDomain = emitter.kind == VFX::VfxLayerKind::Fluid;
    if (!fluidDomain && emitter.kind != VFX::VfxLayerKind::FluidSource) {
        if (ImGui::Button(VfxUiText("Add SkinnedAfterimage Output").c_str())) {
            addOutput(VFX::VfxSpecialOutputType::SkinnedAfterimage);
        }
    }
    if (emitter.kind != VFX::VfxLayerKind::FluidSource && ImGui::Button(VfxUiText("Add Light Output").c_str())) {
        addOutput(VFX::VfxSpecialOutputType::Light);
    }
    if (removeOutput) {
        std::string message{};
        (void)RemoveSpecialOutput(removeOutputId, message);
        statusMessage_ = message;
    }
}
} // namespace HIKARI::EDITOR
