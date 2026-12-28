#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#include <string.h>
#pragma comment(lib, "d3d11.lib")
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")
static const char* kSrc = "cbuffer C : register(b0) { float4 v; };\n"
 "float4 vs(uint i : SV_VertexID) : SV_Position { return float4((i&1)*2-1.0, (i>>1)*2-1.0, 0, 1); }\n"
 "float4 ps() : SV_Target { return v; }\n";
int main() {
    LoadLibraryW(L"dinput8.dll");
    Sleep(1500);
    ID3D11Device* d; ID3D11DeviceContext* c;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    D3D11_BUFFER_DESC bd = {1 << 20, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE};
    ID3D11Buffer* cb; d->CreateBuffer(&bd, nullptr, &cb);
    ID3DBlob *bv, *bp; D3DCompile(kSrc, strlen(kSrc), 0, 0, 0, "vs", "vs_5_0", 0, 0, &bv, 0); D3DCompile(kSrc, strlen(kSrc), 0, 0, 0, "ps", "ps_5_0", 0, 0, &bp, 0);
    ID3D11VertexShader* vs; ID3D11PixelShader* ps; d->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), 0, &vs); d->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), 0, &ps);
    D3D11_TEXTURE2D_DESC td = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D* rt; d->CreateTexture2D(&td, 0, &rt); ID3D11RenderTargetView* rtv; d->CreateRenderTargetView(rt, 0, &rtv);
    D3D11_VIEWPORT vp = {0, 0, 64, 64, 0, 1}; c->RSSetViewports(1, &vp); c->OMSetRenderTargets(1, &rtv, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); c->VSSetShader(vs, 0, 0); c->PSSetShader(ps, 0, 0);
    ID3D11DeviceContext1* c1; c->QueryInterface(__uuidof(ID3D11DeviceContext1), (void**)&c1);
    DWORD t0 = GetTickCount(); unsigned frame = 0;
    while (GetTickCount() - t0 < 3500) {
        D3D11_MAPPED_SUBRESOURCE m; c->Map(cb, 0, frame ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD, 0, &m);
        float* f = (float*)((char*)m.pData + 299008); f[0] = 1.5f; f[1] = (float)frame; f[2] = -2.25f; f[3] = 42.f;
        c->Unmap(cb, 0);
        UINT first = 299008 / 16, num = 16; c1->PSSetConstantBuffers1(0, 1, &cb, &first, &num);
        c->Draw(3, 0); c->Flush(); frame++; Sleep(5);
    }
    printf("frames %u\n", frame);
    return 0;
}
