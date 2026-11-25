#pragma once

// ゲームの回呼の出錯の隔離（卡 5）。C++ の例外（HIKARI_CHECK の CheckFailure を含む）は入口の thunk の try/catch が、
// アクセス違反・零除算・スタック溢れなどの構造化例外（SEH）は外側の __try/__except が受ける。
// どちらも GameFault に記録し、呼んだ側（GameHost）が持ち主の部品・システムを止めて問題一覧へ出す。
//
// 限度：メモリが既に壊れている（他人の領域へ書いた）時は戻せず、報告だけになる。ゲームの DLL は /EHsc なので、
// SEH で抜けた時にゲームのスタックの局所変数の後片付けは走らない（漏れ・掛けたままの錠はあり得る。持ち主は止める）。

#include <cstdint>
#include <string>

namespace HIKARI::GAME {

struct GameFault {
    enum class Kind : uint8_t { None, Check, Exception, Structured };
    Kind kind = Kind::None;
    uint32_t code = 0u;    // SEH の例外コード
    uint64_t address = 0u; // SEH の起きた命令の番地
    bool stackOverflow = false;
    std::string message{}; // 理由（CHECK の式と文、例外の what、SEH の種類）
    std::string file{};    // 源のファイル（CHECK は source_location、SEH は DbgHelp で引く）
    uint32_t line = 0u;
    std::string function{}; // SEH の起きた関数（DbgHelp）
    std::string module{};   // SEH の起きたモジュール（DLL 名）
};

// thunk(context) を SEH から守って呼ぶ。C++ の例外は thunk の中で受けること。SEH を受けたら fault に記録して false。
// 調試器が付いている時は調試器に先に止めさせる（受けない）。
bool CallWithStructuredGuard(void (*thunk)(void* context), void* context, GameFault& fault) noexcept;

// SEH の番地からファイル:行・関数・モジュールを DbgHelp で引く（全体の錠の下。毎回モジュール一覧を読み直すので、
// 熱い差し替えで新しい影の写しが読まれても引ける）。
void ResolveFaultLocation(GameFault& fault) noexcept;

// HIKARI_CHECK の失敗（source_location のファイル:行付き）。
GameFault MakeCheckFault(const char* file, uint32_t line, const char* expression, const char* message);

// "file:line"（分からなければ "module+0x..." か空）。
std::string FaultLocation(const GameFault& fault);
// 一行の説明（理由 + 場所 + 関数）。
std::string DescribeFault(const GameFault& fault);

} // namespace HIKARI::GAME
