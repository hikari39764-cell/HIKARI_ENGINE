#include "Gfx/Internal/HIKARI_ShaderSymbolScan.h"

#include <array>
#include <cctype>
#include <string_view>

namespace HIKARI::GFX::INTERNAL {
namespace {

enum class TokenKind : uint8_t {
    Identifier,
    Punctuation,
    Other,
};

// 字句がどこから来たか。宣言を拾うのは普通の原文だけ（宏の本体は定義の場所では宣言ではない。#if の式も）。
enum class TokenOrigin : uint8_t {
    Code,
    MacroName, // #define の直後の名前
    MacroBody,
    Condition, // #if / #elif / #ifdef / #ifndef の式
};

struct Token {
    TokenKind kind = TokenKind::Other;
    TokenOrigin origin = TokenOrigin::Code;
    std::string text{};
};

bool IsIdentifierStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_'; }
bool IsIdentifierPart(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; }

// 宣言の前に来ても型ではない語（「return Foo(...)」の Foo を宣言と見ない）。
bool IsStatementKeyword(std::string_view word) {
    static constexpr std::array<std::string_view, 14> kKeywords{
        "return", "else", "case", "do", "if", "while", "for", "switch", "discard", "sizeof", "default", "break",
        "continue", "goto"};
    for (std::string_view keyword : kKeywords) {
        if (keyword == word) {
            return true;
        }
    }
    return false;
}

// 引擎の内部の名前の付け方（Hikari*、HIKARI_*、g + 大文字）。宏の呼び出しの引数で関数や資源を作る書き方
// （HIKARI_MESH_PASS_RESOURCE(Texture2D, HikariMeshPassSceneColor, ...)）から、作られる名前だけを拾うのに使う。
bool HasEngineNaming(std::string_view name) {
    return (name.size() > 6u && name.substr(0u, 6u) == "Hikari" && std::isupper(static_cast<unsigned char>(name[6]))) ||
           (name.size() > 7u && name.substr(0u, 7u) == "HIKARI_") ||
           (name.size() > 1u && name[0] == 'g' && std::isupper(static_cast<unsigned char>(name[1])));
}

// 注釈・文字列を飛ばして字句に分ける。前処理の行は #define の名前と本体、#if / #elif / #ifdef / #ifndef の式を
// 字句として残し、それ以外（#include の路径、#pragma、#error など）は捨てる。行の継ぎ（\ と改行）は空白として扱う。
std::vector<Token> Tokenize(const std::vector<uint8_t>& bytes) {
    std::string_view source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (source.size() >= 3u && static_cast<unsigned char>(source[0]) == 0xefu &&
        static_cast<unsigned char>(source[1]) == 0xbbu && static_cast<unsigned char>(source[2]) == 0xbfu) {
        source.remove_prefix(3u);
    }
    std::vector<Token> tokens{};
    size_t index = 0u;
    bool lineStart = true;
    bool skipDirectiveLine = false;
    TokenOrigin lineOrigin = TokenOrigin::Code;
    bool expectMacroName = false;
    while (index < source.size()) {
        const char c = source[index];
        if (c == '\\' && index + 1u < source.size() && (source[index + 1u] == '\n' || source[index + 1u] == '\r')) {
            index += (source[index + 1u] == '\r' && index + 2u < source.size() && source[index + 2u] == '\n') ? 3u : 2u;
            continue;
        }
        if (c == '\n') {
            lineStart = true;
            skipDirectiveLine = false;
            lineOrigin = TokenOrigin::Code;
            expectMacroName = false;
            ++index;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            ++index;
            continue;
        }
        if (skipDirectiveLine) {
            ++index;
            continue;
        }
        if (c == '/' && index + 1u < source.size() && source[index + 1u] == '/') {
            while (index < source.size() && source[index] != '\n') {
                ++index;
            }
            continue;
        }
        if (c == '/' && index + 1u < source.size() && source[index + 1u] == '*') {
            const size_t end = source.find("*/", index + 2u);
            index = end == std::string_view::npos ? source.size() : end + 2u;
            continue;
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            ++index;
            while (index < source.size() && source[index] != quote && source[index] != '\n') {
                index += source[index] == '\\' ? 2u : 1u;
            }
            if (index < source.size() && source[index] == quote) {
                ++index;
            }
            lineStart = false;
            continue;
        }
        if (c == '#' && lineStart) {
            size_t word = index + 1u;
            while (word < source.size() && (source[word] == ' ' || source[word] == '\t')) {
                ++word;
            }
            size_t wordEnd = word;
            while (wordEnd < source.size() && IsIdentifierPart(source[wordEnd])) {
                ++wordEnd;
            }
            const std::string_view directive = source.substr(word, wordEnd - word);
            expectMacroName = directive == "define";
            const bool condition =
                directive == "if" || directive == "elif" || directive == "ifdef" || directive == "ifndef";
            lineOrigin = expectMacroName ? TokenOrigin::MacroBody : TokenOrigin::Condition;
            skipDirectiveLine = !(expectMacroName || condition);
            index = wordEnd;
            lineStart = false;
            continue;
        }
        lineStart = false;
        if (IsIdentifierStart(c)) {
            size_t end = index + 1u;
            while (end < source.size() && IsIdentifierPart(source[end])) {
                ++end;
            }
            const TokenOrigin origin = expectMacroName ? TokenOrigin::MacroName : lineOrigin;
            expectMacroName = false;
            tokens.push_back({TokenKind::Identifier, origin, std::string(source.substr(index, end - index))});
            index = end;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
            size_t end = index + 1u;
            while (end < source.size() && (IsIdentifierPart(source[end]) || source[end] == '.')) {
                ++end;
            }
            tokens.push_back({TokenKind::Other, lineOrigin, std::string(source.substr(index, end - index))});
            index = end;
            continue;
        }
        tokens.push_back({TokenKind::Punctuation, lineOrigin, std::string(1u, c)});
        ++index;
    }
    return tokens;
}

bool IsPunctuation(const Token& token, char c) {
    return token.kind == TokenKind::Punctuation && token.text.size() == 1u && token.text[0] == c;
}

// 普通の原文の字句だけ（宣言を探す対象）。
std::vector<Token> CodeTokens(const std::vector<Token>& tokens) {
    std::vector<Token> code{};
    code.reserve(tokens.size());
    for (const Token& token : tokens) {
        if (token.origin == TokenOrigin::Code) {
            code.push_back(token);
        }
    }
    return code;
}

// 型の後ろに付く「<…>」の閉じ（Texture2D<float4> の >）か。比較の > と分けるため、名前の直後の < から始まり、
// 途中に演算子らしい記号（; { } ( ) & | ? =）の無いものだけを型の引数と見る。
std::vector<bool> FindTemplateCloses(const std::vector<Token>& tokens) {
    std::vector<bool> closes(tokens.size(), false);
    for (size_t open = 1u; open < tokens.size(); ++open) {
        if (!IsPunctuation(tokens[open], '<') || tokens[open - 1u].kind != TokenKind::Identifier) {
            continue;
        }
        int depth = 0;
        for (size_t index = open; index < tokens.size(); ++index) {
            const Token& token = tokens[index];
            if (IsPunctuation(token, '<')) {
                ++depth;
            } else if (IsPunctuation(token, '>')) {
                if (--depth == 0) {
                    closes[index] = true;
                    break;
                }
            } else if (token.kind == TokenKind::Punctuation &&
                       (token.text == ";" || token.text == "{" || token.text == "}" || token.text == "(" ||
                        token.text == ")" || token.text == "&" || token.text == "|" || token.text == "?" ||
                        token.text == "=")) {
                break;
            }
        }
    }
    return closes;
}

// code[index] が「型 名前」の名前の位置にあるか（直前が型の終わり：型名か型の引数の閉じ、直後が ( ; = : [ , ) のどれか）。
bool IsDeclarationName(const std::vector<Token>& code, const std::vector<bool>& templateCloses, size_t index) {
    if (index == 0u || index + 1u >= code.size() || code[index].kind != TokenKind::Identifier) {
        return false;
    }
    const Token& previous = code[index - 1u];
    const bool afterType = (previous.kind == TokenKind::Identifier && !IsStatementKeyword(previous.text)) ||
                           (IsPunctuation(previous, '>') && templateCloses[index - 1u]);
    if (!afterType) {
        return false;
    }
    const Token& next = code[index + 1u];
    return IsPunctuation(next, '(') || IsPunctuation(next, ';') || IsPunctuation(next, '=') ||
           IsPunctuation(next, ':') || IsPunctuation(next, '[') || IsPunctuation(next, ',') ||
           IsPunctuation(next, ')');
}

// 宣言の文の続きの名前（float a, b; や for (uint i = 0, j = 0; …) の b、j）。直前が「,」で、同じ文・同じ括弧の
// 深さで既に変数を宣言していて、直後が ; = : [ , のどれか。
bool IsFollowingDeclarator(const std::vector<Token>& code, size_t index) {
    if (index == 0u || index + 1u >= code.size() || code[index].kind != TokenKind::Identifier ||
        !IsPunctuation(code[index - 1u], ',')) {
        return false;
    }
    const Token& next = code[index + 1u];
    return IsPunctuation(next, ';') || IsPunctuation(next, '=') || IsPunctuation(next, ':') ||
           IsPunctuation(next, '[') || IsPunctuation(next, ',');
}

// 宣言を拾う走査（深さと文の状態を持つ）。onDeclared(名前, 一番外側か) を宣言ごとに呼ぶ。macroArguments が真なら
// 一番外側の宏の呼び出しの引数のうち引擎の名前の付け方をした物も宣言と見る（引擎の头を読む時だけ）。
template <typename OnDeclared>
void WalkDeclarations(const std::vector<Token>& code, bool macroArguments, OnDeclared onDeclared) {
    const std::vector<bool> templateCloses = FindTemplateCloses(code);
    // 中括弧の種類：cbuffer / tbuffer の中は大域の宣言、それ以外（構造体、関数の本体、初期化子）は外の名前ではない。
    std::vector<bool> braceIsBuffer{};
    int parenDepth = 0;
    bool statementIsBuffer = false;
    int declaratorDepth = -1; // この文で変数を宣言した括弧の深さ（-1 は無し）
    for (size_t index = 0u; index < code.size(); ++index) {
        const Token& token = code[index];
        if (IsPunctuation(token, '(')) {
            ++parenDepth;
            continue;
        }
        if (IsPunctuation(token, ')')) {
            if (declaratorDepth == parenDepth) {
                declaratorDepth = -1;
            }
            parenDepth = parenDepth > 0 ? parenDepth - 1 : 0;
            continue;
        }
        if (IsPunctuation(token, '{')) {
            braceIsBuffer.push_back(statementIsBuffer && braceIsBuffer.empty());
            statementIsBuffer = false;
            declaratorDepth = -1;
            continue;
        }
        if (IsPunctuation(token, '}')) {
            if (!braceIsBuffer.empty()) {
                braceIsBuffer.pop_back();
            }
            declaratorDepth = -1;
            continue;
        }
        if (IsPunctuation(token, ';')) {
            statementIsBuffer = false;
            if (declaratorDepth == parenDepth) {
                declaratorDepth = -1;
            }
            continue;
        }
        if (token.kind != TokenKind::Identifier) {
            continue;
        }
        const bool outermost =
            parenDepth == 0 && (braceIsBuffer.empty() || (braceIsBuffer.size() == 1u && braceIsBuffer.back()));
        if (token.text == "cbuffer" || token.text == "tbuffer") {
            statementIsBuffer = true;
            continue;
        }
        if (token.text == "struct" && index + 1u < code.size() && code[index + 1u].kind == TokenKind::Identifier) {
            onDeclared(code[index + 1u].text, outermost);
            ++index;
            continue;
        }
        if (IsDeclarationName(code, templateCloses, index)) {
            onDeclared(token.text, outermost);
            if (!IsPunctuation(code[index + 1u], '(')) {
                declaratorDepth = parenDepth;
            }
            continue;
        }
        if (declaratorDepth == parenDepth && IsFollowingDeclarator(code, index)) {
            onDeclared(token.text, outermost);
            continue;
        }
        // 一番外側の宏の呼び出し（文の頭の「名前(」。前の宏の呼び出しの「)」の直後も含む）の引数で、引擎の名前の付け方を
        // した物は、その宏が作る宣言。
        if (macroArguments && parenDepth == 0 && braceIsBuffer.empty() && index + 1u < code.size() &&
            IsPunctuation(code[index + 1u], '(') &&
            (index == 0u || IsPunctuation(code[index - 1u], ';') || IsPunctuation(code[index - 1u], '}') ||
             IsPunctuation(code[index - 1u], ')'))) {
            int depth = 0;
            for (size_t argument = index + 1u; argument < code.size(); ++argument) {
                if (IsPunctuation(code[argument], '(')) {
                    ++depth;
                } else if (IsPunctuation(code[argument], ')')) {
                    if (--depth == 0) {
                        break;
                    }
                } else if (depth == 1 && code[argument].kind == TokenKind::Identifier &&
                           HasEngineNaming(code[argument].text)) {
                    onDeclared(code[argument].text, true);
                }
            }
        }
    }
}

} // namespace

void CollectDeclaredShaderNames(const std::vector<uint8_t>& source, std::unordered_set<std::string>& outNames) {
    const std::vector<Token> tokens = Tokenize(source);
    for (const Token& token : tokens) {
        if (token.origin == TokenOrigin::MacroName) {
            outNames.insert(token.text);
        }
    }
    WalkDeclarations(CodeTokens(tokens), true, [&outNames](const std::string& name, bool outermost) {
        if (outermost) {
            outNames.insert(name);
        }
    });
}

void CollectShaderNameUse(const std::vector<uint8_t>& source, ShaderNameUse& outUse) {
    const std::vector<Token> tokens = Tokenize(source);
    WalkDeclarations(CodeTokens(tokens), false,
                     [&outUse](const std::string& name, bool) { outUse.declared.insert(name); });
    for (size_t index = 0u; index < tokens.size(); ++index) {
        const Token& token = tokens[index];
        if (token.kind != TokenKind::Identifier) {
            continue;
        }
        if (token.origin == TokenOrigin::MacroName) {
            outUse.declared.insert(token.text);
            continue;
        }
        if (token.origin == TokenOrigin::Condition && token.text == "defined") {
            continue;
        }
        if (index > 0u && IsPunctuation(tokens[index - 1u], '.')) {
            continue;
        }
        outUse.used.insert(token.text);
    }
}

} // namespace HIKARI::GFX::INTERNAL
