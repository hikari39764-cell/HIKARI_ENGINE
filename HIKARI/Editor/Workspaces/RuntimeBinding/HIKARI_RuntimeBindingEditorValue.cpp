#include "Editor/Workspaces/RuntimeBinding/HIKARI_RuntimeBindingEditorValue.h"

#include <algorithm>
#include <cstddef>

#include "Core/Binding/HIKARI_BindingValue.h"
#include "Core/Serialization/Json/HIKARI_TypedValueJson.h"
#include "Core/Text/HIKARI_AsciiId.h"
#include "Editor/Widgets/HIKARI_TypedValueEditor.h"

namespace HIKARI::EDITOR {

namespace {
// kValueTypeNames にない別名。型名は大文字小文字を区別せず受け付ける。
constexpr TEXT::EnumName<BINDING::ValueType> kValueTypeAliases[] = {
    {BINDING::ValueType::Bool, "boolean"}, {BINDING::ValueType::Int, "integer"}, {BINDING::ValueType::Float2, "vec2"},
    {BINDING::ValueType::Float3, "vec3"},  {BINDING::ValueType::Float4, "vec4"}, {BINDING::ValueType::Color, "colour"},
};

template <std::size_t N>
bool TryParseValueTypeFolded(const TEXT::EnumName<BINDING::ValueType> (&table)[N], std::string_view text,
                             BINDING::ValueType& outType) noexcept {
    for (const TEXT::EnumName<BINDING::ValueType>& entry : table) {
        if (TEXT::AsciiEqualFold(text, entry.name)) {
            outType = entry.value;
            return true;
        }
    }
    return false;
}

constexpr SERIALIZATION::JSON::TypedValueMessages kMessages{"", "Runtime binding", "runtime binding"};
} // namespace

bool TryParseRuntimeBindingEditorValueType(std::string_view text, BINDING::ValueType& outType) noexcept {
    return TryParseValueTypeFolded(BINDING::kValueTypeNames, text, outType) ||
           TryParseValueTypeFolded(kValueTypeAliases, text, outType);
}

bool TryReadRuntimeBindingEditorValue(const nlohmann::json& node, BINDING::ValueType expectedType,
                                      BINDING::Value& outValue, std::string& outMessage) {
    return SERIALIZATION::JSON::TryReadTypedValue(node, expectedType, BINDING::MakeDefaultValue(expectedType), outValue,
                                                  outMessage, kMessages);
}

nlohmann::json WriteRuntimeBindingEditorValue(const BINDING::Value& value) {
    return SERIALIZATION::JSON::WriteTypedValue(value);
}

RuntimeBindingValueEditResult DrawRuntimeBindingValueEditor(const char* id, BINDING::Value& value,
                                                            const BINDING::VariableDefinition* range, float width) {
    TypedValueRange limits{};
    if (range != nullptr) {
        limits = {range->hasRange, range->minimum, range->maximum, std::max(range->step, 0.0001f)};
    }
    return DrawTypedEditorValue(id, value, limits, width);
}

} // namespace HIKARI::EDITOR
