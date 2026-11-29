#include "Gfx/HIKARI_ShaderCompiler.h"
#include "Core/HIKARI_StartupTimer.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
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
// dxcompiler の読み込みを省く）。
// 模块の着色器（include 計画あり）：鍵は中身だけ（ContentShaderKey：原文と計画の全部の文件の中身の哈希、define、
// 編訳の引数、固定した DXC の版）。引擎を作り直しても着色器が同じなら当たり、遊戯の包の事前の編訳結果とも同じ鍵。
// それ以外（引擎の原文・計画なしの原文の文字列）：出荷ビルドは鍵に実行ファイルの大きさと更新時刻を含める（引擎に
// 同梱の原文と翻訳器は実行ファイルと一緒にしか変わらない）。開発用のビルドは引擎の着色器の原文も直されるので、
// 実行ファイルの印の代わりに引擎の着色器フォルダ全体の印・編訳の引数・固定した DXC の版を含める（取り込まれる
// .hlsli を直しても古い結果を拾わず、引擎を作り直しただけなら当たる）。
#if defined(HIKARI_SHIPPING)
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
#endif

#if !defined(HIKARI_SHIPPING)
// フォルダ（下位を含む）の .hlsl / .hlsli / .h 全部の印（パス・大きさ・更新時刻）。開発用のビルドの引擎の着色器の印だけが
// 使う。.h は C++ と HLSL が共有する頭（HIKARI_ClusterGeometryConfig.h など）で、実行時に編む着色器も取り込む。
std::wstring ShaderFolderStamp(const std::filesystem::path& folder) {
    std::vector<std::wstring> entries{};
    std::error_code error{};
    for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        const std::filesystem::path extension = it->path().extension();
        std::error_code entryError{};
        if ((extension == L".hlsl" || extension == L".hlsli" || extension == L".h") &&
            it->is_regular_file(entryError)) {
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

uint64_t CompileArgumentsFingerprint();

uint64_t RuntimeShaderKey(const void* source, size_t sourceBytes, const wchar_t* name, const char* entry,
                          const wchar_t* profile) {
    uint64_t key = HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, source, sourceBytes);
    const std::wstring nameText = name != nullptr ? name : L"";
    const std::string entryText = entry != nullptr ? entry : "";
    const std::wstring profileText = profile != nullptr ? profile : L"";
    key = HASH::Fnv1aBytes(key, nameText.data(), nameText.size() * sizeof(wchar_t));
    key = HASH::Fnv1aBytes(key, entryText.data(), entryText.size());
    key = HASH::Fnv1aBytes(key, profileText.data(), profileText.size() * sizeof(wchar_t));
#if defined(_DEBUG)
    key = HASH::Fnv1aBytes(key, "debug", 5);
#endif
#if defined(HIKARI_SHIPPING)
    key = HASH::Fnv1aBytes(key, ExecutableStamp().data(), ExecutableStamp().size());
#else
    // 開発用のビルドは引擎の着色器フォルダ全体の印で原文と include の変化を拾うので、実行文件の印は入れない（入れると
    // 引擎を作り直すたびに全部の実行時の着色器を編み直す）。代わりに編訳の引数と固定した DXC の版を入れる。
    const std::wstring engineStamp = EngineShaderFolderStamp();
    key = HASH::Fnv1aBytes(key, engineStamp.data(), engineStamp.size() * sizeof(wchar_t));
    const uint64_t arguments = CompileArgumentsFingerprint();
    key = HASH::Fnv1aBytes(key, &arguments, sizeof(arguments));
    const char* const dxc = INTERNAL::PinnedDxcCompilerSha256();
    key = HASH::Fnv1aBytes(key, dxc, std::strlen(dxc));
#endif
    return key;
}

// 編訳の引数のうち、場所（原文の名前と include のフォルダ）以外の部分の哈希（-HV、最適化、debug の埋め込みなど）。
// 引数の組み方を変えると鍵も変わる。include のフォルダの順は入らない（中身は include 計画か引擎の着色器フォルダの印が持つ）。
uint64_t CompileArgumentsFingerprint() {
    static const uint64_t fingerprint = [] {
        std::vector<LPCWSTR> args{};
        std::vector<std::wstring> owned{};
        owned.reserve(5);
        AppendCommonArgs(args, owned, L"source.hlsl", "main", L"ps_6_6", L"root/source.hlsl", {}, false);
        uint64_t key = HASH::kFnv1a64OffsetBasis;
        for (const LPCWSTR arg : args) {
            const bool owns = std::any_of(owned.begin(), owned.end(),
                                          [arg](const std::wstring& text) { return text.c_str() == arg; });
            if (owns)
                continue; // 名前・入口・profile・フォルダは鍵に別に入れるか、入れない。
            key = HASH::Fnv1aBytes(key, arg, std::wcslen(arg) * sizeof(wchar_t));
            key = HASH::Fnv1aBytes(key, "\n", 1);
        }
        return key;
    }();
    return fingerprint;
}

// 模块の着色器（include 計画あり）の鍵。keyText は原文、計画の全部の文件の論理名と中身の哈希、define。名前は文件名
// だけを入れる（遊戯の包と編輯器の項目とでフォルダが違っても同じ鍵）。引擎の公开层の头は計画に入っているので、
// 実行文件の印と引擎の着色器フォルダの印は入れない。DXC は構成で固定した版の哈希を入れる。
uint64_t ContentShaderKey(const std::string& keyText, const wchar_t* name, const char* entry, const wchar_t* profile) {
    static constexpr char kKeyFormat[] = "HIKARI.ModuleShaderContentKey.v1";
    uint64_t key = HASH::Fnv1aBytes(HASH::kFnv1a64OffsetBasis, kKeyFormat, sizeof(kKeyFormat) - 1u);
    key = HASH::Fnv1aBytes(key, keyText.data(), keyText.size());
    const std::wstring fileName = name != nullptr ? std::filesystem::path(name).filename().wstring() : L"";
    const std::string entryText = entry != nullptr ? entry : "";
    const std::wstring profileText = profile != nullptr ? profile : L"";
    key = HASH::Fnv1aBytes(key, fileName.data(), fileName.size() * sizeof(wchar_t));
    key = HASH::Fnv1aBytes(key, entryText.data(), entryText.size());
    key = HASH::Fnv1aBytes(key, profileText.data(), profileText.size() * sizeof(wchar_t));
    const uint64_t arguments = CompileArgumentsFingerprint();
    key = HASH::Fnv1aBytes(key, &arguments, sizeof(arguments));
    const char* const dxc = INTERNAL::PinnedDxcCompilerSha256();
    key = HASH::Fnv1aBytes(key, dxc, std::strlen(dxc));
    return key;
}

std::mutex gPrecompiledDirectoryMutex;
std::filesystem::path gPrecompiledDirectory{};

std::filesystem::path PrecompiledShaderDirectory() {
    std::scoped_lock lock(gPrecompiledDirectoryMutex);
    return gPrecompiledDirectory;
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

bool LoadShaderCacheFile(const std::filesystem::path& directory, uint64_t key, ID3DBlob** outBlob) {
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

// 遊戯の包の事前の編訳結果を先に引き、無ければ利用者の残しを引く。
bool LoadRuntimeShaderCache(uint64_t key, ID3DBlob** outBlob) {
    return LoadShaderCacheFile(PrecompiledShaderDirectory(), key, outBlob) ||
           LoadShaderCacheFile(RuntimeShaderCacheDirectory(), key, outBlob);
}

bool WriteShaderCacheFile(const std::filesystem::path& directory, uint64_t key, ID3DBlob* blob) {
    if (directory.empty() || blob == nullptr || blob->GetBufferSize() == 0)
        return false;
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
        // 閉じてから確かめる（書き込みの失敗は閉じる時の flush で分かることがある）。途中までの文件は置き換えない。
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.write(static_cast<const char*>(blob->GetBufferPointer()), header.size);
        out.close();
        if (out.fail()) {
            std::filesystem::remove(temporary, error);
            return false;
        }
    }
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::error_code removeError{};
        std::filesystem::remove(temporary, removeError);
        return false;
    }
    return true;
}

void StoreRuntimeShaderCache(uint64_t key, ID3DBlob* blob) {
    (void)WriteShaderCacheFile(RuntimeShaderCacheDirectory(), key, blob);
}

// 鍵が実行文件の印の代わりに固定した DXC の版を含む結果（模块の中身の鍵、開発用のビルドの実行時の鍵）を残してよいか：
// 読み込んだ DXC がその版の時だけ（別の DXC の結果を同じ鍵で残すと、包の結果や他の実行文件と食い違う）。違えば一度だけ
// 警告する（その間は残さず毎回編む）。
bool LoadedDxcIsPinned() {
    INTERNAL::DxcRuntimeSnapshot runtime{};
    std::string runtimeError{};
    if (INTERNAL::AcquireDxcRuntime(INTERNAL::DxcRuntimePurpose::RuntimeSourceFallback, runtime, runtimeError) &&
        INTERNAL::IsPinnedDxcCompiler(runtime)) {
        return true;
    }
    static std::once_flag warned;
    std::call_once(warned, [&runtime, &runtimeError] {
        HIKARI_LOG_WARN("[ShaderCompiler] the loaded DXC (" +
                        (runtime.compilerPath.empty() ? runtimeError : runtime.compilerPath.generic_string()) +
                        ") is not the configured one; runtime shader results are compiled every time, not cached");
    });
    return false;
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

std::filesystem::path EngineShaderRootIn(const std::filesystem::path& engineContentRoot) {
    return engineContentRoot / MakeEngineContentRelativePath(L"HIKARI/Shaders");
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
#if defined(HIKARI_SHIPPING)
    const bool storable = true; // 鍵に実行文件の印がある
#else
    const bool storable = LoadedDxcIsPinned();
#endif
    if (cacheKey != 0 && storable)
        StoreRuntimeShaderCache(cacheKey, *outBlob);
    return true;
}

bool CompileShaderFileSm6(const wchar_t* path, const char* entry, ShaderStage stage, ID3DBlob** outBlob) {
    return CompileShaderFileSm6(path, entry, ShaderModel6Profile(stage), outBlob);
}

namespace {
// 原文（とその include の閉包）を鍵にして、残しておいた結果があれば使い、無ければ編んで残す。
// closure は include 計画に入った文件（無ければ原文だけが鍵）。include 計画があれば中身の鍵（ContentShaderKey）を使い、
// その鍵を outContentKey に返す（固定した DXC で編めなかった時は 0）。
bool CompileSourceCached(const char* source, size_t sourceBytes, const wchar_t* sourceName, const wchar_t* filePath,
                         const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines,
                         const std::shared_ptr<const INTERNAL::ShaderIncludePlan>& includePlan, ID3DBlob** outBlob,
                         std::string* outError, uint64_t* outContentKey = nullptr) {
    if (outContentKey != nullptr) {
        *outContentKey = 0;
    }
    if (source == nullptr || sourceBytes == 0 || outBlob == nullptr) {
        if (outError != nullptr) {
            *outError = "shader source is empty";
        }
        return false;
    }
    uint64_t cacheKey = 0;
    const bool contentKeyed = includePlan != nullptr;
    if (contentKeyed || !RuntimeShaderCacheDirectory().empty()) {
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
        cacheKey = contentKeyed ? ContentShaderKey(keyText, sourceName, entry, profile)
                                : RuntimeShaderKey(keyText.data(), keyText.size(), sourceName, entry, profile);
        // 中身の鍵の残しは固定した DXC の結果だけなので、当たればそのまま包に入れてよい。
        if (LoadRuntimeShaderCache(cacheKey, outBlob)) {
            if (contentKeyed && outContentKey != nullptr) {
                *outContentKey = cacheKey;
            }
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
    if (cacheKey == 0) {
        return true;
    }
    // 中身の鍵と開発用のビルドの鍵は DXC の版を固定した版として含むので、別の DXC（開発用の構成の Windows Kits など）で
    // 編んだ結果は同じ鍵で残さない（包に入れる結果や他の実行文件と食い違わない）。
#if defined(HIKARI_SHIPPING)
    const bool storable = !contentKeyed || LoadedDxcIsPinned(); // 中身の鍵でなければ鍵に実行文件の印がある
#else
    const bool storable = LoadedDxcIsPinned();
#endif
    if (!storable) {
        return true;
    }
    if (contentKeyed && outContentKey != nullptr) {
        *outContentKey = cacheKey;
    }
    StoreRuntimeShaderCache(cacheKey, *outBlob);
    return true;
}

} // namespace

void SetPrecompiledShaderDirectory(const std::filesystem::path& directory) {
    std::error_code error{};
    const bool present = !directory.empty() && std::filesystem::is_directory(directory, error) && !error;
    {
        std::scoped_lock lock(gPrecompiledDirectoryMutex);
        gPrecompiledDirectory = present ? directory : std::filesystem::path{};
    }
    if (present) {
        HIKARI_LOG_INFO("[ShaderCompiler] precompiled module shaders: " + directory.generic_string());
    }
}

struct ModuleShaderSource::State {
    std::filesystem::path sourcePath{};
    INTERNAL::ShaderCookFile source{};
    std::shared_ptr<const INTERNAL::ShaderIncludePlan> includePlan{};
};

namespace {
// 読んだ原文を編む。中身の鍵を outContentKey に返す（固定した DXC で編めなかった時は 0）。
bool CompileLoadedModuleShader(const ModuleShaderSource::State& state, const char* entry, const wchar_t* profile,
                               std::span<const wchar_t* const> defines, ID3DBlob** outBlob, std::string& outError,
                               uint64_t* outContentKey) {
    outError.clear();
    if (outBlob == nullptr || entry == nullptr || profile == nullptr) {
        outError = "module shader compile request is invalid";
        return false;
    }
    *outBlob = nullptr;
    try {
        // StartupTimer は名前を string_view で持つので、名前の文字列は計り終わるまで生かしておく。
        const std::string compileStage = "Shader.module." + state.sourcePath.filename().string();
        CORE::StartupTimer compileTimer(compileStage);
        return CompileSourceCached(reinterpret_cast<const char*>(state.source.bytes.data()), state.source.bytes.size(),
                                   state.sourcePath.c_str(), state.sourcePath.c_str(), entry, profile, defines,
                                   state.includePlan, outBlob, &outError, outContentKey);
    } catch (const std::exception& error) {
        outError = std::string("[ShaderCompiler][ERROR] module shader compile failed: ") + error.what();
        ReportCompileError(outError);
        return false;
    }
}
} // namespace

bool ModuleShaderSource::Load(const std::filesystem::path& sourcePath, std::string& outError,
                              const std::filesystem::path& engineShaderRoot) {
    state_.reset();
    outError.clear();
    if (!sourcePath.is_absolute()) {
        outError = "module shader compile request is invalid";
        return false;
    }
    try {
        const std::string planStage = "Shader.module.plan." + sourcePath.filename().string();
        CORE::StartupTimer planTimer(planStage);
        // 項目の着色器の烹饪と同じ根の組（模块の根 = 原文のフォルダ、引擎 = EngineSdk）と同じ include 計画を使う。
        ShaderCookRequest roots{};
        roots.projectShaderRoot = sourcePath.parent_path();
        roots.engineSdkIncludeRoot =
            engineShaderRoot.empty() ? ResolveShaderSourcePath(L"HIKARI/Shaders") : engineShaderRoot;
        roots.primarySourceRoot = ShaderCookIncludeRoot::Project;
        roots.includeRoots = {ShaderCookIncludeRoot::Project, ShaderCookIncludeRoot::EngineSdk};
        INTERNAL::ShaderCookRoot sourceRoot{};
        std::vector<INTERNAL::ShaderCookRoot> includeRoots{};
        auto state = std::make_shared<State>();
        state->sourcePath = sourcePath;
        if (!INTERNAL::BuildShaderCookRoots(roots, includeRoots, sourceRoot, outError) ||
            !INTERNAL::ReadShaderCookFile(sourceRoot, sourcePath.filename(), ".hlsl", state->source, outError) ||
            !INTERNAL::BuildShaderIncludePlan(state->source, sourceRoot, includeRoots, true, state->includePlan,
                                              outError)) {
            outError = "[ShaderCompiler][ERROR] module shader " + NarrowUtf8(sourcePath.c_str()) + ": " + outError;
            ReportCompileError(outError);
            return false;
        }
        state_ = std::move(state);
        return true;
    } catch (const std::exception& error) {
        outError = std::string("[ShaderCompiler][ERROR] module shader compile failed: ") + error.what();
        ReportCompileError(outError);
        return false;
    }
}

bool ModuleShaderSource::Compile(const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines,
                                 ID3DBlob** outBlob, std::string& outError) const {
    if (!state_) {
        outError = "module shader source is not loaded";
        return false;
    }
    return CompileLoadedModuleShader(*state_, entry, profile, defines, outBlob, outError, nullptr);
}

bool ModuleShaderSource::Precompile(const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines,
                                    const std::filesystem::path& outputDirectory, std::string& outError) const {
    if (!state_) {
        outError = "module shader source is not loaded";
        return false;
    }
    // 固定した DXC でなければ編む前に断る（編んでも中身の鍵で包に入れられない）。
    if (!LoadedDxcIsPinned()) {
        outError = "the loaded DXC is not the configured one; module shaders are not packaged";
        return false;
    }
    ComPtr<ID3DBlob> blob{};
    uint64_t key = 0;
    if (!CompileLoadedModuleShader(*state_, entry, profile, defines, blob.GetAddressOf(), outError, &key)) {
        return false;
    }
    if (key == 0) {
        outError = "module shader " + NarrowUtf8(state_->sourcePath.c_str()) +
                   " was compiled by a DXC other than the configured one; it is not packaged";
        return false;
    }
    if (!WriteShaderCacheFile(outputDirectory, key, blob.Get())) {
        outError = "could not write the precompiled shader into " + outputDirectory.generic_string();
        return false;
    }
    return true;
}

bool PrecompileModuleShaderFileSm6(const std::filesystem::path& sourcePath, const char* entry, const wchar_t* profile,
                                   std::span<const wchar_t* const> defines,
                                   const std::filesystem::path& outputDirectory, std::string& outError) {
    ModuleShaderSource source{};
    return source.Load(sourcePath, outError) && source.Precompile(entry, profile, defines, outputDirectory, outError);
}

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
    if (outBlob != nullptr) {
        *outBlob = nullptr;
    }
    ModuleShaderSource source{};
    return source.Load(sourcePath, outError) && source.Compile(entry, profile, defines, outBlob, outError);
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
