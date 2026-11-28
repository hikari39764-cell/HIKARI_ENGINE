#include "Gfx/HIKARI_ShaderCompiler.h"
#include "Core/HIKARI_StartupTimer.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <d3dcompiler.h>
#include <dxcapi.h>
#include <wrl/client.h>

#include "Core/Content/HIKARI_EngineContentContext.h"
#include "Core/Hashing/HIKARI_FnvHash.h"
#include "Core/HIKARI_Logger.h"
#include "Diagnostics/HIKARI_DebugLogBuffer.h"
#include "Gfx/HIKARI_DXCheck.h"
#include "Gfx/HIKARI_ShaderCookCompiler.h"
#include "Gfx/Internal/HIKARI_DxcRuntime.h"
#include "Gfx/Internal/HIKARI_ShaderCookFileSystem.h"
#include "Gfx/Internal/HIKARI_ShaderIncludePlan.h"
#include "Core/Paths/HIKARI_UserDataPath.h"

#pragma comment(lib, "d3dcompiler.lib")

namespace HIKARI::GFX {

using Microsoft::WRL::ComPtr;

namespace {
bool IsEngineShaderLogicalPath(const std::filesystem::path& path) {
    const std::filesystem::path normalized = path.lexically_normal();
    auto part = normalized.begin();
    if (part == normalized.end() || *part != L"HIKARI") {
        return false;
    }
    ++part;
    return part != normalized.end() && *part == L"Shaders";
}

std::filesystem::path MakeEngineContentRelativePath(const std::filesystem::path& logicalPath) {
    std::filesystem::path relative{};
    const std::filesystem::path normalized = logicalPath.lexically_normal();
    auto part = normalized.begin();
    const auto end = normalized.end();
    if (part != end && *part == L"HIKARI") {
        ++part;
    }
    for (; part != end; ++part) {
        relative /= *part;
    }
    return relative;
}

std::wstring WidenAscii(const char* text) {
    std::wstring out;
    if (text == nullptr) {
        return out;
    }
    while (*text != '\0') {
        out.push_back(static_cast<wchar_t>(*text));
        ++text;
    }
    return out;
}

std::string NarrowUtf8(const wchar_t* text) {
    if (text == nullptr || *text == L'\0') {
        return {};
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(bytes - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), bytes, nullptr, nullptr);
    return out;
}

std::string BlobToString(IDxcBlobUtf8* blob) {
    if (blob == nullptr || blob->GetStringLength() == 0) {
        return {};
    }
    return std::string(blob->GetStringPointer(), blob->GetStringPointer() + blob->GetStringLength());
}

void ReportCompileError(const std::string& message) {
    if (!message.empty()) {
        DEBUGLOG::PushRenderError(message);
    }
}

// sourceDirectoryFirst：原文のフォルダを引擎の着色器フォルダより先に探す（include 計画で編む模块の着色器。計画の根の
// 順（模块の根 → EngineSdk）と同じにしないと、<Local.hlsli> の候補を DXC が先に引擎側で問い、計画の外として断られる）。
void AppendCommonArgs(std::vector<LPCWSTR>& args, std::vector<std::wstring>& owned, const wchar_t* sourceName,
                      const char* entry, const wchar_t* profile, const wchar_t* filePath,
                      std::span<const wchar_t* const> defines, bool sourceDirectoryFirst) {
    const std::wstring entryW = WidenAscii(entry);
    owned.push_back(sourceName != nullptr ? std::wstring(sourceName) : L"HIKARI_RuntimeShader");
    owned.push_back(entryW);
    owned.push_back(profile != nullptr ? std::wstring(profile) : L"ps_6_0");
    owned.push_back(ResolveShaderSourcePath(L"HIKARI/Shaders").wstring());
    if (filePath != nullptr) {
        const std::filesystem::path sourcePath(filePath);
        if (sourcePath.has_parent_path()) {
            owned.push_back(sourcePath.parent_path().wstring());
            if (sourceDirectoryFirst) {
                std::swap(owned[3], owned[4]);
            }
        }
    }

    args.push_back(owned[0].c_str());
    args.push_back(L"-E");
    args.push_back(owned[1].c_str());
    args.push_back(L"-T");
    args.push_back(owned[2].c_str());
    args.push_back(L"-HV");
    args.push_back(L"2021");
    args.push_back(L"-I");
    args.push_back(owned[3].c_str());
    if (owned.size() > 4) {
        args.push_back(L"-I");
        args.push_back(owned[4].c_str());
    }
#if defined(_DEBUG)
    args.push_back(DXC_ARG_DEBUG);
    args.push_back(L"-Qembed_debug");
#endif
    for (const wchar_t* define : defines) {
        args.push_back(L"-D");
        args.push_back(define);
    }
    // Runtime PSOs must use production-grade DXIL in every C++ build.
    // Unoptimized mesh/amplification shaders can exceed driver-side
    // compilation budgets even though their source is valid. Debug
    // builds retain embedded symbols for PIX and diagnostics.
    args.push_back(DXC_ARG_OPTIMIZATION_LEVEL3);
}

// 実行時の編譯の残しの鍵に宏を入れる（宏だけが違う編譯を取り違えない）。
void AppendDefinesToKeyText(std::string& text, std::span<const wchar_t* const> defines) {
    for (const wchar_t* define : defines) {
        text.push_back('\n');
        text.append(NarrowUtf8(define));
    }
}

bool CopyDxcBlobToD3DBlob(IDxcBlob* shaderBlob, ID3DBlob** outBlob) {
    if (shaderBlob == nullptr || outBlob == nullptr) {
        return false;
    }
    *outBlob = nullptr;
    ComPtr<ID3DBlob> compatBlob;
    HRESULT hr = D3DCreateBlob(shaderBlob->GetBufferSize(), compatBlob.GetAddressOf());
    if (!HIKARI_DX_CHECK(hr, "ShaderCompiler::Create D3DBlob")) {
        return false;
    }
    std::memcpy(compatBlob->GetBufferPointer(), shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize());
    *outBlob = compatBlob.Detach();
    return true;
}

// 実行時に原文から作ったシェーダーを利用者フォルダーに残し、次の起動では読み直すだけにする（原文の翻訳と
// dxcompiler の読み込みを省く）。鍵には実行ファイルの大きさと更新時刻を含める。
// 出荷ビルド：引擎に同梱の原文と翻訳器は実行ファイルと一緒にしか変わらないので、それで足りる。模块の着色器は
// 実行ファイルと別に入れ替わるので、include 計画に入った全部の文件の中身の哈希を鍵に含める（CompileSourceCached）。
// 開発用のビルド：引擎の着色器の原文も直されるので、引擎の着色器フォルダ全体の印を全部の鍵に含める（取り込まれる
// .hlsli を直しても古い結果を拾わない）。これが無い間は起動のたびに 1〜5 秒かけて編み直していた。
const std::string& ExecutableStamp() {
    static const std::string stamp = [] {
        wchar_t buffer[MAX_PATH * 2]{};
        const DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
        std::error_code error{};
        const std::filesystem::path exe(std::wstring(buffer, length));
        const auto size = std::filesystem::file_size(exe, error);
        const auto time = std::filesystem::last_write_time(exe, error).time_since_epoch().count();
        return std::to_string(error ? 0 : size) + ":" + std::to_string(time);
    }();
    return stamp;
}

#if !defined(HIKARI_SHIPPING)
// フォルダ（下位を含む）の .hlsl / .hlsli 全部の印（パス・大きさ・更新時刻）。開発用のビルドの引擎の着色器の印だけが使う。
std::wstring ShaderFolderStamp(const std::filesystem::path& folder) {
    std::vector<std::wstring> entries{};
    std::error_code error{};
    for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        const std::filesystem::path extension = it->path().extension();
        std::error_code entryError{};
        if ((extension == L".hlsl" || extension == L".hlsli") && it->is_regular_file(entryError)) {
            entries.push_back(it->path().generic_wstring() + L":" + std::to_wstring(it->file_size(entryError)) + L":" +
                              std::to_wstring(it->last_write_time(entryError).time_since_epoch().count()));
        }
    }
    std::sort(entries.begin(), entries.end());
    std::wstring stamp{};
    for (const std::wstring& entry : entries) {
        stamp += entry + L"\n";
    }
    return stamp;
}
#endif

#if defined(HIKARI_SHIPPING)
std::filesystem::path RuntimeShaderCacheDirectory() {
    const std::filesystem::path root = PLATFORM::GetHikariRuntimeUserRoot();
    return root.empty() ? std::filesystem::path{} : root / "Cache" / "Shaders";
}
#else
// 開発用のビルドは利用者ごとに 1 か所（項目をまたいで共有する）。原文を直すたびに新しい鍵の結果が増えるので、
// プロセスで最初に使う時に 30 日より古いものを消す。
std::filesystem::path RuntimeShaderCacheDirectory() {
    static const std::filesystem::path directory = [] {
        const std::filesystem::path root = PLATFORM::GetLocalAppDataDirectory();
        if (root.empty()) {
            return std::filesystem::path{};
        }
        std::filesystem::path result = root / "HIKARI" / "Editor" / "Cache" / "Shaders";
        std::error_code error{};
        const auto expiry = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 30);
        for (std::filesystem::directory_iterator it(result, error), end; !error && it != end; it.increment(error)) {
            std::error_code entryError{};
            if (it->path().extension() == L".dxil" && it->last_write_time(entryError) < expiry && !entryError) {
                std::filesystem::remove(it->path(), entryError);
            }
        }
        return result;
    }();
    return directory;
}

