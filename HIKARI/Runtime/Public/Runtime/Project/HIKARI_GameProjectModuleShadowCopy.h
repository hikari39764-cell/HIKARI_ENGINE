#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// 編集器で読む項目モジュールの DLL の影の写し。編集器は写しを読むので、原本はいつでも構築し直せる（VS・cmake・
// 引擎の構築の命令）。書き出したゲームと編集器でない起動は写さずに原本を読む。
namespace HIKARI::RUNTIME {

// 原本の DLL の見分け（大きさと書き込み時刻）。書き込み中（書く側が開いている）なら ready は偽。
struct GameProjectModuleFileSignature {
    bool exists = false;
    bool ready = false;
    uint64_t size = 0u;
    int64_t writeTime = 0;

    bool SameFile(const GameProjectModuleFileSignature& other) const noexcept {
        return exists == other.exists && size == other.size && writeTime == other.writeTime;
    }
};

GameProjectModuleFileSignature ReadGameProjectModuleFileSignature(const std::filesystem::path& path) noexcept;

// 編集器の起動で、項目が開いている時だけ真（写しの置き場所は項目の Library/HotReload）。
bool IsGameProjectModuleShadowCopyAvailable() noexcept;

// source（と同じ名前の .pdb）を Library/HotReload/<PID>-<番号>/ へ写し、写した DLL の場所を返す。
// 前に外した写しのうち、消せなかった物と終わった編集器の物はここで片付ける。
bool CreateGameProjectModuleShadowCopy(const std::filesystem::path& source, std::filesystem::path& outCopy,
                                       std::string& outMessage);

// FreeLibrary の後に呼ぶ。写しの置き場所ごと消す（消せなければ次の写しの時にもう一度消す）。
void ReleaseGameProjectModuleShadowCopy(const std::filesystem::path& copy) noexcept;

// 同じ場所の DLL がまだ読み込まれたまま（FreeLibrary しても参照が残っている）なら真。
bool IsGameProjectModuleStillMapped(const std::filesystem::path& copy) noexcept;

} // namespace HIKARI::RUNTIME
