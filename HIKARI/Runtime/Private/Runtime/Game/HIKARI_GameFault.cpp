#include "Runtime/Game/HIKARI_GameFault.h"

#include <Windows.h>

#include <DbgHelp.h>
#include <malloc.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>

#pragma comment(lib, "dbghelp.lib")

namespace HIKARI::GAME {
namespace {

constexpr DWORD kCppExceptionCode = 0xE06D7363u; // MSVC の C++ 例外（thunk の try/catch が受ける）

// __except の濾過器。スタック溢れの時はここが残り僅かなスタックで走るので、記録するだけにする。
int FilterStructuredFault(DWORD code, const EXCEPTION_POINTERS* info, uint32_t& outCode,
                          uint64_t& outAddress) noexcept {
    if (code == kCppExceptionCode || IsDebuggerPresent()) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    outCode = static_cast<uint32_t>(code);
    outAddress = info != nullptr && info->ExceptionRecord != nullptr
                     ? reinterpret_cast<uint64_t>(info->ExceptionRecord->ExceptionAddress)
                     : 0u;
    return EXCEPTION_EXECUTE_HANDLER;
}

// 破棄の要る局所変数を持たない薄い関数（MSVC の __try の決まり）。
bool CallSeh(void (*thunk)(void* context), void* context, uint32_t& outCode, uint64_t& outAddress) {
    __try {
        thunk(context);
        return true;
    } __except (FilterStructuredFault(GetExceptionCode(), GetExceptionInformation(), outCode, outAddress)) {
        return false;
    }
}

const char* DescribeCode(uint32_t code) noexcept {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation (null or invalid pointer)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer overflow";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "float divide by zero";
    case EXCEPTION_FLT_INVALID_OPERATION: return "invalid float operation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow (infinite recursion?)";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data access";
    case EXCEPTION_BREAKPOINT: return "breakpoint (__debugbreak without a debugger)";
    default: return "structured exception";
    }
}

std::mutex& SymbolMutex() {
    static std::mutex mutex;
    return mutex;
}

std::string Narrow(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size > 0 ? size : 0), '\0');
    if (size > 0) {
        (void)WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                                  nullptr);
    }
    return out;
}

} // namespace

bool CallWithStructuredGuard(void (*thunk)(void* context), void* context, GameFault& fault) noexcept {
    uint32_t code = 0u;
    uint64_t address = 0u;
    if (CallSeh(thunk, context, code, address)) {
        return true;
    }
    // ここはもう溢れたスタックの外（__except で巻き戻った後）。
    const bool stackOverflow = code == static_cast<uint32_t>(EXCEPTION_STACK_OVERFLOW);
    if (stackOverflow) {
        (void)_resetstkoflw(); // 保護頁を張り直す（しないと次の溢れで落ちる）
    }
    try {
        fault.kind = GameFault::Kind::Structured;
        fault.code = code;
        fault.address = address;
        fault.stackOverflow = stackOverflow;
        char codeText[16]{};
        (void)std::snprintf(codeText, sizeof(codeText), "0x%08X", code);
        fault.message = std::string(DescribeCode(code)) + " " + codeText;
    } catch (...) {
    }
    return false;
}

void ResolveFaultLocation(GameFault& fault) noexcept {
    if (fault.address == 0u) {
        return;
    }
    try {
        HMODULE module = nullptr;
        wchar_t modulePath[MAX_PATH]{};
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(fault.address), &module) &&
            GetModuleFileNameW(module, modulePath, MAX_PATH) != 0u) {
            const std::filesystem::path path(modulePath);
            fault.module = Narrow(path.filename().wstring());
            char offset[32]{};
            (void)std::snprintf(offset, sizeof(offset), "+0x%llX",
                                static_cast<unsigned long long>(fault.address - reinterpret_cast<uint64_t>(module)));
            fault.module += offset;
        }

        const std::lock_guard<std::mutex> lock(SymbolMutex());
        const HANDLE process = GetCurrentProcess();
        static bool initialized = false;
        if (!initialized) {
            SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS |
                          SYMOPT_NO_PROMPTS);
            // 他で初期化済みなら失敗するが、そのまま使える。
            (void)SymInitializeW(process, nullptr, FALSE);
            initialized = true;
        }
        // モジュールの置き場所（熱い差し替えの影の写し。PDB はその隣）を探し先に入れ、モジュール一覧を読み直す。
        if (modulePath[0] != L'\0') {
            const std::wstring directory = std::filesystem::path(modulePath).parent_path().wstring();
            (void)SymSetSearchPathW(process, directory.c_str());
        }
        (void)SymRefreshModuleList(process);

        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 displacement = 0u;
        // PDB が無いと DbgHelp は一番近い書き出し関数の名前を返す（無関係の名前）。それは使わない。
        if (SymFromAddr(process, fault.address, &displacement, symbol) && (symbol->Flags & SYMFLAG_EXPORT) == 0u) {
            fault.function.assign(symbol->Name, symbol->NameLen);
        }
        // 広い文字の版を使う：ANSI の版は、PDB に UTF-8 で入った非 ASCII のパス（日本語・中国語のフォルダ名）で
        // ファイル名の後ろを欠いて返す。
        IMAGEHLP_LINEW64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD lineDisplacement = 0u;
        if (SymGetLineFromAddrW64(process, fault.address, &lineDisplacement, &line) && line.FileName != nullptr) {
            fault.file = Narrow(line.FileName);
            fault.line = line.LineNumber;
        }
    } catch (...) {
    }
}

GameFault MakeCheckFault(const char* file, uint32_t line, const char* expression, const char* message) {
    GameFault fault{};
    fault.kind = GameFault::Kind::Check;
    fault.file = file != nullptr ? file : "";
    fault.line = line;
    fault.message = "CHECK(" + std::string(expression != nullptr ? expression : "") + ") failed";
    if (message != nullptr && message[0] != '\0') {
        fault.message += ": ";
        fault.message += message;
    }
    return fault;
}

std::string FaultLocation(const GameFault& fault) {
    if (!fault.file.empty()) {
        std::string file = fault.file;
        // 長い絶対パスは最後の二段だけ（Runtime/Foo.cpp 程度）にして読みやすくする。バイトのまま切る：PDB のパスは
        // UTF-8 で、std::filesystem::path(std::string) は ANSI として読むので、日本語・中国語のフォルダ名があると壊れる。
        const size_t last = file.find_last_of("\\/");
        if (last != std::string::npos && last > 0u) {
            const size_t parent = file.find_last_of("\\/", last - 1u);
            file = file.substr(parent == std::string::npos ? 0u : parent + 1u);
            std::replace(file.begin(), file.end(), '\\', '/');
        }
        return file + ":" + std::to_string(fault.line);
    }
    return fault.module;
}

std::string DescribeFault(const GameFault& fault) {
    std::string text = fault.message.empty() ? std::string("failure") : fault.message;
    const std::string location = FaultLocation(fault);
    if (!location.empty()) {
        text += " at " + location;
    }
    if (!fault.function.empty()) {
        text += " in " + fault.function;
    }
    return text;
}

} // namespace HIKARI::GAME