// 引擎の着色器フォルダ全体の印。起動時は続けて何十本も編むので、1 秒以内の再計算は省く。
std::wstring EngineShaderFolderStamp() {
    static std::mutex mutex;
    static std::wstring stamp;
    static ULONGLONG computedAt = 0u;
    std::scoped_lock lock(mutex);
    const ULONGLONG now = GetTickCount64();
    if (stamp.empty() || now - computedAt > 1000u) {
        stamp = ShaderFolderStamp(ResolveShaderSourcePath(L"HIKARI/Shaders"));
        computedAt = now;
    }
    return stamp;
}
#endif

uint64_t RuntimeShaderKey(const void* source, size_t sourceBytes, const wchar_t* name, const char* entry,
                          const wchar_t* profile) {
    uint64_t key = HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, source, sourceBytes);
    const std::wstring nameText = name != nullptr ? name : L"";
    const std::string entryText = entry != nullptr ? entry : "";
    const std::wstring profileText = profile != nullptr ? profile : L"";
    key = HASH::Fnv1aBytes(key, nameText.data(), nameText.size() * sizeof(wchar_t));
    key = HASH::Fnv1aBytes(key, entryText.data(), entryText.size());
    key = HASH::Fnv1aBytes(key, profileText.data(), profileText.size() * sizeof(wchar_t));
    key = HASH::Fnv1aBytes(key, ExecutableStamp().data(), ExecutableStamp().size());
