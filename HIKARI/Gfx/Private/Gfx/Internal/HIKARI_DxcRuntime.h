#pragma once

#include <filesystem>
#include <mutex>
#include <string>

#include <Windows.h>
#include <dxcapi.h>
#include <wrl/client.h>

#include "Core/Hashing/HIKARI_Sha256.h"

namespace HIKARI::GFX::INTERNAL {

enum class DxcRuntimePurpose {
    RuntimeSourceFallback,
    Cook,
};

struct DxcRuntimeSnapshot {
    Microsoft::WRL::ComPtr<IDxcUtils> utils{};
    Microsoft::WRL::ComPtr<IDxcCompiler3> compiler{};
    Microsoft::WRL::ComPtr<IDxcValidator> validator{};
    Microsoft::WRL::ComPtr<IDxcIncludeHandler> defaultIncludeHandler{};
    std::filesystem::path compilerPath{};
    std::filesystem::path validatorPath{};
    std::string compilerVersion{};
    HASH::Sha256Digest compilerBinaryHash{};
    HASH::Sha256Digest validatorBinaryHash{};
    bool cookContractVerified = false;
};

bool AcquireDxcRuntime(DxcRuntimePurpose purpose, DxcRuntimeSnapshot& outRuntime, std::string& outError) noexcept;

// 引擎の構成で固定した dxcompiler.dll の SHA-256（16 進）。中身で鍵を作る編訳結果の鍵に入れる（DXC を読み込まずに分かる）。
const char* PinnedDxcCompilerSha256() noexcept;
// 読み込んだ DXC がその固定の版か（中身の鍵で残してよいか）。
bool IsPinnedDxcCompiler(const DxcRuntimeSnapshot& runtime) noexcept;

std::mutex& GetDxcInvocationMutex() noexcept;

} // namespace HIKARI::GFX::INTERNAL
