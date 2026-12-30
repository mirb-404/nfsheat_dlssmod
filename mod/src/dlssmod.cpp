// NFS Heat DLSS mod: replaces the game's TAA pass with NVIDIA DLSS (DLAA: same input and output size).
//
// How it works:
//  - Frostbite runs TAA as one compute dispatch (CS c01f6c280db39ee1) on the immediate context:
//      t0 depth (R32G8X24, reversed Z), t1 velocity (R16G16 float, full motion in NDC units),
//      t3 current HDR colour (RGBA16F), u2 TAA output (RGBA16F). Only TAA itself reads its other outputs.
//  - The dispatch is hooked; when DLSS is ready the mod runs DLSS on those resources, writes the result
//    into u2 and skips the game's TAA. When anything is missing it lets the game's TAA run unchanged.
//  - The camera jitter is in the main-view constants (projection rows 6/7 .z), which the game writes
//    into a 1 MB dynamic constant-buffer ring. The mod hands the game a write-watched CPU mirror of that
//    ring on Map, copies the written pages to the real memory on Unmap and scans them for the view
//    constants (signature: row 1 = render size and its reciprocal, perspective rows 5/8/9).
//  - d3d11 context hooks patch the static vtable template in d3d11.dll (see probe.cpp for why).
//
// Output folder NFSHeatDLSS\ next to the DLL: NFSHeatDLSS.log, snap_N.png; command.txt is read and
// deleted (one command per line: on, off, toggle, reload, reset, snap, status).
// Loaded as dinput8.dll or version.dll (proxy; exports jump to the real system DLL).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_4.h>
#include <stdio.h>
#include <share.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <string>
#include <vector>

#include "nvsdk_ngx.h"
#include "nvsdk_ngx_helpers.h"

#include "prep_inputs_cs.h" // g_csPrepInputs (fxc output of prep_inputs.hlsl)
#include "finish_cs.h"      // g_csFinish (fxc output of finish.hlsl)
#include "final_cs.h"       // g_csFinalPass (fxc output of final.hlsl)
#include "final_sdr_cs.h"   // g_csFinalPassSdr (final.hlsl with SDR=1)
#include "overlay_cs.h"     // g_csOverlay (fxc output of overlay.hlsl)
#include "font.h"           // kFontAtlas (from GRB-DLSS)
#include "minhook/include/MinHook.h" // inline detours (Present, input functions)

#define MOD_VERSION "0.5.0"

// ================================================================== proxy exports
extern "C" void* g_thunkTargets[32];
static const char* const kThunkNames[] = {
    // dinput8.dll (0..5)
    "DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject", "DllRegisterServer", "DllUnregisterServer",
    "GetdfDIJoystick",
    // version.dll (6..22)
    "GetFileVersionInfoA", "GetFileVersionInfoByHandle", "GetFileVersionInfoExA", "GetFileVersionInfoExW",
    "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW", "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW", "VerLanguageNameA",
    "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"};

extern "C" INT_PTR WINAPI ThunkMissing() { return 0; }
extern "C" __declspec(noinline) const char* WINAPI NFSHeatDLSS_Version() { return MOD_VERSION; }

static HMODULE g_self;
static HMODULE g_realDll;
static wchar_t g_dllDir[MAX_PATH]; // folder of this DLL, with trailing backslash
static wchar_t g_outDir[MAX_PATH]; // g_dllDir + NFSHeatDLSS\ (trailing backslash)

static void InitThunks()
{
    for (auto& t : g_thunkTargets)
        t = (void*)ThunkMissing;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(g_self, self, MAX_PATH);
    const wchar_t* base = wcsrchr(self, L'\\');
    base = base ? base + 1 : self;
    int first = -1, last = -1;
    const wchar_t* sysName = nullptr;
    if (_wcsicmp(base, L"dinput8.dll") == 0)
        first = 0, last = 5, sysName = L"dinput8.dll";
    else if (_wcsicmp(base, L"version.dll") == 0)
        first = 6, last = 22, sysName = L"version.dll";
    if (!sysName)
        return;
    wchar_t p[MAX_PATH];
    UINT n = GetSystemDirectoryW(p, MAX_PATH);
    if (n == 0 || n > MAX_PATH - 20)
        return;
    lstrcatW(p, L"\\");
    lstrcatW(p, sysName);
    g_realDll = LoadLibraryW(p);
    if (!g_realDll)
        return;
    for (int i = first; i <= last; i++)
    {
        FARPROC f = GetProcAddress(g_realDll, kThunkNames[i]);
        if (f)
            g_thunkTargets[i] = (void*)f;
    }
}

// ================================================================== logging / config
static CRITICAL_SECTION g_logCs;
static FILE* g_log;
static uint64_t g_qpcStart, g_qpcFreq;

static double NowSec()
{
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return (double)(li.QuadPart - g_qpcStart) / (double)g_qpcFreq;
}

static void Log(const char* fmt, ...)
{
    if (!g_log)
        return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    EnterCriticalSection(&g_logCs);
    fprintf(g_log, "[%9.3f t%05lu] %s\n", NowSec(), GetCurrentThreadId(), buf);
    fflush(g_log);
    LeaveCriticalSection(&g_logCs);
}

struct Config
{
    int enabled = 1;            // DLAA on at start
    int toggleKey = 0x79;       // F10
    int menuKey = 0x24;         // Home
    int preset = 11;            // DLSS render preset hint for DLAA (11 = K, 0 = DLSS default)
    int createFlags = 0x4B;     // IsHDR | MVLowRes | DepthInverted | AutoExposure
    int upscale = 1;            // 1: when the game renders below output resolution, DLSS upscales to it
    int upscaleFlags = 0x0A;    // MVLowRes | DepthInverted (the upscale input is the game's tone-mapped image)
    float renderScale = 0.0f;   // mod-controlled render scale (0 = leave the game's Resolution Scale alone)
    int mipBias = 1;            // 1: while upscaling, sharpen texture LOD to the output resolution
    float mipBiasOffset = 0.0f; // added to log2(render / output)
    float mvScaleX = -0.5f;     // MV texture -> pixels: times render width
    float mvScaleY = 0.5f;      // times render height
    float jitterScaleX = -1.0f; // projection row6.z -> pixels: times width/2
    float jitterScaleY = 1.0f;  // projection row7.z -> pixels: times height/2
    float colorClamp = 0.0f;    // cap on colour channels fed to DLSS (0 = only the f16 range)
    int ngxLogging = 1;         // 0 off, 1 on, 2 verbose
    int statsEverySec = 10;
    int reflex = 1;             // NVIDIA Reflex Low Latency: 0 off, 1 on, 2 on + boost
    int reflexMarkerOpt = 1;    // let the driver use the latency markers to optimize
    int reflexSleep = 1;        // where Reflex sleeps: 1 auto, 2 after Present, 3 game thread, 0 driver only
};
static Config g_cfg;
static wchar_t g_iniPath[MAX_PATH];
// TAA shader hashes: read once at startup (game threads compare against them while shaders load).
static uint64_t g_taaHashes[8] = {0xc01f6c280db39ee1ull};
static int g_taaHashCount = 1;

static int IniInt(const wchar_t* key, int def)
{
    wchar_t b[64];
    GetPrivateProfileStringW(L"DLSS", key, L"", b, 64, g_iniPath);
    if (!b[0])
        return def;
    return (int)wcstol(b, nullptr, 0);
}

static float IniFloat(const wchar_t* key, float def)
{
    wchar_t b[64];
    GetPrivateProfileStringW(L"DLSS", key, L"", b, 64, g_iniPath);
    if (!b[0])
        return def;
    return (float)wcstod(b, nullptr);
}

static void LoadConfig(bool startup)
{
    Config c;
    c.enabled = IniInt(L"Enabled", c.enabled);
    c.toggleKey = IniInt(L"ToggleKey", c.toggleKey);
    c.menuKey = IniInt(L"MenuKey", c.menuKey);
    c.preset = IniInt(L"Preset", c.preset);
    c.createFlags = IniInt(L"CreateFlags", c.createFlags);
    c.upscale = IniInt(L"Upscale", c.upscale);
    c.upscaleFlags = IniInt(L"UpscaleFlags", c.upscaleFlags);
    c.renderScale = IniFloat(L"RenderScale", c.renderScale);
    c.mipBias = IniInt(L"MipBias", c.mipBias);
    c.mipBiasOffset = IniFloat(L"MipBiasOffset", c.mipBiasOffset);
    c.mvScaleX = IniFloat(L"MVScaleX", c.mvScaleX);
    c.mvScaleY = IniFloat(L"MVScaleY", c.mvScaleY);
    c.jitterScaleX = IniFloat(L"JitterScaleX", c.jitterScaleX);
    c.jitterScaleY = IniFloat(L"JitterScaleY", c.jitterScaleY);
    c.colorClamp = IniFloat(L"ColorClamp", c.colorClamp);
    c.ngxLogging = IniInt(L"NGXLogging", c.ngxLogging);
    c.statsEverySec = IniInt(L"StatsEverySec", c.statsEverySec);
    c.reflex = std::min(std::max(IniInt(L"Reflex", c.reflex), 0), 2);
    c.reflexMarkerOpt = IniInt(L"ReflexMarkerOptimize", c.reflexMarkerOpt);
    c.reflexSleep = std::min(std::max(IniInt(L"ReflexSleep", c.reflexSleep), 0), 3);
    wchar_t tw[512];
    GetPrivateProfileStringW(L"DLSS", L"TAAShaders", L"", tw, 512, g_iniPath);
    if (startup && tw[0])
    {
        g_taaHashCount = 0;
        for (wchar_t* q = tw; *q && g_taaHashCount < 8;)
        {
            wchar_t* end = nullptr;
            unsigned long long h = wcstoull(q, &end, 16);
            if (end == q)
            {
                q++;
                continue;
            }
            g_taaHashes[g_taaHashCount++] = (uint64_t)h;
            q = end;
        }
    }
    g_cfg = c;
}

// ================================================================== small helpers
template <class T> static inline void SafeRelease(T*& p)
{
    if (p)
    {
        p->Release();
        p = nullptr;
    }
}

static uint64_t Fnv(const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++)
        h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// Set while the mod itself calls d3d11 or NGX, so the hooks pass those calls straight through.
static thread_local int t_inMod;
struct InModScope
{
    InModScope() { t_inMod++; }
    ~InModScope() { t_inMod--; }
};

// ================================================================== vtable hooking (device)
struct VtRec
{
    void** vt;
    void* orig[160];
};
static VtRec g_vts[16];
static volatile LONG g_vtCount;
static SRWLOCK g_vtLock = SRWLOCK_INIT;

static VtRec* RecFor(void** vt)
{
    LONG n = g_vtCount;
    for (LONG i = 0; i < n; i++)
        if (g_vts[i].vt == vt)
            return &g_vts[i];
    return nullptr;
}

static inline void* Orig(void* obj, int slot)
{
    VtRec* r = RecFor(*(void***)obj);
    return r ? r->orig[slot] : nullptr;
}

static VtRec* RecCreate(void** vt) // caller holds g_vtLock exclusive
{
    VtRec* r = RecFor(vt);
    if (r)
        return r;
    if (g_vtCount >= (LONG)(sizeof(g_vts) / sizeof(g_vts[0])))
        return nullptr;
    r = &g_vts[g_vtCount];
    r->vt = vt;
    MemoryBarrier();
    g_vtCount = g_vtCount + 1;
    return r;
}

static bool PatchSlot(VtRec* r, int idx, void* hook)
{
    void** vt = r->vt;
    if (vt[idx] == hook)
        return true;
    if (r->orig[idx] && vt[idx] != r->orig[idx])
        return true; // another layer hooked in front of us since: leave it
    DWORD old;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_READWRITE, &old) &&
        !VirtualProtect(&vt[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old))
        return false;
    r->orig[idx] = vt[idx];
    MemoryBarrier();
    vt[idx] = hook;
    DWORD tmp;
    VirtualProtect(&vt[idx], sizeof(void*), old, &tmp);
    return true;
}

// ================================================================== TAA shader identification
static void* g_taaCS[32];
static volatile LONG g_taaCount;
static SRWLOCK g_taaLock = SRWLOCK_INIT;

static void RegisterComputeShader(const void* code, SIZE_T len, void* obj)
{
    uint64_t h = Fnv(code, len);
    for (int i = 0; i < g_taaHashCount; i++)
        if (g_taaHashes[i] == h)
        {
            AcquireSRWLockExclusive(&g_taaLock);
            if (g_taaCount < 32)
            {
                g_taaCS[g_taaCount] = obj;
                MemoryBarrier();
                g_taaCount = g_taaCount + 1;
            }
            ReleaseSRWLockExclusive(&g_taaLock);
            Log("TAA compute shader %016llx created: %p", (unsigned long long)h, obj);
            return;
        }
}

// The game's final pass (render-res post-processed image -> output res, tone curve, UI blend): HDR and SDR.
static const uint64_t kFinalHashes[] = {0x16466b8cac726454ull, 0xd8c9a9a456c7b3f5ull};
// The game has ~96 final-pass variants (per resolution scale, HDR, colour-blind mode, ...). Only the two
// above are understood well enough to replace when upscaling; every variant is recognised by its
// colour-blind LMS constant (17.882401f) so the menu can be drawn after any of them.
static void* g_finalCS[256];
static int g_finalKindCS[256];
static volatile LONG g_finalCount;

static void RegisterFinalShader(const void* code, SIZE_T len, void* obj)
{
    uint64_t h = Fnv(code, len);
    int kind = h == kFinalHashes[0] ? 2 : h == kFinalHashes[1] ? 1 : 0;
    if (!kind)
    {
        static const uint8_t kLms[4] = {0x28, 0x0f, 0x8f, 0x41};
        const uint8_t* b = (const uint8_t*)code;
        for (SIZE_T i = 0; i + 4 <= len && !kind; i += 4)
            if (!memcmp(b + i, kLms, 4))
                kind = 3;
    }
    if (!kind)
        return;
    AcquireSRWLockExclusive(&g_taaLock);
    if (g_finalCount < 256)
    {
        g_finalCS[g_finalCount] = obj;
        g_finalKindCS[g_finalCount] = kind;
        MemoryBarrier();
        g_finalCount = g_finalCount + 1;
    }
    ReleaseSRWLockExclusive(&g_taaLock);
    if (kind != 3)
        Log("Final-pass compute shader %016llx created: %p", (unsigned long long)h, obj);
}

// 0: not the final pass, 1: SDR variant, 2: HDR variant, 3: another variant (overlay only, no upscaling)
static int FinalShaderKind(void* cs)
{
    LONG n = g_finalCount;
    for (LONG i = 0; cs && i < n; i++)
        if (g_finalCS[i] == cs)
            return g_finalKindCS[i];
    return 0;
}

static bool IsTaaShader(void* cs)
{
    if (!cs)
        return false;
    LONG n = g_taaCount;
    for (LONG i = 0; i < n; i++)
        if (g_taaCS[i] == cs)
            return true;
    return false;
}

// ================================================================== jitter from the constant ring
// Jitter per render size, newest first wins. Written by the Unmap hook, read by the TAA dispatch hook;
// both run on the game's render thread (immediate context).
struct JitSlot
{
    uint32_t w, h;
    float row6z, row7z;
    uint64_t serial;
};
static JitSlot g_jit[8];
static uint64_t g_jitSerial;

static void StoreJitter(uint32_t w, uint32_t h, float r6z, float r7z)
{
    JitSlot* oldest = &g_jit[0];
    for (auto& s : g_jit)
    {
        if (s.w == w && s.h == h)
        {
            oldest = &s;
            break;
        }
        if (s.serial < oldest->serial)
            oldest = &s;
    }
    oldest->w = w, oldest->h = h, oldest->row6z = r6z, oldest->row7z = r7z, oldest->serial = ++g_jitSerial;
}

static const JitSlot* FindJitter(uint32_t w, uint32_t h)
{
    for (auto& s : g_jit)
        if (s.serial && s.w == w && s.h == h)
            return &s;
    return nullptr;
}

static inline bool IsSize(float f) { return f >= 64.0f && f <= 16384.0f && f == floorf(f); }

// Looks for the main-view constants in [mem+off, mem+off+n). Layout (16-byte rows from the CB start):
// row1 = (W, H, 1/W, 1/H), row5 = (0,0,0,1), rows 6/7 = projection x/y with the clip-space jitter in .z,
// row8 = (0, 0, a, b), row9 = (0, 0, -1, 0).
static void ScanForView(const uint8_t* mem, uint32_t size, uint32_t off, uint32_t n)
{
    uint32_t start = (off + 15) & ~15u, end = off + n;
    for (uint32_t q = start; q + 16 <= end; q += 16)
    {
        const float* r1 = (const float*)(mem + q);
        if (!IsSize(r1[0]) || !IsSize(r1[1]))
            continue;
        if (fabsf(r1[2] * r1[0] - 1.0f) > 1e-5f || fabsf(r1[3] * r1[1] - 1.0f) > 1e-5f)
            continue;
        if (q < 16 || q - 16 + 160 > size)
            continue;
        const float* cb = (const float*)(mem + q - 16);
        const float* r5 = cb + 20;
        const float* r6 = cb + 24;
        const float* r7 = cb + 28;
        const float* r8 = cb + 32;
        const float* r9 = cb + 36;
        if (r5[0] != 0 || r5[1] != 0 || r5[2] != 0 || r5[3] != 1.0f)
            continue;
        if (r9[0] != 0 || r9[1] != 0 || r9[2] != -1.0f || r9[3] != 0)
            continue;
        if (r6[1] != 0 || r7[0] != 0 || r8[0] != 0 || r8[1] != 0 || r6[0] <= 0 || r7[1] <= 0)
            continue;
        if (fabsf(r6[2]) > 0.05f || fabsf(r7[2]) > 0.05f)
            continue;
        StoreJitter((uint32_t)r1[0], (uint32_t)r1[1], r6[2], r7[2]);
    }
}

struct Mirror
{
    ID3D11Buffer* buf; // not referenced: identity only
    uint32_t size;
    uint8_t* mem;      // write-watched copy handed to the game while mapped
    uint8_t* real;     // the driver's mapping, valid between Map and Unmap
    std::vector<void*> pages;
};
static Mirror g_mirrors[8];
static int g_mirrorCount;
static Mirror* g_mapped[8]; // currently mapped mirrors (render thread only)
static int g_mappedCount;
static volatile LONG64 g_flushedBytes;

static Mirror* MirrorFor(ID3D11Buffer* b, uint32_t size)
{
    for (int i = 0; i < g_mirrorCount; i++)
        if (g_mirrors[i].buf == b && g_mirrors[i].size == size)
            return &g_mirrors[i];
    if (g_mirrorCount >= 8)
        return nullptr;
    SIZE_T bytes = ((SIZE_T)size + 0xFFFF) & ~(SIZE_T)0xFFFF;
    uint8_t* mem = (uint8_t*)VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (!mem)
        return nullptr;
    Mirror& m = g_mirrors[g_mirrorCount++];
    m.buf = b;
    m.size = size;
    m.mem = mem;
    m.real = nullptr;
    m.pages.resize(bytes / 4096 + 1);
    ResetWriteWatch(mem, bytes);
    Log("Constant ring %p (%u bytes) mirrored for jitter tracking", b, size);
    return &m;
}

// Copies the pages the game wrote since Map to the driver's memory and scans them for the view constants.
static void FlushMirror(Mirror* m)
{
    for (;;)
    {
        ULONG_PTR count = m->pages.size();
        ULONG gran = 0;
        if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, m->mem, m->size, m->pages.data(), &count, &gran) != 0)
        {
            // Should not happen; fall back to copying everything so the game never sees stale data.
            memcpy(m->real, m->mem, m->size);
            return;
        }
        for (ULONG_PTR i = 0; i < count; i++)
        {
            uint32_t off = (uint32_t)((uint8_t*)m->pages[i] - m->mem);
            if (off >= m->size)
                continue;
            uint32_t n = std::min<uint32_t>(gran, m->size - off);
            memcpy(m->real + off, m->mem + off, n);
            ScanForView(m->mem, m->size, off, n);
            g_flushedBytes += n;
        }
        if (count < m->pages.size())
            return;
    }
}

// ================================================================== D3D11 context hooks
enum
{
    C_Map = 14,
    C_Unmap = 15,
    C_Dispatch = 41,
    C_CopyResource = 47,
};
typedef HRESULT(STDMETHODCALLTYPE* PFN_Map)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                            D3D11_MAPPED_SUBRESOURCE*);
typedef void(STDMETHODCALLTYPE* PFN_Unmap)(ID3D11DeviceContext*, ID3D11Resource*, UINT);
typedef void(STDMETHODCALLTYPE* PFN_Dispatch)(ID3D11DeviceContext*, UINT, UINT, UINT);

struct CtxTemplate
{
    void** table;
    void* orig[160];
    bool found;
};
static CtxTemplate g_tmplImm;

static volatile bool g_rsPending; // Reflex: the render thread's next D3D call starts a new frame
static void ReflexRenderStart();

static HRESULT STDMETHODCALLTYPE Hk_Map(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub, D3D11_MAP type, UINT flags,
                                        D3D11_MAPPED_SUBRESOURCE* m)
{
    if (g_rsPending)
        ReflexRenderStart();
    HRESULT hr = ((PFN_Map)g_tmplImm.orig[C_Map])(c, r, sub, type, flags, m);
    if (FAILED(hr) || !m || !m->pData || sub != 0 || t_inMod)
        return hr;
    if (type != D3D11_MAP_WRITE_DISCARD && type != D3D11_MAP_WRITE_NO_OVERWRITE)
        return hr;
    D3D11_RESOURCE_DIMENSION dim;
    r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER)
        return hr;
    D3D11_BUFFER_DESC bd;
    ((ID3D11Buffer*)r)->GetDesc(&bd);
    if (!(bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) || bd.ByteWidth < 262144 || g_mappedCount >= 8)
        return hr;
    Mirror* mi = MirrorFor((ID3D11Buffer*)r, bd.ByteWidth);
    if (!mi || mi->real)
        return hr; // unknown or already mapped (should not happen): leave the game's pointer alone
    mi->real = (uint8_t*)m->pData;
    g_mapped[g_mappedCount++] = mi;
    m->pData = mi->mem;
    return hr;
}