#if defined(_DEBUG)
    key = HASH::Fnv1aBytes(key, "debug", 5);
#endif
#if !defined(HIKARI_SHIPPING)
    const std::wstring engineStamp = EngineShaderFolderStamp();
    key = HASH::Fnv1aBytes(key, engineStamp.data(), engineStamp.size() * sizeof(wchar_t));
#endif
    return key;
}

struct RuntimeShaderCacheHeader {
    uint32_t magic = 0x31435348u; // "HSC1"
    uint32_t size = 0;
    uint64_t key = 0;
    uint64_t checksum = 0;
};

std::filesystem::path RuntimeShaderCachePath(const std::filesystem::path& directory, uint64_t key) {
    char name[32]{};
    std::snprintf(name, sizeof(name), "%016llx.dxil", static_cast<unsigned long long>(key));
    return directory / name;
}

bool LoadRuntimeShaderCache(uint64_t key, ID3DBlob** outBlob) {
    const std::filesystem::path directory = RuntimeShaderCacheDirectory();
    if (directory.empty())
        return false;
    std::ifstream in(RuntimeShaderCachePath(directory, key), std::ios::binary);
    RuntimeShaderCacheHeader header{};
    if (!in.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        header.magic != RuntimeShaderCacheHeader{}.magic || header.key != key || header.size == 0 ||
        header.size > (64u << 20))
        return false;
    ComPtr<ID3DBlob> blob;
    if (FAILED(D3DCreateBlob(header.size, blob.GetAddressOf())) ||
        !in.read(static_cast<char*>(blob->GetBufferPointer()), header.size) ||
        HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, blob->GetBufferPointer(), header.size) != header.checksum)
        return false;
    *outBlob = blob.Detach();
    return true;
}

