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

struct Token {
    TokenKind kind = TokenKind::Other;
    std::string text{};
    bool macroName = false; // #define の直後の名前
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

// 注釈・文字列を飛ばして字句に分ける。前処理の行は #define の名前と本体、#if / #elif / #ifdef / #ifndef の式を
// 字句として残し、それ以外（#include の路径、#pragma、#error など）は捨てる。行の継ぎ（\ と改行）は空白として扱う。
std::vector<Token> Tokenize(const std::vector<uint8_t>& bytes) {
    const std::string_view source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<Token> tokens{};
    size_t index = 0u;
    bool lineStart = true;
    bool skipDirectiveLine = false;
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
            expectMacroName = false;
            ++index;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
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
        if (skipDirectiveLine) {
            ++index;
            continue;
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            ++index;
            while (index < source.size() && source[index] != quote && source[index] != '\n') {
                index += source[index] == '\\' ? 2u : 1u;
            }
            ++index;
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
            skipDirectiveLine = !(expectMacroName || directive == "if" || directive == "elif" ||
                                  directive == "ifdef" || directive == "ifndef");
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
            Token token{TokenKind::Identifier, std::string(source.substr(index, end - index)), expectMacroName};
            expectMacroName = false;
            tokens.push_back(std::move(token));
            index = end;
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
            size_t end = index + 1u;
            while (end < source.size() && (IsIdentifierPart(source[end]) || source[end] == '.')) {
                ++end;
            }
            tokens.push_back({TokenKind::Other, std::string(source.substr(index, end - index)), false});
            index = end;
            continue;
        }
        tokens.push_back({TokenKind::Punctuation, std::string(1u, c), false});
        ++index;
    }
    return tokens;
}

bool IsPunctuation(const Token& token, char c) {
    return token.kind == TokenKind::Punctuation && token.text.size() == 1u && token.text[0] == c;
}

// tokens[index] が「型 名前」の名前の位置にあるか（直前が型の終わり：型名か「>」、直後が ( ; = : [ , ) のどれか）。
bool IsDeclarationName(const std::vector<Token>& tokens, size_t index) {
    if (index == 0u || index + 1u >= tokens.size() || tokens[index].kind != TokenKind::Identifier) {
        return false;
    }
    const Token& previous = tokens[index - 1u];
    const bool afterType = (previous.kind == TokenKind::Identifier && !IsStatementKeyword(previous.text) &&
                            !previous.macroName) ||
                           IsPunctuation(previous, '>');
    if (!afterType) {
        return false;
    }
    const Token& next = tokens[index + 1u];
    return IsPunctuation(next, '(') || IsPunctuation(next, ';') || IsPunctuation(next, '=') ||
           IsPunctuation(next, ':') || IsPunctuation(next, '[') || IsPunctuation(next, ',') ||
           IsPunctuation(next, ')');
}

} // namespace

void CollectDeclaredShaderNames(const std::vector<uint8_t>& source, std::unordered_set<std::string>& outNames) {
    const std::vector<Token> tokens = Tokenize(source);
    // 中括弧の種類：cbuffer / tbuffer の中は大域の宣言、それ以外（構造体、関数の本体、初期化子）は外の名前ではない。
    std::vector<bool> braceIsBuffer{};
    int parenDepth = 0;
    bool statementIsBuffer = false;
    for (size_t index = 0u; index < tokens.size(); ++index) {
        const Token& token = tokens[index];
        if (token.macroName) {
            outNames.insert(token.text);
            continue;
        }
        if (IsPunctuation(token, '(')) {
            ++parenDepth;
            continue;
        }
        if (IsPunctuation(token, ')')) {
            parenDepth = parenDepth > 0 ? parenDepth - 1 : 0;
            continue;
        }
        if (IsPunctuation(token, '{')) {
            braceIsBuffer.push_back(statementIsBuffer && braceIsBuffer.empty());
            statementIsBuffer = false;
            continue;
        }
        if (IsPunctuation(token, '}')) {
            if (!braceIsBuffer.empty()) {
                braceIsBuffer.pop_back();
            }
            continue;
        }
        if (IsPunctuation(token, ';')) {
            statementIsBuffer = false;
            continue;
        }
        const bool declarationScope =
            parenDepth == 0 && (braceIsBuffer.empty() || (braceIsBuffer.size() == 1u && braceIsBuffer.back()));
        if (!declarationScope || token.kind != TokenKind::Identifier) {
            continue;
        }
        if (token.text == "cbuffer" || token.text == "tbuffer") {
            statementIsBuffer = true;
            continue;
        }
        if ((token.text == "struct" || token.text == "typedef") && index + 1u < tokens.size() &&
            tokens[index + 1u].kind == TokenKind::Identifier) {
            if (token.text == "struct") {
                outNames.insert(tokens[index + 1u].text);
            }
            continue;
        }
        if (IsDeclarationName(tokens, index)) {
            outNames.insert(token.text);
        }
    }
}

void CollectShaderNameUse(const std::vector<uint8_t>& source, ShaderNameUse& outUse) {
    const std::vector<Token> tokens = Tokenize(source);
    for (size_t index = 0u; index < tokens.size(); ++index) {
        const Token& token = tokens[index];
        if (token.kind != TokenKind::Identifier) {
            continue;
        }
        if (token.macroName || IsDeclarationName(tokens, index) ||
            (index > 0u && tokens[index - 1u].kind == TokenKind::Identifier && tokens[index - 1u].text == "struct")) {
            outUse.declared.insert(token.text);
            continue;
        }
        if (index > 0u && IsPunctuation(tokens[index - 1u], '.')) {
            continue;
        }
        outUse.used.insert(token.text);
    }
}

} // namespace HIKARI::GFX::INTERNAL