static void STDMETHODCALLTYPE Hk_Unmap(ID3D11DeviceContext* c, ID3D11Resource* r, UINT sub)
{
    if (sub == 0)
        for (int i = 0; i < g_mappedCount; i++)
            if (g_mapped[i]->buf == (ID3D11Buffer*)r)
            {
                Mirror* m = g_mapped[i];
                FlushMirror(m);
                m->real = nullptr;
                g_mapped[i] = g_mapped[--g_mappedCount];
                break;
            }
    ((PFN_Unmap)g_tmplImm.orig[C_Unmap])(c, r, sub);
}

static bool RunDlss(ID3D11DeviceContext* c, UINT gx, UINT gy);
static bool RunFinal(ID3D11DeviceContext* c);
static void DrawOverlay(ID3D11DeviceContext* c);
static void FinalPassDiag(ID3D11DeviceContext* c, UINT x, UINT y, bool after);
static volatile LONG g_wantFinalDiag;
static volatile LONG64 g_nFinal;
// What the game's final pass looked like most recently (render thread only).
static uint32_t g_finalInW, g_finalInH, g_finalOutW, g_finalOutH;
static bool g_finalIsHdr;
static bool g_finalKnown; // the final pass is a variant the mod can replace (upscaling possible)
static uint64_t g_finalSeenFrame;
static uint64_t g_frame;
// Set by the TAA pass when DLSS will upscale in this frame's final pass.
struct UpscaleFrame
{
    bool pending;
    struct DlssView* v;
    float jx, jy;
    bool reset;
};
static UpscaleFrame g_upf;

static void NoteFinalPass(ID3D11DeviceContext* c, int kind)
{
    ID3D11ShaderResourceView* s = nullptr;
    ID3D11UnorderedAccessView* u = nullptr;
    c->CSGetShaderResources(0, 1, &s);
    c->CSGetUnorderedAccessViews(0, 1, &u);
    auto size = [](ID3D11View* v, uint32_t& w, uint32_t& h) {
        w = h = 0;
        if (!v)
            return;
        ID3D11Resource* r = nullptr;
        v->GetResource(&r);
        ID3D11Texture2D* t = nullptr;
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)))
        {
            D3D11_TEXTURE2D_DESC d;
            t->GetDesc(&d);
            w = d.Width, h = d.Height;
            t->Release();
        }
        SafeRelease(r);
    };
    size(s, g_finalInW, g_finalInH);
    size(u, g_finalOutW, g_finalOutH);
    g_finalKnown = kind != 3;
    g_finalIsHdr = kind == 2;
    if (kind == 3 && u)
    {
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud;
        u->GetDesc(&ud);
        g_finalIsHdr = ud.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || ud.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ||
                       ud.Format == DXGI_FORMAT_R11G11B10_FLOAT;
    }
    SafeRelease(s), SafeRelease(u);
    g_finalSeenFrame = g_frame;
}

// ------------------------------------------------------------------ cost measurement
// GPU timestamps around the TAA stage and the final stage, whoever runs them (the mod or the game), so the
// status line shows what the mod costs against what the game's own passes cost. CPU time of the mod's work too.
struct GpuFrame
{
    ID3D11Query *disj, *ts[4];
    bool open, used[2], mod[2];
};
static GpuFrame g_gpu[4];
static int g_gpuCur = -1;
static bool g_gpuFailed;
static double g_gpuMs[2][2]; // [stage][0 game, 1 mod] summed ms
static int g_gpuN[2][2];
static int g_gpuNotReady, g_gpuDisjoint;
static double g_cpuModMs;
static int g_cpuModN;

static void GpuCollect(ID3D11DeviceContext* c, GpuFrame& f)
{
    if (!f.disj)
        return;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
    if (c->GetData(f.disj, &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
    {
        g_gpuNotReady++;
        return;
    }
    if (dj.Disjoint)
        g_gpuDisjoint++;
    for (int s = 0; s < 2; s++)
    {
        UINT64 a, b;
        if (f.used[s] && !dj.Disjoint && dj.Frequency &&
            c->GetData(f.ts[s * 2], &a, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            c->GetData(f.ts[s * 2 + 1], &b, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && b >= a)
            g_gpuMs[s][f.mod[s]] += (double)(b - a) * 1000.0 / (double)dj.Frequency, g_gpuN[s][f.mod[s]]++;
        f.used[s] = false;
    }
}

// stage 0 = TAA, 1 = final. Stage 0 starts a frame.
static void GpuMark(ID3D11DeviceContext* c, int stage, bool end, bool mod)
{
    if (g_gpuFailed)
        return;
    if (!g_gpu[0].disj)
    {
        ID3D11Device* dev = nullptr;
        c->GetDevice(&dev);
        D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, qt = {D3D11_QUERY_TIMESTAMP, 0};
        for (auto& f : g_gpu)
        {
            bool ok = SUCCEEDED(dev->CreateQuery(&qd, &f.disj));
            for (auto& t : f.ts)
                ok = ok && SUCCEEDED(dev->CreateQuery(&qt, &t));
            if (!ok)
                g_gpuFailed = true;
        }
        dev->Release();
        if (g_gpuFailed)
            return Log("GPU timing unavailable");
    }
    if (stage == 0 && !end)
    {
        if (g_gpuCur >= 0 && g_gpu[g_gpuCur].open)
            c->End(g_gpu[g_gpuCur].disj), g_gpu[g_gpuCur].open = false;
        g_gpuCur = (g_gpuCur + 1) & 3;
        GpuFrame& f = g_gpu[g_gpuCur];
        GpuCollect(c, f); // issued four frames ago
        c->Begin(f.disj);
        f.open = true, f.used[0] = f.used[1] = false;
    }
    if (g_gpuCur < 0 || !g_gpu[g_gpuCur].open)
        return;
    GpuFrame& f = g_gpu[g_gpuCur];
    c->End(f.ts[stage * 2 + (end ? 1 : 0)]);
    if (end)
    {
        f.used[stage] = true, f.mod[stage] = mod;
        if (stage == 1)
            c->End(f.disj), f.open = false;
    }
}

static ID3D11Resource* ViewResource(ID3D11View* v, D3D11_TEXTURE2D_DESC* d);
static volatile uint32_t g_taaW; // width of the newest TAA pass

// ------------------------------------------------------------------ FPS per mode
// One TAA pass per frame: the time between them is the frame time. Kept per mode and render size, so the
// log compares the game's own TAA (DLSS off) with DLAA and DLSS upscaling. Gaps over 250 ms (loading,
// pause, alt-tab) and the first second after a mode or size change are left out.
struct FpsBucket
{
    int mode; // 0 game TAA, 1 DLAA, 2 DLSS upscaling
    uint32_t w, h, ow, oh;
    double sec;
    int64_t frames;
    uint32_t hist[500]; // frame time in 0.5 ms bins
};
static FpsBucket g_fps[16];
static int g_fpsCount;
static volatile float g_fpsNow; // smoothed, for the menu
static volatile float g_ftAvg, g_ftMax; // frame time (ms) over the last 0.5 s, for the menu
static volatile float g_latNow;         // Reflex input -> GPU done (ms), for the menu (0 = none)
static volatile LONG64 g_presents;      // Present calls seen by the Reflex hook

// One frame interval (s). Fed from Present when it is hooked, else from the TAA pass.
static void NoteFrameTime(double dt)
{
    static double sum, worst, start;
    static int n;
    if (dt <= 0 || dt > 0.25)
        return;
    sum += dt, n++, worst = std::max(worst, dt);
    double t = NowSec();
    if (t - start < 0.5)
        return;
    g_ftAvg = (float)(sum / n * 1000), g_ftMax = (float)(worst * 1000);
    sum = worst = 0, n = 0, start = t;
}
static SRWLOCK g_fpsLock = SRWLOCK_INIT;

static void NoteFrame(int mode, uint32_t w, uint32_t h)
{
    static double last, settleUntil;
    static int lastMode = -1;
    static uint32_t lastW, lastH;
    double t = NowSec(), dt = t - last;
    last = t;
    if (!g_presents)
        NoteFrameTime(dt);
    if (mode != lastMode || w != lastW || h != lastH)
    {
        lastMode = mode, lastW = w, lastH = h, settleUntil = t + 1.0;
        return;
    }
    if (dt <= 0 || dt > 0.25)
    {
        settleUntil = t + 1.0;
        return;
    }
    g_fpsNow = g_fpsNow > 0 ? g_fpsNow * 0.95f + 0.05f / (float)dt : 1.0f / (float)dt;
    if (t < settleUntil)
        return;
    uint32_t ow = mode == 2 ? g_finalOutW : w, oh = mode == 2 ? g_finalOutH : h;
    AcquireSRWLockExclusive(&g_fpsLock);
    FpsBucket* b = nullptr;
    for (int i = 0; i < g_fpsCount; i++)
        if (g_fps[i].mode == mode && g_fps[i].w == w && g_fps[i].h == h && g_fps[i].ow == ow && g_fps[i].oh == oh)
            b = &g_fps[i];
    if (!b && g_fpsCount < 16)
    {
        b = &g_fps[g_fpsCount++];
        *b = {};
        b->mode = mode, b->w = w, b->h = h, b->ow = ow, b->oh = oh;
    }
    if (b)
        b->sec += dt, b->frames++, b->hist[std::min(499, (int)(dt * 2000.0))]++;
    ReleaseSRWLockExclusive(&g_fpsLock);
}

static void LogFps()
{
    static const char* kModeName[] = {"Game TAA (DLSS off)", "DLAA", "DLSS"};
    AcquireSRWLockShared(&g_fpsLock);
    for (int i = 0; i < g_fpsCount; i++)
    {
        const FpsBucket& b = g_fps[i];
        if (b.frames < 30)
            continue;
        // 1% low: the average FPS of the slowest 1% of frames
        int64_t want = std::max<int64_t>(1, b.frames / 100), n = 0;
        double slowSec = 0;
        for (int k = 499; k >= 0 && n < want; k--)
        {
            int64_t take = std::min<int64_t>(b.hist[k], want - n);
            slowSec += take * (k + 0.5) / 2000.0, n += take;
        }
        char res[64];
        if (b.mode == 2)
            sprintf_s(res, "%ux%u -> %ux%u (%d%%)", b.w, b.h, b.ow, b.oh, (int)(100.0 * b.w / b.ow + 0.5));
        else
            sprintf_s(res, "%ux%u", b.w, b.h);
        Log("FPS %-19s %-28s %6.1f avg, %6.1f 1%% low, %5.2f ms avg frame (%lld frames, %.0f s)", kModeName[b.mode],
            res, b.frames / b.sec, n / slowSec, 1000.0 * b.sec / b.frames, (long long)b.frames, b.sec);
    }
    ReleaseSRWLockShared(&g_fpsLock);
}

// ------------------------------------------------------------------ NVIDIA Reflex
// Native-style Reflex: what a game with built-in Reflex does, done from outside.
//  - NvAPI_D3D_SetSleepMode turns low latency mode (and boost) on for the game's device.
//  - NvAPI_D3D_Sleep runs once per frame at the start of the game's simulation frame, before input is
//    read. The mod hooks the functions the game calls to read input or pump window messages
//    (PeekMessage, raw input, XInput, DirectInput), measures which of them starts each frame on the
//    game thread (one burst of calls per presented frame, on a thread that is not the render thread)
//    and marks the simulation start there. Reflex then sleeps either there (as a game with built-in
//    Reflex does) or right after Present on the render thread: with ReflexSleep=1 the mod measures
//    both in play (driver latency report, input to GPU done) and keeps the lower one. Until a frame
//    start qualifies it sleeps after Present.
//  - Latency markers: SIMULATION_START and INPUT_SAMPLE at that point; SIMULATION_END when the game
//    thread starts its next frame (it has handed the last one to the render thread) or when the render
//    thread starts on it, whichever is first; RENDERSUBMIT_START at the render thread's first D3D call
//    of the frame; RENDERSUBMIT_END and
//    PRESENT_START/END around Present. Present is hooked by an inline detour of dxgi.dll's code (not
//    the swap-chain vtable, which the Steam overlay also patches: two vtable hooks call each other).
// NVAPI is loaded at run time from the driver's nvapi64.dll; struct layouts and interface IDs are those
// of NVIDIA's public NVAPI SDK (nvapi.h / nvapi_interface.h).
namespace nv
{
struct SleepModeParams // NV_SET_SLEEP_MODE_PARAMS_V1
{
    uint32_t version;
    uint8_t lowLatencyMode, lowLatencyBoost;
    uint32_t minimumIntervalUs;
    uint8_t useMarkersToOptimize, useMinQueueTime;
    uint8_t rsvd[30];
};
struct SleepStatusParams // NV_GET_SLEEP_STATUS_PARAMS_V1
{
    uint32_t version;
    uint8_t lowLatencyMode, fsVrr, cplVsyncOn;
    uint32_t sleepIntervalUs;
    uint8_t useGameSleep, fullscreenIFlip, fgMultiplier, dfgControl;
    uint32_t dfgFrameTimeTargetUs;
    uint8_t rsvd[114];
};
enum { SIMULATION_START, SIMULATION_END, RENDERSUBMIT_START, RENDERSUBMIT_END, PRESENT_START, PRESENT_END,
       INPUT_SAMPLE };
struct MarkerParams // NV_LATENCY_MARKER_PARAMS_V1
{
    uint32_t version;
    uint64_t frameID;
    int markerType;
    uint64_t rsvd0;
    uint8_t rsvd[56];
};
struct LatencyResult // NV_LATENCY_RESULT_PARAMS_V1
{
    uint32_t version;
    struct FrameReport
    {
        uint64_t frameID, inputSampleTime, simStartTime, simEndTime, renderSubmitStartTime, renderSubmitEndTime,
            presentStartTime, presentEndTime, driverStartTime, driverEndTime, osRenderQueueStartTime,
            osRenderQueueEndTime, gpuRenderStartTime, gpuRenderEndTime;
        uint32_t gpuActiveRenderTimeUs, gpuFrameTimeUs;
        uint64_t cameraConstructedTime;
        uint32_t crossAdapterCopyTimeUs, aiFrameTimeUs;
        uint8_t rsvd[104];
    } frameReport[64];
    uint8_t rsvd[32];
};
template <class T> static uint32_t Ver(uint32_t v) { return (uint32_t)sizeof(T) | (v << 16); } // MAKE_NVAPI_VERSION
typedef void*(__cdecl* PFN_QueryInterface)(uint32_t id);
typedef int(__cdecl* PFN_Initialize)();
typedef int(__cdecl* PFN_SetSleepMode)(IUnknown*, SleepModeParams*);
typedef int(__cdecl* PFN_GetSleepStatus)(IUnknown*, SleepStatusParams*);
typedef int(__cdecl* PFN_Sleep)(IUnknown*);
typedef int(__cdecl* PFN_SetLatencyMarker)(IUnknown*, MarkerParams*);
typedef int(__cdecl* PFN_GetLatency)(IUnknown*, LatencyResult*);
static PFN_SetSleepMode SetSleepMode;
static PFN_GetSleepStatus GetSleepStatus;
static PFN_Sleep Sleep;
static PFN_SetLatencyMarker SetLatencyMarker;
static PFN_GetLatency GetLatency;
} // namespace nv

static INIT_ONCE g_nvapiOnce = INIT_ONCE_STATIC_INIT;
static bool g_nvapiOk;
static ID3D11Device* volatile g_reflexDev; // the game's device (AddRef'd), set once from the render thread
static int g_reflexApplied = -1;           // mode last applied (-1 = none yet)
static volatile LONG g_reflexActive;       // driver reports low latency mode on

static BOOL CALLBACK InitNvapiOnce(PINIT_ONCE, PVOID, PVOID*)
{
    HMODULE m = LoadLibraryW(L"nvapi64.dll");
    auto qi = m ? (nv::PFN_QueryInterface)GetProcAddress(m, "nvapi_QueryInterface") : nullptr;
    auto init = qi ? (nv::PFN_Initialize)qi(0x0150e828) : nullptr;
    int st = init ? init() : -1;
    if (st == 0)
    {
        nv::SetSleepMode = (nv::PFN_SetSleepMode)qi(0xac1ca9e0);
        nv::GetSleepStatus = (nv::PFN_GetSleepStatus)qi(0xaef96ca1);
        nv::Sleep = (nv::PFN_Sleep)qi(0x852cd1d2);
        nv::SetLatencyMarker = (nv::PFN_SetLatencyMarker)qi(0xd9984c05);
        nv::GetLatency = (nv::PFN_GetLatency)qi(0x1a587f9c);
    }
    g_nvapiOk = nv::SetSleepMode && nv::GetSleepStatus && nv::Sleep && nv::SetLatencyMarker && nv::GetLatency;
    Log("Reflex: NVAPI %s (nvapi64.dll %s, init %d)", g_nvapiOk ? "ready" : "not available", m ? "found" : "missing", st);
    return TRUE;
}

static bool InitNvapi()
{
    InitOnceExecuteOnce(&g_nvapiOnce, InitNvapiOnce, nullptr, nullptr);
    return g_nvapiOk;
}

// The device Reflex talks to: the one whose immediate context runs the game's frame.
static void ReflexSetDevice(ID3D11Device* d)
{
    if (g_reflexDev || !d || !InitNvapi())
        return;
    d->AddRef();
    if (InterlockedCompareExchangePointer((void* volatile*)&g_reflexDev, d, nullptr) != nullptr)
        d->Release();
    else
        Log("Reflex: game device %p", d);
}

static void Marker(int type, uint64_t frame)
{
    nv::MarkerParams p = {};
    p.version = nv::Ver<nv::MarkerParams>(1);
    p.frameID = frame;
    p.markerType = type;
    nv::SetLatencyMarker(g_reflexDev, &p);
}

static bool ReflexStatus(nv::SleepStatusParams& s)
{
    memset(&s, 0, sizeof(s));
    s.version = nv::Ver<nv::SleepStatusParams>(1);
    return g_reflexDev && g_nvapiOk && nv::GetSleepStatus(g_reflexDev, &s) == 0;
}

// Render thread, once per frame (cheap when nothing changed).
static void ApplyReflex()
{
    int want = g_cfg.reflex;
    want |= g_cfg.reflexMarkerOpt << 4; // re-apply when either changes
    if (want == g_reflexApplied || !g_reflexDev)
        return;
    g_reflexApplied = want;
    want &= 15;
    nv::SleepModeParams p = {};
    p.version = nv::Ver<nv::SleepModeParams>(1);
    p.lowLatencyMode = want >= 1;
    p.lowLatencyBoost = want == 2;
    p.useMarkersToOptimize = g_cfg.reflexMarkerOpt != 0;
    int st = nv::SetSleepMode(g_reflexDev, &p);

    nv::SleepStatusParams s;
    bool got = ReflexStatus(s);
    InterlockedExchange(&g_reflexActive, got && s.lowLatencyMode);
    Log("Reflex: %s requested -> SetSleepMode %d; driver low latency %s%s", want == 2 ? "on + boost" : want ? "on" : "off",
        st, !got ? "unknown" : s.lowLatencyMode ? "on" : "off", got && s.cplVsyncOn ? " (control panel forces VSync on)" : "");
}

// ---- frame ids and sleep sites
// One id per simulation frame, handed out where the frame starts. The render thread adopts the newest
// ended one when it starts submitting (or the running one, if the game thread has not started the next
// frame yet); a render frame that finds no new simulation frame gets no markers.
static volatile LONG64 g_simId;    // newest simulation frame started
static volatile LONG64 g_simEnded; // newest simulation frame with SIMULATION_END sent
static uint64_t g_renderId;        // render thread: frame being submitted
static bool g_renderValid;         // render thread: markers are being sent for g_renderId
static volatile DWORD g_ctxTid;    // thread that drives the immediate context
static volatile DWORD g_presentTid;
static double g_lastPresentAt;
static volatile double g_presentDt = 1.0 / 60; // smoothed present interval
static volatile double g_burstGap = 0.004;      // a call after this much quiet starts a new burst

enum { kSrcPeekW, kSrcPeekA, kSrcRawData, kSrcRawBuffer, kSrcXInput, kSrcDiState, kSrcDiData, kSrcCount };
static const char* const kSrcNames[] = {"PeekMessageW", "PeekMessageA", "GetRawInputData", "GetRawInputBuffer",
                                        "XInputGetState", "DirectInput GetDeviceState",
                                        "DirectInput GetDeviceData"};
struct SrcStat
{
    volatile DWORD tid;
    double last;
    volatile LONG64 calls, bursts;
    LONG64 seenBursts; // evaluator snapshot
    int goodWindows;   // consecutive windows with one burst per present
};
static const int kSrcThreads = 16;
static SrcStat g_src[kSrcCount][kSrcThreads];
static volatile LONG g_simSrc = -1, g_simSlot = -1; // chosen frame start (-1 = none: the render thread's)
static volatile LONG g_sleepGame; // 1: Reflex sleeps at the game thread's frame start, 0: after Present

static double g_sleepMs; // time spent in NvAPI_D3D_Sleep since the last status (one thread at a time)
static int g_sleepN;
static void SimEnd(uint64_t id) // SIMULATION_END once per frame, from whichever thread gets there first
{
    for (LONG64 cur = g_simEnded; (uint64_t)cur < id; cur = g_simEnded)
        if (InterlockedCompareExchange64(&g_simEnded, (LONG64)id, cur) == cur)
        {
            Marker(nv::SIMULATION_END, id);
            return;
        }
}

static void ReflexSleep()
{
    double t0 = NowSec();
    nv::Sleep(g_reflexDev);
    g_sleepMs += (NowSec() - t0) * 1000, g_sleepN++;
}

// A simulation frame starts: on the game thread once it is known (where the game reads input), else on
// the render thread after Present. `sleep`: Reflex sleeps here first.
static void SimFrameStart(bool gameThread, bool sleep)
{
    if (gameThread && g_simId)
        SimEnd((uint64_t)g_simId); // the previous frame went to the render thread
    if (sleep)
        ReflexSleep();
    uint64_t id = (uint64_t)InterlockedIncrement64(&g_simId);
    Marker(nv::SIMULATION_START, id);
    Marker(nv::INPUT_SAMPLE, id);
}

// Called first thing in every hooked input / message function.
static void FrameSource(int src)
{
    if (!g_reflexDev || t_inMod)
        return;
    DWORD tid = GetCurrentThreadId();
    SrcStat* row = g_src[src];
    int k = 0;
    for (; k < kSrcThreads; k++)
        if (row[k].tid == tid || (!row[k].tid && InterlockedCompareExchange(&row[k].tid, tid, 0) == 0))
            break;
    if (k == kSrcThreads)
        return;
    SrcStat& s = row[k];
    double t = NowSec();
    bool burst = t - s.last > g_burstGap;
    s.last = t;
    s.calls++;
    if (!burst)
        return;
    s.bursts++;
    if (g_simSrc == src && g_simSlot == k)
    {
        SimFrameStart(true, g_sleepGame != 0);
        s.last = NowSec(); // the sleep itself is not quiet time of the game
    }
}

// Driver latency report: average input (simulation start) -> GPU done over the newest 64 frames
// (only frames from minId on).
static nv::LatencyResult g_lr; // boot thread only
static int LatencyReport(double* sim, double* render, double* gpu, double* total, uint64_t minId = 0)
{
    memset(&g_lr, 0, sizeof(g_lr));
    g_lr.version = nv::Ver<nv::LatencyResult>(1);
    double s = 0, r = 0, g = 0, a = 0;
    int n = 0;
    if (g_reflexDev && nv::GetLatency(g_reflexDev, &g_lr) == 0)
        for (auto& f : g_lr.frameReport)
            if (f.frameID >= minId && f.simStartTime && f.gpuRenderEndTime > f.simStartTime &&
                f.presentEndTime >= f.simStartTime)
            {
                s += (double)(f.simEndTime - f.simStartTime), r += (double)(f.presentStartTime - f.renderSubmitStartTime);
                a += (double)(f.gpuRenderEndTime - f.simStartTime), g += f.gpuActiveRenderTimeUs, n++;
            }
    double k = n ? 1.0 / n / 1000 : 0; // us -> ms
    if (sim)
        *sim = s * k, *render = r * k, *gpu = g * k;
    *total = a * k;
    return n;
}

// Where Reflex sleeps. ReflexSleep=1 (auto) compares both sites in play: 4 rounds of 4 s alternating
// game thread / after Present (2 s to settle, 2 s measured), then keeps the one with lower latency
// unless it costs frame rate. Runs again when the frame start changes, or on command "reflextune".
static int g_tuneStep = -1;
static bool g_tuned, g_tunedGame;
static double g_tuneLat[2], g_tuneFps[2];
static uint64_t g_tuneFrom; // first frame id of the window being measured
static int g_tuneN[2];

static void SetSleepSite()
{
    int m = g_cfg.reflexSleep;
    bool game = g_simSrc >= 0 && (m == 3 || (m == 1 && (g_tuneStep >= 0 ? (g_tuneStep / 2) % 2 == 0 : g_tunedGame)));
    InterlockedExchange(&g_sleepGame, game);
}

static void ReflexTuneTick(bool valid, double fps) // every 2 s
{
    if (g_cfg.reflexSleep != 1 || g_simSrc < 0 || !g_cfg.reflex)
        g_tuneStep = -1;
    else if (!valid)
    {
        if (g_tuneStep > 0)
            g_tuneStep = 0, memset(g_tuneN, 0, sizeof(g_tuneN)), memset(g_tuneLat, 0, sizeof(g_tuneLat)),
            memset(g_tuneFps, 0, sizeof(g_tuneFps)); // loading or paused: start over
    }
    else if (g_tuneStep < 0 && !g_tuned)
    {
        g_tuneStep = 0;
        memset(g_tuneN, 0, sizeof(g_tuneN)), memset(g_tuneLat, 0, sizeof(g_tuneLat)), memset(g_tuneFps, 0, sizeof(g_tuneFps));
        Log("Reflex: comparing sleep on the game thread and after Present (16 s)");
    }
    else if (g_tuneStep >= 0)
    {
        int site = (g_tuneStep / 2) % 2; // 0 game thread, 1 after Present
        double lat = 0;
        if (g_tuneStep % 2 == 1 && LatencyReport(nullptr, nullptr, nullptr, &lat, g_tuneFrom) >= 16)
            g_tuneLat[site] += lat, g_tuneFps[site] += fps, g_tuneN[site]++;
        g_tuneFrom = (uint64_t)g_simId + 1; // the next window counts only frames from here
        if (++g_tuneStep == 8)
        {
            g_tuneStep = -1;
            g_tuned = true;
            for (int i = 0; i < 2; i++)
                if (g_tuneN[i])
                    g_tuneLat[i] /= g_tuneN[i], g_tuneFps[i] /= g_tuneN[i];
            g_tunedGame = g_tuneN[0] && (!g_tuneN[1] || (g_tuneLat[0] <= g_tuneLat[1] * 1.03 &&
                                                       g_tuneFps[0] >= g_tuneFps[1] * 0.95));
            Log("Reflex: game thread %.1f ms at %.0f FPS, after Present %.1f ms at %.0f FPS -> sleep %s",
                g_tuneLat[0], g_tuneFps[0], g_tuneLat[1], g_tuneFps[1], g_tunedGame ? "on the game thread" : "after Present");
        }
    }
    SetSleepSite();
}

// Every 2 s (boot thread): pick the source that starts each simulation frame.
static void EvaluateFrameSources()
{
    static LONG64 lastPresents;
    static double lastT;
    double t = NowSec();
    LONG64 p = g_presents, dp = p - lastPresents;
    double dt = t - lastT;
    lastPresents = p, lastT = t;
    if (dt <= 0 || dp < 40 || dp / dt < 20)
    {
        ReflexTuneTick(false, 0);
        return; // loading, paused or too slow to tell
    }
    struct TuneAfter
    {
        double fps;
        ~TuneAfter() { ReflexTuneTick(true, fps); }
    } tuneAfter{dp / dt};
    int best = -1, bestSlot = -1;
    char line[512];
    int n = 0;
    for (int s = 0; s < kSrcCount; s++)
        for (int k = 0; k < kSrcThreads; k++)
        {
            SrcStat& st = g_src[s][k];
            if (!st.tid)
                continue;
            LONG64 b = st.bursts, db = b - st.seenBursts;
            st.seenBursts = b;
            double ratio = (double)db / dp;
            bool render = st.tid == g_presentTid || st.tid == g_ctxTid;
            st.goodWindows = !render && ratio > 0.9 && ratio < 1.1 ? st.goodWindows + 1 : 0;
            if (st.goodWindows >= 2 && best < 0)
                best = s, bestSlot = k; // sources are in order of preference
            if (n < (int)sizeof(line) - 80)
                n += sprintf_s(line + n, sizeof(line) - n, " %s/t%lu %.2f%s", kSrcNames[s], st.tid, ratio,
                               render ? "(render)" : "");
        }
    if (best == g_simSrc && bestSlot == g_simSlot)
        return;
    // Keep a working source through short dips (menus); give it up after 3 bad windows in a row.
    if (best < 0 && g_simSrc >= 0 && g_src[g_simSrc][g_simSlot].goodWindows == 0)
    {
        static int bad;
        if (++bad < 3)
            return;
        bad = 0;
    }
    else if (best < 0)
        return;
    InterlockedExchange(&g_simSlot, bestSlot);
    InterlockedExchange(&g_simSrc, best);
    g_tuned = false, g_tuneStep = -1; // compare the sleep sites again for the new frame start
    Log("Reflex: frame start %s (bursts per present:%s)",
        best >= 0 ? kSrcNames[best] : "after Present (render thread)", n ? line : " none");
}

// Render thread: first D3D call of a frame (from the context hooks) or Present, whichever comes first.
static void ReflexRenderStart()
{
    if (GetCurrentThreadId() != g_ctxTid)
        return;
    g_rsPending = false;
    uint64_t e = (uint64_t)g_simEnded, s = (uint64_t)g_simId;
    uint64_t id = e > g_renderId ? e : s;
    g_renderValid = id > g_renderId;
    if (!g_renderValid)
        return;
    g_renderId = id;
    SimEnd(id);
    Marker(nv::RENDERSUBMIT_START, id);
}

static thread_local int t_inPresent;

static void ReflexPresent(IDXGISwapChain* sc, bool before)
{
    if (!g_reflexDev)
    {
        ID3D11Device* d = nullptr;
        if (sc && SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&d)))
            ReflexSetDevice(d), d->Release();
        if (!g_reflexDev)
            return;
    }
    if (before)
    {
        ApplyReflex();
        if (!g_ctxTid)
            g_ctxTid = GetCurrentThreadId();
        if (g_rsPending)
            ReflexRenderStart();
        if (g_renderValid)
            Marker(nv::RENDERSUBMIT_END, g_renderId), Marker(nv::PRESENT_START, g_renderId);
        return;
    }
    if (g_renderValid)
        Marker(nv::PRESENT_END, g_renderId);
    double t = NowSec();
    if (g_lastPresentAt > 0)
    {
        NoteFrameTime(t - g_lastPresentAt);
        double dt = std::min(t - g_lastPresentAt, 0.25);
        g_presentDt = g_presentDt * 0.95 + dt * 0.05;
        g_burstGap = std::min(std::max(g_presentDt * 0.3, 0.0003), 0.0015); // a pump loop is far tighter
    }
    g_lastPresentAt = t;
    g_presentTid = GetCurrentThreadId();
    InterlockedIncrement64(&g_presents);
    bool sleepHere = g_cfg.reflexSleep != 0 && !g_sleepGame;
    if (g_simSrc < 0)
        SimFrameStart(false, sleepHere); // the render thread's next frame starts here
    else if (sleepHere)
        ReflexSleep();
    g_rsPending = true;
}

typedef HRESULT(STDMETHODCALLTYPE* PFN_Present)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_Present1)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
static PFN_Present g_origPresent;
static PFN_Present1 g_origPresent1;

static HRESULT STDMETHODCALLTYPE Hk_Present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    bool mark = !t_inPresent++ && !(flags & DXGI_PRESENT_TEST);
    if (mark)
        ReflexPresent(sc, true);
    HRESULT hr = g_origPresent(sc, sync, flags);
    if (mark)
        ReflexPresent(sc, false);
    t_inPresent--;
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hk_Present1(IDXGISwapChain1* sc, UINT sync, UINT flags,
                                             const DXGI_PRESENT_PARAMETERS* pp)
{
    bool mark = !t_inPresent++ && !(flags & DXGI_PRESENT_TEST);
    if (mark)
        ReflexPresent(sc, true);
    HRESULT hr = g_origPresent1(sc, sync, flags, pp);
    if (mark)
        ReflexPresent(sc, false);
    t_inPresent--;
    return hr;
}

// ---- input / message hooks (frame start candidates)
typedef BOOL(WINAPI* PFN_PeekMessage)(LPMSG, HWND, UINT, UINT, UINT);
typedef UINT(WINAPI* PFN_GetRawInputData)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
typedef UINT(WINAPI* PFN_GetRawInputBuffer)(PRAWINPUT, PUINT, UINT);
typedef DWORD(WINAPI* PFN_XInputGetState)(DWORD, void*);
static PFN_PeekMessage g_origPeekW, g_origPeekA;
static PFN_GetRawInputData g_origRawData;
static PFN_GetRawInputBuffer g_origRawBuffer;

static BOOL WINAPI Hk_PeekMessageW(LPMSG m, HWND h, UINT a, UINT b, UINT r)
{
    FrameSource(kSrcPeekW);
    return g_origPeekW(m, h, a, b, r);
}
static BOOL WINAPI Hk_PeekMessageA(LPMSG m, HWND h, UINT a, UINT b, UINT r)
{
    FrameSource(kSrcPeekA);
    return g_origPeekA(m, h, a, b, r);
}
static UINT WINAPI Hk_GetRawInputData(HRAWINPUT ri, UINT cmd, LPVOID d, PUINT sz, UINT hs)
{
    FrameSource(kSrcRawData);
    return g_origRawData(ri, cmd, d, sz, hs);
}
static UINT WINAPI Hk_GetRawInputBuffer(PRAWINPUT d, PUINT sz, UINT hs)
{
    FrameSource(kSrcRawBuffer);
    return g_origRawBuffer(d, sz, hs);
}
// XInput can come from several DLLs, DirectInput devices from A and W interfaces: one detour per target.
template <int N> struct XInputHook
{
    static PFN_XInputGetState orig;
    static DWORD WINAPI Fn(DWORD i, void* s)
    {
        FrameSource(kSrcXInput);
        return orig(i, s);
    }
};
template <int N> PFN_XInputGetState XInputHook<N>::orig;

typedef HRESULT(STDMETHODCALLTYPE* PFN_DiState)(IUnknown*, DWORD, LPVOID);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DiData)(IUnknown*, DWORD, void*, LPDWORD, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_DiCreateDevice)(IUnknown*, REFGUID, IUnknown**, IUnknown*);
typedef HRESULT(WINAPI* PFN_DirectInput8Create)(HINSTANCE, DWORD, REFIID, LPVOID*, IUnknown*);
template <int N> struct DiHook
{
    static PFN_DiState origState;
    static PFN_DiData origData;
    static PFN_DiCreateDevice origCreate;
    static HRESULT STDMETHODCALLTYPE State(IUnknown* d, DWORD n, LPVOID p)
    {
        FrameSource(kSrcDiState);
        return origState(d, n, p);
    }
    static HRESULT STDMETHODCALLTYPE Data(IUnknown* d, DWORD cb, void* p, LPDWORD n, DWORD f)
    {
        FrameSource(kSrcDiData);
        return origData(d, cb, p, n, f);
    }
    static HRESULT STDMETHODCALLTYPE Create(IUnknown* di, REFGUID g, IUnknown** dev, IUnknown* o);
};
template <int N> PFN_DiState DiHook<N>::origState;
template <int N> PFN_DiData DiHook<N>::origData;
template <int N> PFN_DiCreateDevice DiHook<N>::origCreate;

