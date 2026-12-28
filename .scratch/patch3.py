import sys
p=sys.argv[1]; s=open(p,encoding='utf-8').read()
def rep(o,n):
    global s
    assert s.count(o)==1,o
    s=s.replace(o,n)
rep('#define PROBE_VERSION "0.2.0"','#define PROBE_VERSION "0.3.0"')
rep('    D3_CreateDeferredContext3 = 62,\n','    D3_CreateDeferredContext3 = 62,\n    D_GetImmediateContext = 40,\n')
# GetImmediateContext hook, defined before HookDeviceVtable
rep('static void HookDeviceVtable(ID3D11Device* dev)\n{',
'''typedef void(STDMETHODCALLTYPE* PFN_GetImmediateContext)(ID3D11Device*, ID3D11DeviceContext**);
static void HookContext(ID3D11DeviceContext* ctx);
static void STDMETHODCALLTYPE Hk_GetImmediateContext(ID3D11Device* d, ID3D11DeviceContext** out)
{
    ((PFN_GetImmediateContext)Orig(d, D_GetImmediateContext))(d, out);
    if (out && *out)
        HookContext(*out);
}

static void HookDeviceVtable(ID3D11Device* dev)
{''')
rep('        PatchSlot(r, D_CreateDeferredContext, (void*)Hk_CreateDeferredContext);\n',
    '        PatchSlot(r, D_CreateDeferredContext, (void*)Hk_CreateDeferredContext);\n        PatchSlot(r, D_GetImmediateContext, (void*)Hk_GetImmediateContext);\n')
# creation hooks + EAT/pointer patching, inserted before bootstrap section
rep('// ================================================================== bootstrap\n',
r'''// ================================================================== D3D11CreateDevice interception
// Frostbite appears to copy the context's method pointers when it creates the device: hooking the
// context vtable later (at the first shader) saw no draws at all in probe 0.2.0. So the creation
// functions are intercepted, and the new device and immediate context are hooked before the game
// gets them back. Done two ways: the d3d11.dll export table (for later GetProcAddress calls), and
// every copy of the real function address already stored in the game's image (its import table,
// which Denuvo resolves itself).
static PFN_D3D11_CREATE_DEVICE g_realCreateDevice;
static PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN g_realCreateDeviceSc;

static void OnDeviceCreated(const char* fn, HRESULT hr, ID3D11Device** dev, ID3D11DeviceContext** ctx, UINT flags)
{
    Log("%s(flags %X) -> %08lX device %p context %p", fn, flags, hr, dev ? *dev : nullptr, ctx ? *ctx : nullptr);
    if (FAILED(hr))
        return;
    if (dev && *dev)
        EnsureDevice(*dev);
    if (ctx && *ctx)
        HookContext(*ctx);
}

static HRESULT WINAPI Hk_D3D11CreateDevice(IDXGIAdapter* a, D3D_DRIVER_TYPE t, HMODULE sw, UINT flags,
                                           const D3D_FEATURE_LEVEL* fl, UINT n, UINT sdk, ID3D11Device** dev,
                                           D3D_FEATURE_LEVEL* got, ID3D11DeviceContext** ctx)
{
    HRESULT hr = g_realCreateDevice(a, t, sw, flags, fl, n, sdk, dev, got, ctx);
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
    OnDeviceCreated("D3D11CreateDeviceAndSwapChain", hr, dev, ctx, flags);
    return hr;
}

// A jmp stub inside 2 GB above `base`, so its address fits a 32-bit export RVA.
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

// Replaces every stored copy of real[i] with hook[i] in the game's own image.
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
        {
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
                            Log("Game pointer to the real %s at exe+0x%llX replaced", i ? "D3D11CreateDeviceAndSwapChain" : "D3D11CreateDevice",
                                (unsigned long long)((uint8_t*)q - base));
                        }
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

// ================================================================== bootstrap
''')
rep('''    HookDeviceVtable(dev);
    Log("Hooks installed: device vtable %p", *(void**)dev);
    SafeRelease(ctx);
    dev->Release();
    return true;''','''    HookDeviceVtable(dev);
    Log("Hooks installed: device vtable %p", *(void**)dev);
    SafeRelease(ctx);
    dev->Release();
    HookDeviceCreation(d3d11);
    return true;''')
# stats: always log, and check whether hooked slots are still ours
rep('''    if (dt > 0 && d != ld)
        Log(''','''    int live = 0, lost = 0;
    for (LONG i = 0; i < g_vtCount; i++)
        if (!strcmp(g_vts[i].what, "context"))
            (g_vts[i].vt[C_Draw] == (void*)Hk_Draw ? live : lost)++;
    if (dt > 0)
        Log("Context vtables: %d still hooked, %d overwritten by someone else", live, lost);
    if (dt > 0)
        Log(''')
open(p,'w',encoding='utf-8').write(s)
