#include "resource_runtime.h"
#include "geometry_view.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>

#ifndef BOTOX_MAPGEO_OFFLINE
#include "../../features.h"
#include "../../../schema/schema.h"
#include "../../../../valve/functions/entity_system.h"
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace n_vp_mapgeo
{
namespace
{
std::string relative_path(std::string_view input)
{
    if (input.empty() || input.size() > 512) return {};
    std::string path(input);
    for (char& c : path)
    {
        if (c == '\\') c = '/';
        if (static_cast<unsigned char>(c) < 32 || c == ':' || c == '?') return {};
    }
    if (path.front() == '/' || path.back() == '/') return {};
    size_t begin = 0;
    while (begin < path.size())
    {
        const auto end = path.find('/', begin);
        const auto part = std::string_view(path).substr(begin, end == std::string::npos ? end : end - begin);
        if (part.empty() || part == "." || part == "..") return {};
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return path;
}

std::shared_ptr<const PreparedGeometry> decode(const std::vector<uint8_t>& bytes,
    std::string& error, const std::atomic_bool& cancel)
{
    auto geometry = std::make_shared<Geometry>();
    if (!DecodeResourceGeometry(bytes.data(), bytes.size(), *geometry, error, &cancel)) return {};
    if (cancel.load(std::memory_order_relaxed)) return {};
    auto result = prepare_geometry(std::move(geometry), &cancel);
    if (!result && error.empty() && !cancel.load()) error = "Could not prepare collision geometry.";
    return result;
}
}

std::vector<std::string> WorldResourcePaths(std::string_view levelName)
{
    auto path = relative_path(levelName);
    if (path.empty()) return {};
    if (path.starts_with("maps/")) path.erase(0, 5);
    constexpr std::string_view physics = "/world_physics.vmdl_c";
    if (path.ends_with(physics)) path.resize(path.size() - physics.size());
    else
        for (std::string_view extension : {".vmap_c", ".vmap", ".vpk", ".bsp_c", ".bsp"})
            if (path.ends_with(extension)) { path.resize(path.size() - extension.size()); break; }
    if (path.empty() || path.ends_with('/')) return {};
    std::vector<std::string> paths{"maps/" + path + "/world_physics.vmdl_c"};
    if (const auto slash = path.find_last_of('/'); slash != std::string::npos)
    {
        auto flat = "maps/" + path.substr(slash + 1) + "/world_physics.vmdl_c";
        if (flat != paths.front()) paths.push_back(std::move(flat));
    }
    return paths;
}

std::string ModelResourcePath(std::string_view modelName)
{
    auto path = relative_path(modelName);
    if (!path.starts_with("models/") && !path.starts_with("maps/")) return {};
    if (path.ends_with(".vmdl")) path += "_c";
    return path.ends_with(".vmdl_c") ? path : std::string{};
}

Vec3 TransformPoint(const std::array<float,12>& m, const Vec3& v)
{
    return {m[0]*v.x+m[1]*v.y+m[2]*v.z+m[3],
            m[4]*v.x+m[5]*v.y+m[6]*v.z+m[7],
            m[8]*v.x+m[9]*v.y+m[10]*v.z+m[11]};
}
bool InverseTransformPoint(const std::array<float,12>& m, const Vec3& point, Vec3& local)
{
    const float a=m[0],b=m[1],c=m[2],d=m[4],e=m[5],f=m[6],g=m[8],h=m[9],i=m[10];
    const float determinant = a*(e*i-f*h)-b*(d*i-f*g)+c*(d*h-e*g);
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) return false;
    const float x=point.x-m[3],y=point.y-m[7],z=point.z-m[11],inv=1.f/determinant;
    local = {((e*i-f*h)*x+(c*h-b*i)*y+(b*f-c*e)*z)*inv,
             ((f*g-d*i)*x+(a*i-c*g)*y+(c*d-a*f)*z)*inv,
             ((d*h-e*g)*x+(b*g-a*h)*y+(a*e-b*d)*z)*inv};
    return std::isfinite(local.x) && std::isfinite(local.y) && std::isfinite(local.z);
}

struct ResourceRuntime::Impl
{
    struct Task
    {
        uint64_t generation{};
        bool world{}, dependency{};
        std::string path;
        std::vector<uint8_t> bytes;
        std::shared_ptr<std::atomic_bool> cancel;
    };
    struct Result
    {
        uint64_t generation{};
        bool world{};
        std::string path, error;
        std::shared_ptr<const PreparedGeometry> prepared;
        std::vector<std::string> dependencies;
    };
    struct ModelRecord
    {
        bool attempted{}, failed{}, dependencyAttempted{};
        size_t bytes{};
        std::string dependency;
        std::shared_ptr<const PreparedGeometry> prepared;
    };
    ResourceIo io;
    ResourceDecoder decoder;
    bool defaultDecoder{};
    RuntimeLimits limits;
    std::atomic<std::shared_ptr<const ResourceSnapshot>> published{std::make_shared<ResourceSnapshot>()};
    ResourceSnapshot current;
    bool enabled{}, stopped{};
    std::string key;
    std::vector<std::string> worldPaths;
    size_t candidate{};
    ResourceIo::Handle file{};
    bool readingWorld{};
    bool readingDependency{};
    std::string readingPath, readingModel;
    size_t fileSize{};
    std::vector<uint8_t> bytes;
    std::shared_ptr<std::atomic_bool> cancellation = std::make_shared<std::atomic_bool>(false);
    std::unordered_map<std::string, ModelRecord> models;
    size_t modelCacheBytes{};
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping{}, busy{};
    std::optional<Task> pending;
    std::vector<Result> results;
    std::thread worker;

    Impl(ResourceIo reader, ResourceDecoder parser, RuntimeLimits bounds)
        : io(std::move(reader)), decoder(parser ? parser : decode), defaultDecoder(!parser), limits(bounds)
    {
        limits.bytesPerUpdate = std::clamp<size_t>(limits.bytesPerUpdate, 1, 1024*1024);
        limits.maxModels = std::min<size_t>(limits.maxModels, 64);
        limits.maxInstances = std::min<size_t>(limits.maxInstances, 512);
        worker = std::thread([this] { Run(); });
    }
    ~Impl() { Shutdown(); }
    void Publish()
    {
        current.modelsReady = current.modelsFailed = 0;
        for (auto& instance : current.instances)
        {
            const auto found = models.find(instance.resourcePath);
            instance.prepared = found == models.end() ? nullptr : found->second.prepared;
        }
        for (const auto& [path, model] : models)
        {
            if (model.prepared) ++current.modelsReady;
            else if (model.failed) ++current.modelsFailed;
        }
        published.store(std::make_shared<const ResourceSnapshot>(current));
    }
    void Close()
    {
        if (file) io.close(std::exchange(file, nullptr));
        bytes.clear(); fileSize = 0; readingPath.clear(); readingModel.clear();
    }
    void Run()
    {
        for (;;)
        {
            Task task;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return stopping || pending.has_value(); });
                if (stopping) return;
                task = std::move(*pending); pending.reset(); busy = true;
            }
            Result result{task.generation, task.world, task.path};
            try
            {
                if (!task.cancel->load()) result.prepared = decoder(task.bytes, result.error, *task.cancel);
                if (defaultDecoder && !task.world && !task.dependency && !result.prepared && !task.cancel->load())
                {
                    std::string dependencyError;
                    if (!FindPhysicsDependencies(task.bytes.data(), task.bytes.size(), result.dependencies, dependencyError, task.cancel.get()))
                        result.dependencies.clear();
                    if (result.dependencies.size() > 1)
                    {
                        // Do not silently draw only one of several physics bodies.
                        result.dependencies.clear();
                        result.error = "Model references several physics resources; instance skipped.";
                    }
                }
            }
            catch (const std::exception& e) { result.error = e.what(); }
            catch (...) { result.error = "Collision decoder failed."; }
            {
                std::lock_guard lock(mutex);
                busy = false;
                if (!stopping && !task.cancel->load() && results.size() < 2)
                    results.push_back(std::move(result));
            }
        }
    }
    void Reset(std::string map, bool active)
    {
        cancellation->store(true);
        cancellation = std::make_shared<std::atomic_bool>(false);
        Close(); models.clear(); modelCacheBytes = 0; candidate = 0;
        {
            std::lock_guard lock(mutex);
            pending.reset(); results.clear();
        }
        const auto next = current.generation + 1;
        current = {}; current.generation = next; current.map = std::move(map);
        current.status = active ? RuntimeStatus::Reading : RuntimeStatus::Disabled;
        if (active && worldPaths.empty()) current.status = RuntimeStatus::WaitingForMap;
        current.message = !active ? "Map visuals disabled." : worldPaths.empty()
            ? "Waiting for a supported map name." : "Reading mounted world collision.";
        Publish();
    }
    bool WorkerIdle()
    {
        std::lock_guard lock(mutex);
        return !busy && !pending;
    }
    void Poll()
    {
        std::vector<Result> completed;
        { std::lock_guard lock(mutex); completed.swap(results); }
        for (auto& result : completed)
        {
            if (result.generation != current.generation) continue;
            if (result.world)
            {
                current.prepared = std::move(result.prepared);
                current.status = current.prepared ? RuntimeStatus::Ready : RuntimeStatus::Failed;
                current.message = current.prepared ? "Mounted world collision ready." :
                    result.error.empty() ? "Resource contains no supported collision geometry." : std::move(result.error);
            }
            else if (auto found = models.find(result.path); found != models.end())
            {
                found->second.attempted = true;
                if (!result.prepared && result.dependencies.size() == 1)
                {
                    found->second.dependency = std::move(result.dependencies.front());
                    continue;
                }
                if (result.prepared && result.prepared->geometry)
                {
                    const auto& p = *result.prepared;
                    // Budget cache-owned geometry and derived arrays; old immutable
                    // snapshots may briefly retain a previous map while rendering.
                    const auto& g = *p.geometry;
                    size_t size = p.lines.capacity()*sizeof(Line)+p.nodes.capacity()*sizeof(Node)+
                        p.order.capacity()*sizeof(uint32_t)+g.vertices.capacity()*sizeof(Vec3)+
                        g.triangles.capacity()*sizeof(Triangle)+g.shapes.capacity()*sizeof(Shape)+
                        g.surfacePropertyHashes.capacity()*sizeof(uint32_t)+
                        g.attributes.capacity()*sizeof(CollisionAttribute);
                    for (const auto& attr : g.attributes)
                    {
                        size += attr.collisionGroup.capacity();
                        for (const auto* names : {&attr.interactAs,&attr.interactExclude,&attr.interactWith,&attr.detailLayers})
                        {
                            size += names->capacity()*sizeof(std::string);
                            for (const auto& name : *names) size += name.capacity();
                        }
                        size += (attr.interactAsHashes.capacity()+attr.interactExcludeHashes.capacity()+
                                 attr.interactWithHashes.capacity()+attr.detailLayerHashes.capacity())*sizeof(uint32_t);
                    }
                    if (size <= limits.maxModelCacheBytes-modelCacheBytes)
                    {
                        modelCacheBytes += size;
                        found->second.bytes = size;
                        found->second.prepared = std::move(result.prepared);
                    }
                }
                found->second.failed = !found->second.prepared;
            }
        }
    }
    bool Open(const std::string& path, bool world, const std::string& model = {})
    {
        if (!io.open || !io.size || !io.read || !io.close) return false;
        file = io.open(path);
        if (!file) return false;
        readingPath = path; readingWorld = world;
        readingModel = world ? std::string{} : model.empty() ? path : model;
        readingDependency = !model.empty() && model != path;
        fileSize = io.size(file);
        const auto maximum = world ? limits.maxWorldBytes : limits.maxModelBytes;
        if (!fileSize || fileSize > maximum)
        {
            Close();
            if (world) current.message = "Mounted collision resource is empty or exceeds the size limit.";
            return false;
        }
        bytes.clear();
        try { bytes.reserve(fileSize); }
        catch (...) { Close(); if (world) current.message = "Could not allocate the collision resource buffer."; return false; }
        if (world)
        {
            current.resourcePath = path; current.resourceBytes = fileSize;
            current.readBytes = 0;
        }
        return true;
    }
    void ReadChunk()
    {
        const size_t oldSize = bytes.size(), count = std::min(limits.bytesPerUpdate, fileSize-oldSize);
        bytes.resize(oldSize + count);
        const int read = io.read(file, bytes.data()+oldSize, count);
        if (read <= 0 || size_t(read) > count)
        {
            if (readingWorld)
            {
                current.status = RuntimeStatus::Failed;
                current.message = "Mounted collision resource read failed.";
            }
            else { models[readingModel].attempted = true; models[readingModel].failed = true; }
            Close(); return;
        }
        bytes.resize(oldSize + size_t(read));
        if (readingWorld) current.readBytes = bytes.size();
        if (bytes.size() != fileSize) return;
        Task task;
        task.generation = current.generation; task.world = readingWorld; task.dependency = readingDependency;
        task.path = readingWorld ? readingPath : readingModel;
        task.bytes = std::move(bytes); task.cancel = cancellation;
        const bool world = readingWorld;
        Close();
        if (world)
        {
            current.status = RuntimeStatus::Decoding;
            current.message = "Decoding world collision on the worker.";
        }
        {
            std::lock_guard lock(mutex);
            pending = std::move(task);
        }
        wake.notify_one();
    }
    void Update(std::string_view levelName, bool active)
    {
        if (stopped) return;
        const auto paths = WorldResourcePaths(levelName);
        const std::string map = paths.empty() ? std::string{} : paths.front();
        if (enabled != active || key != map)
        {
            enabled = active; key = map; worldPaths = paths;
            Reset(relative_path(levelName), active);
        }
        if (!enabled || worldPaths.empty()) return;
        Poll();
        if (!file && current.status == RuntimeStatus::Reading && WorkerIdle())
        {
            while (candidate < worldPaths.size())
                if (Open(worldPaths[candidate++], true)) break;
            if (!file)
            {
                current.status = RuntimeStatus::Unavailable;
                if (current.message == "Reading mounted world collision.")
                    current.message = "Mounted world_physics.vmdl_c was not found.";
            }
        }
        if (!file && current.status == RuntimeStatus::Ready && WorkerIdle())
        {
            for (auto& [path, model] : models)
            {
                if (!model.attempted)
                {
                    // Mark before I/O: missing or unsupported models are not reopened every frame.
                    model.attempted = true;
                    if (Open(path, false)) break;
                    model.failed = true;
                }
                else if (!model.prepared && !model.failed && !model.dependency.empty() && !model.dependencyAttempted)
                {
                    model.dependencyAttempted = true;
                    if (Open(model.dependency, false, path)) break;
                    model.failed = true;
                }
            }
        }
        if (file) ReadChunk();
        Publish();
    }
    void SetInstances(std::vector<ModelInstance> instances)
    {
        if (stopped || !enabled) return;
        current.instances.clear();
        current.instances.reserve(std::min(instances.size(), limits.maxInstances));
        for (auto& instance : instances)
        {
            if (current.instances.size() >= limits.maxInstances) break;
            instance.resourcePath = ModelResourcePath(instance.resourcePath);
            if (instance.resourcePath.empty() || !std::all_of(instance.transform.begin(), instance.transform.end(),
                [](float f) { return std::isfinite(f); })) continue;
            auto found = models.find(instance.resourcePath);
            if (found == models.end())
            {
                if (models.size() >= limits.maxModels) continue;
                found = models.emplace(instance.resourcePath, ModelRecord{}).first;
            }
            instance.prepared = found->second.prepared;
            current.instances.push_back(std::move(instance));
        }
        Publish();
    }
    void Shutdown()
    {
        if (stopped) return;
        stopped = true; cancellation->store(true); Close();
        {
            std::lock_guard lock(mutex);
            stopping = true; pending.reset(); results.clear();
        }
        wake.notify_all();
        if (worker.joinable()) worker.join();
        models.clear(); current = {}; Publish();
    }
};

