#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace HIKARI::GFX::INTERNAL {

// HLSL の原文から名前を拾う（引擎の外の着色器が引擎の内部の名前を使っていないかの核对に使う）。
// 字句だけで見る：注釈と文字列を飛ばし、宏は展開しない。

// 一番外側（と cbuffer / tbuffer の中）で宣言された名前：関数、大域の変数・資源、構造体、typedef、#define の宏。
void CollectDeclaredShaderNames(const std::vector<uint8_t>& source, std::unordered_set<std::string>& outNames);

// 使われている名前と、その原文の中で宣言された名前（どの深さでも：局所変数、引数、構造体の要素、宏を含む）。
// 「.」の後の名前（要素の参照）は使われた名前に含めない。
struct ShaderNameUse {
    std::unordered_set<std::string> used{};
    std::unordered_set<std::string> declared{};
};
void CollectShaderNameUse(const std::vector<uint8_t>& source, ShaderNameUse& outUse);

} // namespace HIKARI::GFX::INTERNAL