void StoreRuntimeShaderCache(uint64_t key, ID3DBlob* blob) {
    const std::filesystem::path directory = RuntimeShaderCacheDirectory();
    if (directory.empty() || blob == nullptr || blob->GetBufferSize() == 0)
        return;
    std::error_code error{};
    std::filesystem::create_directories(directory, error);
    RuntimeShaderCacheHeader header{};
    header.size = static_cast<uint32_t>(blob->GetBufferSize());
    header.key = key;
    header.checksum = HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, blob->GetBufferPointer(), blob->GetBufferSize());
    // 別のスレッドが同じ鍵を書いても壊れないよう、一時名で書いてから置き換える。
    const std::filesystem::path path = RuntimeShaderCachePath(directory, key);
    std::filesystem::path temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.write(static_cast<const char*>(blob->GetBufferPointer()), header.size);
        if (!out)
            return;
    }
    std::filesystem::rename(temporary, path, error);
    if (error)
        std::filesystem::remove(temporary, error);
}

// includePlan が有れば、include はその計画の文件だけを渡す（計画の外は拒否し、理由を報告に足す）。
// 無ければ DXC の既定の処理（引擎の着色器）。失敗の文面は outError にも入れる。
bool CompileDxcBuffer(const DxcBuffer& source, const wchar_t* sourceName, const char* entry, const wchar_t* profile,
                      const wchar_t* filePath, std::span<const wchar_t* const> defines, ID3DBlob** outBlob,
                      const std::shared_ptr<const INTERNAL::ShaderIncludePlan>& includePlan = {},
                      std::string* outError = nullptr) {
    if (outBlob == nullptr) {
        return false;
    }
    *outBlob = nullptr;
    const auto fail = [outError](const std::string& message) {
        ReportCompileError(message);
        if (outError != nullptr) {
            *outError = message;
        }
        return false;
    };
    INTERNAL::DxcRuntimeSnapshot runtime{};
    std::string runtimeError{};
    if (!INTERNAL::AcquireDxcRuntime(INTERNAL::DxcRuntimePurpose::RuntimeSourceFallback, runtime, runtimeError)) {
        return fail("[ShaderCompiler][ERROR] " + runtimeError);
    }
    ComPtr<INTERNAL::TrackingDxcIncludeHandler> planHandler{};
    if (includePlan) {
        planHandler.Attach(new (std::nothrow) INTERNAL::TrackingDxcIncludeHandler(runtime.utils.Get(), includePlan));
        if (planHandler == nullptr) {
            return fail("[ShaderCompiler][ERROR] could not allocate the shader include handler");
        }
    }
    IDxcIncludeHandler* const includeHandler =
        planHandler != nullptr ? static_cast<IDxcIncludeHandler*>(planHandler.Get()) : runtime.defaultIncludeHandler.Get();

    std::vector<LPCWSTR> args;
    std::vector<std::wstring> owned;
    owned.reserve(5);
    args.reserve(16 + defines.size() * 2u);
    AppendCommonArgs(args, owned, sourceName, entry, profile, filePath, defines, includePlan != nullptr);

    std::scoped_lock invocationLock(INTERNAL::GetDxcInvocationMutex());
    ComPtr<IDxcResult> result;
    HRESULT hr = runtime.compiler->Compile(&source, args.data(), static_cast<UINT32>(args.size()), includeHandler,
                                           IID_PPV_ARGS(result.GetAddressOf()));
    if (!HIKARI_DX_CHECK(hr, "ShaderCompiler::Compile")) {
        return fail("[ShaderCompiler][ERROR] DXC could not run for " + NarrowUtf8(sourceName));
    }

    ComPtr<IDxcBlobUtf8> errors;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(errors.GetAddressOf()), nullptr);
    std::string errorText = BlobToString(errors.Get());

    HRESULT status = S_OK;
    result->GetStatus(&status);
    if (FAILED(status) || (planHandler != nullptr && !planHandler->LastError().empty())) {
        std::ostringstream oss;
        oss << "[ShaderCompiler][ERROR] SM6 compile failed. source=" << NarrowUtf8(sourceName)
            << " entry=" << (entry ? entry : "") << " profile=" << NarrowUtf8(profile) << "\n"
            << errorText;
        if (planHandler != nullptr && !planHandler->LastError().empty()) {
            oss << "\ninclude: " << planHandler->LastError();
        }
        return fail(oss.str());
    }

    if (!errorText.empty()) {
        HIKARI_LOG_WARN("[ShaderCompiler] warnings. source=" + NarrowUtf8(sourceName) +
                        " entry=" + (entry ? entry : "") + "\n" + errorText);
    }

    ComPtr<IDxcBlob> shaderBlob;
    hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(shaderBlob.GetAddressOf()), nullptr);
    if (!HIKARI_DX_CHECK(hr, "ShaderCompiler::GetObject") || !CopyDxcBlobToD3DBlob(shaderBlob.Get(), outBlob)) {
        return fail("[ShaderCompiler][ERROR] DXC produced no shader object for " + NarrowUtf8(sourceName));
    }
    return true;
}
} // namespace