ResourceRuntime::ResourceRuntime(ResourceIo io, ResourceDecoder decoder, RuntimeLimits limits)
    : impl_(std::make_unique<Impl>(std::move(io), std::move(decoder), limits)) {}
ResourceRuntime::~ResourceRuntime() = default;
void ResourceRuntime::Update(std::string_view map, bool enabled) { impl_->Update(map, enabled); }
void ResourceRuntime::SetInstances(std::vector<ModelInstance> instances) { impl_->SetInstances(std::move(instances)); }
std::shared_ptr<const ResourceSnapshot> ResourceRuntime::Snapshot() const { return impl_->published.load(); }
void ResourceRuntime::Shutdown() { impl_->Shutdown(); }

#ifndef BOTOX_MAPGEO_OFFLINE
namespace
{
constexpr int ENT_ENTRY_MASK = 0x7fff;

// CFileSystem_Stdio ( filesystem_stdio.dll VFileSystem017 ): [11] Read -> ReadEx, [13] Open -> OpenEx, [14] Close,
// [18] Size( FileHandle_t ) ( [17] is Size( const char* ): msvc reverses the overload pair )
void* file_system()
{
    static void* fs = [] () -> void* {
        using create_t = void*(__fastcall*)(const char*, int*);
        const HMODULE module = GetModuleHandleA("filesystem_stdio.dll");
        const auto create = module ? reinterpret_cast<create_t>(GetProcAddress(module, "CreateInterface")) : nullptr;
        void* out = create ? create("VFileSystem017", nullptr) : nullptr;
        if (out) { MESSAGE_INFO("[vp_mapgeo] VFileSystem017 %p", out); }
        else { MESSAGE_ERROR("[vp_mapgeo] VFileSystem017 not found, map geometry off"); }
        return out;
    }();
    return fs;
}
template<class T> T fs_slot(size_t index) { return reinterpret_cast<T>((*static_cast<void***>(file_system()))[index]); }

ResourceRuntime& runtime()
{
    static ResourceRuntime state({
        [](const std::string& path) -> void* {
            auto* fs = file_system();
            return fs ? fs_slot<void*(__fastcall*)(void*, const char*, const char*, const char*)>(13)(fs, path.c_str(), "rb", nullptr) : nullptr;
        },
        [](void* file) -> size_t { return fs_slot<unsigned int(__fastcall*)(void*, void*)>(18)(file_system(), file); },
        [](void* file, void* buffer, size_t count) { return fs_slot<int(__fastcall*)(void*, void*, int, void*)>(11)(file_system(), buffer, int(count), file); },
        [](void* file) { fs_slot<void(__fastcall*)(void*, void*)>(14)(file_system(), file); }
    });
    return state;
}

bool copy(const void* from, void* to, size_t size)
{
    __try { std::memcpy(to, from, size); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// game thread only ( schema lookups cached unguarded )
uint32_t offset(const char* type, const char* name)
{
    static std::unordered_map<std::string, uint32_t> cache;
    const std::string key = std::string(type) + "::" + name;
    auto it = cache.find(key);
    if (it == cache.end())
    {
        it = cache.emplace(key, SchemaManager::FindOffsetIn(type, name)).first;
        if (!it->second) { MESSAGE_ERROR("[vp_mapgeo] schema %s missing", key.c_str()); }
    }
    return it->second;
}
template<class T> std::optional<T> field(const void* p, const char* type, const char* name)
{
    const auto at = offset(type, name);
    T value{};
    if (!p || !at || !copy(static_cast<const char*>(p) + at, &value, sizeof(T))) return std::nullopt;
    return value;
}
C_BaseEntity* entity_at(int index)
{
    __try { return EntitySystem::GetEntityByIndex(index); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
C_BaseEntity* entity_by_handle(uint32_t handle)
{
    __try { return EntitySystem::GetEntityByHandle(C_BaseHandle(handle)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
// identity +0x10 = handle ( same read as movement\fireman\geometry.cpp raw_identity )
void* identity_of(C_BaseEntity* entity, uint32_t* handle)
{
    const auto identity = field<void*>(entity, "CEntityInstance", "m_pEntity");
    if (!identity || !*identity || !copy(static_cast<char*>(*identity) + 0x10, handle, sizeof(*handle)) || *handle == 0xffffffffu) return nullptr;
    return *identity;
}
bool valid(C_BaseEntity* entity, uint32_t handle)
{
    uint32_t current{};
    return entity && identity_of(entity, &current) && current == handle && entity_by_handle(handle) == entity;
}

std::string native_string(const char* value)
{
    if (!value) return {};
    std::string output;
    for (size_t i=0; i<512; ++i)
    {
        char c{};
        if (!copy(value+i, &c, 1)) return {};
        if (!c) return output;
        output.push_back(c);
    }
    return {};
}
bool dynamic_model_class(std::string_view name)
{
    // Static props are already baked into world physics. Restrict extra instances
    // to known moving/model entity names to avoid drawing baked geometry twice.
    return name == "prop_dynamic" || name == "prop_dynamic_override" || name == "prop_physics" ||
        name == "prop_physics_multiplayer" || name == "prop_door_rotating" || name == "func_door" ||
        name == "func_door_rotating" || name == "func_movelinear" || name == "func_rotating";
}
std::optional<ModelInstance> model_instance(C_BaseEntity* entity, uint32_t handle)
{
    if (!valid(entity, handle)) return {};
    uint32_t unused{};
    const auto identity = identity_of(entity, &unused);
    const auto designer = field<const char*>(identity, "CEntityIdentity", "m_designerName");
    const auto name = designer ? native_string(*designer) : std::string{};
    if (!dynamic_model_class(name)) return {};
    const auto scene = field<char*>(entity, "C_BaseEntity", "m_pGameSceneNode");
    if (!scene || !*scene || field<bool>(*scene, "CGameSceneNode", "m_bDormant").value_or(true)) return {};
    const auto collisionOffset = offset("C_BaseModelEntity", "m_Collision");
    auto* collision = collisionOffset ? reinterpret_cast<char*>(entity)+collisionOffset : nullptr;
    const auto solid = field<uint8_t>(collision, "CCollisionProperty", "m_nSolidType");
    const auto solidFlags = field<uint16_t>(collision, "CCollisionProperty", "m_usSolidFlags");
    if (!solid || !*solid || !solidFlags || (*solidFlags & 4)) return {};
    const auto stateOffset = offset("CSkeletonInstance", "m_modelState");
    if (!stateOffset) return {};
    const auto model = field<const char*>(*scene+stateOffset, "CModelState", "m_ModelName");
    const auto path = model ? ModelResourcePath(native_string(*model)) : std::string{};
    const auto origin = field<Vec3>(*scene, "CGameSceneNode", "m_vecAbsOrigin");
    const auto angles = field<std::array<float,3>>(*scene, "CGameSceneNode", "m_angAbsRotation");
    const auto scale = field<float>(*scene, "CGameSceneNode", "m_flAbsScale");
    if (path.empty() || !origin || !angles || !scale || !std::isfinite(*scale) || *scale <= 0 || *scale > 64) return {};
    for (float v : *angles) if (!std::isfinite(v)) return {};
    if (!std::isfinite(origin->x) || !std::isfinite(origin->y) || !std::isfinite(origin->z)) return {};
    constexpr float radians = 3.14159265358979323846f/180.f;
    const float sp=std::sin((*angles)[0]*radians),cp=std::cos((*angles)[0]*radians);
    const float sy=std::sin((*angles)[1]*radians),cy=std::cos((*angles)[1]*radians);
    const float sr=std::sin((*angles)[2]*radians),cr=std::cos((*angles)[2]*radians),s=*scale;
    ModelInstance instance;
    instance.handle=handle; instance.className=name; instance.resourcePath=path;
    // Source AngleMatrix: columns are forward, left, and up, with absolute scale.
    instance.transform={cp*cy*s,(sp*sr*cy-cr*sy)*s,(sp*cr*cy+sr*sy)*s,origin->x,
        cp*sy*s,(sp*sr*sy+cr*cy)*s,(sp*cr*sy-sr*cy)*s,origin->y,
        -sp*s,sr*cp*s,cr*cp*s,origin->z};
    return instance;
}

struct InstanceCollector
{
    std::string map;
    std::vector<uint32_t> handles;
    int cursor{};
    std::chrono::steady_clock::time_point next{};
    void Update(std::string_view level, bool enabled)
    {
        if (!enabled || map != level)
        {
            map=level; handles.clear(); cursor=0; next={};
            if (!enabled) return;
        }
        if (!EntitySystem::pEntitySystem) return;
        const auto now=std::chrono::steady_clock::now();
        if (now < next) return;
        next=now+std::chrono::milliseconds(100);
        const int highest=EntitySystem::GetHighestEntityIndex();
        if (highest < 0 || highest > ENT_ENTRY_MASK) return;
        // Bound discovery to 256 entity slots per sampling pass. Known moving
        // entities refresh their transforms each pass, including serial validation.
        for (int n=0; n<256 && cursor<=highest; ++n,++cursor)
        {
            auto* entity=entity_at(cursor);
            uint32_t handle{};
            if (!entity || !identity_of(entity, &handle)) continue;
            if (!model_instance(entity,handle)) continue;
            if (handles.size()<256 && std::find(handles.begin(),handles.end(),handle)==handles.end()) handles.push_back(handle);
        }
        if (cursor>highest) cursor=0;
        std::vector<ModelInstance> instances;
        std::erase_if(handles,[&](uint32_t handle) {
            auto instance=model_instance(entity_at(int(handle&ENT_ENTRY_MASK)),handle);
            if (!instance) return true;
            instances.push_back(std::move(*instance)); return false;
        });
        runtime().SetInstances(std::move(instances));
    }
};
InstanceCollector collector;
// paint ( game thread ) vs shutdown ( unload thread ): never both inside the runtime
std::mutex runtime_mutex;
}
void UpdateResourceRuntime(std::string_view levelName, bool enabled,bool includeModels)
{
    std::lock_guard lock(runtime_mutex);
    if (enabled && !file_system()) enabled = false;
    runtime().Update(levelName,enabled);
    collector.Update(levelName,enabled && includeModels && !WorldResourcePaths(levelName).empty());
}
std::shared_ptr<const ResourceSnapshot> ResourceSnapshotNow() { return runtime().Snapshot(); }
void ShutdownResourceRuntime() { std::lock_guard lock(runtime_mutex); collector.Update({},false); runtime().Shutdown(); }
#endif
}
