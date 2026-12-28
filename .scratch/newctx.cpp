// d3d11 gives every context its own copy of the vtable (inside the object) and swaps 24 of its slots
// between a "steady" and a "first call after Flush" variant all the time. A patched object table is
// therefore undone at the next Flush. The steady variant is copied from a static template table in
// d3d11.dll's .rdata, and the flush variant re-dispatches through the table after restoring it, so
// patching the template catches every call. The templates are found by matching a fresh dummy
// context's table (immediate and deferred have different ones).
static const struct
{
    int slot;
    void* hook;
} kCtxHooks[] = {
    {C_DrawIndexed, (void*)Hk_DrawIndexed},
    {C_Draw, (void*)Hk_Draw},
    {C_Map, (void*)Hk_Map},
    {C_Unmap, (void*)Hk_Unmap},
    {C_DrawIndexedInstanced, (void*)Hk_DrawIndexedInstanced},
    {C_DrawInstanced, (void*)Hk_DrawInstanced},
    {C_DrawIndexedInstancedIndirect, (void*)Hk_DrawIndexedInstancedIndirect},
    {C_DrawInstancedIndirect, (void*)Hk_DrawInstancedIndirect},
    {C_Dispatch, (void*)Hk_Dispatch},
    {C_DispatchIndirect, (void*)Hk_DispatchIndirect},
    {C_CopySubresourceRegion, (void*)Hk_CopySubresourceRegion},
    {C_CopyResource, (void*)Hk_CopyResource},
    {C_UpdateSubresource, (void*)Hk_UpdateSubresource},
    {C_ClearRenderTargetView, (void*)Hk_ClearRTV},
    {C_ResolveSubresource, (void*)Hk_ResolveSubresource},
    {C_ExecuteCommandList, (void*)Hk_ExecuteCommandList},
    {C_FinishCommandList, (void*)Hk_FinishCommandList},
    {C1_UpdateSubresource1, (void*)Hk_UpdateSubresource1},
};
static const int kTableSlots = 117; // ID3D11DeviceContext1 up to UpdateSubresource1

static bool FindTemplate(ID3D11DeviceContext* c, CtxTemplate& t, const char* what)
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
        for (void** q = (void**)p + C_Draw; (uint8_t*)(q - C_Draw + kTableSlots) <= e; q++)
        {
            if (*q != live[C_Draw])
                continue;
            void** tb = q - C_Draw;
            int score = 0;
            for (int i = 0; i < kTableSlots; i++)
                score += tb[i] == live[i];
            if (score > bestScore)
                bestScore = score, best = tb;
        }
    }
    if (!best || bestScore < 100)
    {
        Log("WARNING: %s context template not found (best match %d/%d) - hooks may miss calls", what, bestScore,
            kTableSlots);
        return false;
    }
    t.table = best;
    t.found = true;
    Log("%s context template at d3d11+0x%llX (%d/%d slots match)", what,
        (unsigned long long)((uint8_t*)best - base), bestScore, kTableSlots);
    return true;
}

static void PatchTemplate(CtxTemplate& t, ID3D11DeviceContext* c, const char* what)
{
    if (!t.found)
        return;
    void** live = *(void***)c;
    int n = 0;
    for (auto& h : kCtxHooks)
    {
        void** slot = &t.table[h.slot];
        if (*slot == h.hook)
            continue;
        if (*slot != live[h.slot])
        {
            Log("%s template slot %d differs from the live table - not hooked", what, h.slot);
            continue;
        }
        t.orig[h.slot] = *slot;
        MemoryBarrier();
        DWORD old;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
        {
            *slot = h.hook;
            VirtualProtect(slot, sizeof(void*), old, &old);
            n++;
        }
    }
    Log("%s context template: %d slots hooked", what, n);
}

static std::unordered_map<void*, int> g_ctxSeen; // under g_vtLock

// Patches the context's own table for the slots that currently hold the steady variant (the
// others are restored from the patched template at the next call).
static void HookContext(ID3D11DeviceContext* ctx)
{
    if (!ctx)
        return;
    bool imm = ctx->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
    CtxTemplate& t = imm ? g_tmplImm : g_tmplDef;
    void** vt = *(void***)ctx;
    AcquireSRWLockExclusive(&g_vtLock);
    int n = 0;
    for (auto& h : kCtxHooks)
    {
        if (!t.orig[h.slot])
        {
            if (t.found)
                continue; // template slot not hooked
            t.orig[h.slot] = vt[h.slot]; // no template: hook the object table only (best effort)
        }
        if (vt[h.slot] == t.orig[h.slot])
        {
            DWORD old;
            if (VirtualProtect(&vt[h.slot], sizeof(void*), PAGE_READWRITE, &old))
            {
                vt[h.slot] = h.hook;
                VirtualProtect(&vt[h.slot], sizeof(void*), old, &old);
                n++;
            }
        }
    }
    bool fresh = g_ctxSeen.emplace(ctx, 1).second;
    ReleaseSRWLockExclusive(&g_vtLock);
    if (fresh)
        Log("Context %p %s hooked (%d live slots patched, template %s)", ctx, imm ? "immediate" : "deferred", n,
            t.found ? "yes" : "NO");
}

static void InstallContextTemplates(ID3D11Device* dev, ID3D11DeviceContext* imm)
{
    if (FindTemplate(imm, g_tmplImm, "Immediate"))
        PatchTemplate(g_tmplImm, imm, "Immediate");
    ID3D11DeviceContext* def = nullptr;
    if (SUCCEEDED(dev->CreateDeferredContext(0, &def)) && def)
    {
        if (FindTemplate(def, g_tmplDef, "Deferred"))
            PatchTemplate(g_tmplDef, def, "Deferred");
        def->Release();
    }
}