static SRWLOCK g_hookLock = SRWLOCK_INIT;
static void* g_hooked[32];
static int g_hookedCount;

// Detours `target` once (MinHook). Later calls for the same target do nothing.
static bool Detour(void* target, void* hook, void** orig, const char* what)
{
    if (!target)
        return false;
    AcquireSRWLockExclusive(&g_hookLock);
    bool done = false;
    for (int i = 0; i < g_hookedCount; i++)
        done |= g_hooked[i] == target;
    MH_STATUS st = MH_OK;
    if (!done && g_hookedCount < 32)
    {
        st = MH_CreateHook(target, hook, orig);
        if (st == MH_OK)
            st = MH_EnableHook(target);
        if (st == MH_OK)
            g_hooked[g_hookedCount++] = target;
    }
    ReleaseSRWLockExclusive(&g_hookLock);
    if (!done)
    {
        HMODULE m = nullptr;
        wchar_t mod[MAX_PATH] = L"?";
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCWSTR)target, &m))
            GetModuleFileNameW(m, mod, MAX_PATH);
        const wchar_t* base = wcsrchr(mod, L'\\');
        Log("Hook %s at %p (%S): %s", what, target, base ? base + 1 : mod, st == MH_OK ? "ok" : MH_StatusToString(st));
    }
    return st == MH_OK;
}

static void HookDiDevice(IUnknown* dev);
template <int N>
HRESULT STDMETHODCALLTYPE DiHook<N>::Create(IUnknown* di, REFGUID g, IUnknown** dev, IUnknown* o)
{
    HRESULT hr = origCreate(di, g, dev, o);
    if (SUCCEEDED(hr) && dev && *dev)
        HookDiDevice(*dev);
    return hr;
}

// Each DiHook instance serves one target function: the A and W interfaces have their own tables.
static SRWLOCK g_diLock = SRWLOCK_INIT;
static void *g_diStateT[2], *g_diDataT[2], *g_diCreateT[2];
static int DiSlot(void* t, void** used) // instance for target t: 0 or 1, -1 = hooked already or none left
{
    AcquireSRWLockExclusive(&g_diLock);
    int r = -1;
    if (used[0] != t && used[1] != t)
        for (int i = 0; i < 2 && r < 0; i++)
            if (!used[i])
                used[i] = t, r = i;
    ReleaseSRWLockExclusive(&g_diLock);
    return r;
}

// IDirectInputDevice8: GetDeviceState = slot 9, GetDeviceData = slot 10.
static void HookDiDevice(IUnknown* dev)
{
    void** vt = *(void***)dev;
    int a = DiSlot(vt[9], g_diStateT), b = DiSlot(vt[10], g_diDataT);
    if (a == 0)
        Detour(vt[9], (void*)DiHook<0>::State, (void**)&DiHook<0>::origState, "DirectInput GetDeviceState");
    if (a == 1)
        Detour(vt[9], (void*)DiHook<1>::State, (void**)&DiHook<1>::origState, "DirectInput GetDeviceState (2)");
    if (b == 0)
        Detour(vt[10], (void*)DiHook<0>::Data, (void**)&DiHook<0>::origData, "DirectInput GetDeviceData");
    if (b == 1)
        Detour(vt[10], (void*)DiHook<1>::Data, (void**)&DiHook<1>::origData, "DirectInput GetDeviceData (2)");
}

static PFN_DirectInput8Create g_origDi8Create;
static HRESULT WINAPI Hk_DirectInput8Create(HINSTANCE h, DWORD v, REFIID iid, LPVOID* out, IUnknown* o)
{
    HRESULT hr = g_origDi8Create(h, v, iid, out, o);
    if (SUCCEEDED(hr) && out && *out)
    {
        void** vt = *(void***)*out; // IDirectInput8: CreateDevice = slot 3
        int a = DiSlot(vt[3], g_diCreateT);
        if (a == 0)
            Detour(vt[3], (void*)DiHook<0>::Create, (void**)&DiHook<0>::origCreate, "DirectInput CreateDevice");
        if (a == 1)
            Detour(vt[3], (void*)DiHook<1>::Create, (void**)&DiHook<1>::origCreate, "DirectInput CreateDevice (2)");
    }
    return hr;
}

// XInput DLLs may load late: called at start and again every few seconds.
static void HookXInput()
{
    static const wchar_t* const kDlls[] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};
    static bool tried[3];
    void* hooks[3] = {(void*)XInputHook<0>::Fn, (void*)XInputHook<1>::Fn, (void*)XInputHook<2>::Fn};
    void** origs[3] = {(void**)&XInputHook<0>::orig, (void**)&XInputHook<1>::orig, (void**)&XInputHook<2>::orig};
    for (int i = 0; i < 3; i++)
        if (!tried[i])
            if (HMODULE m = GetModuleHandleW(kDlls[i]))
            {
                tried[i] = true;
                Detour((void*)GetProcAddress(m, "XInputGetState"), hooks[i], origs[i], "XInputGetState");
            }
}

// Present / Present1 code inside dxgi.dll, read from a throwaway swap chain.
static void HookPresent(PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN createSc)
{
    HWND w = CreateWindowExW(0, L"STATIC", L"NFSHeatDLSS", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferDesc.Width = sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 1;
    sd.OutputWindow = w;
    sd.Windowed = TRUE;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    HRESULT hr = E_FAIL;
    if (w && createSc)
    {
        InModScope g;
        hr = createSc(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &sd, &sc, &dev,
                      nullptr, nullptr);
    }
    if (SUCCEEDED(hr) && sc)
    {
        void** vt = *(void***)sc;
        Detour(vt[8], (void*)Hk_Present, (void**)&g_origPresent, "IDXGISwapChain::Present");
        IDXGISwapChain1* sc1 = nullptr;
        if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), (void**)&sc1)))
        {
            Detour((*(void***)sc1)[22], (void*)Hk_Present1, (void**)&g_origPresent1, "IDXGISwapChain1::Present1");
            sc1->Release();
        }
    }
    else
        Log("Reflex: no swap chain for the Present hook (%08lX): markers and sleep after Present are off", hr);
    SafeRelease(sc);
    SafeRelease(dev);
    if (w)
        DestroyWindow(w);
}

static void InstallReflexHooks(PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN createSc)
{
    if (!g_cfg.reflexSleep && !g_cfg.reflex)
        return;
    MH_STATUS st = MH_Initialize();
    if (st != MH_OK)
    {
        Log("Reflex: MinHook init failed (%s)", MH_StatusToString(st));
        return;
    }
    HookPresent(createSc);
    HMODULE u = GetModuleHandleW(L"user32.dll");
    Detour((void*)GetProcAddress(u, "PeekMessageW"), (void*)Hk_PeekMessageW, (void**)&g_origPeekW, "PeekMessageW");
    Detour((void*)GetProcAddress(u, "PeekMessageA"), (void*)Hk_PeekMessageA, (void**)&g_origPeekA, "PeekMessageA");
    Detour((void*)GetProcAddress(u, "GetRawInputData"), (void*)Hk_GetRawInputData, (void**)&g_origRawData,
           "GetRawInputData");
    Detour((void*)GetProcAddress(u, "GetRawInputBuffer"), (void*)Hk_GetRawInputBuffer, (void**)&g_origRawBuffer,
           "GetRawInputBuffer");
    // DirectInput8Create of the system dinput8.dll (when the mod is dinput8.dll, that is g_realDll).
    HMODULE di = g_thunkTargets[0] != (void*)ThunkMissing ? g_realDll : GetModuleHandleW(L"dinput8.dll");
    if (di && di != g_self)
        Detour((void*)GetProcAddress(di, "DirectInput8Create"), (void*)Hk_DirectInput8Create,
               (void**)&g_origDi8Create, "DirectInput8Create");
    HookXInput();
}

