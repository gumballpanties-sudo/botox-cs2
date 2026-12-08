#pragma once

#include "resource_geometry.h"
#include <array>
#include <functional>
#include <memory>
#include <string_view>

/* Mori CMapVisuals resource_runtime 1:1: world_physics.vmdl_c read in chunks on the game thread, decode + prepare on one worker */
namespace n_vp_mapgeo
{
struct PreparedGeometry;
enum class RuntimeStatus { Disabled, WaitingForMap, Reading, Decoding, Ready, Unavailable, Failed };

// Row-major affine model-to-world transform. Native pointers never enter a snapshot.
struct ModelInstance
{
    uint32_t handle{};
    std::string className, resourcePath;
    std::array<float, 12> transform{1,0,0,0, 0,1,0,0, 0,0,1,0};
    std::shared_ptr<const PreparedGeometry> prepared;
};

struct ResourceSnapshot
{
    RuntimeStatus status{RuntimeStatus::Disabled};
    uint64_t generation{};
    std::string map, resourcePath, message;
    size_t readBytes{}, resourceBytes{};
    std::shared_ptr<const PreparedGeometry> prepared;
    std::vector<ModelInstance> instances;
    size_t modelsReady{}, modelsFailed{};
};

std::vector<std::string> WorldResourcePaths(std::string_view levelName);
std::string ModelResourcePath(std::string_view modelName);
Vec3 TransformPoint(const std::array<float,12>& transform, const Vec3& point);
bool InverseTransformPoint(const std::array<float,12>& transform, const Vec3& point, Vec3& local);

// Injectable I/O keeps engine calls on the thread which calls Update/Shutdown.
struct ResourceIo
{
    using Handle = void*;
    std::function<Handle(const std::string&)> open;
    std::function<size_t(Handle)> size;
    std::function<int(Handle, void*, size_t)> read;
    std::function<void(Handle)> close;
};
struct RuntimeLimits
{
    size_t bytesPerUpdate{256 * 1024};
    size_t maxWorldBytes{256 * 1024 * 1024};
    size_t maxModelBytes{64 * 1024 * 1024};
    size_t maxModelCacheBytes{128 * 1024 * 1024};
    size_t maxModels{32}, maxInstances{256};
};
using ResourceDecoder = std::function<std::shared_ptr<const PreparedGeometry>(
    const std::vector<uint8_t>&, std::string&, const std::atomic_bool&)>;

class ResourceRuntime
{
public:
    explicit ResourceRuntime(ResourceIo io, ResourceDecoder decoder = {}, RuntimeLimits limits = {});
    ~ResourceRuntime();
    ResourceRuntime(const ResourceRuntime&) = delete;
    ResourceRuntime& operator=(const ResourceRuntime&) = delete;
    void Update(std::string_view levelName, bool enabled);
    void SetInstances(std::vector<ModelInstance> instances);
    std::shared_ptr<const ResourceSnapshot> Snapshot() const;
    void Shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// game thread ( paint ), outside command simulation. Shutdown joins the worker: unload thread, before the dll goes away
void UpdateResourceRuntime(std::string_view levelName, bool enabled, bool includeModels = true);
std::shared_ptr<const ResourceSnapshot> ResourceSnapshotNow();
void ShutdownResourceRuntime();
}
