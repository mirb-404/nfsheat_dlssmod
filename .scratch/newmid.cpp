// ================================================================== bootstrap
// No DXGI swap-chain hooks: the Steam overlay re-hooks the shared swap-chain vtable and saves our hook
// as its "original", so the two hooks call each other until the stack overflows (crash at startup in
// probe 0.1.0, via ResizeBuffers). Captures are therefore time-based (CaptureMs).
static bool InstallHooks()
{
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    auto create = d3d11 ? (PFN_D3D11_CREATE_DEVICE)GetProcAddress(d3d11, "D3D11CreateDevice") : nullptr;
    if (!create)
    {
        Log("ERROR: d3d11.dll / D3D11CreateDevice not available");
        return false;
    }
    D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL got;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &dev, &got, &ctx);
    if (FAILED(hr))
        hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls + 1, 1, D3D11_SDK_VERSION, &dev, &got, &ctx);
    if (FAILED(hr) || !dev)
    {
        Log("ERROR: temporary D3D11 device creation failed %08lX", hr);
        return false;
    }
    // Device vtables live in d3d11.dll and are shared by all devices. Context vtables can be per device,
    // so the game's contexts are hooked when its device shows up (first shader creation).
    HookDeviceVtable(dev);
    Log("Hooks installed: device vtable %p", *(void**)dev);
    SafeRelease(ctx);
    dev->Release();
    return true;
}

static void LogStats()
{
    static LONG64 ld, lc, le, lfi;
    static double lt;
    double t = NowSec();
    LONG64 d = g_nDraw, c = g_nDispatch, e = g_nExec, fi = g_nFinish;
    double dt = t - lt;
    if (dt > 0 && d != ld)
        Log("Stats per second: %.0f draws, %.0f dispatches, %.1f ExecuteCommandList, %.1f FinishCommandList; "
            "%ld unique shaders, %ld vtables hooked",
            (d - ld) / dt, (c - lc) / dt, (e - le) / dt, (fi - lfi) / dt, (long)g_shaderCount, (long)g_vtCount);
    ld = d, lc = c, le = e, lfi = fi, lt = t;
}

static DWORD WINAPI BootThread(LPVOID)
{
    if (g_cfg.hookDelayMs > 0)
        Sleep(g_cfg.hookDelayMs);
    if (!InstallHooks())
        return 0;
    bool keyWasDown = false;
    bool autoDone = false;
    double firstDrawAt = -1, lastStats = NowSec();
    for (;;)
    {
        Sleep(25);
        double t = NowSec();
        if (firstDrawAt < 0 && g_nDraw > 0)
            firstDrawAt = t;
        bool down = g_cfg.captureKey && (GetAsyncKeyState(g_cfg.captureKey) & 0x8000) != 0;
        bool trigger = down && !keyWasDown;
        keyWasDown = down;
        if (!autoDone && g_cfg.autoCaptureSec > 0 && firstDrawAt >= 0 && t - firstDrawAt >= g_cfg.autoCaptureSec)
        {
            autoDone = true;
            trigger = true;
        }
        if (trigger)
        {
            Beep(880, 80);
            ShadowClear();
            g_shadowOn = 1; // collect CB contents a little before the capture too
            Sleep(60);
            CaptureStart("hotkey / auto");
            Sleep(g_cfg.captureMs);
            CaptureStop();
            Beep(660, 80);
        }
        if (g_cfg.statsEverySec > 0 && t - lastStats >= g_cfg.statsEverySec)
        {
            lastStats = t;
            LogStats();
        }
    }
}