// Status line: Reflex state and the driver's latency report (averages over the last 64 frames).
static void LogReflex()
{
    nv::SleepStatusParams rs;
    if (!ReflexStatus(rs))
        return;
    double sim, render, gpu, total;
    int n = LatencyReport(&sim, &render, &gpu, &total);
    Log("Reflex: mode %d, frame start %s, sleep %s, driver low latency %s, game sleep %s, sleep interval %u us, "
        "fullscreen VRR %d, control panel VSync %d, Reflex sleep %.2f ms per frame; %d frames: sim %.2f ms, "
        "render submit %.2f ms, GPU %.2f ms, input -> GPU done %.2f ms",
        g_reflexApplied & 15, g_simSrc >= 0 ? kSrcNames[g_simSrc] : "render thread",
        g_cfg.reflexSleep == 0 ? "in the driver" : g_sleepGame ? "on the game thread" : "after Present",
        rs.lowLatencyMode ? "on" : "off", rs.useGameSleep ? "yes" : "no", rs.sleepIntervalUs, rs.fsVrr, rs.cplVsyncOn,
        g_sleepN ? g_sleepMs / g_sleepN : 0.0, n, sim, render, gpu, total);
    const auto& f = g_lr.frameReport[63]; // newest frame, times relative to its simulation start (ms)
    if (n && f.simStartTime)
    {
        auto r = [&](uint64_t x) { return x ? ((double)x - (double)f.simStartTime) / 1000 : -1.0; };
        Log("Reflex: frame %llu: input %.2f, sim end %.2f, submit %.2f-%.2f, present %.2f-%.2f, driver %.2f-%.2f, "
            "OS queue %.2f-%.2f, GPU %.2f-%.2f ms", f.frameID, r(f.inputSampleTime), r(f.simEndTime),
            r(f.renderSubmitStartTime), r(f.renderSubmitEndTime), r(f.presentStartTime), r(f.presentEndTime),
            r(f.driverStartTime), r(f.driverEndTime), r(f.osRenderQueueStartTime), r(f.osRenderQueueEndTime),
            r(f.gpuRenderStartTime), r(f.gpuRenderEndTime));
    }
    g_sleepMs = 0, g_sleepN = 0;
}

static void STDMETHODCALLTYPE Hk_Dispatch(ID3D11DeviceContext* c, UINT x, UINT y, UINT z)
{
    if (g_rsPending)
        ReflexRenderStart();
    if (!t_inMod && (g_taaCount || g_finalCount))
    {
        ID3D11ComputeShader* cs = nullptr;
        c->CSGetShader(&cs, nullptr, nullptr);
        bool taa = IsTaaShader(cs);
        int finKind = taa ? 0 : FinalShaderKind(cs);
        bool fin = finKind != 0;
        SafeRelease(cs);
        if (taa)
        {
            bool imm = c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
            if (imm)
                GpuMark(c, 0, false, false);
            double t0 = NowSec();
            bool mod = RunDlss(c, x, y);
            if (mod)
                g_cpuModMs += (NowSec() - t0) * 1000.0, g_cpuModN++;
            else
                ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, x, y, z);
            if (imm)
            {
                ID3D11UnorderedAccessView* u = nullptr;
                c->CSGetUnorderedAccessViews(2, 1, &u);
                D3D11_TEXTURE2D_DESC d = {};
                ID3D11Resource* r = ViewResource(u, &d);
                SafeRelease(r), SafeRelease(u);
                g_taaW = d.Width;
                NoteFrame(!mod ? 0 : g_upf.pending ? 2 : 1, d.Width, d.Height);
            }
            if (imm)
                GpuMark(c, 0, true, mod);
            return;
        }
        if (fin)
        {
            g_nFinal++;
            g_ctxTid = GetCurrentThreadId();
            if (!g_reflexDev)
            {
                ID3D11Device* d = nullptr;
                c->GetDevice(&d);
                ReflexSetDevice(d);
                SafeRelease(d);
            }
            ApplyReflex();
            NoteFinalPass(c, finKind);
            bool up = g_upf.pending;
            g_upf.pending = false;
            GpuMark(c, 1, false, false);
            double t0 = NowSec();
            if (up && finKind != 3 && RunFinal(c))
            {
                g_cpuModMs += (NowSec() - t0) * 1000.0;
                GpuMark(c, 1, true, true);
                DrawOverlay(c);
                return;
            }
            bool diag = g_wantFinalDiag > 0 && InterlockedDecrement(&g_wantFinalDiag) >= 0;
            if (diag)
                FinalPassDiag(c, x, y, false);
            ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, x, y, z);
            GpuMark(c, 1, true, false);
            if (diag)
                FinalPassDiag(c, x, y, true);
            DrawOverlay(c);
            return;
        }
    }
    ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, x, y, z);
}

// ------------------------------------------------------------------ texture LOD bias while upscaling
// The game picks texture mips for its render resolution; DLSS outputs more detail, so samplers get
// MipLODBias += log2(render / output). Biased copies are cached per game sampler (render thread only).
typedef void(STDMETHODCALLTYPE* PFN_SetSamplers)(ID3D11DeviceContext*, UINT, UINT, ID3D11SamplerState* const*);
static float g_mipBiasNow; // set by the TAA hook when upscaling, 0 otherwise
static struct
{
    ID3D11SamplerState *src, *dst;
    float bias;
} g_samplerCache[4096];
static int g_samplerCacheCount;
static volatile LONG64 g_nBiasedSamplers;

static ID3D11SamplerState* BiasedSampler(ID3D11SamplerState* s)
{
    if (!s)
        return s;
    if (g_samplerCacheCount > 3000)
    {
        for (auto& e : g_samplerCache)
        {
            if (e.dst && e.dst != e.src)
                e.dst->Release();
            e = {};
        }
        g_samplerCacheCount = 0;
    }
    uint32_t bk;
    memcpy(&bk, &g_mipBiasNow, 4);
    size_t i = (((uintptr_t)s >> 4) ^ bk) * 2654435761u % 4096;
    for (;; i = (i + 1) % 4096)
    {
        if (g_samplerCache[i].src == s && g_samplerCache[i].bias == g_mipBiasNow)
            return g_samplerCache[i].dst;
        if (!g_samplerCache[i].src)
            break;
    }
    D3D11_SAMPLER_DESC d;
    s->GetDesc(&d);
    ID3D11SamplerState* out = s;
    bool comparison = (d.Filter & 0x80) != 0, aniso = (d.Filter & 0x40) != 0, mipLinear = (d.Filter & 1) != 0;
    if (!comparison && (aniso || mipLinear) && d.MaxLOD > 0.0f)
    {
        d.MipLODBias = std::max(-16.0f, std::min(15.99f, d.MipLODBias + g_mipBiasNow));
        ID3D11Device* dev = nullptr;
        s->GetDevice(&dev);
        ID3D11SamplerState* b = nullptr;
        InModScope guard;
        if (dev && SUCCEEDED(dev->CreateSamplerState(&d, &b)))
            out = b, g_nBiasedSamplers++;
        SafeRelease(dev);
    }
    g_samplerCache[i] = {s, out, g_mipBiasNow};
    g_samplerCacheCount++;
    return out;
}

template <int Slot> static void STDMETHODCALLTYPE Hk_SetSamplers(ID3D11DeviceContext* c, UINT start, UINT n,
                                                                  ID3D11SamplerState* const* s)
{
    auto orig = (PFN_SetSamplers)g_tmplImm.orig[Slot];
    if (g_mipBiasNow == 0.0f || t_inMod || !s || n > 16 || c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
        return orig(c, start, n, s);
    ID3D11SamplerState* tmp[16];
    for (UINT i = 0; i < n; i++)
        tmp[i] = BiasedSampler(s[i]);
    orig(c, start, n, tmp);
}

static const struct
{
    int slot;
    void* hook;
} kCtxHooks[] = {
    {10, (void*)Hk_SetSamplers<10>}, // PSSetSamplers
    {70, (void*)Hk_SetSamplers<70>}, // CSSetSamplers
    {C_Map, (void*)Hk_Map},
    {C_Unmap, (void*)Hk_Unmap},
    {C_Dispatch, (void*)Hk_Dispatch},
};
static const int kTableSlots = 117;

// d3d11 keeps a per-object copy of the context vtable and refreshes slots from a static template in its
// .rdata on every Flush, so the template is patched (found by matching a fresh context's table).
static bool FindTemplate(ID3D11DeviceContext* c, CtxTemplate& t)
{
    void** live = *(void***)c;
    uint8_t* base = (uint8_t*)GetModuleHandleW(L"d3d11.dll");
    if (!base)
        return false;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
    void** best = nullptr;
    int bestScore = 0;
    for (int s = 0; s < nt->FileHeader.NumberOfSections; s++)
    {
        if (sh[s].Characteristics & IMAGE_SCN_MEM_EXECUTE)
            continue;
        uint8_t* p = base + sh[s].VirtualAddress;
        uint8_t* e = p + sh[s].Misc.VirtualSize;
        for (void** q = (void**)p + C_Dispatch; (uint8_t*)(q - C_Dispatch + kTableSlots) <= e; q++)
        {
            if (*q != live[C_Dispatch])
                continue;
            void** tb = q - C_Dispatch;
            int score = 0;
            for (int i = 0; i < kTableSlots; i++)
                score += tb[i] == live[i];
            if (score > bestScore)
                bestScore = score, best = tb;
        }
    }
    if (!best || bestScore < 100)
    {
        Log("ERROR: immediate context template not found (best match %d/%d)", bestScore, kTableSlots);
        return false;
    }
    t.table = best;
    t.found = true;
    Log("Immediate context template at d3d11+0x%llX (%d/%d slots match)", (unsigned long long)((uint8_t*)best - base),
        bestScore, kTableSlots);
    return true;
}

static void PatchTemplate(CtxTemplate& t, ID3D11DeviceContext* c)
{
    void** live = *(void***)c;
    for (auto& h : kCtxHooks)
    {
        void** slot = &t.table[h.slot];
        if (*slot == h.hook)
            continue;
        if (*slot != live[h.slot])
        {
            Log("Template slot %d differs from the live table - not hooked", h.slot);
            continue;
        }
        t.orig[h.slot] = *slot;
        MemoryBarrier();
        DWORD old;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
        {
            *slot = h.hook;
            VirtualProtect(slot, sizeof(void*), old, &old);
        }
    }
}

// Patches a context's own table where it currently holds the template value.
static void HookContext(ID3D11DeviceContext* ctx)
{
    if (!ctx || ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || !g_tmplImm.found)
        return;
    void** vt = *(void***)ctx;
    AcquireSRWLockExclusive(&g_vtLock);
    for (auto& h : kCtxHooks)
        if (g_tmplImm.orig[h.slot] && vt[h.slot] == g_tmplImm.orig[h.slot])
        {
            DWORD old;
            if (VirtualProtect(&vt[h.slot], sizeof(void*), PAGE_READWRITE, &old))
            {
                vt[h.slot] = h.hook;
                VirtualProtect(&vt[h.slot], sizeof(void*), old, &old);
            }
        }
    ReleaseSRWLockExclusive(&g_vtLock);
}

// ================================================================== D3D11 device hooks
enum
{
    D_CreateComputeShader = 18,
    D_GetImmediateContext = 40,
};
typedef HRESULT(STDMETHODCALLTYPE* PFN_CreateShader)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, void**);
typedef void(STDMETHODCALLTYPE* PFN_GetImmediateContext)(ID3D11Device*, ID3D11DeviceContext**);

static HRESULT STDMETHODCALLTYPE Hk_CreateComputeShader(ID3D11Device* d, const void* code, SIZE_T len,
                                                        ID3D11ClassLinkage* l, void** out)
{
    HRESULT hr = ((PFN_CreateShader)Orig(d, D_CreateComputeShader))(d, code, len, l, out);
    if (SUCCEEDED(hr) && out && *out && !t_inMod)
        RegisterComputeShader(code, len, *out), RegisterFinalShader(code, len, *out);
    return hr;
}

static void STDMETHODCALLTYPE Hk_GetImmediateContext(ID3D11Device* d, ID3D11DeviceContext** out)
{
    ((PFN_GetImmediateContext)Orig(d, D_GetImmediateContext))(d, out);
    if (out && *out)
        HookContext(*out);
}

static void HookDeviceVtable(ID3D11Device* dev)
{
    AcquireSRWLockExclusive(&g_vtLock);
    VtRec* r = RecCreate(*(void***)dev);
    if (r)
    {
        PatchSlot(r, D_CreateComputeShader, (void*)Hk_CreateComputeShader);
        PatchSlot(r, D_GetImmediateContext, (void*)Hk_GetImmediateContext);
    }
    ReleaseSRWLockExclusive(&g_vtLock);
}

// ================================================================== D3D11CreateDevice interception
// Frostbite copies context method pointers at device creation, so the new device and its immediate
// context are hooked before the game gets them back (export table + stored pointers in the exe).
static PFN_D3D11_CREATE_DEVICE g_realCreateDevice;
static PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN g_realCreateDeviceSc;
static ID3D11Device* g_gameDevice;

static void OnDeviceCreated(const char* fn, HRESULT hr, ID3D11Device** dev, ID3D11DeviceContext** ctx, UINT flags)
{
    Log("%s(flags %X) -> %08lX device %p", fn, flags, hr, dev ? *dev : nullptr);
    if (FAILED(hr) || !dev || !*dev)
        return;
    HookDeviceVtable(*dev);
    ID3D11DeviceContext* imm = nullptr;
    (*dev)->GetImmediateContext(&imm);
    HookContext(imm);
    SafeRelease(imm);
    if (ctx && *ctx)
        HookContext(*ctx);
}

static HRESULT WINAPI Hk_D3D11CreateDevice(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT flags,
                                           const D3D_FEATURE_LEVEL* fl, UINT n, UINT sdk, ID3D11Device** dev,
                                           D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx)
{
    HRESULT hr = g_realCreateDevice(a, t, sw, flags, fl, n, sdk, dev, got, ctx);
    if (!t_inMod)
        OnDeviceCreated("D3D11CreateDevice", hr, dev, ctx, flags);
    return hr;
}

static HRESULT WINAPI Hk_D3D11CreateDeviceAndSwapChain(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT flags,
                                                       const D3D_FEATURE_LEVEL* fl, UINT n, UINT sdk,
                                                       const DXGI_SWAP_CHAIN_DESC* sd, IDXGISwapChain** sc,
                                                       ID3D11Device** dev, D3D_FEATURE_LEVEL* got,
                                                       ID3D11DeviceContext** ctx)
{
    HRESULT hr = g_realCreateDeviceSc(a, t, sw, flags, fl, n, sdk, sd, sc, dev, got, ctx);
    if (!t_inMod)
        OnDeviceCreated("D3D11CreateDeviceAndSwapChain", hr, dev, ctx, flags);
    return hr;
}

static uint8_t* StubAbove(uint8_t* base, uint32_t imageSize, void* target)
{
    static uint8_t* page;
    static size_t used;
    if (!page)
    {
        for (uintptr_t a = ((uintptr_t)base + imageSize + 0xFFFF) & ~(uintptr_t)0xFFFF;
             a < (uintptr_t)base + 0x7FFF0000ull; a += 0x10000)
        {
            page = (uint8_t*)VirtualAlloc((void*)a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (page)
                break;
        }
        if (!page)
            return nullptr;
    }
    if (used + 16 > 0x1000)
        return nullptr;
    uint8_t* s = page + used;
    used += 16;
    s[0] = 0xFF;
    s[1] = 0x25;
    *(int32_t*)(s + 2) = 0;
    *(void**)(s + 6) = target;
    FlushInstructionCache(GetCurrentProcess(), s, 16);
    return s;
}

static bool PatchExport(HMODULE mod, const char* name, void* hook)
{
    uint8_t* base = (uint8_t*)mod;
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd.VirtualAddress)
        return false;
    IMAGE_EXPORT_DIRECTORY* ed = (IMAGE_EXPORT_DIRECTORY*)(base + dd.VirtualAddress);
    uint32_t* names = (uint32_t*)(base + ed->AddressOfNames);
    uint16_t* ords = (uint16_t*)(base + ed->AddressOfNameOrdinals);
    uint32_t* funcs = (uint32_t*)(base + ed->AddressOfFunctions);
    for (DWORD i = 0; i < ed->NumberOfNames; i++)
    {
        if (strcmp((const char*)(base + names[i]), name) != 0)
            continue;
        uint8_t* stub = StubAbove(base, nt->OptionalHeader.SizeOfImage, hook);
        if (!stub)
            return false;
        uint32_t* slot = &funcs[ords[i]];
        DWORD old;
        if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
            return false;
        *slot = (uint32_t)(stub - base);
        VirtualProtect(slot, 4, old, &old);
        return true;
    }
    return false;
}

static int PatchGamePointers(void* const* real, void* const* hook, int count)
{
    uint8_t* base = (uint8_t*)GetModuleHandleW(nullptr);
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    uint8_t* end = base + nt->OptionalHeader.SizeOfImage;
    int patched = 0;
    for (uint8_t* p = base; p < end;)
    {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery(p, &mi, sizeof(mi)))
            break;
        uint8_t* rEnd = (uint8_t*)mi.BaseAddress + mi.RegionSize;
        if (rEnd > end)
            rEnd = end;
        DWORD pr = mi.Protect & 0xFF;
        bool readable = mi.State == MEM_COMMIT && !(mi.Protect & PAGE_GUARD) && pr != PAGE_NOACCESS && pr != PAGE_EXECUTE;
        if (readable)
            for (void** q = (void**)mi.BaseAddress; (uint8_t*)(q + 1) <= rEnd; q++)
                for (int i = 0; i < count; i++)
                    if (*q == real[i])
                    {
                        DWORD old;
                        if (VirtualProtect(q, sizeof(void*), PAGE_READWRITE, &old))
                        {
                            *q = hook[i];
                            VirtualProtect(q, sizeof(void*), old, &old);
                            patched++;
                        }
                    }
        p = rEnd;
    }
    return patched;
}

static void HookDeviceCreation(HMODULE d3d11)
{
    g_realCreateDevice = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(d3d11, "D3D11CreateDevice");
    g_realCreateDeviceSc = (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain");
    if (!g_realCreateDevice || !g_realCreateDeviceSc)
        return;
    bool a = PatchExport(d3d11, "D3D11CreateDevice", (void*)Hk_D3D11CreateDevice);
    bool b = PatchExport(d3d11, "D3D11CreateDeviceAndSwapChain", (void*)Hk_D3D11CreateDeviceAndSwapChain);
    void* real[2] = {(void*)g_realCreateDevice, (void*)g_realCreateDeviceSc};
    void* hook[2] = {(void*)Hk_D3D11CreateDevice, (void*)Hk_D3D11CreateDeviceAndSwapChain};
    int n = PatchGamePointers(real, hook, 2);
    Log("Device creation hooks: export table %s/%s, %d stored game pointer(s) replaced", a ? "ok" : "FAILED",
        b ? "ok" : "FAILED", n);
}

// ================================================================== PNG snapshot (debug)
static uint32_t Crc32(const uint8_t* p, size_t n, uint32_t c = 0)
{
    static uint32_t tab[256];
    if (!tab[1])
        for (uint32_t i = 0; i < 256; i++)
        {
            uint32_t v = i;
            for (int k = 0; k < 8; k++)
                v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            tab[i] = v;
        }
    c = ~c;
    for (size_t i = 0; i < n; i++)
        c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

static void PutBE(std::vector<uint8_t>& v, uint32_t x)
{
    v.push_back(x >> 24), v.push_back(x >> 16), v.push_back(x >> 8), v.push_back(x);
}

static void PngChunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
    PutBE(out, (uint32_t)data.size());
    std::vector<uint8_t> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    PutBE(out, Crc32(td.data(), td.size()));
}

// RGB8 rows -> PNG with stored (uncompressed) deflate blocks.
static bool WritePng(const wchar_t* path, const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h)
{
    std::vector<uint8_t> raw;
    raw.reserve((size_t)(w * 3 + 1) * h);
    for (uint32_t y = 0; y < h; y++)
    {
        raw.push_back(0);
        raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    for (size_t i = 0; i < raw.size(); i += 65535)
    {
        size_t n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size() ? 1 : 0);
        z.push_back(n & 0xFF), z.push_back(n >> 8), z.push_back(~n & 0xFF), z.push_back((~n >> 8) & 0xFF);
        z.insert(z.end(), raw.begin() + i, raw.begin() + i + n);
    }
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw)
        a = (a + c) % 65521, b = (b + a) % 65521;
    PutBE(z, (b << 16) | a);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, ihdr;
    PutBE(ihdr, w), PutBE(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    PngChunk(png, "IHDR", ihdr);
    PngChunk(png, "IDAT", z);
    PngChunk(png, "IEND", {});
    FILE* f = nullptr;
    if (_wfopen_s(&f, path, L"wb") || !f)
        return false;
    fwrite(png.data(), 1, png.size(), f);
    fclose(f);
    return true;
}

static float HalfToFloat(uint16_t h)
{
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? 65504.0f : ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -v : v;
}

// Reads a 2D texture back as floats (RGBA16F -> 4 channels, RG16F -> 2). Stalls the GPU once.
static bool ReadTexture(ID3D11DeviceContext* c, ID3D11Resource* tex, DXGI_FORMAT fmt, int ch, std::vector<float>& out,
                        uint32_t& w, uint32_t& h)
{
    ID3D11Texture2D* t2 = nullptr;
    if (!tex || FAILED(tex->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2)))
        return false;
    D3D11_TEXTURE2D_DESC d;
    t2->GetDesc(&d);
    t2->Release();
    D3D11_TEXTURE2D_DESC sd = {d.Width, d.Height, 1, 1, fmt, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Device* dev = nullptr;
    c->GetDevice(&dev);
    ID3D11Texture2D* st = nullptr;
    HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &st);
    dev->Release();
    if (FAILED(hr))
    {
        Log("Readback: staging texture failed %08lX", hr);
        return false;
    }
    c->CopyResource(st, tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m)))
    {
        st->Release();
        return false;
    }
    w = d.Width, h = d.Height;
    out.resize((size_t)w * h * ch);
    for (uint32_t y = 0; y < h; y++)
    {
        const uint16_t* row = (const uint16_t*)((const uint8_t*)m.pData + (size_t)y * m.RowPitch);
        for (size_t i = 0; i < (size_t)w * ch; i++)
            out[(size_t)y * w * ch + i] = HalfToFloat(row[i]);
    }
    c->Unmap(st, 0);
    st->Release();
    return true;
}