const wchar_t* ShaderModel6Profile(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex: return L"vs_6_0";
    case ShaderStage::Compute: return L"cs_6_0";
    case ShaderStage::Amplification: return L"as_6_5";
    case ShaderStage::Mesh: return L"ms_6_5";
    case ShaderStage::Geometry: return L"gs_6_0";
    case ShaderStage::Pixel:
    default: return L"ps_6_0";
    }
}

bool SupportsShaderModel6(ID3D12Device* device) { return SupportsShaderModel(device, D3D_SHADER_MODEL_6_0); }

bool SupportsShaderModel(ID3D12Device* device, D3D_SHADER_MODEL minimumModel) {
    if (device == nullptr) {
        return false;
    }

    D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{};
    shaderModel.HighestShaderModel = minimumModel;
    HRESULT hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel));
    if (FAILED(hr)) {
        return false;
    }
    return shaderModel.HighestShaderModel >= minimumModel;
}

std::filesystem::path ResolveShaderSourcePath(const std::filesystem::path& path) {
    const std::filesystem::path normalized = path.lexically_normal();
    if (normalized.is_absolute() || !IsEngineShaderLogicalPath(normalized)) {
        return normalized;
    }

    const CONTENT::EngineContentContext& content = CONTENT::GetEngineContentContext();
    if (!content.IsOpen()) {
        return normalized;
    }
    return content.Resolve(MakeEngineContentRelativePath(normalized));
}

