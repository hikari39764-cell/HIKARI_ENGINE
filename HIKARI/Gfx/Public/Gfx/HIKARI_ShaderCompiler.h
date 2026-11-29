#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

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
// engineContentRoot（EngineContent のフォルダ）の中で、引擎の着色器の根（HIKARI/Shaders にあたる所）。
std::filesystem::path EngineShaderRootIn(const std::filesystem::path& engineContentRoot);

// defines は "NAME=VALUE" の並び（-D で渡し、実行時の編譯の残しの鍵にも入れる）。
bool CompileShaderFileSm6(const wchar_t* path, const char* entry, const wchar_t* profile, ID3DBlob** outBlob,
                          std::span<const wchar_t* const> defines = {});

bool CompileShaderFileSm6(const wchar_t* path, const char* entry, ShaderStage stage, ID3DBlob** outBlob);

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            const wchar_t* profile, ID3DBlob** outBlob, std::span<const wchar_t* const> defines = {});

bool CompileShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                            ShaderStage stage, ID3DBlob** outBlob);

// 模块が持つ着色器の文件（絶対パス）を実行時に編む。include できるのは、その文件と同じフォルダ（模块の根）の下と、
// 引擎の公开着色层（HIKARI/…）だけ。引擎の内部の头は公开层の头を通してしか届かない（項目の着色器の烹饪と同じ規則）。
// 失敗した理由は outError に入れ、編訳の報告にも出す。
bool CompileModuleShaderFileSm6(const std::filesystem::path& sourcePath, const char* entry, const wchar_t* profile,
                                std::span<const wchar_t* const> defines, ID3DBlob** outBlob, std::string& outError);

// 模块が原文の文字列で渡す着色器（計算）を編む。根が無いので include は一切使えない。
bool CompileModuleShaderSourceSm6(const char* source, size_t sourceBytes, const wchar_t* virtualName, const char* entry,
                                  const wchar_t* profile, ID3DBlob** outBlob, std::string& outError);

// 模块の着色器の編訳結果は中身で鍵を作る（原文と include した全部の文件の中身の哈希、define、入口、profile、
// 編訳の引数、固定した DXC の版）。実行文件の印は入れないので、引擎を作り直しても着色器が同じなら残しが当たり、
// 遊戯の包に入れた事前の編訳結果も同じ鍵で引ける。

// 事前の編訳結果を置いた読むだけのフォルダ（遊戯の包の Content/PrecompiledShaders）。利用者の残しより先に引く。
// 空にすると引かない。単体の遊戯の起動で一度だけ設定する。
inline constexpr const char* kPrecompiledShaderDirectoryName = "PrecompiledShaders";
void SetPrecompiledShaderDirectory(const std::filesystem::path& directory);

// 模块の着色器を CompileModuleShaderFileSm6 と同じ規則・同じ鍵で編み（利用者の残しがあればそれを使う）、
// outputDirectory に <鍵>.dxil として書く（遊戯の書き出しが包に入れる）。
bool PrecompileModuleShaderFileSm6(const std::filesystem::path& sourcePath, const char* entry, const wchar_t* profile,
                                   std::span<const wchar_t* const> defines,
                                   const std::filesystem::path& outputDirectory, std::string& outError);

// 一つの模块の着色器の原文と include 計画（一度だけ読んで検める。計画づくりは頭の名前の検査を含み数百 ms かかる）。
// 同じ原文の変体を続けて編む時に使う（着色の類の PS の変体、書き出しの事前の編訳）。
class ModuleShaderSource final {
public:
    // 原文を読み、include 計画を作る（CompileModuleShaderFileSm6 と同じ根と規則）。engineShaderRoot を渡すと、引擎の
    // 公开层をこの進程の EngineContent ではなくそこから読む（書き出しが包に入れる EngineContent で鍵を作る）。
    bool Load(const std::filesystem::path& sourcePath, std::string& outError,
              const std::filesystem::path& engineShaderRoot = {});
    bool IsLoaded() const noexcept { return state_ != nullptr; }
    // 読んだ原文を defines で編む（CompileModuleShaderFileSm6 と同じ鍵で残しを引く）。
    bool Compile(const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines, ID3DBlob** outBlob,
                 std::string& outError) const;
    // 編んで outputDirectory に <鍵>.dxil として書く（PrecompileModuleShaderFileSm6 と同じ）。
    bool Precompile(const char* entry, const wchar_t* profile, std::span<const wchar_t* const> defines,
                    const std::filesystem::path& outputDirectory, std::string& outError) const;

    struct State;

private:
    std::shared_ptr<const State> state_{};
};

} // namespace HIKARI::GFX
