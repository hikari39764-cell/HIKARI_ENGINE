#pragma once

#include <string>

#include "Assets/Material/Compiler/HIKARI_MaterialCompiler.h"

namespace HIKARI::MATERIAL_COMPILER_INTERNAL {

// 診断を 1 件積む。検証・関数展開・コンパイラ本体が共有する。
void AddDiagnostic(MaterialCompileResult& result, MaterialCompileDiagnosticSeverity severity, std::string code,
                   std::string message, std::string subjectId = {});
void AddError(MaterialCompileResult& result, std::string code, std::string message, std::string subjectId = {});

bool ValidateMaterialSource(const MaterialAssetData& source, MaterialCompileResult& result);

} // namespace HIKARI::MATERIAL_COMPILER_INTERNAL