static inline float Lum(const float* p) { return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }

// Exposure that maps the image's log-average luminance to 0.18.
static float AutoExposure(const std::vector<float>& rgba)
{
    double logSum = 0;
    size_t n = rgba.size() / 4, used = 0;
    for (size_t i = 0; i < n; i++)
    {
        float l = Lum(&rgba[i * 4]);
        if (l >= 0 && l < 1e30f)
            logSum += log(1e-4 + l), used++;
    }
    return used ? (float)(0.18 / exp(logSum / used)) : 1.0f;
}

static void SaveRgbaPng(const std::vector<float>& rgba, uint32_t w, uint32_t h, float exposure, const wchar_t* path)
{
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++)
        for (int k = 0; k < 3; k++)
        {
            float v = rgba[i * 4 + k];
            v = (v >= 0 && v < 1e30f) ? v * exposure : (v != v ? 0.0f : 1e30f);
            v = powf(v / (1.0f + v), 1.0f / 2.2f);
            rgb[i * 3 + k] = (uint8_t)std::min(255.0f, v * 255.0f + 0.5f);
        }
    WritePng(path, rgb, w, h);
}

static void SaveSnap(ID3D11DeviceContext* c, ID3D11Resource* tex, const char* what)
{
    static int n;
    std::vector<float> img;
    uint32_t w, h;
    if (!ReadTexture(c, tex, DXGI_FORMAT_R16G16B16A16_FLOAT, 4, img, w, h))
        return;
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%ssnap_%d_%S.png", g_outDir, ++n, what);
    SaveRgbaPng(img, w, h, AutoExposure(img), path);
    Log("Snap %d (%s, %ux%u) saved", n, what, w, h);
}

// One frame of DLSS diagnostics: value statistics of the game's colour and velocity and of the DLSS
// output, plus input and output PNGs with the same exposure.
static void Diagnose(ID3D11DeviceContext* c, ID3D11Resource* rColor, ID3D11Resource* rMv, ID3D11Resource* out)
{
    static int n;
    n++;
    std::vector<float> in, mv, o;
    uint32_t w = 0, h = 0, w2, h2;
    if (!ReadTexture(c, rColor, DXGI_FORMAT_R16G16B16A16_FLOAT, 4, in, w, h) ||
        !ReadTexture(c, rMv, DXGI_FORMAT_R16G16_FLOAT, 2, mv, w2, h2) ||
        !ReadTexture(c, out, DXGI_FORMAT_R16G16B16A16_FLOAT, 4, o, w2, h2))
        return;
    size_t px = (size_t)w * h, nan = 0, inf = 0, neg = 0, over100 = 0, over1k = 0, over10k = 0, oOver1k = 0, spikes = 0;
    float maxIn = 0, maxOut = 0, maxMv = 0;
    size_t maxInAt = 0, maxOutAt = 0, maxMvAt = 0;
    for (size_t i = 0; i < px; i++)
    {
        for (int k = 0; k < 3; k++)
        {
            float v = in[i * 4 + k];
            if (v != v)
                nan++;
            else if (v >= 65504.0f)
                inf++;
            else if (v < 0)
                neg++;
        }
        float l = Lum(&in[i * 4]), lo = Lum(&o[i * 4]);
        if (l == l && l < 65504.0f)
        {
            over100 += l > 100, over1k += l > 1000, over10k += l > 10000;
            if (l > maxIn)
                maxIn = l, maxInAt = i;
        }
        if (lo == lo)
        {
            oOver1k += lo > 1000;
            if (lo > maxOut)
                maxOut = lo, maxOutAt = i;
        }
        // Output much brighter than the brightest input pixel around it: a DLSS spike.
        uint32_t x = (uint32_t)(i % w), y = (uint32_t)(i / w);
        if (lo == lo && lo > 4.0f && x > 0 && y > 0 && x + 1 < w && y + 1 < h)
        {
            float nb = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                {
                    float q = Lum(&in[((size_t)(y + dy) * w + x + dx) * 4]);
                    if (q == q)
                        nb = std::max(nb, q);
                }
            spikes += lo > 8.0f * nb + 1.0f;
        }
        float mx = fabsf(mv[i * 2] * g_cfg.mvScaleX * w), my = fabsf(mv[i * 2 + 1] * g_cfg.mvScaleY * h);
        float m = std::max(mx, my);
        if (m == m && m > maxMv)
            maxMv = m, maxMvAt = i;
    }
    float exposure = AutoExposure(in);
    Log("Diag %d %ux%u input: NaN %zu, >=65504 %zu, negative %zu channels; luminance >100 %zu, >1000 %zu, "
        ">10000 %zu px, max %.1f at %zu,%zu", n, w, h, nan, inf, neg, over100, over1k, over10k, maxIn, maxInAt % w,
        maxInAt / w);
    Log("Diag %d output: luminance >1000 %zu px, max %.1f at %zu,%zu; spikes (out > 8x brightest input nearby) %zu; "
        "max motion %.1f px at %zu,%zu; exposure %.4f; colour clamp %.0f", n, oOver1k, maxOut, maxOutAt % w,
        maxOutAt / w, spikes, maxMv, maxMvAt % w, maxMvAt / w, exposure, g_cfg.colorClamp);
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%sdiag_%d_in.png", g_outDir, n);
    SaveRgbaPng(in, w, h, exposure, path);
    swprintf_s(path, L"%sdiag_%d_out.png", g_outDir, n);
    SaveRgbaPng(o, w, h, exposure, path);
    // Motion in pixels: hue = direction, brightness = log2 magnitude (1 px dim .. 4096 px full); white = >4096 px.
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (size_t i = 0; i < px; i++)
    {
        float mx = mv[i * 2] * g_cfg.mvScaleX * w, my = mv[i * 2 + 1] * g_cfg.mvScaleY * h;
        float m = sqrtf(mx * mx + my * my);
        uint8_t* q = &rgb[i * 3];
        if (!(m == m) || m > 4096.0f)
        {
            q[0] = q[1] = q[2] = 255;
            continue;
        }
        float b = std::min(1.0f, std::max(0.0f, log2f(1.0f + m) / 12.0f));
        float a = atan2f(my, mx) / 6.2831853f + 0.5f; // 0..1
        float r = fabsf(a * 6 - 3) - 1, g = 2 - fabsf(a * 6 - 2), bl = 2 - fabsf(a * 6 - 4);
        q[0] = (uint8_t)(255 * b * std::min(1.0f, std::max(0.0f, r)));
        q[1] = (uint8_t)(255 * b * std::min(1.0f, std::max(0.0f, g)));
        q[2] = (uint8_t)(255 * b * std::min(1.0f, std::max(0.0f, bl)));
    }
    swprintf_s(path, L"%sdiag_%d_motion.png", g_outDir, n);
    WritePng(path, rgb, w, h);
}

// Reads any common colour texture as RGBA floats (half, float, 8-bit unorm, 10:10:10:2, 11:11:10 float).
static float UF(uint32_t m, int mb, uint32_t e, int eb) // small unsigned float: mantissa bits mb, exponent bits eb
{
    if (e == 0)
        return ldexpf((float)m / (float)(1 << mb), 1 - ((1 << (eb - 1)) - 1));
    if (e == (uint32_t)((1 << eb) - 1))
        return m ? NAN : INFINITY;
    return ldexpf(1.0f + (float)m / (float)(1 << mb), (int)e - ((1 << (eb - 1)) - 1));
}

static bool ReadAnyTexture(ID3D11DeviceContext* c, ID3D11Resource* tex, std::vector<float>& rgba, uint32_t& w,
                           uint32_t& h, DXGI_FORMAT& fmt)
{
    ID3D11Texture2D* t2 = nullptr;
    if (!tex || FAILED(tex->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t2)))
        return false;
    D3D11_TEXTURE2D_DESC d;
    t2->GetDesc(&d);
    t2->Release();
    fmt = d.Format;
    D3D11_TEXTURE2D_DESC sd = {d.Width, d.Height, 1, 1, d.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ID3D11Device* dev = nullptr;
    c->GetDevice(&dev);
    ID3D11Texture2D* st = nullptr;
    HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &st);
    dev->Release();
    if (FAILED(hr))
        return Log("Readback: staging texture (format %d) failed %08lX", (int)d.Format, hr), false;
    c->CopySubresourceRegion(st, 0, 0, 0, 0, tex, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(c->Map(st, 0, D3D11_MAP_READ, 0, &m)))
        return st->Release(), false;
    w = d.Width, h = d.Height;
    rgba.assign((size_t)w * h * 4, 0.0f);
    bool ok = true;
    for (uint32_t y = 0; y < h && ok; y++)
    {
        const uint8_t* row = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
        for (uint32_t x = 0; x < w; x++)
        {
            float* o = &rgba[((size_t)y * w + x) * 4];
            switch (d.Format)
            {
            case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
                for (int k = 0; k < 4; k++)
                    o[k] = HalfToFloat(((const uint16_t*)row)[x * 4 + k]);
                break;
            case DXGI_FORMAT_R32G32B32A32_TYPELESS:
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
                memcpy(o, row + x * 16, 16);
                break;
            case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8A8_TYPELESS:
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                for (int k = 0; k < 4; k++)
                    o[k] = row[x * 4 + k] / 255.0f;
                break;
            case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            case DXGI_FORMAT_R10G10B10A2_UNORM:
            {
                uint32_t v = ((const uint32_t*)row)[x];
                o[0] = (v & 1023) / 1023.0f, o[1] = ((v >> 10) & 1023) / 1023.0f, o[2] = ((v >> 20) & 1023) / 1023.0f,
                o[3] = (v >> 30) / 3.0f;
                break;
            }
            case DXGI_FORMAT_R11G11B10_FLOAT:
            {
                uint32_t v = ((const uint32_t*)row)[x];
                o[0] = UF(v & 63, 6, (v >> 6) & 31, 5);
                o[1] = UF((v >> 11) & 63, 6, (v >> 17) & 31, 5);
                o[2] = UF((v >> 22) & 31, 5, (v >> 27) & 31, 5);
                o[3] = 1;
                break;
            }
            default:
                ok = false;
            }
            if (!ok)
                break;
        }
    }
    c->Unmap(st, 0);
    st->Release();
    if (!ok)
        Log("Readback: format %d not supported", (int)d.Format);
    return ok;
}

static void LogImageStats(const char* name, const std::vector<float>& img, uint32_t w, uint32_t h)
{
    size_t n = (size_t)w * h, bad = 0, neg = 0, over1 = 0;
    double sum[4] = {};
    float mx[4] = {-1e30f, -1e30f, -1e30f, -1e30f}, mn[4] = {1e30f, 1e30f, 1e30f, 1e30f};
    for (size_t i = 0; i < n; i++)
    {
        for (int k = 0; k < 4; k++)
        {
            float v = img[i * 4 + k];
            if (!(v == v) || v > 1e30f || v < -1e30f)
            {
                bad++;
                continue;
            }
            sum[k] += v, mx[k] = std::max(mx[k], v), mn[k] = std::min(mn[k], v);
            neg += v < 0 && k < 3;
        }
        over1 += Lum(&img[i * 4]) > 1.0f;
    }
    Log("  %s %ux%u: mean %.4f %.4f %.4f %.4f, min %.4f %.4f %.4f %.4f, max %.4f %.4f %.4f %.4f; "
        "luminance >1: %zu px, negative %zu, NaN/Inf %zu",
        name, w, h, sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n, mn[0], mn[1], mn[2], mn[3], mx[0], mx[1], mx[2],
        mx[3], over1, neg, bad);
}

// Bindings, constants and images of the game's final pass, before (inputs) and after (output) it runs.
static void FinalPassDiag(ID3D11DeviceContext* c, UINT gx, UINT gy, bool after)
{
    static int n;
    InModScope g;
    wchar_t path[MAX_PATH];
    if (!after)
    {
        n++;
        Log("Final diag %d: dispatch %ux%u", n, gx, gy);
        ID3D11ShaderResourceView* srv[8] = {};
        c->CSGetShaderResources(0, 8, srv);
        for (int i = 0; i < 8; i++)
        {
            if (!srv[i])
                continue;
            D3D11_SHADER_RESOURCE_VIEW_DESC vd;
            srv[i]->GetDesc(&vd);
            ID3D11Resource* r = nullptr;
            srv[i]->GetResource(&r);
            D3D11_RESOURCE_DIMENSION dim;
            r->GetType(&dim);
            if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
            {
                D3D11_TEXTURE2D_DESC d;
                ((ID3D11Texture2D*)r)->GetDesc(&d);
                Log("  t%d: tex2d %ux%u res format %d view format %d mips %u", i, d.Width, d.Height, (int)d.Format,
                    (int)vd.Format, d.MipLevels);
                if (i <= 1)
                {
                    std::vector<float> img;
                    uint32_t w, h;
                    DXGI_FORMAT f;
                    if (ReadAnyTexture(c, r, img, w, h, f))
                    {
                        char nm[8];
                        sprintf_s(nm, "t%d", i);
                        LogImageStats(nm, img, w, h);
                        swprintf_s(path, L"%sfinal_%d_t%d.png", g_outDir, n, i);
                        SaveRgbaPng(img, w, h, i == 0 ? AutoExposure(img) : 1.0f, path);
                    }
                }
            }
            else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE1D)
            {
                D3D11_TEXTURE1D_DESC d;
                ((ID3D11Texture1D*)r)->GetDesc(&d);
                Log("  t%d: tex1d %u format %d", i, d.Width, (int)d.Format);
            }
            else if (dim == D3D11_RESOURCE_DIMENSION_BUFFER)
            {
                D3D11_BUFFER_DESC d;
                ((ID3D11Buffer*)r)->GetDesc(&d);
                Log("  t%d: buffer %u bytes stride %u, view elements %u..+%u", i, d.ByteWidth, d.StructureByteStride,
                    vd.Buffer.FirstElement, vd.Buffer.NumElements);
            }
            r->Release();
            srv[i]->Release();
        }
        // cb0 through a GPU copy.
        ID3D11DeviceContext1* c1 = nullptr;
        if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)))
        {
            ID3D11Buffer* b = nullptr;
            UINT first = 0, num = 0;
            c1->CSGetConstantBuffers1(0, 1, &b, &first, &num);
            if (b)
            {
                D3D11_BUFFER_DESC bd;
                b->GetDesc(&bd);
                D3D11_BUFFER_DESC sd = {256, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
                ID3D11Device* dev = nullptr;
                c->GetDevice(&dev);
                ID3D11Buffer* st = nullptr;
                if (SUCCEEDED(dev->CreateBuffer(&sd, nullptr, &st)))
                {
                    UINT start = first * 16, len = std::min<UINT>(256, bd.ByteWidth - std::min(bd.ByteWidth, start));
                    D3D11_BOX box = {start, 0, 0, start + len, 1, 1};
                    c->CopySubresourceRegion(st, 0, 0, 0, 0, b, 0, &box);
                    D3D11_MAPPED_SUBRESOURCE m;
                    if (SUCCEEDED(c->Map(st, 0, D3D11_MAP_READ, 0, &m)))
                    {
                        const float* f = (const float*)m.pData;
                        const uint32_t* u = (const uint32_t*)m.pData;
                        Log("  cb0 (buffer %u bytes, offset %u):", bd.ByteWidth, start);
                        for (int r = 0; r < 7; r++)
                            Log("    c%d = %.6g %.6g %.6g %.6g  (%08X %08X %08X %08X)", r, f[r * 4], f[r * 4 + 1],
                                f[r * 4 + 2], f[r * 4 + 3], u[r * 4], u[r * 4 + 1], u[r * 4 + 2], u[r * 4 + 3]);
                        c->Unmap(st, 0);
                    }
                    st->Release();
                }
                dev->Release();
                b->Release();
            }
            c1->Release();
        }
    }
    ID3D11UnorderedAccessView* u = nullptr;
    c->CSGetUnorderedAccessViews(0, 1, &u);
    if (u)
    {
        D3D11_UNORDERED_ACCESS_VIEW_DESC vd;
        u->GetDesc(&vd);
        ID3D11Resource* r = nullptr;
        u->GetResource(&r);
        std::vector<float> img;
        uint32_t w, h;
        DXGI_FORMAT f;
        if (ReadAnyTexture(c, r, img, w, h, f))
        {
            if (!after)
                Log("  u0: %ux%u res format %d view format %d", w, h, (int)f, (int)vd.Format);
            else
            {
                LogImageStats("u0 (output)", img, w, h);
                swprintf_s(path, L"%sfinal_%d_out.png", g_outDir, n);
                SaveRgbaPng(img, w, h, 1.0f, path);
            }
        }
        r->Release();
        u->Release();
    }
}

// ================================================================== DLSS
static volatile LONG g_enabled = 1;
static volatile LONG g_wantSnap, g_wantReset, g_wantRecreate, g_wantDiag;
static bool g_ngxReady, g_ngxFailed;
static NVSDK_NGX_Parameter* g_ngxCaps;   // capability parameters
static NVSDK_NGX_Parameter* g_ngxParams; // create/evaluate parameters
static ID3DDeviceContextState* g_modState;
static ID3D11ComputeShader* g_csPrep;
static ID3D11ComputeShader* g_csFinishObj;
static ID3D11ComputeShader *g_csFinalObj, *g_csFinalSdrObj;
static ID3D11SamplerState* g_linearClamp;
static ID3D11Buffer* g_prepCB;
static int g_evalFailures;

struct DlssView
{
    uint32_t w, h;   // render size (inputs)
    uint32_t ow, oh; // output size (== w, h for DLAA)
    NVSDK_NGX_Handle* handle;
    ID3D11Texture2D *color, *mv, *depth, *out;
    ID3D11Texture2D* colorLdr; // upscale only: copy of the game's tone-mapped render-res image
    ID3D11UnorderedAccessView* uav[3]; // depth, mv, color
    ID3D11ShaderResourceView *outSrv, *colorSrv;
    bool reset;
    uint64_t lastUse;
};
static DlssView g_views[4];

static volatile LONG64 g_nDlss, g_nFallback, g_nStaleJitter, g_nCutResets, g_nNoTaaConsts, g_nUpscaled;
static char g_lastFallback[128];

static void Fallback(const char* why)
{
    g_nFallback++;
    static int logged;
    if (strcmp(g_lastFallback, why) != 0 && logged < 50)
    {
        logged++;
        strncpy_s(g_lastFallback, why, _TRUNCATE);
        Log("Game TAA used: %s", why);
    }
}

static void NVSDK_CONV NgxLog(const char* msg, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r'))
        n--;
    Log("NGX: %.*s", (int)n, msg);
}

static bool InitNgx(ID3D11DeviceContext* c)
{
    if (g_ngxReady || g_ngxFailed)
        return g_ngxReady;
    g_ngxFailed = true; // until proven otherwise
    ID3D11Device* dev = nullptr;
    c->GetDevice(&dev);
    ID3D11Device1* dev1 = nullptr;
    dev->QueryInterface(__uuidof(ID3D11Device1), (void**)&dev1);
    dev->Release();
    if (!dev1)
    {
        Log("ERROR: ID3D11Device1 not available");
        return false;
    }
    D3D_FEATURE_LEVEL fl = dev1->GetFeatureLevel();
    HRESULT hr = dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr,
                                                &g_modState);
    if (FAILED(hr))
    {
        Log("ERROR: CreateDeviceContextState failed %08lX", hr);
        dev1->Release();
        return false;
    }
    D3D11_BUFFER_DESC cbd = {16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    hr = dev1->CreateBuffer(&cbd, nullptr, &g_prepCB);
    if (SUCCEEDED(hr))
        hr = dev1->CreateComputeShader(g_csPrepInputs, sizeof(g_csPrepInputs), nullptr, &g_csPrep);
    if (SUCCEEDED(hr))
        hr = dev1->CreateComputeShader(g_csFinish, sizeof(g_csFinish), nullptr, &g_csFinishObj);
    if (SUCCEEDED(hr))
        hr = dev1->CreateComputeShader(g_csFinalPass, sizeof(g_csFinalPass), nullptr, &g_csFinalObj);
    if (SUCCEEDED(hr))
        hr = dev1->CreateComputeShader(g_csFinalPassSdr, sizeof(g_csFinalPassSdr), nullptr, &g_csFinalSdrObj);
    if (SUCCEEDED(hr))
    {
        D3D11_SAMPLER_DESC sd = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP,
                                 D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, {0, 0, 0, 0}, 0,
                                 D3D11_FLOAT32_MAX};
        hr = dev1->CreateSamplerState(&sd, &g_linearClamp);
    }
    if (FAILED(hr))
    {
        Log("ERROR: input preparation shader creation failed %08lX", hr);
        dev1->Release();
        return false;
    }

    const wchar_t* paths[] = {g_dllDir};
    NVSDK_NGX_FeatureCommonInfo info = {};
    info.PathListInfo.Path = paths;
    info.PathListInfo.Length = 1;
    info.LoggingInfo.LoggingCallback = NgxLog;
    info.LoggingInfo.MinimumLoggingLevel = (NVSDK_NGX_Logging_Level)std::min(std::max(g_cfg.ngxLogging, 0), 2);
    NVSDK_NGX_Result r = NVSDK_NGX_D3D11_Init_with_ProjectID("8f2c6a1e-3b47-4d59-9e0a-6c1f2b3d4e5a",
                                                             NVSDK_NGX_ENGINE_TYPE_CUSTOM, MOD_VERSION, g_outDir, dev1,
                                                             &info);
    dev1->Release();
    Log("NGX D3D11 init -> %08X", (unsigned)r);
    if (NVSDK_NGX_FAILED(r))
        return false;
    r = NVSDK_NGX_D3D11_GetCapabilityParameters(&g_ngxCaps);
    if (NVSDK_NGX_FAILED(r) || !g_ngxCaps)
    {
        Log("ERROR: NGX capability parameters failed %08X", (unsigned)r);
        return false;
    }
    int avail = 0, needDriver = 0, initResult = 0;
    unsigned major = 0, minor = 0;
    g_ngxCaps->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &avail);
    g_ngxCaps->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needDriver);
    g_ngxCaps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
    g_ngxCaps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
    g_ngxCaps->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult);
    Log("DLSS available=%d needsDriver=%d (min %u.%u) initResult=%08X", avail, needDriver, major, minor,
        (unsigned)initResult);
    if (!avail)
        return false;
    r = NVSDK_NGX_D3D11_AllocateParameters(&g_ngxParams);
    if (NVSDK_NGX_FAILED(r) || !g_ngxParams)
    {
        Log("ERROR: NGX parameter allocation failed %08X", (unsigned)r);
        return false;
    }
    g_ngxReady = true;
    g_ngxFailed = false;
    return true;
}

