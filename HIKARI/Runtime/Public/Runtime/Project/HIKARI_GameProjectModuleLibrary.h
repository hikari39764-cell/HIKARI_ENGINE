#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "HIKARI/Project/GameProjectModuleApi.h"
#include "Runtime/Project/HIKARI_GameProjectModuleShadowCopy.h"
#include "Scene/Features/HIKARI_RuntimeExtension.h"

namespace HIKARI {

class RuntimeFeatureCatalog;
struct ModuleManifest;

} // namespace HIKARI

namespace HIKARI::RUNTIME {

// moduleId が、項目に入れた追加モジュール（LoadInstalledModule）として今読み込まれているか。項目のモジュール
// （LoadForLaunch）・読み込んでいない ID は false。ゲーム層の部品の分類（「部品を足す」の見出し）を分けるのに使う。
bool IsInstalledGameProjectModule(std::string_view moduleId) noexcept;

class GameProjectModuleLibrary {
public:
    GameProjectModuleLibrary() = default;
    ~GameProjectModuleLibrary();

    GameProjectModuleLibrary(const GameProjectModuleLibrary&) = delete;
    GameProjectModuleLibrary& operator=(const GameProjectModuleLibrary&) = delete;

    bool LoadForLaunch(bool allowMissing, std::string& outMessage);
    // 項目に入れた追加モジュールとして読む。登録した Feature は常に有効になる。
    // 今の引擎と違う界面で編訳した DLL・宣言と違う ID の DLL は読まない。
    bool LoadInstalledModule(const ModuleManifest& manifest, std::string& outMessage);

    bool IsLoaded() const noexcept;
    std::string_view GetModuleId() const noexcept;
    // モジュールの Feature 登録を引擎内部の拡張として場面へ渡す。未読込なら nullptr。
    // 拡張は最初に読み込んだ時に一つだけ作り、熱い再読込の後も同じ物を使う（場面が借りたまま）。
    IRuntimeExtension* GetRuntimeExtension() const noexcept;
    // 今読み込んでいる DLL の Feature を catalog へ登録する（拡張から呼ぶ）。未読込なら何もしない。
    bool RegisterModuleRuntimeFeatures(RuntimeFeatureCatalog& catalog);
    // 原本の DLL の場所（影の写しを読んでいても原本）。
    const std::filesystem::path& GetModulePath() const noexcept;

    // 編集器の熱い再読込。読み込んだ時の原本の見分けと、今の原本の見分け。
    bool IsHotReloadable() const noexcept { return IsLoaded() && !installedModule_ && !shadowCopy_.empty(); }
    const GameProjectModuleFileSignature& GetLoadedSourceSignature() const noexcept { return loadedSignature_; }
    GameProjectModuleFileSignature ReadSourceSignature() const noexcept;
    // 原本の DLL を写し直して読み直す。呼ぶ側が、このモジュールの code を指す物（場面の物体・システム・
    // 登記・Feature）を先に全部外しておく。新しい DLL を読めなければ前の写しを読み直し、false と理由を返す。
    bool ReloadFromSource(std::string& outMessage);

private:
    bool Load(const std::filesystem::path& modulePath, std::string& outMessage);
    // 解決済みの原本を（編集器なら影の写しを作ってから）読む。allowInPlace：写せない時に原本を直接読んでよい。
    bool LoadResolved(const std::filesystem::path& source, bool allowInPlace, std::string& outMessage);
    bool LoadBinary(const std::filesystem::path& binary, std::string& outMessage);
    // keepShadowCopy：写しの置き場所を消さずに残す（再読込の失敗で読み直すため）。
    void Unload(bool keepShadowCopy) noexcept;
    void Reset() noexcept;

    void* libraryHandle_ = nullptr;
    const GameProjectModuleApi* api_ = nullptr;
    void* instance_ = nullptr;
    std::filesystem::path modulePath_{};
    // 読んでいる影の写し（編集器だけ）。空なら原本を直接読んでいる。
    std::filesystem::path shadowCopy_{};
    GameProjectModuleFileSignature loadedSignature_{};
    std::string moduleId_{};
    std::unique_ptr<IRuntimeExtension> extension_{};
    bool installedModule_ = false;
    bool shadowCopyRequested_ = false;
};

} // namespace HIKARI::RUNTIME
