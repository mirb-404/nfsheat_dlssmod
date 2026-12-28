#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#pragma comment(lib, "d3d11.lib")
static void dump(const char* w, ID3D11DeviceContext* c) {
    void** vt = *(void***)c;
    HMODULE m = GetModuleHandleW(L"d3d11.dll");
    printf("%-14s obj %p vt %p (obj+%lld) Draw=%p(d3d11+%llX) DrawIndexed=%p Dispatch=%p\n", w, c, vt, (char*)vt-(char*)c,
        vt[13], (char*)vt[13]-(char*)m, vt[12], vt[41]);
}
int main() {
    ID3D11Device* d; ID3D11DeviceContext* c;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    dump("created", c);
    c->Draw(3,0); dump("after draw", c);
    ID3D11DeviceContext1* c1; c->QueryInterface(__uuidof(ID3D11DeviceContext1),(void**)&c1); dump("ctx1 QI", c1);
    ID3D11DeviceContext* dc; d->CreateDeferredContext(0,&dc); dump("deferred", dc);
    dc->Draw(3,0); dump("deferred drw", dc);
    // patch test: write slot 13 in obj table, see if it sticks
    void** vt=*(void***)c; DWORD o; VirtualProtect(&vt[13],8,PAGE_READWRITE,&o); void* save=vt[13]; vt[13]=(void*)0x1234; 
    MEMORY_BASIC_INFORMATION mi; VirtualQuery(vt,&mi,sizeof mi); printf("table prot %lX type %lX\n", mi.Protect, mi.Type);
    vt[13]=save;
    c->ClearState(); dump("after clear", c);
    c->Flush(); dump("after flush", c);
    return 0;
}
