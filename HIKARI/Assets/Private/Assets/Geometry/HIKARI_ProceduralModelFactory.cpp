#include "Assets/Geometry/HIKARI_ProceduralModelFactory.h"
#include "Core/Hashing/HIKARI_HashCombine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Assets/Geometry/Cooking/HIKARI_ClusteredGeometryCooker.h"
#include "RenderContracts/Geometry/HIKARI_HcmeshFormat.h"
#include "RenderContracts/Model/HIKARI_ModelAsset.h"
#include "RenderContracts/Model/HIKARI_ModelBounds.h"
#include "RenderContracts/Model/HIKARI_ModelMaterialSlot.h"
#include "Core/HIKARI_Logger.h"
#include "Core/Tasks/HIKARI_TaskExecutor.h"
#include "Core/Paths/HIKARI_UserDataPath.h"
#include "Core/Hashing/HIKARI_FnvHash.h"
#include "Render3D/Procedural/HIKARI_ProceduralMeshBuilder.h"
#include "Render3D/Resources/HIKARI_ClusterGeometryResourceSystem.h"

namespace HIKARI::PROCEDURAL {
namespace {
// 形の作り方を決める正規化した設定そのものを鍵にする。
using ProceduralModelKey = ProceduralMeshSettings;

struct KeyHasher {
    size_t operator()(const ProceduralModelKey& key) const noexcept {
        size_t seed = static_cast<size_t>(key.kind);
        const auto mix = [&seed](size_t value) { seed = HASH::Combine(seed, value); };
        mix(std::hash<float>{}(key.width));
        mix(std::hash<float>{}(key.height));
        mix(std::hash<float>{}(key.depth));
        mix(key.segmentsX);
        mix(key.segmentsY);
        mix(key.segmentsZ);
        mix(key.sphereSlices);
        mix(key.sphereStacks);
        mix(key.doubleSided ? 1u : 0u);
        mix(key.generateTangents ? 1u : 0u);
        mix(std::hash<float>{}(key.uvTilesX));
        mix(std::hash<float>{}(key.uvTilesY));
        for (const ProceduralMeshCut& cut : key.cuts) {
            for (const float value : {cut.center.x, cut.center.y, cut.center.z, cut.size.x, cut.size.y, cut.size.z}) {
                mix(std::hash<float>{}(value));
            }
            mix(static_cast<size_t>(cut.roundAxis + 1));
        }
        return seed;
    }
};

std::unordered_map<ProceduralModelKey, std::unique_ptr<ModelAsset>, KeyHasher> gCache;
std::unordered_map<std::string, std::string> gClusterPathCache;
ProceduralModelDebugStats gStats{};
// 頂点属性の意味が変わった場合、旧 hcmesh を再利用しない。
// v2: GridPlane の uv1 を正規化地形座標として生成する。
// v3: response subdivision と独立した uv0 tile 数を含める。
constexpr uint32_t kProceduralGeometryRevision = 3u;
constexpr std::array<ProceduralMeshKind, 6> kDefaultWarmUpKinds{{
    ProceduralMeshKind::Box,
    ProceduralMeshKind::Plane,
    ProceduralMeshKind::GridPlane,
    ProceduralMeshKind::Sphere,
    ProceduralMeshKind::Cylinder,
    ProceduralMeshKind::Capsule,
}};
std::filesystem::path gWarmUpProjectRoot{};
size_t gWarmUpIndex = 0u;
uint64_t gWarmUpGeneration = 1u;
std::unordered_set<std::string> gPendingClusterWarmUps{};

ProceduralModelKey MakeKey(const ProceduralMeshSettings& rawSettings) {
    return SanitizeProceduralMeshSettings(rawSettings);
}

void HashAppendBytes(uint64_t& hash, const void* data, size_t size) { hash = HASH::Fnv1aBytes(hash, data, size); }

void HashAppendU32(uint64_t& hash, uint32_t value) { HashAppendBytes(hash, &value, sizeof(value)); }

void HashAppendFloat(uint64_t& hash, float value) {
    uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    HashAppendU32(hash, bits);
}

uint64_t HashProceduralModelKey(const ProceduralModelKey& key) {
    uint64_t hash = HASH::kFnv1a64OffsetBasis;
    HashAppendU32(hash, kProceduralGeometryRevision);
    HashAppendU32(hash, static_cast<uint32_t>(key.kind));
    HashAppendFloat(hash, key.width);
    HashAppendFloat(hash, key.height);
    HashAppendFloat(hash, key.depth);
    HashAppendU32(hash, key.segmentsX);
    HashAppendU32(hash, key.segmentsY);
    HashAppendU32(hash, key.segmentsZ);
    HashAppendU32(hash, key.sphereSlices);
    HashAppendU32(hash, key.sphereStacks);
    HashAppendU32(hash, key.doubleSided ? 1u : 0u);
    HashAppendU32(hash, key.generateTangents ? 1u : 0u);
    HashAppendFloat(hash, key.uvTilesX);
    HashAppendFloat(hash, key.uvTilesY);
    // 切り抜きの無い形は以前と同じ名前のまま（焼いた幾何をそのまま使う）。
    for (const ProceduralMeshCut& cut : key.cuts) {
        for (const float value : {cut.center.x, cut.center.y, cut.center.z, cut.size.x, cut.size.y, cut.size.z}) {
            HashAppendFloat(hash, value);
        }
        HashAppendU32(hash, static_cast<uint32_t>(cut.roundAxis + 1));
    }
    return hash;
}

std::string MakeClusterGuidValue(const ProceduralModelKey& key) {
    std::ostringstream oss;
    oss << "procedural-" << std::hex << std::setw(16) << std::setfill('0') << HashProceduralModelKey(key);
    return oss.str();
}

std::filesystem::path ResolveClusterCachePath(const ProceduralModelKey& key, const std::filesystem::path& projectRoot) {
    return ResolveGeneratedClusterGeometryPath(projectRoot, "ProceduralCluster", MakeClusterGuidValue(key));
}

ASSETS::GEOMETRY::ClusteredGeometryCookSettings MakeProceduralClusteredGeometryCookSettings() {
    ASSETS::GEOMETRY::ClusteredGeometryCookSettings settings{};
    settings.maxSurfaceLodCount = 1u;
    settings.buildSurfaceLods = false;
    settings.partitionLargeStaticSurfaces = true;
    settings.surfacePartitionPolicy = ASSETS::GEOMETRY::SurfacePartitionPolicy::SceneStatic;
    return settings;
}

std::unique_ptr<ModelAsset> BuildModel(const ProceduralModelKey& key, bool recordStats) {
    auto model = std::make_unique<ModelAsset>();
    const std::string proceduralId = MakeClusterGuidValue(key);
    model->SetName(proceduralId);
    model->SetSourcePath("procedural://" + proceduralId);
    model->SetState(ModelAsset::State::Loaded);

    MaterialAsset material{};
    material.name = "Procedural Default";
    material.slotId =
        ASSETS::MODELS::MakeMaterialSlotId(ASSETS::MODELS::MaterialSlotImporterSemantic::Procedural, material.name, 0u);
    material.shaderProfileId = "PBR";
    material.doubleSided = key.doubleSided;
    material.baseColorFactor = {1, 1, 1, 1};

    // プロシージャル形状の既定マテリアルは無地の白。
    // チェッカー(デバッグ)は ProceduralMeshComponent の
    // マテリアル選択で明示的に選ぶ。
    model->materials.push_back(material);

    MeshPrimitive primitive{};
    primitive.name = "Procedural Primitive";
    primitive.layout = VertexLayoutKind::StaticPNTT;
    primitive.materialIndex = 0;
    BuildProceduralMesh(key, primitive);

    MeshAsset mesh{};
    mesh.name = "Procedural Mesh";
    primitive.bounds = BOUNDS::ComputePrimitiveBounds(primitive);
    mesh.bounds = model->bounds = primitive.bounds;
    if (recordStats) {
        gStats.generatedVertexCount += primitive.staticVertices.size();
        gStats.generatedIndexCount += primitive.indices.size();
    }
    mesh.primitives.push_back(std::move(primitive));
    model->meshes.push_back(std::move(mesh));

    ModelNode node{};
    node.name = "Procedural Root";
    node.meshIndex = 0;
    model->nodes.push_back(node);
    model->defaultSceneRootNode = 0;
    if (recordStats) {
        ++gStats.generatedModelCount;
    }
    return model;
}

void RecordGeneratedModelStats(const ModelAsset& model) {
    ++gStats.generatedModelCount;
    for (const MeshAsset& mesh : model.meshes) {
        for (const MeshPrimitive& primitive : mesh.primitives) {
            gStats.generatedVertexCount += primitive.staticVertices.size();
            gStats.generatedIndexCount += primitive.indices.size();
        }
    }
}

struct ClusterWarmUpJob {
    ProceduralModelKey key{};
    std::filesystem::path path{};
    std::string normalizedPath{};
    uint64_t generation = 0u;
    bool cookClusteredGeometry = true;
};

struct ClusterWarmUpResult {
    ProceduralModelKey key{};
    std::filesystem::path path{};
    std::string normalizedPath{};
    uint64_t generation = 0u;
    std::unique_ptr<ModelAsset> model{};
    RENDER3D::CLUSTER::ClusterGeometryPackedBytes packed{};
    bool packedValid = false;
    bool success = false;
};

class ClusterWarmUpWorker final {
public:
    ClusterWarmUpWorker() = default;
    ~ClusterWarmUpWorker() {
        executor_.StopAccepting();
        executor_.WaitIdle();
    }

