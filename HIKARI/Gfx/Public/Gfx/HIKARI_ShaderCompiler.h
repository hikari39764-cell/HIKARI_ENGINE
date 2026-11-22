#pragma once

#include <cstddef>
#include <filesystem>
#include <span>

#include "Gfx/HIKARI_D3DBlobCompat.h"

#include <d3d12.h>

namespace HIKARI::GFX {

enum class ShaderStage {
    Vertex,
    Pixel,
    Compute,
    Amplification,
    Mesh,
    Geometry,
};
static_assert(static_cast<int>(ShaderStage::Vertex) == 0);
static_assert(static_cast<int>(ShaderStage::Pixel) == 1);
static_assert(static_cast<int>(ShaderStage::Compute) == 2);
static_assert(static_cast<int>(ShaderStage::Amplification) == 3);
static_assert(static_cast<int>(ShaderStage::Mesh) == 4);
static_assert(static_cast<int>(ShaderStage::Geometry) == 5);

const wchar_t* ShaderModel6Profile(ShaderStage stage);

bool SupportsShaderModel6(ID3D12Device* device);
bool SupportsShaderModel(ID3D12Device* device, D3D_SHADER_MODEL minimumModel);

// HIKARI/Shaders/... は EngineContent に固定し、
// その他の相対パスは Project 側の呼び出し規約を維持する。
std::filesystem::path ResolveShaderSourcePath(const std::filesystem::path& path);

// defines は "NAME=VALUE" の並び（-D で渡し、実行時の編譯の残しの鍵にも入れる）。
bool CompileShaderFileSm6(const wchar_t* path, const char* entry, const wchar_t* profile, ID3DBlob** outBlob,
                          std::span<const wchar_t* const> defines = {});

bool CompileShaderFileSm6(const wchar_t* path, const char* entry, ShaderStage stage, ID3DBlob** outBlob);

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            const wchar_t* profile, ID3DBlob** outBlob, std::span<const wchar_t* const> defines = {});

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            ShaderStage stage, ID3DBlob** outBlob);

} // namespace HIKARI::GFX