static void ReleaseView(DlssView& v)
{
    if (v.handle)
        NVSDK_NGX_D3D11_ReleaseFeature(v.handle);
    SafeRelease(v.color), SafeRelease(v.mv), SafeRelease(v.depth), SafeRelease(v.out), SafeRelease(v.outSrv);
    SafeRelease(v.colorLdr), SafeRelease(v.colorSrv);
    for (auto& u : v.uav)
        SafeRelease(u);
    v = DlssView{};
}

static DlssView* GetView(ID3D11DeviceContext* c, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh)
{
    DlssView* slot = nullptr;
    for (auto& v : g_views)
        if (v.w == w && v.h == h && v.ow == ow && v.oh == oh && v.handle)
        {
            v.lastUse = g_frame;
            return &v;
        }
    slot = &g_views[0];
    for (auto& v : g_views)
        if (v.lastUse < slot->lastUse || !v.handle)
        {
            slot = &v;
            if (!v.handle)
                break;
        }
    ReleaseView(*slot);
    ID3D11Device* dev = nullptr;
    c->GetDevice(&dev);
    bool upscale = ow != w || oh != h;
    auto texAt = [&](uint32_t tw, uint32_t th, DXGI_FORMAT f, UINT bind, ID3D11Texture2D** out) {
        D3D11_TEXTURE2D_DESC d = {tw, th, 1, 1, f, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
        return SUCCEEDED(dev->CreateTexture2D(&d, nullptr, out));
    };
    auto tex = [&](DXGI_FORMAT f, UINT bind, ID3D11Texture2D** out) { return texAt(w, h, f, bind, out); };
    const UINT srv = D3D11_BIND_SHADER_RESOURCE, uav = D3D11_BIND_UNORDERED_ACCESS;
    bool ok = tex(DXGI_FORMAT_R16G16B16A16_FLOAT, srv | uav, &slot->color) &&
              tex(DXGI_FORMAT_R16G16_FLOAT, srv | uav, &slot->mv) && tex(DXGI_FORMAT_R32_FLOAT, srv | uav, &slot->depth) &&
              texAt(ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, srv | uav, &slot->out) &&
              (!upscale || tex(DXGI_FORMAT_R10G10B10A2_UNORM, srv, &slot->colorLdr)) &&
              SUCCEEDED(dev->CreateShaderResourceView(slot->color, nullptr, &slot->colorSrv)) &&
              SUCCEEDED(dev->CreateUnorderedAccessView(slot->depth, nullptr, &slot->uav[0])) &&
              SUCCEEDED(dev->CreateUnorderedAccessView(slot->mv, nullptr, &slot->uav[1])) &&
              SUCCEEDED(dev->CreateUnorderedAccessView(slot->color, nullptr, &slot->uav[2])) &&
              SUCCEEDED(dev->CreateShaderResourceView(slot->out, nullptr, &slot->outSrv));
    dev->Release();
    if (!ok)
    {
        Log("ERROR: DLSS working textures (%ux%u -> %ux%u) could not be created", w, h, ow, oh);
        ReleaseView(*slot);
        return nullptr;
    }
    NVSDK_NGX_Parameter* p = g_ngxParams;
    if (g_cfg.preset > 0)
    {
        p->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, (unsigned)g_cfg.preset);
        p->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, (unsigned)g_cfg.preset);
        p->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, (unsigned)g_cfg.preset);
        p->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, (unsigned)g_cfg.preset);
        p->Set(NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, (unsigned)g_cfg.preset);
    }
    float ratio = (float)w / (float)ow;
    NVSDK_NGX_PerfQuality_Value q = ratio >= 0.99f   ? NVSDK_NGX_PerfQuality_Value_DLAA
                                    : ratio >= 0.65f ? NVSDK_NGX_PerfQuality_Value_MaxQuality
                                    : ratio >= 0.56f ? NVSDK_NGX_PerfQuality_Value_Balanced
                                    : ratio >= 0.45f ? NVSDK_NGX_PerfQuality_Value_MaxPerf
                                                     : NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    static const char* kQ[] = {"Performance", "Balanced", "Quality", "UltraPerformance", "UltraQuality", "DLAA"};
    int flags = upscale ? g_cfg.upscaleFlags : g_cfg.createFlags;
    NVSDK_NGX_DLSS_Create_Params cp = {};
    cp.Feature.InWidth = w;
    cp.Feature.InHeight = h;
    cp.Feature.InTargetWidth = ow;
    cp.Feature.InTargetHeight = oh;
    cp.Feature.InPerfQualityValue = q;
    cp.InFeatureCreateFlags = flags;
    NVSDK_NGX_Result r = NGX_D3D11_CREATE_DLSS_EXT(c, &slot->handle, p, &cp);
    Log("DLSS feature %ux%u -> %ux%u (%s, preset %d, flags %X) -> %08X", w, h, ow, oh,
        (unsigned)q < 6 ? kQ[q] : "?", g_cfg.preset, flags, (unsigned)r);
    if (NVSDK_NGX_FAILED(r) || !slot->handle)
    {
        slot->handle = nullptr;
        ReleaseView(*slot);
        return nullptr;
    }
    slot->w = w, slot->h = h, slot->ow = ow, slot->oh = oh, slot->reset = true, slot->lastUse = g_frame;
    return slot;
}

static ID3D11Resource* ViewResource(ID3D11View* v, D3D11_TEXTURE2D_DESC* d)
{
    if (!v)
        return nullptr;
    ID3D11Resource* r = nullptr;
    v->GetResource(&r);
    ID3D11Texture2D* t = nullptr;
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&t)))
    {
        t->GetDesc(d);
        t->Release();
        return r;
    }
    SafeRelease(r);
    return nullptr;
}

static bool FormatIn(DXGI_FORMAT f, DXGI_FORMAT a, DXGI_FORMAT b) { return f == a || f == b; }

// Runs DLSS in place of the game's TAA dispatch. Returns false to let the game's TAA run.
// The TAA shader multiplies its history by cb0[24].x (1 in normal frames). Reads it from the CPU copy of
// the constant ring when cb0 lives there; returns -1 when it can't be read.
static float TaaHistoryWeight(ID3D11DeviceContext1* c1, uint32_t w, uint32_t h)
{
    ID3D11Buffer* b = nullptr;
    UINT first = 0, num = 0;
    c1->CSGetConstantBuffers1(0, 1, &b, &first, &num);
    if (!b)
        return -1;
    float r = -1;
    for (int i = 0; i < g_mirrorCount; i++)
    {
        const Mirror& m = g_mirrors[i];
        if (m.buf != b || (uint64_t)first * 16 + 25 * 16 > m.size)
            continue;
        const uint8_t* cb = m.mem + (size_t)first * 16;
        uint32_t size[2];
        memcpy(size, cb, 8);
        if (size[0] == w && size[1] == h)
            memcpy(&r, cb + 24 * 16, 4);
        break;
    }
    b->Release();
    return r;
}

// Upscale: DLSS on the game's final-pass input (render res, tone-mapped), then the rest of the final pass
// at output resolution with the game's own curve, HUD and constants. False: let the game's pass run.
static bool RunFinal(ID3D11DeviceContext* c)
{
    DlssView* v = g_upf.v;
    if (!g_enabled || !v || !v->handle || !v->colorLdr)
        return false;
    InModScope guard;
    ID3D11ShaderResourceView* srv[3] = {};
    ID3D11UnorderedAccessView* uav = nullptr;
    ID3D11Buffer* cb = nullptr;
    UINT first = 0, num = 0;
    ID3D11DeviceContext1* c1 = nullptr;
    c->CSGetShaderResources(0, 3, srv);
    c->CSGetUnorderedAccessViews(0, 1, &uav);
    if (SUCCEEDED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)))
        c1->CSGetConstantBuffers1(0, 1, &cb, &first, &num);
    D3D11_TEXTURE2D_DESC din = {}, dout = {};
    ID3D11Resource* rIn = ViewResource(srv[0], &din);
    ID3D11Resource* rOut = ViewResource(uav, &dout);
    const char* why = nullptr;
    if (!rIn || !rOut || !srv[1] || !srv[2] || !cb || !c1)
        why = "final pass bindings not as expected";
    else if (din.Width != v->w || din.Height != v->h || dout.Width != v->ow || dout.Height != v->oh)
        why = "final pass sizes changed";
    else if (!FormatIn(din.Format, DXGI_FORMAT_R10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_UNORM))
    {
        why = "unexpected final pass input format";
        static bool once;
        if (!once)
            once = true, Log("Final pass input format %d (expected R10G10B10A2)", (int)din.Format);
    }
    bool ok = false;
    if (!why)
    {
        ID3DDeviceContextState* gameState = nullptr;
        c1->SwapDeviceContextState(g_modState, &gameState);
        c->CopyResource(v->colorLdr, rIn);
        NVSDK_NGX_D3D11_DLSS_Eval_Params ep = {};
        ep.Feature.pInColor = v->colorLdr;
        ep.Feature.pInOutput = v->out;
        ep.pInDepth = v->depth;
        ep.pInMotionVectors = v->mv;
        ep.InJitterOffsetX = g_upf.jx;
        ep.InJitterOffsetY = g_upf.jy;
        ep.InRenderSubrectDimensions = {v->w, v->h};
        ep.InReset = g_upf.reset ? 1 : 0;
        ep.InMVScaleX = g_cfg.mvScaleX * (float)v->w;
        ep.InMVScaleY = g_cfg.mvScaleY * (float)v->h;
        NVSDK_NGX_Result r = NGX_D3D11_EVALUATE_DLSS_EXT(c, v->handle, g_ngxParams, &ep);
        if (NVSDK_NGX_SUCCEED(r))
        {
            ID3D11ShaderResourceView* in[3] = {v->outSrv, srv[1], srv[2]};
            c->CSSetShader(g_finalIsHdr ? g_csFinalObj : g_csFinalSdrObj, nullptr, 0);
            c->CSSetShaderResources(0, 3, in);
            c1->CSSetConstantBuffers1(0, 1, &cb, &first, &num);
            c->CSSetSamplers(0, 1, &g_linearClamp);
            c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
            ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, (v->ow + 7) / 8, (v->oh + 7) / 8, 1);
            ID3D11ShaderResourceView* ns[3] = {};
            ID3D11UnorderedAccessView* nu = nullptr;
            ID3D11Buffer* nb = nullptr;
            c->CSSetShaderResources(0, 3, ns);
            c->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            c->CSSetConstantBuffers(0, 1, &nb);
            c->CSSetShader(nullptr, nullptr, 0);
            ok = true;
            g_evalFailures = 0;
            g_nDlss++, g_nUpscaled++;
            if (g_nUpscaled == 1)
                Log("First upscaled frame %ux%u -> %ux%u, jitter %.3f, %.3f px", v->w, v->h, v->ow, v->oh, g_upf.jx,
                    g_upf.jy);
        }
        else
        {
            Log("DLSS evaluate (upscale) failed %08X", (unsigned)r);
            if (++g_evalFailures >= 3)
            {
                Log("DLSS turned off after repeated failures");
                InterlockedExchange(&g_enabled, 0);
            }
            why = "DLSS evaluate failed";
        }
        c1->SwapDeviceContextState(gameState, nullptr);
        gameState->Release();
    }
    if (!ok)
        Fallback(why);
    for (auto& x : srv)
        SafeRelease(x);
    SafeRelease(uav), SafeRelease(cb), SafeRelease(c1), SafeRelease(rIn), SafeRelease(rOut);
    return ok;
}

static bool RunDlss(ID3D11DeviceContext* c, UINT gx, UINT gy)
{
    g_frame++;
    if (g_wantRecreate)
    {
        InterlockedExchange(&g_wantRecreate, 0);
        for (auto& v : g_views)
            ReleaseView(v);
    }
    bool snap = InterlockedExchange(&g_wantSnap, 0) != 0;
    if (!g_enabled)
    {
        if (snap) // after the game's TAA has run
        {
            ID3D11UnorderedAccessView* u = nullptr;
            c->CSGetUnorderedAccessViews(2, 1, &u);
            ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, gx, gy, 1);
            D3D11_TEXTURE2D_DESC d;
            ID3D11Resource* r = ViewResource(u, &d);
            if (r)
            {
                InModScope g;
                SaveSnap(c, r, "taa");
            }
            SafeRelease(r), SafeRelease(u);
            return true;
        }
        return false;
    }
    if (c->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
        return Fallback("deferred context"), false;

    InModScope guard;
    ID3D11ShaderResourceView* srv[4] = {};
    ID3D11UnorderedAccessView* uav = nullptr;
    c->CSGetShaderResources(0, 4, srv);
    c->CSGetUnorderedAccessViews(2, 1, &uav);
    D3D11_TEXTURE2D_DESC dd = {}, dm = {}, dc = {}, dout = {};
    ID3D11Resource* rDepth = ViewResource(srv[0], &dd);
    ID3D11Resource* rMv = ViewResource(srv[1], &dm);
    ID3D11Resource* rColor = ViewResource(srv[3], &dc);
    ID3D11Resource* rOut = ViewResource(uav, &dout);
    bool ok = false;
    const char* why = nullptr;
    uint32_t w = dout.Width, h = dout.Height;
    if (!rDepth || !rMv || !rColor || !rOut)
        why = "TAA inputs/outputs not bound as expected";
    else if (dd.Width != w || dm.Width != w || dc.Width != w || dd.Height != h || dm.Height != h || dc.Height != h)
        why = "TAA input sizes differ";
    else if (!FormatIn(dout.Format, DXGI_FORMAT_R16G16B16A16_TYPELESS, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
             !FormatIn(dc.Format, DXGI_FORMAT_R16G16B16A16_TYPELESS, DXGI_FORMAT_R16G16B16A16_FLOAT) ||
             !FormatIn(dm.Format, DXGI_FORMAT_R16G16_TYPELESS, DXGI_FORMAT_R16G16_FLOAT) || dc.SampleDesc.Count != 1 ||
             dc.MipLevels != 1 || dc.ArraySize != 1 || dm.MipLevels != 1 || dout.MipLevels != 1 || dout.ArraySize != 1)
        why = "unexpected TAA texture formats";
    else if (gx * 8 < w || gy * 8 < h)
        why = "TAA dispatch covers less than the texture (dynamic resolution?)";
    const JitSlot* js = why ? nullptr : FindJitter(w, h);
    if (!why && !js)
        why = "no camera jitter found for this render size";
    // NGX may change pipeline state, so everything from here runs on the mod's own context state.
    ID3D11DeviceContext1* c1 = nullptr;
    ID3DDeviceContextState* gameState = nullptr;
    if (!why && FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)))
        why = "ID3D11DeviceContext1 not available";
    if (!why && !InitNgx(c))
        why = "NGX/DLSS not available (see log)";
    if (!why)
        c1->SwapDeviceContextState(g_modState, &gameState);
    // Upscale when the game's final pass stretches this image to a larger output (seen in the last frames).
    bool up = !why && g_cfg.upscale && g_finalKnown && g_finalInW == w && g_finalInH == h &&
              (g_finalOutW > w || g_finalOutH > h) && g_frame - g_finalSeenFrame < 8;
    uint32_t ow = up ? g_finalOutW : w, oh = up ? g_finalOutH : h;
    g_mipBiasNow = up && g_cfg.mipBias ? log2f((float)w / (float)ow) + g_cfg.mipBiasOffset : 0.0f;
    DlssView* v = why ? nullptr : GetView(c, w, h, ow, oh);
    if (!why && !v)
        why = "DLSS feature creation failed";
    if (!why)
    {
        static uint64_t lastSerial;
        if (js->serial == lastSerial)
            g_nStaleJitter++;
        lastSerial = js->serial;

        ID3D11ShaderResourceView* in[3] = {srv[0], srv[1], srv[3]}; // depth, velocity, colour
        D3D11_MAPPED_SUBRESOURCE cm;
        if (SUCCEEDED(c->Map(g_prepCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm)))
        {
            float k[4] = {g_cfg.colorClamp, 0, 0, 0};
            memcpy(cm.pData, k, sizeof(k));
            c->Unmap(g_prepCB, 0);
        }
        c->CSSetConstantBuffers(0, 1, &g_prepCB);
        c->CSSetShader(g_csPrep, nullptr, 0);
        c->CSSetShaderResources(0, 3, in);
        c->CSSetUnorderedAccessViews(0, 3, v->uav, nullptr);
        ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, (w + 7) / 8, (h + 7) / 8, 1);
        ID3D11ShaderResourceView* nullSrv[3] = {};
        ID3D11UnorderedAccessView* nullUav[3] = {};
        c->CSSetShaderResources(0, 3, nullSrv);
        c->CSSetUnorderedAccessViews(0, 3, nullUav, nullptr);
        c->CSSetShader(nullptr, nullptr, 0);

        if (InterlockedExchange(&g_wantReset, 0))
            v->reset = true;
        // Camera cuts: the game drops its TAA history by setting the history weight to 0.
        float hw = TaaHistoryWeight(c1, w, h);
        static float lastHw = 1.0f;
        static int hwLogs;
        if (hw < 0)
            g_nNoTaaConsts++;
        else
        {
            if (hw != lastHw && hwLogs < 40)
                hwLogs++, Log("TAA history weight %.4f -> %.4f", lastHw, hw);
            lastHw = hw;
            if (hw < 0.5f && !v->reset)
                v->reset = true, g_nCutResets++;
        }
        if (up)
        {
            // The game's post-processing runs on this frame's jittered image; DLSS runs at the final pass.
            c->CSSetShader(g_csFinishObj, nullptr, 0);
            c->CSSetShaderResources(0, 1, &v->colorSrv);
            c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
            ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, (w + 7) / 8, (h + 7) / 8, 1);
            ID3D11ShaderResourceView* ns = nullptr;
            ID3D11UnorderedAccessView* nu = nullptr;
            c->CSSetShaderResources(0, 1, &ns);
            c->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            c->CSSetShader(nullptr, nullptr, 0);
            g_upf.pending = true;
            g_upf.v = v;
            g_upf.jx = g_cfg.jitterScaleX * js->row6z * (float)w * 0.5f;
            g_upf.jy = g_cfg.jitterScaleY * js->row7z * (float)h * 0.5f;
            g_upf.reset = v->reset;
            v->reset = false;
            ok = true;
        }
        else
        {
        NVSDK_NGX_D3D11_DLSS_Eval_Params ep = {};
        ep.Feature.pInColor = v->color;
        ep.Feature.pInOutput = v->out;
        ep.pInDepth = v->depth;
        ep.pInMotionVectors = v->mv;
        ep.InJitterOffsetX = g_cfg.jitterScaleX * js->row6z * (float)w * 0.5f;
        ep.InJitterOffsetY = g_cfg.jitterScaleY * js->row7z * (float)h * 0.5f;
        ep.InRenderSubrectDimensions = {w, h};
        ep.InReset = v->reset ? 1 : 0;
        ep.InMVScaleX = g_cfg.mvScaleX * (float)w;
        ep.InMVScaleY = g_cfg.mvScaleY * (float)h;
        NVSDK_NGX_Result r = NGX_D3D11_EVALUATE_DLSS_EXT(c, v->handle, g_ngxParams, &ep);
        if (NVSDK_NGX_SUCCEED(r))
        {
            // Into the game's TAA output UAV (still bound at u2 in the game's state), alpha = red like TAA.
            c->CSSetShader(g_csFinishObj, nullptr, 0);
            c->CSSetShaderResources(0, 1, &v->outSrv);
            c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
            ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, (w + 7) / 8, (h + 7) / 8, 1);
            ID3D11ShaderResourceView* ns = nullptr;
            ID3D11UnorderedAccessView* nu = nullptr;
            c->CSSetShaderResources(0, 1, &ns);
            c->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
            c->CSSetShader(nullptr, nullptr, 0);
            v->reset = false;
            g_evalFailures = 0;
            ok = true;
            g_nDlss++;
            if (g_nDlss == 1)
                Log("First DLSS frame %ux%u, jitter %.3f, %.3f px", w, h, ep.InJitterOffsetX, ep.InJitterOffsetY);
        }
        else
        {
            Log("DLSS evaluate failed %08X", (unsigned)r);
            if (++g_evalFailures >= 3)
            {
                Log("DLSS turned off after repeated failures");
                InterlockedExchange(&g_enabled, 0);
            }
        }
        }
        if (ok)
            g_lastFallback[0] = 0;
        else
            why = "DLSS evaluate failed";
    }
    if (gameState)
    {
        c1->SwapDeviceContextState(gameState, nullptr);
        gameState->Release();
    }
    SafeRelease(c1);
    if (ok && g_wantDiag > 0)
    {
        InterlockedDecrement(&g_wantDiag);
        Diagnose(c, rColor, rMv, rOut);
    }
    if (ok && snap)
        SaveSnap(c, rOut, "dlss");
    else if (snap)
        InterlockedExchange(&g_wantSnap, 1); // try again next frame
    for (auto& s : srv)
        SafeRelease(s);
    SafeRelease(uav), SafeRelease(rDepth), SafeRelease(rMv), SafeRelease(rColor), SafeRelease(rOut);
    if (!ok)
        Fallback(why);
    return ok;
}