    bool Enqueue(ClusterWarmUpJob job) {
        return executor_.Submit([this, job = std::move(job)]() mutable { Execute(std::move(job)); });
    }

    bool Drain(std::vector<ClusterWarmUpResult>& outResults) {
        std::scoped_lock lock(mutex_);
        outResults.clear();
        outResults.swap(results_);
        return !resultQueueFailed_.exchange(false, std::memory_order_relaxed);
    }

private:
    void Execute(ClusterWarmUpJob job) {
        ClusterWarmUpResult result{};
        result.key = job.key;
        result.path = job.path;
        result.normalizedPath = job.normalizedPath;
        result.generation = job.generation;
        try {
            result.model = BuildModel(job.key, false);
            if (result.model != nullptr) {
                if (job.cookClusteredGeometry) {
                    result.success = CookGeneratedClusterGeometry(*result.model, MakeClusterGuidValue(job.key),
                                                                  MakeProceduralClusteredGeometryCookSettings(),
                                                                  job.path, result.packed);
                    result.packedValid = result.success &&
                                         (!result.packed.geometryBytes.empty() || !result.packed.metadataBytes.empty());
                } else {
                    result.success = true;
                }
            }
        } catch (...) {
            result.model.reset();
            result.packed = {};
            result.packedValid = false;
            result.success = false;
        }
        try {
            std::scoped_lock lock(mutex_);
            results_.push_back(std::move(result));
        } catch (...) {
            resultQueueFailed_.store(true, std::memory_order_relaxed);
        }
    }

