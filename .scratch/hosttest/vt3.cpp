#include <windows.h>
#include <d3d11_1.h>
#include <stdio.h>
#pragma comment(lib, "d3d11.lib")
int main() {
    HMODULE m = GetModuleHandleW(L"d3d11.dll");
    ID3D11Device* d; ID3D11DeviceContext* c;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &c);
    m = GetModuleHandleW(L"d3d11.dll");
    void** vt=*(void***)c;
    void* A[140]; void* B[140];
    c->Draw(3,0); memcpy(A,vt,sizeof A);  // steady
    c->Flush();   memcpy(B,vt,sizeof B);  // after flush
    int diff[140], nd=0; for(int i=0;i<140;i++) if(A[i]!=B[i]) diff[nd++]=i;
    printf("toggling slots (%d):", nd); for(int i=0;i<nd;i++) printf(" %d",diff[i]); printf("\n");
    IMAGE_NT_HEADERS64* nt=(IMAGE_NT_HEADERS64*)((char*)m+((IMAGE_DOS_HEADER*)m)->e_lfanew);
    char* base=(char*)m; size_t size=nt->OptionalHeader.SizeOfImage;
    IMAGE_SECTION_HEADER* sh=IMAGE_FIRST_SECTION(nt);
    for(int s=0;s<nt->FileHeader.NumberOfSections;s++){
      char* p=base+sh[s].VirtualAddress; size_t n=sh[s].Misc.VirtualSize;
      for(int which=0;which<2;which++){ void** T=which?B:A;
        for(void** q=(void**)p;(char*)(q+1)<=p+n;q++) if(*q==T[13]) {
          // compare neighbourhood: is this a full table copy (q-13)?
          int full=0; void** t=q-13; for(int i=0;i<140;i++) if((char*)&t[i]>=p && (char*)&t[i+1]<=p+n && t[i]==T[i]) full++;
          printf("%.8s +%llX holds %s Draw; full-table match %d/140\n", sh[s].Name, (char*)q-base, which?"FLUSH":"STEADY", full);
        }
      }
    }
    return 0;
}
