#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#pragma comment(lib, "d3d11.lib")
static void* g_o; static long g_n;
static void STDMETHODCALLTYPE HkDraw(ID3D11DeviceContext* c, UINT a, UINT b){ g_n++; ((void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT))g_o)(c,a,b);}
int main() {
    ID3D11Device* d; ID3D11DeviceContext* c;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    char* base=(char*)GetModuleHandleW(L"d3d11.dll");
    void** vt=*(void***)c;
    c->Draw(3,0); // steady state
    void* steadyDraw = vt[13];
    void** tmpl = (void**)(base + 0x1D3560) - 13;
    printf("template Draw %s steady\n", tmpl[13]==steadyDraw?"==":"!=");
    g_o = steadyDraw;
    DWORD o; VirtualProtect(&tmpl[13],8,PAGE_READWRITE,&o); tmpl[13]=(void*)HkDraw; VirtualProtect(&tmpl[13],8,o,&o);
    VirtualProtect(&vt[13],8,PAGE_READWRITE,&o); vt[13]=(void*)HkDraw;
    int N=0;
    for (int k=0;k<5;k++){ c->Draw(3,0); c->Draw(3,0); c->Flush(); N+=2; }
    // new context created after patch
    ID3D11DeviceContext* dc; d->CreateDeferredContext(0,&dc);
    printf("immediate: hooked draws counted %ld of %d\n", g_n, N);
    // also a second device
    ID3D11Device* d2; ID3D11DeviceContext* c2;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d2, nullptr, &c2);
    long before=g_n; for (int k=0;k<3;k++){ c2->Draw(3,0); c2->Flush(); }
    printf("second device: %ld of 3\n", g_n-before);
    return 0;
}