    std::mutex mutex_{};
    std::vector<ClusterWarmUpResult> results_{};
    std::atomic_bool resultQueueFailed_{false};
    TASKS::TaskExecutor executor_{1u};
};

std::unique_ptr<ClusterWarmUpWorker>& GetClusterWarmUpWorkerStorage() {
    static std::unique_ptr<ClusterWarmUpWorker> worker{};
    return worker;
}

ClusterWarmUpWorker& GetClusterWarmUpWorker() {
    auto& worker = GetClusterWarmUpWorkerStorage();
    if (!worker) {
        worker = std::make_unique<ClusterWarmUpWorker>();
    }
    return *worker;
}

bool CookClusteredGeometry(const ProceduralMeshSettings& settings, const ProceduralModelKey& key,
                           const std::filesystem::path& outputPath) {
    const ModelAsset* model = GetOrCreateModel(settings);
    RENDER3D::CLUSTER::ClusterGeometryPackedBytes packed{};
    if (model == nullptr ||
        !CookGeneratedClusterGeometry(*model, MakeClusterGuidValue(key), MakeProceduralClusteredGeometryCookSettings(),
                                      outputPath, packed)) {
        return false;
    }
    // 初回の描画がファイルを読まないよう、packed データをメモリへ登録する。
    if (!packed.geometryBytes.empty()) {
        RENDER3D::RegisterClusterGeometryPackedSource(outputPath.generic_string(), std::move(packed));
    }
    return true;
}
} // namespace

std::filesystem::path ResolveGeneratedClusterGeometryPath(const std::filesystem::path& projectRoot,
                                                          std::string_view category, std::string_view sourceId) {
    const std::string fileName =
        std::string(sourceId) + "-hcmesh" + std::to_string(ASSETS::GEOMETRY::kHcmeshVersion) + ".hcmesh";
    const std::filesystem::path relative =
        std::filesystem::path("Generated") / std::filesystem::path(category) / fileName;
    std::filesystem::path libraryRoot =
        projectRoot.empty() ? std::filesystem::path("Library") : projectRoot / "Library";
#if defined(HIKARI_SHIPPING)
    const std::filesystem::path packagedPath = (libraryRoot / relative).lexically_normal();
    std::error_code packagedError{};
    if (std::filesystem::is_regular_file(packagedPath, packagedError) && !packagedError) {
        return packagedPath;
    }
    const std::filesystem::path runtimeUserRoot = PLATFORM::GetHikariRuntimeUserRoot();
    if (!runtimeUserRoot.empty()) {
        libraryRoot = runtimeUserRoot / "Cache";
    }
#endif
    return (libraryRoot / relative).lexically_normal();
}

bool CookGeneratedClusterGeometry(const ModelAsset& model, std::string_view sourceId,
                                  const ASSETS::GEOMETRY::ClusteredGeometryCookSettings& settings,
                                  const std::filesystem::path& outputPath,
                                  RENDER3D::CLUSTER::ClusterGeometryPackedBytes& outPacked) {
    outPacked = {};
    RENDER3D::CLUSTER::ClusteredGeometryAsset clusteredGeometry{};
    RENDER3D::CLUSTER::ClusteredGeometryBuildReport report{};
    AssetGuid sourceGuid{};
    sourceGuid.value = std::string(sourceId);
    if (!ASSETS::GEOMETRY::CookClusteredGeometryFromModel(model, sourceGuid, settings, clusteredGeometry, report)) {
        HIKARI_LOG_WARN("[GeneratedClusterGeometry] cook failed: " + sourceGuid.value);
        return false;
    }
    std::string message{};
    if (!RENDER3D::CLUSTER::PackClusterGeometryForGpu(clusteredGeometry, {}, outPacked, &message)) {
        HIKARI_LOG_WARN("[GeneratedClusterGeometry] pack failed: " + sourceGuid.value + " " + message);
        outPacked = {};
    }
    if (!ASSETS::GEOMETRY::WriteHcmeshFile(outputPath, clusteredGeometry, message)) {
        HIKARI_LOG_WARN("[GeneratedClusterGeometry] write failed: " + message);
        return false;
    }
    HIKARI_LOG_INFO("[GeneratedClusterGeometry] cooked: " + outputPath.generic_string());
    return true;
}

const ModelAsset* GetOrCreateModel(const ProceduralMeshSettings& settings) {
    PumpClusteredGeometryWarmUps();
    const ProceduralModelKey key = MakeKey(settings);
    const auto found = gCache.find(key);
    if (found != gCache.end()) {
        ++gStats.cacheHitCount;
        return found->second.get();
    }
    ++gStats.cacheMissCount;
    auto model = BuildModel(key, true);
    const ModelAsset* raw = model.get();
    gCache.emplace(key, std::move(model));
    return raw;
}

std::string GetOrCreateClusteredGeometryPath(const ProceduralMeshSettings& settings,
                                             const std::filesystem::path& projectRoot) {
    const ProceduralModelKey key = MakeKey(settings);
    const std::filesystem::path path = ResolveClusterCachePath(key, projectRoot);
    const std::string normalizedPath = path.generic_string();
    const auto cached = gClusterPathCache.find(normalizedPath);
    if (cached != gClusterPathCache.end()) {
        return cached->second;
    }

    std::error_code existsError{};
    if (std::filesystem::exists(path, existsError) && !existsError) {
        gClusterPathCache.emplace(normalizedPath, normalizedPath);
        return normalizedPath;
    }
    if (!CookClusteredGeometry(settings, key, path)) {
        return {};
    }
    gClusterPathCache.emplace(normalizedPath, normalizedPath);
    return normalizedPath;
}

void RequestClusteredGeometryWarmUp(const ProceduralMeshSettings& settings, const std::filesystem::path& projectRoot) {
    PumpClusteredGeometryWarmUps();
    if (projectRoot.empty()) {
        return;
    }

    const ProceduralModelKey key = MakeKey(settings);
    const std::filesystem::path path = ResolveClusterCachePath(key, projectRoot);
    const std::string normalizedPath = path.generic_string();
    std::error_code existsError{};
    const bool pathExists = std::filesystem::exists(path, existsError) && !existsError;
    const bool modelReady = gCache.find(key) != gCache.end();
    if (modelReady && (pathExists || gClusterPathCache.find(normalizedPath) != gClusterPathCache.end())) {
        gClusterPathCache.emplace(normalizedPath, normalizedPath);
        return;
    }
    if (!gPendingClusterWarmUps.emplace(normalizedPath).second) {
        return;
    }

    if (!GetClusterWarmUpWorker().Enqueue(ClusterWarmUpJob{
            key,
            path,
            normalizedPath,
            gWarmUpGeneration,
            !pathExists,
        })) {
        gPendingClusterWarmUps.erase(normalizedPath);
    }
}

bool TryGetWarmedClusteredGeometry(const ProceduralMeshSettings& settings, const std::filesystem::path& projectRoot,
                                   const ModelAsset*& outModel, std::string& outPath) {
    outModel = nullptr;
    outPath.clear();
    PumpClusteredGeometryWarmUps();
    if (projectRoot.empty()) {
        return false;
    }

    const ProceduralModelKey key = MakeKey(settings);
    const auto model = gCache.find(key);
    if (model == gCache.end() || model->second == nullptr) {
        return false;
    }

    const std::filesystem::path path = ResolveClusterCachePath(key, projectRoot);
    const std::string normalizedPath = path.generic_string();
    const auto cachedPath = gClusterPathCache.find(normalizedPath);
    if (cachedPath == gClusterPathCache.end()) {
        std::error_code existsError{};
        if (!std::filesystem::exists(path, existsError) || existsError) {
            return false;
        }
        gClusterPathCache.emplace(normalizedPath, normalizedPath);
    }
    outModel = model->second.get();
    outPath = normalizedPath;
    return true;
}

void PumpClusteredGeometryWarmUps() {
    std::vector<ClusterWarmUpResult> results{};
    auto& worker = GetClusterWarmUpWorkerStorage();
    if (!worker) {
        return;
    }
    if (!worker->Drain(results)) {
        // A completion could not be queued. Release main-thread pending
        // admission so the request can be retried instead of wedging.
        gPendingClusterWarmUps.clear();
    }
    for (ClusterWarmUpResult& result : results) {
        gPendingClusterWarmUps.erase(result.normalizedPath);
        if (result.generation != gWarmUpGeneration) {
            continue;
        }
        if (!result.success || result.model == nullptr) {
            HIKARI_LOG_WARN("[ProceduralModelFactory] background clustered geometry warm-up failed: " +
                            result.normalizedPath);
            continue;
        }

        if (gCache.find(result.key) == gCache.end()) {
            RecordGeneratedModelStats(*result.model);
            gCache.emplace(result.key, std::move(result.model));
        }
        if (result.packedValid) {
            RENDER3D::RegisterClusterGeometryPackedSource(result.normalizedPath, std::move(result.packed));
        }
        gClusterPathCache[result.normalizedPath] = result.normalizedPath;
        HIKARI_LOG_INFO("[ProceduralModelFactory] background clustered geometry ready: " + result.normalizedPath);
    }
}

void WarmUpDefaultPrimitiveClusters(const std::filesystem::path& projectRoot) {
    if (projectRoot.empty()) {
        return;
    }
    const std::filesystem::path normalized = projectRoot.lexically_normal();
    if (gWarmUpProjectRoot != normalized) {
        gWarmUpProjectRoot = normalized;
        gWarmUpIndex = 0u;
    }
    if (gWarmUpIndex >= kDefaultWarmUpKinds.size()) {
        return;
    }

    ProceduralMeshSettings settings{};
    settings.kind = kDefaultWarmUpKinds[gWarmUpIndex];
    settings = SanitizeProceduralMeshSettings(settings);
    RequestClusteredGeometryWarmUp(settings, projectRoot);
    ++gWarmUpIndex;
}

void ClearCache() {
    // Finish and release the domain worker before invalidating caches so
    // no old generation can keep cooking or writing after Clear returns.
    GetClusterWarmUpWorkerStorage().reset();
    ++gWarmUpGeneration;
    gPendingClusterWarmUps.clear();
    gCache.clear();
    gClusterPathCache.clear();
    gStats = {};
    gWarmUpProjectRoot.clear();
    gWarmUpIndex = 0u;
}

const ProceduralModelDebugStats& GetDebugStats() { return gStats; }

} // namespace HIKARI::PROCEDURAL