// ================================================================== bootstrap
static bool InstallHooks()
{
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    auto create = d3d11 ? (PFN_D3D11_CREATE_DEVICE)GetProcAddress(d3d11, "D3D11CreateDevice") : nullptr;
    if (!create)
    {
        Log("ERROR: d3d11.dll / D3D11CreateDevice not available");
        return false;
    }
    HookDeviceCreation(d3d11); // first, before the game creates its device; `create` stays the real one
    InstallReflexHooks(g_realCreateDeviceSc);
    D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr;
    {
        InModScope g;
        hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    }
    if (FAILED(hr) || !dev)
    {
        Log("ERROR: temporary D3D11 device creation failed %08lX", hr);
        return false;
    }
    if (FindTemplate(ctx, g_tmplImm))
        PatchTemplate(g_tmplImm, ctx);
    HookDeviceVtable(dev);
    Log("Hooks installed");
    SafeRelease(ctx);
    dev->Release();
    return g_tmplImm.found;
}

static void LogStatus()
{
    static LONG64 ld, lf;
    LONG64 d = g_nDlss, f = g_nFallback;
    const JitSlot* newest = nullptr;
    for (auto& s : g_jit)
        if (s.serial && (!newest || s.serial > newest->serial))
            newest = &s;
    Log("Status: DLSS %s, %lld DLSS frames (+%lld), %lld game-TAA frames (+%lld), %lld stale jitter, "
        "%lld upscaled, final pass %ux%u -> %ux%u %s, mip bias %.2f (%lld samplers), %lld camera-cut resets, %lld frames without TAA constants, "
        "%lld final passes, %lld KB constants mirrored; newest view %ux%u jitter z %.6f %.6f",
        g_enabled ? "on" : "off", d, d - ld, f, f - lf, (LONG64)g_nStaleJitter, (LONG64)g_nUpscaled, g_finalInW,
        g_finalInH, g_finalOutW, g_finalOutH, g_finalIsHdr ? "HDR" : "SDR", g_mipBiasNow, (LONG64)g_nBiasedSamplers,
        (LONG64)g_nCutResets,
        (LONG64)g_nNoTaaConsts, (LONG64)g_nFinal, (LONG64)(g_flushedBytes / 1024),
        newest ? newest->w : 0, newest ? newest->h : 0, newest ? newest->row6z : 0, newest ? newest->row7z : 0);
    ld = d, lf = f;
    auto avg = [](int s, int m) { return g_gpuN[s][m] ? g_gpuMs[s][m] / g_gpuN[s][m] : -1.0; };
    Log("Cost (avg since last status): GPU TAA stage mod %.3f ms / game %.3f ms, final stage mod %.3f ms / game %.3f ms"
        " (-1 = not run), mod CPU %.3f ms per frame; %d not ready, %d disjoint",
        avg(0, 1), avg(0, 0), avg(1, 1), avg(1, 0), g_cpuModN ? g_cpuModMs / g_cpuModN : 0.0, g_gpuNotReady,
        g_gpuDisjoint);
    g_gpuNotReady = g_gpuDisjoint = 0;
    memset(g_gpuMs, 0, sizeof(g_gpuMs)), memset(g_gpuN, 0, sizeof(g_gpuN));
    LogFps();
    LogReflex();
    g_cpuModMs = 0, g_cpuModN = 0;
}

// The engine's live render scale (a float the renderer reads every frame), once found.
static volatile float* g_scaleAddr;
static float g_scaleGame = 1.0f; // the game's own value when the mod took over

static bool WriteFloatSafe(volatile float* a, float v)
{
    __try
    {
        *a = v;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// ================================================================== in-game menu (Home) and notices
// The input thread builds a text grid; the render thread uploads it and draws it into the game's final
// output after the final pass (no swap-chain hooks: those crash with the Steam overlay in this game).
static const int kMenuCols = 58, kMenuRows = 13;
static uint32_t g_grid[kMenuCols * kMenuRows];
static int g_gridCols, g_gridRows; // used part; 0 rows = nothing to draw
static volatile LONG g_gridVersion;
static SRWLOCK g_gridLock = SRWLOCK_INIT;
static volatile bool g_menuOpen;
// Failsafes: the menu only holds game input while it is actually on screen, and closes by itself after
// kMenuIdleSec without a key. Esc also closes it from the game's own window thread.
static volatile double g_menuDrawnAt; // last time the overlay drew the open menu
static volatile double g_menuInputAt; // last menu key
static const double kMenuIdleSec = 60.0, kMenuUnseenSec = 1.0;

static void CloseMenu(const char* why)
{
    if (!g_menuOpen)
        return;
    g_menuOpen = false;
    Log("Menu closed (%s)", why);
}
static volatile LONG g_wantShot;
static int g_menuSel;
static bool g_menuDirty;
static char g_toast[64];
static double g_toastUntil;
enum { kItemScale, kItemDlss, kItemUpscale, kItemPreset, kItemReflex, kItemReflexSleep, kItemSave, kItemCount };
static const int kSleepOrder[] = {1, 3, 2, 0}; // menu order of ReflexSleep values: auto, game, render, driver
static const char* const kReflexNames[] = {"off", "on", "on + boost"};
static const struct
{
    float scale;
    const char* name;
} kScales[] = {{0.0f, "game setting"}, {1.0f, "100% DLAA"}, {0.77f, "77% Ultra Quality"}, {0.667f, "67% Quality"},
               {0.58f, "58% Balanced"}, {0.5f, "50% Performance"}, {0.333f, "33% Ultra Perf."}};
static const struct
{
    int value;
    const char* name;
} kPresets[] = {{0, "NVIDIA default"}, {6, "F (CNN)"}, {10, "J (DLSS 4)"}, {11, "K (DLSS 4)"},
                {12, "L (DLSS 4.5)"}, {13, "M (DLSS 4.5)"}};

static const char* PresetName(int v)
{
    for (auto& p : kPresets)
        if (p.value == v)
            return p.name;
    return "custom";
}

static const char* QualityName(float ratio)
{
    return ratio >= 0.99f ? "DLAA" : ratio >= 0.65f ? "Quality" : ratio >= 0.56f ? "Balanced"
                                 : ratio >= 0.45f   ? "Performance"
                                                    : "Ultra Performance";
}

static void GridPut(uint32_t* g, int row, int col, const char* t, int colour)
{
    for (; *t && col < kMenuCols; t++, col++)
        g[row * kMenuCols + col] = (uint8_t)*t | (colour << 8);
}

enum { cWhite, cGrey, cGreen, cYellow, cCyan };

static void RebuildGrid()
{
    uint32_t g[kMenuCols * kMenuRows] = {};
    int cols = 0, rows = 0;
    char b[96];
    if (g_menuOpen)
    {
        GridPut(g, 0, 0, "NFS Heat DLSS " MOD_VERSION, cCyan);
        uint32_t iw = g_finalInW, ih = g_finalInH, ow = g_finalOutW, oh = g_finalOutH;
        bool upscaling = g_enabled && g_cfg.upscale && g_finalKnown && iw && (iw < ow || ih < oh);
        if (!g_enabled)
            sprintf_s(b, "Game TAA (DLSS off)");
        else if (upscaling)
            sprintf_s(b, "DLSS %ux%u -> %ux%u  %s", iw, ih, ow, oh, QualityName((float)iw / ow));
        else if (iw)
            sprintf_s(b, "DLAA %ux%u", iw, ih);
        else
            sprintf_s(b, "DLSS waiting for the game");
        float fps = g_presents && g_ftAvg > 0 ? 1000.0f / g_ftAvg : g_fpsNow; // Present-based when hooked
        if (fps > 0)
            sprintf_s(b + strlen(b), sizeof(b) - strlen(b), "  %.0f FPS", fps);
        GridPut(g, 1, 0, b, g_enabled ? cGreen : cYellow);
        if (g_ftAvg > 0)
        {
            int k = sprintf_s(b, "Frame time %.1f ms (max %.1f)", g_ftAvg, g_ftMax);
            if (g_latNow > 0)
                sprintf_s(b + k, sizeof(b) - k, "  Input->GPU %.1f ms", g_latNow);
            GridPut(g, 2, 0, b, cWhite);
        }
        auto item = [&](int row, int id, const char* label, const char* value) {
            bool sel = g_menuSel == id;
            GridPut(g, row, 0, sel ? ">" : " ", cYellow);
            GridPut(g, row, 2, label, cWhite);
            if (value)
            {
                sprintf_s(b, "< %s >", value);
                GridPut(g, row, 22, b, sel ? cYellow : cWhite);
            }
        };
        {
            char sv[40];
            const char* nm = nullptr;
            for (auto& k : kScales)
                if (fabsf(k.scale - g_cfg.renderScale) < 0.002f)
                    nm = k.name;
            if (!nm)
                sprintf_s(sv, "%d%%", (int)(g_cfg.renderScale * 100 + 0.5f)), nm = sv;
            item(3, kItemScale, "Render resolution", nm);
        }
        item(4, kItemDlss, "DLSS", g_enabled ? "on" : "off (game TAA)");
        item(5, kItemUpscale, "Upscaling", g_cfg.upscale ? "on" : "off (DLAA only)");
        item(6, kItemPreset, "Preset", PresetName(g_cfg.preset));
        {
            char rv[40];
            bool unavailable = g_cfg.reflex && (g_reflexApplied & 15) == g_cfg.reflex && !g_reflexActive;
            sprintf_s(rv, "%s%s", kReflexNames[g_cfg.reflex], unavailable ? " (unavailable)" : "");
            item(7, kItemReflex, "NVIDIA Reflex", rv);
            const char* now = g_tuneStep >= 0 ? "testing" : g_sleepGame ? "game thread" : "render thread";
            int m = g_cfg.reflexSleep;
            if (m == 1)
                sprintf_s(rv, "auto: %s", now);
            else
                sprintf_s(rv, "%s", m == 3 ? (g_simSrc >= 0 ? "game thread" : "game thread (not found)") : m == 2 ? "render thread" : "driver");
            item(8, kItemReflexSleep, "Reflex sleep", rv);
        }
        item(9, kItemSave, g_menuDirty ? "Save to NFSHeatDLSS.ini (Enter) *" : "Save to NFSHeatDLSS.ini (Enter)", nullptr);
        if (!g_scaleAddr)
            GridPut(g, 10, 0, "Render resolution control not available yet:", cYellow),
                GridPut(g, 11, 0, "using the game's Resolution Scale.", cYellow);
        else
            GridPut(g, 10, 0, "Keep the game's Resolution Scale at 100%.", cGrey);
        GridPut(g, 12, 0, "Up/Down select  Left/Right change  Home/Esc close", cGrey);
        cols = kMenuCols, rows = kMenuRows;
    }
    else if (NowSec() < g_toastUntil)
    {
        GridPut(g, 0, 0, g_toast, cWhite);
        cols = (int)strlen(g_toast), rows = 1;
    }
    AcquireSRWLockExclusive(&g_gridLock);
    memcpy(g_grid, g, sizeof(g));
    g_gridCols = cols, g_gridRows = rows;
    ReleaseSRWLockExclusive(&g_gridLock);
    InterlockedIncrement(&g_gridVersion);
}

static void Toast(const char* t)
{
    strncpy_s(g_toast, t, _TRUNCATE);
    g_toastUntil = NowSec() + 2.0;
    RebuildGrid();
}

static void SetEnabled(bool on)
{
    InterlockedExchange(&g_enabled, on ? 1 : 0);
    if (on)
        InterlockedExchange(&g_wantReset, 1);
    Log("DLSS %s", on ? "on" : "off (game TAA)");
    Beep(on ? 880 : 440, 80);
    if (!g_menuOpen)
        Toast(on ? "DLSS on" : "DLSS off (game TAA)");
}

// While the menu is open, keyboard messages to the game window are swallowed (arrow keys steer otherwise).
static HWND g_gameWnd;
static WNDPROC g_gameWndProc;
static LRESULT CALLBACK MenuWndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (g_menuOpen && NowSec() - g_menuDrawnAt > kMenuUnseenSec)
        CloseMenu("not on screen"); // never block input for a menu the player cannot see
    if (g_menuOpen && m == WM_KEYDOWN && w == VK_ESCAPE)
        CloseMenu("Esc");
    if (g_menuOpen)
        switch (m)
        {
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_CHAR:
            return 0;
        case WM_INPUT:
            return DefWindowProcW(h, m, w, l);
        }
    return CallWindowProcW(g_gameWndProc, h, m, w, l);
}

static void SubclassGameWindow()
{
    HWND h = GetForegroundWindow();
    DWORD pid = 0;
    if (g_gameWnd || !h || !GetWindowThreadProcessId(h, &pid) || pid != GetCurrentProcessId())
        return;
    g_gameWndProc = (WNDPROC)GetWindowLongPtrW(h, GWLP_WNDPROC);
    g_gameWnd = h;
    SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)MenuWndProc);
    Log("Menu: game window %p subclassed for input while the menu is open", h);
}

static void SaveMenuSettings()
{
    wchar_t v[16];
    WritePrivateProfileStringW(L"DLSS", L"Enabled", g_enabled ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"DLSS", L"Upscale", g_cfg.upscale ? L"1" : L"0", g_iniPath);
    swprintf_s(v, L"%.3f", g_cfg.renderScale);
    WritePrivateProfileStringW(L"DLSS", L"RenderScale", v, g_iniPath);
    swprintf_s(v, L"%d", g_cfg.preset);
    WritePrivateProfileStringW(L"DLSS", L"Preset", v, g_iniPath);
    swprintf_s(v, L"%d", g_cfg.reflex);
    WritePrivateProfileStringW(L"DLSS", L"Reflex", v, g_iniPath);
    swprintf_s(v, L"%d", g_cfg.reflexSleep);
    WritePrivateProfileStringW(L"DLSS", L"ReflexSleep", v, g_iniPath);
    g_menuDirty = false;
    Log("Menu: settings saved (DLSS %d, upscale %d, preset %d, reflex %d)", (int)g_enabled, g_cfg.upscale, g_cfg.preset,
        g_cfg.reflex);
}

// Called every 25 ms from the input thread.
static void MenuTick()
{
    static bool was[256];
    auto pressed = [&](int vk, bool repeat = false) {
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        static double next[256];
        bool hit = down && (!was[vk] || (repeat && NowSec() >= next[vk]));
        if (hit)
            next[vk] = NowSec() + (was[vk] ? 0.08 : 0.4);
        was[vk] = down;
        return hit;
    };
    bool changed = false;
    if (g_cfg.menuKey && pressed(g_cfg.menuKey))
    {
        g_menuOpen = !g_menuOpen;
        if (g_menuOpen)
            SubclassGameWindow(), g_menuDrawnAt = g_menuInputAt = NowSec();
        Log("Menu %s", g_menuOpen ? "opened" : "closed");
        changed = true;
    }
    if (g_menuOpen && NowSec() - g_menuDrawnAt > kMenuUnseenSec)
        CloseMenu("not on screen"), changed = true;
    if (g_menuOpen && NowSec() - g_menuInputAt > kMenuIdleSec)
        CloseMenu("idle"), changed = true;
    if (g_menuOpen)
    {
        if (pressed(VK_ESCAPE))
            g_menuOpen = false, changed = true;
        if (pressed(VK_UP, true))
            g_menuSel = (g_menuSel + kItemCount - 1) % kItemCount, changed = true;
        if (pressed(VK_DOWN, true))
            g_menuSel = (g_menuSel + 1) % kItemCount, changed = true;
        int dir = pressed(VK_LEFT, true) ? -1 : pressed(VK_RIGHT, true) ? 1 : 0;
        bool enter = pressed(VK_RETURN);
        if (changed || dir || enter)
            g_menuInputAt = NowSec();
        if (dir || enter)
        {
            changed = true;
            switch (g_menuSel)
            {
            case kItemScale:
            {
                int n = (int)(sizeof(kScales) / sizeof(kScales[0])), i = 0;
                while (i < n && fabsf(kScales[i].scale - g_cfg.renderScale) > 0.002f)
                    i++;
                i = i >= n ? 0 : (i + (dir ? dir : 1) + n) % n;
                g_cfg.renderScale = kScales[i].scale, g_menuDirty = true;
                Log("Menu: render scale %s", kScales[i].name);
                break;
            }
            case kItemDlss:
                SetEnabled(!g_enabled), g_menuDirty = true;
                break;
            case kItemUpscale:
                g_cfg.upscale = !g_cfg.upscale, g_menuDirty = true;
                InterlockedExchange(&g_wantReset, 1);
                Log("Menu: upscaling %s", g_cfg.upscale ? "on" : "off");
                break;
            case kItemPreset:
            {
                int n = (int)(sizeof(kPresets) / sizeof(kPresets[0])), i = 0;
                while (i < n && kPresets[i].value != g_cfg.preset)
                    i++;
                i = i >= n ? 0 : (i + (dir ? dir : 1) + n) % n;
                g_cfg.preset = kPresets[i].value, g_menuDirty = true;
                InterlockedExchange(&g_wantRecreate, 1);
                Log("Menu: preset %s", kPresets[i].name);
                break;
            }
            case kItemReflex:
                g_cfg.reflex = (g_cfg.reflex + (dir ? dir : 1) + 3) % 3, g_menuDirty = true;
                Log("Menu: Reflex %s", kReflexNames[g_cfg.reflex]);
                break;
            case kItemReflexSleep:
            {
                int i = 0;
                while (i < 3 && kSleepOrder[i] != g_cfg.reflexSleep)
                    i++;
                g_cfg.reflexSleep = kSleepOrder[(i + (dir ? dir : 1) + 4) % 4], g_menuDirty = true;
                if (g_cfg.reflexSleep == 1)
                    g_tuned = false; // auto: compare again
                SetSleepSite();
                Log("Menu: Reflex sleep %d (1 auto, 3 game thread, 2 render thread, 0 driver)", g_cfg.reflexSleep);
                break;
            }
            case kItemSave:
                if (enter)
                    SaveMenuSettings();
                break;
            }
        }
    }
    else
        for (int vk : {VK_ESCAPE, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN})
            was[vk] = (GetAsyncKeyState(vk) & 0x8000) != 0;
    // Refresh the open menu twice a second for the status line; drop expired notices.
    static double lastRefresh;
    static bool toastShown;
    static bool openShown;
    bool toastNow = NowSec() < g_toastUntil;
    if (changed || (g_menuOpen && NowSec() - lastRefresh > 0.5) || toastShown != toastNow || openShown != g_menuOpen)
    {
        lastRefresh = NowSec();
        RebuildGrid();
    }
    toastShown = toastNow, openShown = g_menuOpen;
}

