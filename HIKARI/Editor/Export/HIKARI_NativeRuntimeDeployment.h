#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace HIKARI::EDITOR {

// D3D12 Agility SDK の実行時（実行ファイル横の D3D12/、HIKARI_D3D12AgilityExports.cpp の D3D12SDKPath と同じ）。
inline constexpr const char* kD3D12AgilityRuntimePath = "D3D12/D3D12Core.dll";

struct NativeRuntimeDeploymentResult {
    bool success = false;
    uint32_t filesCopied = 0;
    std::string message{};
};

NativeRuntimeDeploymentResult DeployNativeRuntimeDependencies(const std::filesystem::path& sourceDirectory,
                                                              const std::filesystem::path& outputDirectory);

bool ValidateNativeRuntimeDependencies(const std::filesystem::path& packageDirectory, std::string& message);

} // namespace HIKARI::EDITOR
