#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <json.hpp>

#include "Core/Math/HIKARI_Math3D.h"

namespace HIKARI::ASSETS::MODELS::GLTF {

using Json = nlohmann::json;
using BufferStorage = std::vector<std::vector<uint8_t>>;

// data: の base64 URI を復号する（buffer と埋め込み画像で共用）。base64 でない URI は false。
bool DecodeDataUri(const std::string& uri, std::vector<uint8_t>& out);

// bufferView が指す生のバイト列（GLB/VRM の埋め込み画像など）。番号や範囲が不正なら false。
bool ReadBufferViewBytes(const Json& bufferViews, const BufferStorage& buffers, int bufferViewIndex,
                         std::vector<uint8_t>& out);

// FLOAT の accessor を読む。sparse（bufferView の無い全 0 の基底を含む）も展開する。
bool ReadFloatAccessor(const Json& accessors, const Json& bufferViews, const BufferStorage& buffers, int accessorIndex,
                       int expectedComponents, std::vector<float>& out, int* outCount = nullptr);

bool ReadNormalizedFloatAccessor(const Json& accessors, const Json& bufferViews, const BufferStorage& buffers,
                                 int accessorIndex, int expectedComponents, std::vector<float>& out,
                                 int* outCount = nullptr);

bool ReadScalarAccessor(const Json& accessors, const Json& bufferViews, const BufferStorage& buffers, int accessorIndex,
                        std::vector<float>& out);

bool ReadIndexAccessor(const Json& accessors, const Json& bufferViews, const BufferStorage& buffers, int accessorIndex,
                       std::vector<uint32_t>& out);

bool ReadMatrixAccessor(int accessorIndex, const Json& accessors, const Json& bufferViews, const BufferStorage& buffers,
                        std::vector<MATH::Mat4>& out);

bool ReadJointAccessor(int accessorIndex, const Json& accessors, const Json& bufferViews, const BufferStorage& buffers,
                       std::vector<std::array<uint16_t, 4>>& out);

bool ReadWeightAccessor(int accessorIndex, const Json& accessors, const Json& bufferViews, const BufferStorage& buffers,
                        std::vector<std::array<float, 4>>& out);

} // namespace HIKARI::ASSETS::MODELS::GLTF