bool CompileShaderFileSm6(const wchar_t* path, const char* entry, const wchar_t* profile, ID3DBlob** outBlob,
                          std::span<const wchar_t* const> defines) {
    if (path == nullptr) {
        return false;
    }
    const std::string compileStage = "Shader.compile." + std::filesystem::path(path).filename().string() + "/" +
                                     (entry != nullptr ? entry : "<null>");
    CORE::StartupTimer compileTimer(compileStage);
    if (outBlob == nullptr)
        return false;
    *outBlob = nullptr;
    // 原文が前回と同じなら、残しておいた結果を使う。
    uint64_t cacheKey = 0;
    const bool cacheable = !RuntimeShaderCacheDirectory().empty();
    if (cacheable) {
        const std::filesystem::path source = ResolveShaderSourcePath(path);
        std::ifstream file(source, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (!text.empty()) {
            AppendDefinesToKeyText(text, defines);
            cacheKey = RuntimeShaderKey(text.data(), text.size(), path, entry, profile);
            if (LoadRuntimeShaderCache(cacheKey, outBlob))
                return true;
        }
    }
    INTERNAL::DxcRuntimeSnapshot runtime{};
    std::string runtimeError{};
    if (!INTERNAL::AcquireDxcRuntime(INTERNAL::DxcRuntimePurpose::RuntimeSourceFallback, runtime, runtimeError)) {
        ReportCompileError("[ShaderCompiler][ERROR] " + runtimeError);
        return false;
    }

    const std::filesystem::path resolvedPath = ResolveShaderSourcePath(path);
    if (resolvedPath.empty()) {
        return false;
    }

    ComPtr<IDxcBlobEncoding> sourceBlob;
    HRESULT hr = runtime.utils->LoadFile(resolvedPath.c_str(), nullptr, sourceBlob.GetAddressOf());
    if (!HIKARI_DX_CHECK(hr, "ShaderCompiler::LoadFile")) {
        std::ostringstream oss;
        oss << "[ShaderCompiler][ERROR] Failed to load shader file: " << resolvedPath.generic_string();
        ReportCompileError(oss.str());
        return false;
    }

    DxcBuffer source{};
    source.Ptr = sourceBlob->GetBufferPointer();
    source.Size = sourceBlob->GetBufferSize();
    source.Encoding = DXC_CP_UTF8;
    if (!CompileDxcBuffer(source, resolvedPath.c_str(), entry, profile, resolvedPath.c_str(), defines, outBlob))
        return false;
    if (cacheKey != 0)
        StoreRuntimeShaderCache(cacheKey, *outBlob);
    return true;
}

bool CompileShaderFileSm6(const wchar_t* path, const char* entry, ShaderStage stage, ID3DBlob** outBlob) {
    return CompileShaderFileSm6(path, entry, ShaderModel6Profile(stage), outBlob);
}

namespace {
// 原文（とその include の閉包）を鍵にして、残しておいた結果があれば使い、無ければ編んで残す。
// closure は include 計画に入った文件（無ければ原文だけが鍵）。
bool CompileSourceCached(const char* source, size_t sourceBytes, const wchar_t* sourceName, const wchar_t* filePath,
                         const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines,
                         const std::shared_ptr<const INTERNAL::ShaderIncludePlan>& includePlan, ID3DBlob** outBlob,
                         std::string* outError) {
    if (source == nullptr || sourceBytes == 0 || outBlob == nullptr) {
        if (outError != nullptr) {
            *outError = "shader source is empty";
        }
        return false;
    }
    uint64_t cacheKey = 0;
    if (!RuntimeShaderCacheDirectory().empty()) {
        std::string keyText(source, sourceBytes);
        if (includePlan) {
            // 計画に入った文件の中身の哈希も鍵に入れる（模块の头や公开层を直しても古い結果を拾わない）。
            std::vector<const ShaderCookDependency*> closure{};
            closure.reserve(includePlan->aliases.size());
            for (const auto& planned : includePlan->aliases) {
                closure.push_back(&planned.second->dependency);
            }
            const auto byPath = [](const ShaderCookDependency* lhs, const ShaderCookDependency* rhs) {
                return lhs->logicalPath < rhs->logicalPath;
            };
            std::sort(closure.begin(), closure.end(), byPath);
            closure.erase(std::unique(closure.begin(), closure.end(),
                                      [](const ShaderCookDependency* lhs, const ShaderCookDependency* rhs) {
                                          return lhs->logicalPath == rhs->logicalPath;
                                      }),
                          closure.end());
            for (const ShaderCookDependency* dependency : closure) {
                keyText.push_back('\n');
                keyText.append(dependency->logicalPath);
                keyText.append(reinterpret_cast<const char*>(dependency->contentHash.bytes.data()),
                               dependency->contentHash.bytes.size());
            }
        }
        AppendDefinesToKeyText(keyText, defines);
        cacheKey = RuntimeShaderKey(keyText.data(), keyText.size(), sourceName, entry, profile);
        if (LoadRuntimeShaderCache(cacheKey, outBlob)) {
            return true;
        }
    }
    DxcBuffer buffer{};
    buffer.Ptr = source;
    buffer.Size = sourceBytes;
    buffer.Encoding = DXC_CP_UTF8;
    if (!CompileDxcBuffer(buffer, sourceName, entry, profile, filePath, defines, outBlob, includePlan, outError)) {
        return false;
    }
    if (cacheKey != 0) {
        StoreRuntimeShaderCache(cacheKey, *outBlob);
    }
    return true;
}
} // namespace

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            const wchar_t* profile, ID3DBlob** outBlob, std::span<const wchar_t* const> defines) {
    return CompileSourceCached(source, sourceBytes, virtualName, nullptr, entry, profile, defines, {}, outBlob,
                               nullptr);
}

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            ShaderStage stage, ID3DBlob** outBlob) {
    return CompileShaderSourceSm6(source, sourceBytes, virtualName, entry, ShaderModel6Profile(stage), outBlob);
}