// Render thread, after the game's final pass (u0 still bound to the game's output).
static void DrawOverlay(ID3D11DeviceContext* c)
{
    static ID3D11ComputeShader* cs;
    static ID3D11Buffer *textBuf, *cb;
    static ID3D11ShaderResourceView *textSrv, *fontSrv;
    static ID3DDeviceContextState* ovState; // own state: the menu must work before DLSS has ever run
    static LONG uploaded = -1;
    static bool failed;
    if (failed || g_gridRows == 0)
        return;
    InModScope guard;
    if (!cs)
    {
        ID3D11Device* dev = nullptr;
        c->GetDevice(&dev);
        D3D11_BUFFER_DESC tb = {sizeof(g_grid), D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0, 0};
        D3D11_SHADER_RESOURCE_VIEW_DESC tv = {DXGI_FORMAT_R32_UINT, D3D11_SRV_DIMENSION_BUFFER};
        tv.Buffer.NumElements = kMenuCols * kMenuRows;
        D3D11_BUFFER_DESC cbd = {32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        D3D11_TEXTURE2D_DESC fd = {(UINT)kFontW, (UINT)kFontCH, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE,
                                   D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA fdat = {kFontAtlas, (UINT)kFontW, 0};
        ID3D11Texture2D* font = nullptr;
        ID3D11Device1* dev1 = nullptr;
        D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel();
        bool ok = SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), (void**)&dev1)) &&
                  SUCCEEDED(dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1),
                                                           nullptr, &ovState)) &&
                  SUCCEEDED(dev->CreateComputeShader(g_csOverlay, sizeof(g_csOverlay), nullptr, &cs)) &&
                  SUCCEEDED(dev->CreateBuffer(&tb, nullptr, &textBuf)) &&
                  SUCCEEDED(dev->CreateShaderResourceView(textBuf, &tv, &textSrv)) &&
                  SUCCEEDED(dev->CreateBuffer(&cbd, nullptr, &cb)) &&
                  SUCCEEDED(dev->CreateTexture2D(&fd, &fdat, &font)) &&
                  SUCCEEDED(dev->CreateShaderResourceView(font, nullptr, &fontSrv));
        SafeRelease(font), SafeRelease(dev1);
        dev->Release();
        if (!ok)
        {
            Log("ERROR: menu overlay resources could not be created");
            failed = true;
            return;
        }
    }
    ID3D11UnorderedAccessView* uav = nullptr;
    c->CSGetUnorderedAccessViews(0, 1, &uav);
    ID3D11DeviceContext1* c1 = nullptr;
    if (!uav || FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1)))
    {
        SafeRelease(uav);
        return;
    }
    ID3DDeviceContextState* gameState = nullptr;
    c1->SwapDeviceContextState(ovState, &gameState);
    int cols, rows;
    D3D11_MAPPED_SUBRESOURCE m;
    LONG ver = g_gridVersion;
    AcquireSRWLockShared(&g_gridLock);
    cols = g_gridCols, rows = g_gridRows;
    if (ver != uploaded && SUCCEEDED(c->Map(textBuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        // The grid is kMenuCols wide; the shader reads it with the used width, so repack.
        uint32_t* dst = (uint32_t*)m.pData;
        for (int r = 0; r < rows; r++)
            memcpy(dst + r * cols, g_grid + r * kMenuCols, cols * 4);
        c->Unmap(textBuf, 0);
        uploaded = ver;
    }
    ReleaseSRWLockShared(&g_gridLock);
    if (SUCCEEDED(c->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
    {
        struct
        {
            uint32_t x, y, cols, rows;
            float white, pad[3];
        } k = {48, 48, (uint32_t)cols, (uint32_t)rows, g_finalIsHdr ? 2.5f : 1.0f, {}};
        memcpy(m.pData, &k, sizeof(k));
        c->Unmap(cb, 0);
    }
    ID3D11ShaderResourceView* srv[2] = {textSrv, fontSrv};
    c->CSSetShader(cs, nullptr, 0);
    c->CSSetShaderResources(0, 2, srv);
    c->CSSetConstantBuffers(0, 1, &cb);
    c->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    UINT w = cols * 12 + 24, h = rows * 24 + 24;
    ((PFN_Dispatch)g_tmplImm.orig[C_Dispatch])(c, (w + 7) / 8, (h + 7) / 8, 1);
    if (g_menuOpen)
        g_menuDrawnAt = NowSec();
    ID3D11ShaderResourceView* ns[2] = {};
    ID3D11UnorderedAccessView* nu = nullptr;
    c->CSSetShaderResources(0, 2, ns);
    c->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);
    c1->SwapDeviceContextState(gameState, nullptr);
    gameState->Release();
    c1->Release();
    if (InterlockedExchange(&g_wantShot, 0))
    {
        ID3D11Resource* r = nullptr;
        uav->GetResource(&r);
        std::vector<float> img;
        uint32_t iw, ih;
        DXGI_FORMAT f;
        if (ReadAnyTexture(c, r, img, iw, ih, f))
        {
            static int n;
            wchar_t path[MAX_PATH];
            swprintf_s(path, L"%sshot_%d.png", g_outDir, ++n);
            for (auto& v : img)
                v /= g_finalIsHdr ? 2.5f : 1.0f; // paper white -> 1 before the PNG tone map
            SaveRgbaPng(img, iw, ih, 1.0f, path);
            Log("Shot %d saved (%ux%u)", n, iw, ih);
        }
        SafeRelease(r);
    }
    uav->Release();
}

// ------------------------------------------------------------------ memory search (finding the render scale)
// "scan <float>" collects writable addresses holding that value, "next <float>" keeps those that now
// hold the new value, "cands" lists them, "poke <index> <float>" writes one.
static std::vector<uintptr_t> g_scan;

static bool IsWritable(DWORD prot)
{
    if (prot & (PAGE_GUARD | PAGE_NOACCESS))
        return false;
    return (prot & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

static size_t ScanRegion(const float* p, size_t n, float lo, float hi, std::vector<uintptr_t>& out)
{
    size_t found = 0;
    __try
    {
        for (size_t i = 0; i < n; i++)
            if (p[i] >= lo && p[i] <= hi && out.size() < 20000000)
                out.push_back((uintptr_t)&p[i]), found++;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return found;
}

static bool ReadFloatSafe(uintptr_t a, float* v)
{
    __try
    {
        *v = *(const volatile float*)a;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static void DescribeAddress(uintptr_t a, char* b, size_t n)
{
    HMODULE m = nullptr;
    MEMORY_BASIC_INFORMATION mbi = {};
    VirtualQuery((void*)a, &mbi, sizeof(mbi));
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)a, &m) && m)
    {
        wchar_t name[MAX_PATH];
        GetModuleFileNameW(m, name, MAX_PATH);
        const wchar_t* base = wcsrchr(name, L'\\');
        _snprintf_s(b, n, _TRUNCATE, "%S+0x%llX", base ? base + 1 : name, (unsigned long long)(a - (uintptr_t)m));
    }
    else
        _snprintf_s(b, n, _TRUNCATE, "%s region %p+0x%llX", mbi.Type == MEM_PRIVATE ? "heap" : "mapped",
                    mbi.AllocationBase, (unsigned long long)(a - (uintptr_t)mbi.AllocationBase));
}


// The engine's render scale lives in a heap object reached from a static pointer in the exe (found with
// scan/next/ptrscan). Which static pointer survives a restart is not proven yet, so every one that led to it
// is tried, and a candidate is accepted only if its value matches the real render ratio
// (TAA width / window width) while the mod is not writing it.
static const struct
{
    uintptr_t rva, off;
} kScalePaths[] = {{0x4269950, 0x50},  {0x4F030A8, 0xAB0},  {0x4F7E948, 0x1DC0},
                   {0x4F96F78, 0x37F0}, {0x507B788, 0x2CD0}, {0x529A298, 0x1850}};

static bool g_scaleManual; // set by "usecand"
static bool g_scaleWriting;

static bool ReadSafe(uint64_t a, void* out, size_t n)
{
    __try
    {
        memcpy(out, (const void*)a, n);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static float RenderRatio()
{
    HWND h = g_gameWnd ? g_gameWnd : GetForegroundWindow();
    DWORD pid = 0;
    RECT r = {};
    if (!h || !GetWindowThreadProcessId(h, &pid) || pid != GetCurrentProcessId() || !GetClientRect(h, &r) ||
        r.right < 320 || !g_taaW)
        return 0;
    return (float)g_taaW / (float)r.right;
}

static volatile float* ScalePathAddress(int i)
{
    uintptr_t obj = 0;
    float v = 0;
    uintptr_t base = (uintptr_t)GetModuleHandleW(nullptr);
    if (!ReadSafe(base + kScalePaths[i].rva, &obj, sizeof(obj)) || obj < 0x10000 || obj > 0x7FFFFFFF0000ull)
        return nullptr;
    if (!ReadFloatSafe(obj + kScalePaths[i].off, &v) || !(v >= 0.2f && v <= 2.0f))
        return nullptr;
    return (volatile float*)(obj + kScalePaths[i].off);
}

static volatile float* ResolveScaleAddress()
{
    static int good = -1; // path validated this session
    if (good >= 0)
    {
        if (volatile float* a = ScalePathAddress(good))
            return a;
        good = -1;
    }
    float ratio = RenderRatio();
    if (ratio <= 0)
        return nullptr;
    for (int i = 0; i < (int)(sizeof(kScalePaths) / sizeof(kScalePaths[0])); i++)
        if (volatile float* a = ScalePathAddress(i))
            if (fabsf(*a - ratio) < 0.01f)
            {
                good = i;
                Log("Render scale path %d validated (value %.3f, render ratio %.3f)", i, *a, ratio);
                return a;
            }
    return nullptr;
}

// Called from the input thread every tick: keeps the engine at the mod's render scale.
static void ApplyRenderScale()
{
    if (!g_scaleManual)
    {
        volatile float* a = ResolveScaleAddress();
        if (a != g_scaleAddr)
        {
            if (a)
                Log("Render scale found at %p (value %.3f)", (void*)a, *a);
            g_scaleAddr = a, g_scaleWriting = false;
            RebuildGrid();
        }
    }
    if (!g_scaleAddr)
        return;
    float cur = 0;
    if (!ReadFloatSafe((uintptr_t)g_scaleAddr, &cur))
    {
        Log("Render scale address no longer readable");
        g_scaleAddr = nullptr, g_scaleManual = false, g_scaleWriting = false;
        return;
    }
    if (g_cfg.renderScale <= 0.0f || !g_enabled) // DLSS off (F10): the vanilla game, its own resolution
    {
        if (g_scaleWriting) // handing control back: restore the game's own value
            WriteFloatSafe(g_scaleAddr, g_scaleGame), g_scaleWriting = false;
        return;
    }
    if (!g_scaleWriting)
        g_scaleGame = cur, g_scaleWriting = true;
    float want = std::max(0.25f, std::min(1.0f, g_cfg.renderScale));
    if (fabsf(cur - want) > 1e-4f)
        WriteFloatSafe(g_scaleAddr, want);
}

static size_t ScanPointers(const uint64_t* p, size_t n, uint64_t lo, uint64_t hi, std::vector<uintptr_t>& out)
{
    size_t found = 0;
    __try
    {
        for (size_t i = 0; i < n; i++)
            if (p[i] >= lo && p[i] <= hi && out.size() < 100000)
                out.push_back((uintptr_t)&p[i]), found++;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return found;
}

static void ScanCommand(const char* cmd, const char* args)
{
    double t0 = NowSec();
    if (!_stricmp(cmd, "usecand"))
    {
        size_t i = (size_t)atoi(args);
        if (i >= g_scan.size())
            return Log("usecand: %zu candidates", g_scan.size());
        g_scaleAddr = (volatile float*)g_scan[i];
        g_scaleManual = true, g_scaleWriting = false;
        ReadFloatSafe(g_scan[i], &g_scaleGame);
        Log("Render scale address set to %p (game value %.3f)", (void*)g_scan[i], g_scaleGame);
        return;
    }
    if (!_stricmp(cmd, "ptrscan"))
    {
        // Pointers to [target - range, target], level 1, in every readable region (image sections included).
        uint64_t target = _strtoui64(args, nullptr, 16);
        const char* sp = strchr(args, ' ');
        uint64_t range = sp ? _strtoui64(sp + 1, nullptr, 16) : 0x4000;
        if (!target && g_scaleAddr)
            target = (uint64_t)g_scaleAddr;
        std::vector<uintptr_t> hits;
        for (uintptr_t a = 0x10000; a < 0x7FFFFFFF0000ull;)
        {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery((void*)a, &mbi, sizeof(mbi)))
                break;
            uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
                            (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
            if (readable && mbi.RegionSize < (1ull << 32) && (uintptr_t)mbi.BaseAddress != (uintptr_t)g_scan.data())
                ScanPointers((const uint64_t*)mbi.BaseAddress, mbi.RegionSize / 8, target - range, target, hits);
            a = next;
        }
        Log("Pointer scan for %p (-0x%llX): %zu hits in %.1f s", (void*)target, (unsigned long long)range, hits.size(),
            NowSec() - t0);
        // Image (static) pointers first.
        int shown = 0;
        for (int pass = 0; pass < 2; pass++)
            for (uintptr_t h : hits)
            {
                MEMORY_BASIC_INFORMATION mbi;
                VirtualQuery((void*)h, &mbi, sizeof(mbi));
                if ((mbi.Type == MEM_IMAGE) != (pass == 0) || shown >= 80 || mbi.AllocationBase == (void*)g_self)
                    continue;
                char d[160];
                DescribeAddress(h, d, sizeof(d));
                uint64_t v = 0;
                ReadSafe(h, &v, 8);
                Log("  %s %p -> %p (+0x%llX)  %s", pass == 0 ? "STATIC" : "heap", (void*)h, (void*)v,
                    (unsigned long long)(target - v), d);
                shown++;
            }
        return;
    }
    if (!_stricmp(cmd, "dump"))
    {
        uint64_t a = _strtoui64(args, nullptr, 16);
        if (!a && g_scaleAddr)
            a = (uint64_t)g_scaleAddr - 0x100;
        for (int r = 0; r < 32; r++)
        {
            uint64_t q[2] = {};
            float f[4] = {};
            if (!ReadSafe(a + r * 16, q, 16))
                break;
            memcpy(f, q, 16);
            Log("  %p: %016llX %016llX  %.4g %.4g %.4g %.4g", (void*)(a + r * 16), (unsigned long long)q[0],
                (unsigned long long)q[1], f[0], f[1], f[2], f[3]);
        }
        return;
    }
    if (!_stricmp(cmd, "scan"))
    {
        float v = (float)atof(args), lo = v - 1e-4f, hi = v + 1e-4f;
        g_scan.clear();
        g_scan.reserve(1 << 20);
        size_t regions = 0, bytes = 0;
        for (uintptr_t a = 0x10000; a < 0x7FFFFFFF0000ull;)
        {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery((void*)a, &mbi, sizeof(mbi)))
                break;
            uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
            if (mbi.State == MEM_COMMIT && IsWritable(mbi.Protect) && mbi.RegionSize < (1ull << 32))
            {
                ScanRegion((const float*)mbi.BaseAddress, mbi.RegionSize / 4, lo, hi, g_scan);
                regions++, bytes += mbi.RegionSize;
            }
            a = next;
        }
        Log("Scan %.4f: %zu matches in %zu regions (%zu MB) in %.1f s", v, g_scan.size(), regions, bytes >> 20,
            NowSec() - t0);
    }
    else if (!_stricmp(cmd, "next"))
    {
        float v = (float)atof(args), lo = v - 1e-4f, hi = v + 1e-4f;
        size_t before = g_scan.size(), k = 0;
        for (uintptr_t a : g_scan)
        {
            float x;
            if (ReadFloatSafe(a, &x) && x >= lo && x <= hi)
                g_scan[k++] = a;
        }
        g_scan.resize(k);
        Log("Next %.4f: %zu -> %zu matches", v, before, k);
    }
    if (!_stricmp(cmd, "cands") || ((!_stricmp(cmd, "next") || !_stricmp(cmd, "scan")) && g_scan.size() <= 40))
    {
        Log("Candidates (%zu):", g_scan.size());
        for (size_t i = 0; i < g_scan.size() && i < 60; i++)
        {
            char d[160];
            float x = 0;
            ReadFloatSafe(g_scan[i], &x);
            DescribeAddress(g_scan[i], d, sizeof(d));
            Log("  [%zu] %p = %.4f  %s", i, (void*)g_scan[i], x, d);
        }
    }
    else if (!_stricmp(cmd, "poke"))
    {
        size_t i = (size_t)atoi(args);
        const char* sp = strchr(args, ' ');
        if (i >= g_scan.size() || !sp)
            return Log("poke: usage poke <index> <value>, %zu candidates", g_scan.size());
        float v = (float)atof(sp + 1), old = 0;
        ReadFloatSafe(g_scan[i], &old);
        DWORD prot;
        if (VirtualProtect((void*)g_scan[i], 4, PAGE_READWRITE, &prot))
        {
            *(volatile float*)g_scan[i] = v;
            VirtualProtect((void*)g_scan[i], 4, prot, &prot);
        }
        Log("poke [%zu] %p: %.4f -> %.4f", i, (void*)g_scan[i], old, v);
    }
}

static void RunCommand(const char* line)
{
    Log("Command: %s", line);
    if (!_stricmp(line, "on"))
        SetEnabled(true);
    else if (!_stricmp(line, "off"))
        SetEnabled(false);
    else if (!_stricmp(line, "toggle"))
        SetEnabled(!g_enabled);
    else if (!_stricmp(line, "snap"))
        InterlockedExchange(&g_wantSnap, 1);
    else if (!_strnicmp(line, "scan ", 5) || !_strnicmp(line, "next ", 5) || !_stricmp(line, "cands") ||
             !_strnicmp(line, "poke ", 5) || !_strnicmp(line, "usecand", 7) || !_strnicmp(line, "ptrscan", 7) ||
             !_strnicmp(line, "dump", 4))
    {
        char cmd[12] = {};
        sscanf_s(line, "%11s", cmd, (unsigned)sizeof(cmd));
        ScanCommand(cmd, line + strlen(cmd) + (line[strlen(cmd)] ? 1 : 0));
    }
    else if (!_stricmp(line, "fps"))
        LogFps();
    else if (!_stricmp(line, "menu"))
    {
        g_menuOpen = !g_menuOpen;
        g_menuDrawnAt = g_menuInputAt = NowSec();
        RebuildGrid();
    }
    else if (!_stricmp(line, "menutext")) // the menu as text in the log (no screen needed)
    {
        bool was = g_menuOpen;
        g_menuOpen = true;
        RebuildGrid();
        AcquireSRWLockShared(&g_gridLock);
        for (int r = 0; r < g_gridRows; r++)
        {
            char row[kMenuCols + 1];
            for (int c = 0; c < kMenuCols; c++)
                row[c] = (char)(g_grid[r * kMenuCols + c] & 0xFF) ? (char)(g_grid[r * kMenuCols + c] & 0xFF) : ' ';
            int n = kMenuCols;
            while (n > 0 && row[n - 1] == ' ')
                n--;
            row[n] = 0;
            Log("Menu | %s", row);
        }
        ReleaseSRWLockShared(&g_gridLock);
        g_menuOpen = was;
        RebuildGrid();
    }
    else if (!_stricmp(line, "shot"))
    {
        if (g_gridRows == 0)
            Toast("shot");
        InterlockedExchange(&g_wantShot, 1);
    }
    else if (!_stricmp(line, "finaldiag"))
        InterlockedExchange(&g_wantFinalDiag, 1);
    else if (!_strnicmp(line, "diag", 4))
    {
        int n = atoi(line + 4);
        InterlockedExchange(&g_wantDiag, n > 0 ? std::min(n, 20) : 1);
    }
    else if (!_stricmp(line, "reset"))
        InterlockedExchange(&g_wantReset, 1);
    else if (!_stricmp(line, "status"))
        LogStatus();
    else if (!_strnicmp(line, "scale ", 6))
    {
        g_cfg.renderScale = (float)atof(line + 6);
        Log("Render scale %.2f%s", g_cfg.renderScale, g_scaleAddr ? "" : " (address not found yet)");
        RebuildGrid();
    }
    else if (!_strnicmp(line, "reflexsleep ", 12))
    {
        g_cfg.reflexSleep = std::min(std::max(atoi(line + 12), 0), 3);
        Log("Reflex: sleep site %d (1 auto, 2 after Present, 3 game thread, 0 driver only)", g_cfg.reflexSleep);
    }
    else if (!_stricmp(line, "reflextune"))
        g_tuned = false, Log("Reflex: sleep sites will be compared again");
    else if (!_stricmp(line, "reload"))
    {
        // Jitter/MV scales apply at once; preset and flags need a new feature.
        int preset = g_cfg.preset, flags = g_cfg.createFlags, uflags = g_cfg.upscaleFlags;
        LoadConfig(false);
        if (preset != g_cfg.preset || flags != g_cfg.createFlags || uflags != g_cfg.upscaleFlags)
            InterlockedExchange(&g_wantRecreate, 1);
        Log("Config reloaded: preset %d flags %X MV scale %.3f %.3f jitter scale %.3f %.3f colour clamp %.1f",
            g_cfg.preset, g_cfg.createFlags, g_cfg.mvScaleX, g_cfg.mvScaleY, g_cfg.jitterScaleX, g_cfg.jitterScaleY,
            g_cfg.colorClamp);
    }
    else
        Log("Unknown command (on, off, toggle, snap, diag [n], reset, status, reload, reflexsleep 0-3, reflextune)");
}

static void PollCommandFile()
{
    wchar_t cp[MAX_PATH];
    swprintf_s(cp, L"%scommand.txt", g_outDir);
    if (GetFileAttributesW(cp) == INVALID_FILE_ATTRIBUTES)
        return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, cp, L"rb") || !f)
        return;
    char buf[1024] = {};
    fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    DeleteFileW(cp);
    char* ctx = nullptr;
    for (char* line = strtok_s(buf, "\r\n", &ctx); line; line = strtok_s(nullptr, "\r\n", &ctx))
    {
        while (*line == ' ')
            line++;
        if (*line)
            RunCommand(line);
    }
}

// Menu keys and the render scale run on their own thread, so a slow command (memory search, status)
// never leaves the menu stuck open.
static DWORD WINAPI MenuThread(LPVOID)
{
    for (;;)
    {
        Sleep(15);
        MenuTick();
        ApplyRenderScale();
    }
}

static DWORD WINAPI BootThread(LPVOID)
{
    if (!InstallHooks())
        return 0;
    if (HANDLE mt = CreateThread(nullptr, 0, MenuThread, nullptr, 0, nullptr))
        CloseHandle(mt);
    bool keyWasDown = false;
    double lastStats = NowSec(), lastCmd = 0, lastReflex = 0, lastLat = 0;
    for (;;)
    {
        Sleep(25);
        double t = NowSec();
        bool down = g_cfg.toggleKey && (GetAsyncKeyState(g_cfg.toggleKey) & 0x8000) != 0;
        if (down && !keyWasDown)
            SetEnabled(!g_enabled);
        keyWasDown = down;
        if (t - lastCmd >= 0.25)
        {
            lastCmd = t;
            PollCommandFile();
        }
        if (t - lastLat >= 0.5)
        {
            lastLat = t;
            double lat = 0;
            g_latNow = LatencyReport(nullptr, nullptr, nullptr, &lat) >= 8 ? (float)lat : 0.0f;
            nv::SleepStatusParams rs;
            if (ReflexStatus(rs))
                InterlockedExchange(&g_reflexActive, rs.lowLatencyMode); // the driver takes a moment to report it
        }
        if (t - lastReflex >= 2.0)
        {
            lastReflex = t;
            HookXInput();
            EvaluateFrameSources();
        }
        if (g_cfg.statsEverySec > 0 && t - lastStats >= g_cfg.statsEverySec)
        {
            lastStats = t;
            LogStatus();
        }
    }
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;
    g_self = hinst;
    DisableThreadLibraryCalls(hinst);
    InitThunks();

    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* exeName = wcsrchr(exe, L'\\');
    exeName = exeName ? exeName + 1 : exe;
    if (_wcsnicmp(exeName, L"NeedForSpeedHeat", 16) != 0)
        return TRUE; // only the game (launchers and tools load the proxy too)

    wchar_t name[64];
    swprintf_s(name, L"Local\\NFSHeatDLSS_%lu", GetCurrentProcessId());
    HANDLE mtx = CreateMutexW(nullptr, FALSE, name);
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS)
        return TRUE; // loaded twice (as both proxy names): the first copy does the work

    LARGE_INTEGER li;
    QueryPerformanceFrequency(&li);
    g_qpcFreq = li.QuadPart;
    QueryPerformanceCounter(&li);
    g_qpcStart = li.QuadPart;
    InitializeCriticalSection(&g_logCs);

    GetModuleFileNameW(hinst, g_dllDir, MAX_PATH);
    wchar_t* slash = wcsrchr(g_dllDir, L'\\');
    if (slash)
        slash[1] = 0;
    swprintf_s(g_iniPath, L"%sNFSHeatDLSS.ini", g_dllDir);
    swprintf_s(g_outDir, L"%sNFSHeatDLSS\\", g_dllDir);
    CreateDirectoryW(g_outDir, nullptr);
    LoadConfig(true);
    g_enabled = g_cfg.enabled ? 1 : 0;

    wchar_t logPath[MAX_PATH];
    swprintf_s(logPath, L"%sNFSHeatDLSS.log", g_outDir);
    g_log = _wfsopen(logPath, L"w", _SH_DENYNO); // readable while the game runs
    Log("NFSHeatDLSS %s loaded into %S, DLSS %s at start, toggle key 0x%X", MOD_VERSION, exeName,
        g_enabled ? "on" : "off", g_cfg.toggleKey);

    HANDLE th = CreateThread(nullptr, 0, BootThread, nullptr, 0, nullptr);
    if (th)
        CloseHandle(th);
    return TRUE;
}
