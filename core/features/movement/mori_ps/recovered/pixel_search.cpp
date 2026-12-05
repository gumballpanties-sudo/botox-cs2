#include "pixel_search.h"
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>

extern "C" void __chkstk();
extern "C" void __security_check_cookie(std::uintptr_t);
extern "C" std::uintptr_t __security_cookie;
extern "C" EXCEPTION_DISPOSITION __GSHandlerCheck(EXCEPTION_RECORD *,void *,CONTEXT *,void *);
namespace mori::movement::pixelsurf::recovered
{
namespace
{
struct ImageRange {std::uint32_t rva,size,offset,kind;};
enum class ImportKind {cookie_check,stack_probe,gs_handler,operator_new,free,destroy_array,copy_array,
    invalid_parameter,throw_length_error,throw_bad_array_length,qpc,qpf,remainderf,atan2f,sqrtf,ceilf,
    cosf,acosf,sqrt,sinf,floorf,modff,fminf,fmodf,fmaxf,tanf,nearbyintf,memmove,memset,nextafterf};
struct ImageImport {std::uint32_t rva;ImportKind kind;};
struct ImagePatch {std::uint32_t rva;unsigned char header;};
struct ImageRelocation {std::uint32_t rva,target;};
#include "generated/pixel_bytes.inc"
#include "generated/pixel_metadata.inc"
constexpr unsigned image_size=0x1cd1000;
constexpr unsigned native_error=0xe04d5058;
[[noreturn]] void abort_search()
{RaiseException(native_error,0,0,nullptr);std::abort();}
struct Heap
{
    std::unordered_set<void *> blocks;
    std::size_t bytes{};
    std::uint64_t allocations{},frees{},peak{};
    void *allocate(std::size_t size)
    {
        if(size>64u*1024*1024||bytes>64u*1024*1024-size||blocks.size()>=65536)abort_search();
        auto *p=HeapAlloc(GetProcessHeap(),0,std::max<std::size_t>(size,1));
        if(!p)abort_search();
        try {blocks.insert(p);}catch(...){HeapFree(GetProcessHeap(),0,p);abort_search();}
        bytes+=HeapSize(GetProcessHeap(),0,p);
        ++allocations;peak=std::max(peak,std::uint64_t(bytes));
        return p;
    }
    void release(void *p)
    {
        if(!p)return;
        if(!blocks.erase(p))abort_search();
        bytes-=HeapSize(GetProcessHeap(),0,p);
        HeapFree(GetProcessHeap(),0,p);
        ++frees;
    }
    void clear() noexcept
    {for(auto *p:blocks)HeapFree(GetProcessHeap(),0,p);blocks.clear();bytes=0;}
    ~Heap(){clear();}
};
Heap *active_heap{};
void *allocate(std::size_t n){if(!active_heap)abort_search();return active_heap->allocate(n);}
void release(void *p){if(!active_heap)abort_search();active_heap->release(p);}
void destroy_array(char *p,std::size_t size,std::size_t count,void (*destroy)(void *))
{p+=size*count;while(count--){p-=size;destroy(p);}}
void copy_array(char *out,const char *in,std::size_t size,std::size_t count,void (*copy)(void *,const void *))
{for(std::size_t i=0;i<count;++i){copy(out,in);out+=size;in+=size;}}
long long counter(){LARGE_INTEGER q;QueryPerformanceCounter(&q);return q.QuadPart;}
long long frequency(){LARGE_INTEGER q;QueryPerformanceFrequency(&q);return q.QuadPart;}
float fsqrt(float x){return std::sqrt(x);}double dsqrt(double x){return std::sqrt(x);}
float fcos(float x){return std::cos(x);}float fsin(float x){return std::sin(x);}
float ftan(float x){return std::tan(x);}float facos(float x){return std::acos(x);}
float fceil(float x){return std::ceil(x);}float ffloor(float x){return std::floor(x);}
float fnear(float x){return std::nearbyint(x);}float fmod(float x,float y){return std::fmod(x,y);}
float frem(float x,float y){return std::remainder(x,y);}float fatan(float y,float x){return std::atan2(y,x);}
float fmin(float x,float y){return std::fmin(x,y);}float fmax(float x,float y){return std::fmax(x,y);}
float fmodf(float x,float *whole){return std::modf(x,whole);}
float fnext(float x,float y){return std::nextafter(x,y);}
void *move_bytes(void *to,const void *from,std::size_t size){return std::memmove(to,from,size);}
void *set_bytes(void *to,int value,std::size_t size){return std::memset(to,value,size);}
void *address(ImportKind k)
{
#define BIND(name,fn) case ImportKind::name:return reinterpret_cast<void *>(&fn)
    switch(k)
    {
    BIND(cookie_check,__security_check_cookie);BIND(stack_probe,__chkstk);BIND(gs_handler,__GSHandlerCheck);
    BIND(operator_new,allocate);BIND(free,release);BIND(destroy_array,destroy_array);BIND(copy_array,copy_array);
    BIND(invalid_parameter,abort_search);BIND(throw_length_error,abort_search);BIND(throw_bad_array_length,abort_search);
    BIND(qpc,counter);BIND(qpf,frequency);BIND(sqrtf,fsqrt);BIND(sqrt,dsqrt);BIND(cosf,fcos);BIND(sinf,fsin);
    BIND(tanf,ftan);BIND(acosf,facos);BIND(ceilf,fceil);BIND(floorf,ffloor);BIND(nearbyintf,fnear);
    BIND(fmodf,fmod);BIND(remainderf,frem);BIND(atan2f,fatan);BIND(fminf,fmin);BIND(fmaxf,fmax);
    BIND(modff,fmodf);BIND(memmove,move_bytes);BIND(memset,set_bytes);
    BIND(nextafterf,fnext);
    }
#undef BIND
    return nullptr;
}
bool guarded(void *entry,void (*invoke)(void *,void *),void *user,unsigned &exception)
{__try{invoke(entry,user);return true;}__except(EXCEPTION_EXECUTE_HANDLER){exception=GetExceptionCode();return false;}}
}
struct PixelSearch::Impl
{
    std::byte *base{};
    Heap heap;
    bool registered{};
    bool initialized{};
    bool source{};
    std::string failure;
    PixelCache cache_default;
    std::array<RUNTIME_FUNCTION,std::size(pixel_unwind)> unwind{};
    ~Impl(){if(registered)RtlDeleteFunctionTable(unwind.data());if(base)VirtualFree(base,0,MEM_RELEASE);}
    bool fail(const char *s){failure=s;return false;}
};
PixelSearch::PixelSearch():impl_(std::make_unique<Impl>()){}
PixelSearch::~PixelSearch()=default;
bool PixelSearch::initialize()
{
    if(impl_->initialized)return true;
    impl_=std::make_unique<Impl>();auto &s=*impl_;
    s.source=false;
    int cpu[4];__cpuid(cpu,1);
    if((static_cast<unsigned>(cpu[2])&0x18000000u)!=0x18000000u||(_xgetbv(0)&6)!=6)return s.fail("Pixelsurf requires AVX state");
    __cpuidex(cpu,7,0);if(!(cpu[1]&0x20))return s.fail("Pixelsurf requires AVX2");
    s.base=static_cast<std::byte *>(VirtualAlloc(nullptr,image_size,MEM_RESERVE,PAGE_NOACCESS));
    if(!s.base)return s.fail("Cannot reserve Pixelsurf component");
    for(const auto &r:pixel_ranges)
    {
        if(!VirtualAlloc(s.base+r.rva,r.size,MEM_COMMIT,PAGE_READWRITE))return s.fail("Cannot map Pixelsurf range");
        std::memcpy(s.base+r.rva,pixel_bytes+r.offset,r.size);
    }
    for(const auto &r:pixel_relocations)
    {const auto target=s.base+r.target;std::memcpy(s.base+r.rva,&target,8);}
    // Neighboring vtables/CRT records share original constant pages but are
    // outside the closed search graph. Make accidental use trap in our image.
    const auto unused=s.base+0x1cd0010;
    s.base[0x1cd0010]=std::byte{0x0f};s.base[0x1cd0011]=std::byte{0x0b};
    for(auto slot:pixel_unbound_pointers)std::memcpy(s.base+slot,&unused,8);
    for(const auto &i:pixel_imports)
    {
        const auto target=address(i.kind);if(!target)return s.fail("Unbound Pixelsurf runtime import");
        constexpr unsigned char jump[]{0xff,0x25,0x02,0,0,0,0x0f,0x0b};
        std::memcpy(s.base+i.rva,jump,8);std::memcpy(s.base+i.rva+8,&target,8);
    }
    std::memcpy(s.base+0x1ccf180,&__security_cookie,8);
    for(const auto &p:pixel_patches)s.base[p.rva]=static_cast<std::byte>(p.header);
    for(const auto &r:pixel_ranges)
    {DWORD old;if(!VirtualProtect(s.base+r.rva,r.size,r.kind==1?PAGE_EXECUTE_READ:PAGE_READONLY,&old))return s.fail("Cannot seal Pixelsurf component");}
    std::copy(std::begin(pixel_unwind),std::end(pixel_unwind),s.unwind.begin());
    if(!RtlAddFunctionTable(s.unwind.data(),static_cast<DWORD>(s.unwind.size()),reinterpret_cast<DWORD64>(s.base)))return s.fail("Cannot register Pixelsurf unwind");
    FlushInstructionCache(GetCurrentProcess(),s.base,image_size);s.registered=true;s.failure.clear();
    // Use the actual controller constructor for all nonzero cache defaults.
    // Result and continuation cache share some fields, but are distinct formats.
    auto scratch=std::make_unique<ValueBlock<0x4b390>>();
    if(!entry(0xd34260,[](void *fn,void *p){reinterpret_cast<void *(*)(void *)>(fn)(p);},scratch.get()))return false;
    std::memcpy(s.cache_default.bytes.data(),scratch->bytes.data()+0x4abb0,sizeof(PixelCache));
    s.initialized=true;
    return true;
}
bool PixelSearch::entry(std::uint32_t rva,void (*invoke)(void *,void *),void *user)
{
    auto &s=*impl_;if(!s.registered||!invoke||rva>=image_size)return false;
    auto *previous=active_heap;active_heap=&s.heap;unsigned exception{};
    const bool ok=guarded(s.base+rva,invoke,user,exception);active_heap=previous;
    if(!ok){s.heap.clear();s.failure="Pixelsurf component fault "+std::to_string(exception);}
    return ok;
}
bool PixelSearch::continue_search(TraceContext &trace,const ModelRules &rules,const ModelState &state,
    const CommandFrame &command,const PixelOptions &options,int sequence,PixelCache &cache,
    PixelResult &result,PixelStats &stats,unsigned limit,double milliseconds,float radius)
{
    if(!initialize())return false;
    stats={};PixelBudget budget;
    const auto now=counter(),hz=frequency();
    const auto ns=(now/hz)*1000000000ll+(now%hz)*1000000000ll/hz;
    budget.write<long long>(0,ns);budget.write<unsigned>(0x40,limit);budget.write<double>(0x48,milliseconds);
    budget.write<PixelStats *>(0x50,&stats);
    PixelContext context;context.user=trace.user;context.trace=trace.trace;context.sincos=trace.sincos;
    context.surface_friction=trace.surface_friction;context.rules=rules;context.budget=&budget;
    context.hull_radius=radius;
    struct Call {PixelResult *out;PixelContext *ctx;const ModelState *state;const CommandFrame *cmd;PixelCache *cache;int sequence;const PixelOptions *options;PixelBudget *budget;}
        call{&result,&context,&state,&command,&cache,sequence,&options,&budget};
    const bool ok=entry(0xd2d330,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCache *,int,const PixelOptions *,PixelBudget *)>(fn)
            (c.out,c.ctx,c.state,c.cmd,c.cache,c.sequence,c.options,c.budget);},&call);
    trace.failed=context.failed;trace.trace_count+=context.trace_count;trace.surface_friction=context.surface_friction;
    return ok&&!trace.failed;
}
bool PixelSearch::search(TraceContext &trace,const ModelRules &rules,const ModelState &state,
    const CommandFrame &command,const PixelOptions &options,int sequence,PixelSurfaces &surfaces,
    PixelResult &result,PixelStats &stats,unsigned limit,double milliseconds,float radius,TraceContext *surface_trace)
{
    if(!initialize())return false;
    stats={};PixelBudget budget;
    const auto now=counter(),hz=frequency();
    budget.write<long long>(0,(now/hz)*1000000000ll+(now%hz)*1000000000ll/hz);
    budget.write<unsigned>(0x40,limit);budget.write<double>(0x48,milliseconds);budget.write<PixelStats *>(0x50,&stats);
    PixelContext context;context.user=trace.user;context.trace=trace.trace;context.sincos=trace.sincos;
    context.surface_friction=trace.surface_friction;context.rules=rules;context.budget=&budget;
    context.hull_radius=radius;
    if(!surface_trace)surface_trace=&trace;
    PixelCandidates candidates;
    struct Call {PixelContext *ctx;const ModelState *state;const CommandFrame *cmd;const PixelOptions *options;
        PixelSurfaces *surfaces;PixelCandidates *candidates;PixelResult *result;TraceContext *trace;
        int sequence;PixelBudget *budget;}
        call{&context,&state,&command,&options,&surfaces,&candidates,&result,surface_trace,sequence,&budget};
    if(!entry(0xd17fc0,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void (*)(PixelSurfaces *,const ModelState *,const ModelRules *,TraceContext *,float,float,const PixelOptions *,int,PixelBudget *)>(fn)
            (c.surfaces,c.state,&c.ctx->rules,c.trace,c.ctx->hull_radius,c.cmd->yaw,c.options,c.sequence,c.budget);},&call))return false;
    if(!entry(0xd20c00,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void (*)(PixelCandidates *,PixelSurfaces *,const ModelState *,const ModelRules *,float,int)>(fn)
            (c.candidates,c.surfaces,c.state,&c.ctx->rules,c.ctx->hull_radius,std::max(12,c.options->read<int>(8)));},&call))return false;
    const bool ok=entry(0xd30530,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCandidates *,PixelSurfaces *,const PixelOptions *,PixelBudget *)>(fn)
            (c.result,c.ctx,c.state,c.cmd,c.candidates,c.surfaces,c.options,c.budget);},&call);
    trace.failed|=context.failed;trace.trace_count+=context.trace_count;trace.surface_friction=context.surface_friction;
    return ok&&!trace.failed;
}
void PixelSearch::reset() noexcept {impl_->heap.clear();impl_->failure.clear();}
void PixelSearch::clear(PixelCache &cache) noexcept
{
    if(impl_->registered&&cache.read<void *>(0x298))
        entry(0xd2c600,[](void *fn,void *p){reinterpret_cast<void (*)(void *)>(fn)(static_cast<PixelCache *>(p)->bytes.data()+0x298);},&cache);
    cache=impl_->cache_default;
}
bool PixelSearch::retain(PixelCache &cache,const PixelResult &result,int sequence,int tick,bool continuing)
{
    if(!result.read<std::uint8_t>(0xfe4)||sequence<0||tick<1)return false;
    if(!continuing)clear(cache);
    // D27970's selected-result adapter (D2A51D..D2A6D8). D2B7A0 is a cache
    // move assignment, not a result-to-cache conversion. In particular, the
    // feedback clock is a native tick while the plan clock is a command index.
    std::memcpy(cache.bytes.data(),result.bytes.data(),0x98);
    std::memcpy(cache.bytes.data()+0x200,result.bytes.data()+0xb8,12);
    std::memcpy(cache.bytes.data()+0x20c,result.bytes.data()+0x1e8,12);
    cache.write<int>(0x234,result.read<std::uint8_t>(0x310)?sequence+1:-1);
    cache.write<std::uint8_t>(0x28f,1);
    // D2D330 advances its existing cache itself. D27970 only replaces the
    // common result fields in that case, preserving contact confirmation and
    // the original plan's command clock and trajectory.
    if(continuing)return true;
    cache.write<int>(0x218,sequence);
    cache.write<int>(0x21c,result.read<int>(0xb0)+sequence);
    cache.write<int>(0x220,result.read<int>(0xb4)+sequence);
    cache.write<int>(0x224,cache.read<int>(0x220)+8);
    cache.write<int>(0x228,-1);
    cache.write<int>(0x238,tick-1);
    cache.write<std::uint8_t>(0x28e,result.read<std::uint8_t>(0));
    cache.write<int>(0x2b0,result.read<int>(0x1000));
    cache.write<int>(0x2b4,sequence);
    cache.write<int>(0x2bc,result.read<int>(0x1004));
    cache.write<int>(0x2c0,result.read<int>(0x1008));
    cache.write<int>(0x2c4,result.read<int>(0x100c));
    struct Call {PixelCache *cache;const PixelResult *result;} call{&cache,&result};
    return entry(0xd34090,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        const auto first=c.result->read<std::uintptr_t>(0xfe8),last=c.result->read<std::uintptr_t>(0xff0);
        if(last<first||(last-first)%0xc0)abort_search();
        reinterpret_cast<void (*)(void *,const void *,std::size_t)>(fn)(c.cache->bytes.data()+0x298,reinterpret_cast<const void *>(first),(last-first)/0xc0);},&call);
}
bool PixelSearch::copy_cache(const PixelCache &source,PixelCache &destination)
{
    // D2BAB0 is the native copy constructor, including the owned +298 vector.
    // Calling it over an existing vector would leak it. Never shallow-clone a
    // cache which a speculative D2D330 invocation may overwrite/reallocate.
    if(destination.read<std::uintptr_t>(0x298)||destination.read<std::uintptr_t>(0x2a0)||destination.read<std::uintptr_t>(0x2a8))return false;
    struct Call {const PixelCache *source;PixelCache *destination;} call{&source,&destination};
    return entry(0xd2bab0,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void *(*)(PixelCache *,const PixelCache *)>(fn)(c.destination,c.source);},&call);
}
bool PixelSearch::hull_radius(const NativeSnapshot &native,const ModelRules &rules,float &radius)
{
    struct Call {const NativeSnapshot *native;const ModelRules *rules;ValueBlock<0x3c> out;} call{&native,&rules};
    if(!entry(0xbcf1d0,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void *(*)(void *,const NativeSnapshot *,const ModelRules *)>(fn)(&c.out,c.native,c.rules);},&call))return false;
    radius=call.out.read<float>(0x18);return std::isfinite(radius)&&radius>0;
}
bool PixelSearch::observe(PixelCache &cache,const ValueBlock<0x3c> &record,const void *surface,float gravity,float radius)
{
    struct Call {PixelCache *cache;const void *record,*surface;float gravity,radius;} call{&cache,&record,surface,gravity,radius};
    return entry(0xd21210,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void (*)(PixelCache *,const void *,const void *,float,float)>(fn)(c.cache,c.record,c.surface,c.gravity,c.radius);},&call);
}
bool PixelSearch::release(PixelResult &result)
{
    // The result trajectory is at FE8. The cache's 298 vector is a DIFFERENT
    // format; result[298] is copied simulation data and must never be freed.
    struct Call {PixelResult *result;} call{&result};
    const bool ok=entry(0xd2c600,[](void *fn,void *p){auto &r=*static_cast<Call *>(p)->result;
        auto destroy=reinterpret_cast<void (*)(void *)>(fn);
        destroy(r.bytes.data()+0xfe8);},&call);
    result={};return ok;
}
bool PixelSearch::plan(TraceContext &trace,TraceContext &surface_trace,const ModelRules &rules,
    const ModelState &state,const CommandFrame &command,const PixelOptions &options,int sequence,
    float radius,PixelCache &cache,PixelSurfaces &surfaces,PixelResult &result,PixelStats &stats,
    bool &continued,unsigned limit,double milliseconds,PixelRetry *retry,PlanProfile *profile)
{
    if(!initialize())return false;
    continued=false;stats={};PixelBudget budget;
    PlanProfile ignored;auto &metrics=profile?*profile:ignored;const bool profiling=metrics.enabled;const auto replay_ms=metrics.replay_check_ms;metrics={};metrics.enabled=profiling;metrics.replay_check_ms=replay_ms;
    const auto allocations=impl_->heap.allocations,frees=impl_->heap.frees;impl_->heap.peak=impl_->heap.bytes;
    if(retry)retry->skipped=false;
    const auto now=counter(),hz=frequency();
    budget.write<long long>(0,(now/hz)*1000000000ll+(now%hz)*1000000000ll/hz);
    budget.write<unsigned>(0x40,limit);budget.write<double>(0x48,milliseconds);budget.write<PixelStats *>(0x50,&stats);
    PixelContext context;context.user=trace.user;context.trace=trace.trace;context.sincos=trace.sincos;
    context.surface_friction=trace.surface_friction;context.rules=rules;context.budget=&budget;context.hull_radius=radius;
    struct Call {PixelContext *context;TraceContext *surface_trace;const ModelState *state;
        const CommandFrame *command;const PixelOptions *options;PixelCache *cache;PixelSurfaces *surfaces;
        PixelResult *result;PixelBudget *budget;int sequence;bool *continued;PixelRetry *retry;PlanProfile *profile;}
        call{&context,&surface_trace,&state,&command,&options,&cache,&surfaces,&result,&budget,sequence,&continued,retry,&metrics};
    const bool ok=entry(0xd2d330,[](void *fn,void *p)
    {
        auto &c=*static_cast<Call *>(p);auto *base=static_cast<std::byte *>(fn)-0xd2d330;
        {
            ProfileScope timing(c.profile->enabled,c.profile->continuation_ms);++c.profile->continuations;
            reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCache *,int,const PixelOptions *,PixelBudget *)>(fn)
                (c.result,c.context,c.state,c.command,c.cache,c.sequence,c.options,c.budget);
        }
        if(c.result->read<std::uint8_t>(0xfe4))
        {*c.continued=true;if(c.retry)c.retry->until=0;return;}
        reinterpret_cast<void (*)(void *)>(base+0xd2c600)(c.result->bytes.data()+0xfe8);*c.result={};
        if(c.options->read<std::uint8_t>(0x18)&&!(c.command->held&0x618))return;
        {
            ProfileScope timing(c.profile->enabled,c.profile->geometry_ms);
            reinterpret_cast<void (*)(PixelSurfaces *,const ModelState *,const ModelRules *,TraceContext *,float,float,const PixelOptions *,int,PixelBudget *)>(base+0xd17fc0)
                (c.surfaces,c.state,&c.context->rules,c.surface_trace,c.context->hull_radius,c.command->yaw,c.options,c.sequence,c.budget);
        }
        alignas(16) PixelCandidates candidates;
        {
            ProfileScope timing(c.profile->enabled,c.profile->preparation_ms);
            reinterpret_cast<void (*)(PixelCandidates *,PixelSurfaces *,const ModelState *,const ModelRules *,float,int)>(base+0xd20c00)
                (&candidates,c.surfaces,c.state,&c.context->rules,c.context->hull_radius,std::max(12,c.options->read<int>(8)));
        }
        // D27970 does not repeat a failed full search on every CreateMove.
        // Its three-command retry identity uses movement buttons, rounded yaw
        // and the collector's edge generation. Geometry and continuation still
        // run, so a newly discovered edge invalidates the delay immediately.
        const auto rounded=reinterpret_cast<float (*)(float)>(base+0x18810)(c.command->yaw*.5f);
        const auto yaw=static_cast<std::uint32_t>(static_cast<int>(rounded));
        const auto generation=static_cast<std::uint64_t>(static_cast<std::int64_t>(c.surfaces->read<int>(0x1210)));
        const auto key=((static_cast<std::uint64_t>(yaw)<<32)|(c.command->held&0x1061c))^(generation<<16);
        if(c.retry&&c.retry->key==key&&c.sequence<c.retry->until)
        {c.retry->skipped=true;return;}
        {
            ProfileScope timing(c.profile->enabled,c.profile->solve_ms);++c.profile->full_searches;
            reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCandidates *,PixelSurfaces *,const PixelOptions *,PixelBudget *)>(base+0xd30530)
                (c.result,c.context,c.state,c.command,&candidates,c.surfaces,c.options,c.budget);
        }
        if(c.retry)
        {
            c.retry->key=key;
            c.retry->until=c.result->read<std::uint8_t>(0xfe4)?0:c.sequence+3;
        }
    },&call);
    trace.failed|=context.failed;trace.trace_count+=context.trace_count;trace.surface_friction=context.surface_friction;
    metrics.models=stats.read<unsigned>(0x14);metrics.allocations=impl_->heap.allocations-allocations;metrics.frees=impl_->heap.frees-frees;metrics.peak_bytes=impl_->heap.peak;
    return ok&&!trace.failed&&!surface_trace.failed;
}
bool PixelSearch::collect(TraceContext &trace,const ModelRules &rules,const ModelState &state,
    const CommandFrame &command,const PixelOptions &options,int sequence,float radius,
    PixelSurfaces &surfaces,PixelStats &stats,unsigned limit,double milliseconds)
{
    if(!initialize())return false;
    stats={};PixelBudget budget;const auto now=counter(),hz=frequency();
    budget.write<long long>(0,(now/hz)*1000000000ll+(now%hz)*1000000000ll/hz);
    budget.write<unsigned>(0x40,limit);budget.write<double>(0x48,milliseconds);budget.write<PixelStats *>(0x50,&stats);
    struct Call{TraceContext *trace;const ModelRules *rules;const ModelState *state;const CommandFrame *command;
        const PixelOptions *options;int sequence;float radius;PixelSurfaces *surfaces;PixelBudget *budget;}
        call{&trace,&rules,&state,&command,&options,sequence,radius,&surfaces,&budget};
    return entry(0xd17fc0,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void (*)(PixelSurfaces *,const ModelState *,const ModelRules *,TraceContext *,float,float,const PixelOptions *,int,PixelBudget *)>(fn)
            (c.surfaces,c.state,c.rules,c.trace,c.radius,c.command->yaw,c.options,c.sequence,c.budget);},&call)&&!trace.failed;
}
bool PixelSearch::plan_locked(TraceContext &trace,const ModelRules &rules,const ModelState &state,
    const CommandFrame &command,const PixelOptions &options,int sequence,float radius,PixelCache &cache,
    PixelSurfaces &surfaces,PixelResult &result,PixelStats &stats,bool &continued,unsigned limit,double milliseconds,PlanProfile *profile)
{
    if(!initialize())return false;
    stats={};continued=false;PixelBudget budget;const auto now=counter(),hz=frequency();
    budget.write<long long>(0,(now/hz)*1000000000ll+(now%hz)*1000000000ll/hz);
    budget.write<unsigned>(0x40,limit);budget.write<double>(0x48,milliseconds);budget.write<PixelStats *>(0x50,&stats);
    PixelContext context;context.user=trace.user;context.trace=trace.trace;context.sincos=trace.sincos;
    context.surface_friction=trace.surface_friction;context.rules=rules;context.budget=&budget;context.hull_radius=radius;
    struct Call{PixelContext *context;const ModelState *state;const CommandFrame *command;const PixelOptions *options;
        int sequence;PixelCache *cache;PixelSurfaces *surfaces;PixelResult *result;PixelBudget *budget;bool *continued;PlanProfile *profile;}
        call{&context,&state,&command,&options,sequence,&cache,&surfaces,&result,&budget,&continued,profile};
    const bool ok=entry(0xd2d330,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);auto *base=static_cast<std::byte *>(fn)-0xd2d330;double ignored{};
        if(c.cache->read<std::uint8_t>(0x28f)){
            ProfileScope timing(c.profile&&c.profile->enabled,c.profile?c.profile->continuation_ms:ignored);
            if(c.profile)++c.profile->continuations;
            reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCache *,int,const PixelOptions *,PixelBudget *)>(fn)
                (c.result,c.context,c.state,c.command,c.cache,c.sequence,c.options,c.budget);
            if(c.result->read<std::uint8_t>(0xfe4)){*c.continued=true;return;}
            reinterpret_cast<void (*)(void *)>(base+0xd2c600)(c.result->bytes.data()+0xfe8);*c.result={};
        }
        alignas(16) PixelCandidates candidates;
        reinterpret_cast<void (*)(PixelCandidates *,PixelSurfaces *,const ModelState *,const ModelRules *,float,int)>(base+0xd20c00)
            (&candidates,c.surfaces,c.state,&c.context->rules,c.context->hull_radius,std::max(12,c.options->read<int>(8)));
        ProfileScope timing(c.profile&&c.profile->enabled,c.profile?c.profile->solve_ms:ignored);
        if(c.profile)++c.profile->full_searches;
        reinterpret_cast<void *(*)(PixelResult *,PixelContext *,const ModelState *,const CommandFrame *,PixelCandidates *,PixelSurfaces *,const PixelOptions *,PixelBudget *)>(base+0xd30530)
            (c.result,c.context,c.state,c.command,&candidates,c.surfaces,c.options,c.budget);
    },&call);
    trace.failed|=context.failed;trace.trace_count+=context.trace_count;trace.surface_friction=context.surface_friction;
    if(profile)profile->models+=stats.read<unsigned>(0x14);
    return ok&&!trace.failed;
}
bool PixelSearch::publish(const ModelState &state,const CommandFrame &current,const PixelResult &result,CommandFrame &out)
{
    if(!result.read<std::uint8_t>(0xfe4))return false;
    struct Call {const ModelState *state;const CommandFrame *current;const PixelResult *result;
        std::uintptr_t reserved{};
        alignas(16) std::array<float,4> previous{};
        alignas(16) ValueBlock<0x1180> output;bool ok{};std::array<std::byte,15> padding{};} call{&state,&current,&result};
    if(!entry(0xac9650,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        reinterpret_cast<void *(*)(float *,const ModelState *,const CommandFrame *)>(fn)(c.previous.data(),c.state,c.current);},&call))return false;
    if(!entry(0xd199e0,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);
        c.ok=reinterpret_cast<bool (*)(const CommandFrame *,const float *,std::uint64_t,const void *,void *)>(fn)
            (c.current,c.previous.data(),c.state->read<std::uint64_t>(0xc0),c.result->bytes.data()+0x128,c.output.bytes.data());},&call)||!call.ok)return false;
    std::memcpy(&out,call.output.bytes.data(),sizeof(out));
    if(out.count>32)return false;
    for(float v:{out.forward,out.left,out.up,out.yaw,out.pitch,out.roll})if(!std::isfinite(v))return false;
    float previous=0;
    for(unsigned i=0;i<out.count;++i)
    {
        const auto &step=out.steps[i];
        if(!std::isfinite(step.when)||step.when<previous||step.when>1)return false;
        for(float v:{step.forward_delta,step.left_delta,step.yaw_delta,step.pitch_delta})if(!std::isfinite(v))return false;
        previous=step.when;
    }
    return true;
}
std::size_t PixelSearch::allocations() const noexcept{return impl_->heap.blocks.size();}
bool PixelSearch::simulate(TraceContext &trace,const ModelRules &rules,const ModelState &state,const CommandFrame &command,ModelState &out)
{
    struct Call {TraceContext *trace;const ModelRules *rules;const ModelState *state;const CommandFrame *command;ModelState *out;bool ok{};}
        call{&trace,&rules,&state,&command,&out};
    return entry(0xac9880,[](void *fn,void *p){auto &c=*static_cast<Call *>(p);alignas(16) CommandHistory history;
        c.ok=reinterpret_cast<bool(*)(TraceContext *,const ModelRules *,const ModelState *,const CommandFrame *,ModelState *,CommandHistory *)>(fn)
            (c.trace,c.rules,c.state,c.command,c.out,&history);},&call)&&call.ok&&!trace.failed;
}
std::string_view PixelSearch::error() const noexcept{return impl_->failure;}
} // namespace mori::movement::pixelsurf::recovered