bool CompileModuleShaderFileSm6(const std::filesystem::path& sourcePath, const char* entry, const wchar_t* profile,
                                std::span<const wchar_t* const> defines, ID3DBlob** outBlob, std::string& outError) {
    outError.clear();
    if (outBlob == nullptr || entry == nullptr || profile == nullptr || !sourcePath.is_absolute()) {
        outError = "module shader compile request is invalid";
        return false;
    }
    *outBlob = nullptr;
    try {
        // 項目の着色器の烹饪と同じ根の組（模块の根 = 原文のフォルダ、引擎 = EngineSdk）と同じ include 計画を使う。
        ShaderCookRequest roots{};
        roots.projectShaderRoot = sourcePath.parent_path();
        roots.engineSdkIncludeRoot = ResolveShaderSourcePath(L"HIKARI/Shaders");
        roots.primarySourceRoot = ShaderCookIncludeRoot::Project;
        roots.includeRoots = {ShaderCookIncludeRoot::Project, ShaderCookIncludeRoot::EngineSdk};
        INTERNAL::ShaderCookRoot sourceRoot{};
        std::vector<INTERNAL::ShaderCookRoot> includeRoots{};
        INTERNAL::ShaderCookFile source{};
        std::shared_ptr<const INTERNAL::ShaderIncludePlan> includePlan{};
        if (!INTERNAL::BuildShaderCookRoots(roots, includeRoots, sourceRoot, outError) ||
            !INTERNAL::ReadShaderCookFile(sourceRoot, sourcePath.filename(), ".hlsl", source, outError) ||
            !INTERNAL::BuildShaderIncludePlan(source, sourceRoot, includeRoots, true, includePlan, outError)) {
            outError = "[ShaderCompiler][ERROR] module shader " + NarrowUtf8(sourcePath.c_str()) + ": " + outError;
            ReportCompileError(outError);
            return false;
        }
        return CompileSourceCached(reinterpret_cast<const char*>(source.bytes.data()), source.bytes.size(),
                                   sourcePath.c_str(), sourcePath.c_str(), entry, profile, defines, includePlan,
                                   outBlob, &outError);
    } catch (const std::exception& error) {
        outError = std::string("[ShaderCompiler][ERROR] module shader compile failed: ") + error.what();
        ReportCompileError(outError);
        return false;
    }
}

bool CompileModuleShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                                  const wchar_t* profile, ID3DBlob** outBlob, std::string& outError) {
    outError.clear();
    // 空の計画：include は全部「計画の外」として拒否される。
    static const std::shared_ptr<const INTERNAL::ShaderIncludePlan> noIncludes =
        std::make_shared<const INTERNAL::ShaderIncludePlan>();
    if (CompileSourceCached(source, sourceBytes, virtualName, nullptr, entry, profile, {}, noIncludes, outBlob,
                            &outError)) {
        return true;
    }
    if (outError.find("include") != std::string::npos) {
        outError += "\nmodule compute shaders cannot #include: pass the whole HLSL in the source string";
    }
    return false;
}

} // namespace HIKARI::GFX
