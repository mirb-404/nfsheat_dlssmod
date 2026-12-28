#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#pragma comment(lib, "d3d11.lib")
HMODULE m;
static void dump(const char* w, ID3D11DeviceContext* c) {
    void** vt = *(void***)c;
    int changed=0; static void* last[140];
    for (int i=0;i<140;i++){ if(last[i]&&last[i]!=vt[i]) changed++; last[i]=vt[i]; }
    printf("%-22s vt %p Draw=d3d11+%llX DI=+%llX Disp=+%llX Map=+%llX  slots changed:%d\n", w, vt,
        (char*)vt[13]-(char*)m,(char*)vt[12]-(char*)m,(char*)vt[41]-(char*)m,(char*)vt[14]-(char*)m, changed);
}
static void* g_o; static long g_n;
static void STDMETHODCALLTYPE HkDraw(ID3D11DeviceContext* c, UINT a, UINT b){ g_n++; ((void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT))g_o)(c,a,b);}
int main() {
    m = GetModuleHandleW(L"d3d11.dll");
    ID3D11Device* d; ID3D11DeviceContext* c;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    m = GetModuleHandleW(L"d3d11.dll");
    dump("created", c);
    for (int k=0;k<4;k++){ c->Draw(3,0); dump("draw", c); c->Flush(); char b[32]; sprintf(b,"flush %d",k); dump(b, c); }
    D3D11_BUFFER_DESC bd={256,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE};
    ID3D11Buffer* cb; d->CreateBuffer(&bd,nullptr,&cb); D3D11_MAPPED_SUBRESOURCE ms; c->Map(cb,0,D3D11_MAP_WRITE_DISCARD,0,&ms); c->Unmap(cb,0); dump("map/unmap", c);
    c->PSSetConstantBuffers(0,1,&cb); c->Draw(3,0); dump("set cb + draw", c); c->Flush(); dump("flush", c);
    // patch Draw after steady state and test whether it survives more flushes
    void** vt=*(void***)c; g_o=vt[13]; DWORD o; VirtualProtect(&vt[13],8,PAGE_READWRITE,&o); vt[13]=(void*)HkDraw;
    for (int k=0;k<5;k++){ c->Draw(3,0); c->Flush(); }
    printf("hooked draws counted: %ld of 5, slot now %s\n", g_n, vt[13]==(void*)HkDraw?"ours":"rewritten");
    return 0;
}
