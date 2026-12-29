// Mimics NFS Heat's TAA + final pass (upscale) setup for the DLSS mod: formats, constant ring with view constants, TAA dispatch.
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <vector>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
static const char* kTaa =
 "Texture2D<float> d:register(t0); Texture2D<float2> v:register(t1); Texture2D<float4> c:register(t3);"
 "RWTexture2D<float4> o:register(u2);"
 "[numthreads(8,8,1)] void main(uint2 i:SV_DispatchThreadID){ o[i]=float4(7,7,7,1)+0*(d[i]+v[i].x+c[i]); }";
static const char* kEnc =
 "Texture2D<float4> c:register(t0); RWTexture2D<unorm float4> o:register(u0);"
 "[numthreads(8,8,1)] void main(uint2 i:SV_DispatchThreadID){ float3 v=c[i].rgb; o[i]=float4(saturate(v/(1+v)),1); }";
static uint64_t Fnv(const void* p, size_t n){const uint8_t* b=(const uint8_t*)p;uint64_t h=1469598103934665603ull;for(size_t i=0;i<n;i++)h=(h^b[i])*1099511628211ull;return h;}
static float Half(uint16_t h){uint32_t e=(h>>10)&31,m=h&1023;float v=e?ldexpf((float)(m|1024),(int)e-25):ldexpf((float)m,-24);return (h>>15)?-v:v;}
int main(){
  ID3DBlob* bc=nullptr; ID3DBlob* err=nullptr;
  if (FAILED(D3DCompile(kTaa,strlen(kTaa),0,0,0,"main","cs_5_0",0,0,&bc,&err))){printf("compile: %s\n",(char*)err->GetBufferPointer());return 1;}
  uint64_t h=Fnv(bc->GetBufferPointer(),bc->GetBufferSize());
  char hs[64]; sprintf(hs,"%016llx",(unsigned long long)h);
  WritePrivateProfileStringA("DLSS","TAAShaders",hs,".\\NFSHeatDLSS.ini");
  WritePrivateProfileStringA("DLSS","StatsEverySec","2",".\\NFSHeatDLSS.ini");
  if(!LoadLibraryW(L"dinput8.dll")){printf("load failed\n");return 1;}
  Sleep(1500);
  ID3D11Device* d; ID3D11DeviceContext* c;
  if (FAILED(D3D11CreateDevice(0,D3D_DRIVER_TYPE_HARDWARE,0,0x80,0,0,D3D11_SDK_VERSION,&d,0,&c))){printf("device\n");return 1;}
  const UINT W=1280,H=720;
  auto tex=[&](DXGI_FORMAT f,UINT bind){ID3D11Texture2D* t;D3D11_TEXTURE2D_DESC td={W,H,1,1,f,{1,0},D3D11_USAGE_DEFAULT,bind};d->CreateTexture2D(&td,0,&t);return t;};
  ID3D11Texture2D* dep=tex(DXGI_FORMAT_R32G8X24_TYPELESS,D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* vel=tex(DXGI_FORMAT_R16G16_TYPELESS,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* col=tex(DXGI_FORMAT_R16G16B16A16_TYPELESS,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE);
  ID3D11Texture2D* out=tex(DXGI_FORMAT_R16G16B16A16_TYPELESS,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE);
  D3D11_DEPTH_STENCIL_VIEW_DESC dd={DXGI_FORMAT_D32_FLOAT_S8X24_UINT,D3D11_DSV_DIMENSION_TEXTURE2D}; ID3D11DepthStencilView* dsv; d->CreateDepthStencilView(dep,&dd,&dsv);
  D3D11_SHADER_RESOURCE_VIEW_DESC sd={DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,D3D11_SRV_DIMENSION_TEXTURE2D}; sd.Texture2D.MipLevels=1;
  ID3D11ShaderResourceView *sDep,*sVel,*sCol; d->CreateShaderResourceView(dep,&sd,&sDep);
  sd.Format=DXGI_FORMAT_R16G16_FLOAT; d->CreateShaderResourceView(vel,&sd,&sVel);
  sd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT; d->CreateShaderResourceView(col,&sd,&sCol);
  D3D11_RENDER_TARGET_VIEW_DESC rd={DXGI_FORMAT_R16G16_FLOAT,D3D11_RTV_DIMENSION_TEXTURE2D}; ID3D11RenderTargetView *rVel,*rCol; d->CreateRenderTargetView(vel,&rd,&rVel);
  rd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT; d->CreateRenderTargetView(col,&rd,&rCol);
  D3D11_UNORDERED_ACCESS_VIEW_DESC ud={DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_UAV_DIMENSION_TEXTURE2D}; ID3D11UnorderedAccessView* uOut; d->CreateUnorderedAccessView(out,&ud,&uOut);
  ID3D11ComputeShader* cs; d->CreateComputeShader(bc->GetBufferPointer(),bc->GetBufferSize(),0,&cs);
  D3D11_BUFFER_DESC bd={1<<20,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE}; ID3D11Buffer* ring; d->CreateBuffer(&bd,0,&ring);
  const float jit[8][2]={{-0.29f,0.21f},{0.21f,-0.46f},{-0.04f,-0.02f},{0.46f,0.32f},{-0.45f,-0.35f},{0.05f,-0.3f},{-0.2f,0.03f},{0.3f,0.37f}};
  const UINT OW=2560,OH=1440;
  ID3D11DeviceContext1* c1; c->QueryInterface(__uuidof(ID3D11DeviceContext1),(void**)&c1);
  ID3DBlob* eb; D3DCompile(kEnc,strlen(kEnc),0,0,0,"main","cs_5_0",0,0,&eb,&err); ID3D11ComputeShader* csEnc; d->CreateComputeShader(eb->GetBufferPointer(),eb->GetBufferSize(),0,&csEnc);
  bool sdr=getenv("NFS_SDR")!=0; DXGI_FORMAT finFmt=sdr?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R16G16B16A16_FLOAT;
  FILE* fd=fopen(getenv("NFS_OTHER")?"final_other.dxbc":sdr?"final_sdr.dxbc":"final_hdr.dxbc","rb"); fseek(fd,0,SEEK_END); long fl=ftell(fd); fseek(fd,0,SEEK_SET); char* fb=new char[fl]; fread(fb,1,fl,fd); fclose(fd);
  printf("final shader hash %016llx\n",(unsigned long long)Fnv(fb,fl));
  ID3D11ComputeShader* csFin; if(FAILED(d->CreateComputeShader(fb,fl,0,&csFin))){printf("final cs failed\n");return 1;}
  sd.Format=DXGI_FORMAT_R16G16B16A16_FLOAT; ID3D11ShaderResourceView* sOut; d->CreateShaderResourceView(out,&sd,&sOut);
  ID3D11Texture2D* ldr=tex(DXGI_FORMAT_R10G10B10A2_TYPELESS,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE);
  sd.Format=DXGI_FORMAT_R10G10B10A2_UNORM; ID3D11ShaderResourceView* sLdr; d->CreateShaderResourceView(ldr,&sd,&sLdr);
  ud.Format=DXGI_FORMAT_R10G10B10A2_UNORM; ID3D11UnorderedAccessView* uLdr; d->CreateUnorderedAccessView(ldr,&ud,&uLdr);
  D3D11_TEXTURE2D_DESC uid={OW,OH,1,1,DXGI_FORMAT_R8G8B8A8_TYPELESS,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE}; std::vector<uint32_t> uip(OW*OH,0);
  for(UINT y=0;y<40;y++)for(UINT x=0;x<40;x++)uip[(y+10)*OW+x+10]=0xFFFFFFFF; D3D11_SUBRESOURCE_DATA uidat={uip.data(),OW*4};
  ID3D11Texture2D* ui; d->CreateTexture2D(&uid,&uidat,&ui); sd.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; ID3D11ShaderResourceView* sUi; d->CreateShaderResourceView(ui,&sd,&sUi);
  std::vector<uint16_t> lut(1024); for(int i=0;i<1024;i++){float v=2.0f*i/1023.0f; uint32_t u; memcpy(&u,&v,4); uint32_t e=((u>>23)&255); lut[i]=e?(uint16_t)(((e-112)<<10)|((u>>13)&1023)):0;}
  D3D11_TEXTURE1D_DESC ld1={1024,1,1,DXGI_FORMAT_R16_TYPELESS,D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE}; D3D11_SUBRESOURCE_DATA lutd={lut.data()}; ID3D11Texture1D* lt; d->CreateTexture1D(&ld1,&lutd,&lt);
  D3D11_SHADER_RESOURCE_VIEW_DESC l1={DXGI_FORMAT_R16_FLOAT,D3D11_SRV_DIMENSION_TEXTURE1D}; l1.Texture1D.MipLevels=1; ID3D11ShaderResourceView* sLut; d->CreateShaderResourceView(lt,&l1,&sLut);
  auto sbuf=[&](UINT n){D3D11_BUFFER_DESC b={n*8,D3D11_USAGE_DEFAULT,D3D11_BIND_SHADER_RESOURCE,0,D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,8};ID3D11Buffer* bb;d->CreateBuffer(&b,0,&bb);ID3D11ShaderResourceView* v;d->CreateShaderResourceView(bb,0,&v);return v;};
  ID3D11ShaderResourceView *sB5=sbuf(2560),*sB6=sbuf(1440),*sB7=sbuf(40);
  D3D11_TEXTURE2D_DESC fd2={OW,OH,1,1,finFmt,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE}; ID3D11Texture2D* fin; d->CreateTexture2D(&fd2,0,&fin);
  ud.Format=finFmt; ID3D11UnorderedAccessView* uFin; d->CreateUnorderedAccessView(fin,&ud,&uFin);
  D3D11_SAMPLER_DESC smd={D3D11_FILTER_ANISOTROPIC,D3D11_TEXTURE_ADDRESS_WRAP,D3D11_TEXTURE_ADDRESS_WRAP,D3D11_TEXTURE_ADDRESS_WRAP,0,8,D3D11_COMPARISON_NEVER,{0,0,0,0},0,D3D11_FLOAT32_MAX};
  ID3D11SamplerState* smp; d->CreateSamplerState(&smd,&smp);
  int frames=0; DWORD t0=GetTickCount(); bool snapSent=false, shotSent=false; UINT off=0;
  while(GetTickCount()-t0<16000){
    float nanv=getenv("INJECT_NAN")?NAN:0.2f; float cc[4]={nanv,0.5f,getenv("INJECT_NAN")?INFINITY:1.5f,1}; c->ClearRenderTargetView(rCol,cc);
    float vv[4]={0.001f,0,0,0}; c->ClearRenderTargetView(rVel,vv);
    c->ClearDepthStencilView(dsv,D3D11_CLEAR_DEPTH,0.25f,0);
    D3D11_MAPPED_SUBRESOURCE m; c->Map(ring,0,off?D3D11_MAP_WRITE_NO_OVERWRITE:D3D11_MAP_WRITE_DISCARD,0,&m);
    float* cb=(float*)((char*)m.pData+off); memset(cb,0,160);
    float pj[2]={jit[frames&7][0]*2/W, jit[frames&7][1]*2/H};
    cb[4]=W;cb[5]=H;cb[6]=1.0f/W;cb[7]=1.0f/H; cb[23]=1; cb[24]=1.30085f; cb[26]=-pj[0]; cb[29]=2.31261f; cb[30]=pj[1];
    cb[34]=9.4e-6f;cb[35]=0.3f; cb[38]=-1;
    c->Unmap(ring,0); off=(off+4096)%(1<<20);
    c->CSSetShader(cs,0,0); ID3D11ShaderResourceView* s[4]={sDep,sVel,0,sCol}; c->CSSetShaderResources(0,4,s);
    c->CSSetUnorderedAccessViews(2,1,&uOut,0); c->Dispatch(W/8,H/8,1);
    ID3D11ShaderResourceView* ns[4]={}; c->CSSetShaderResources(0,4,ns); ID3D11UnorderedAccessView* nu=0; c->CSSetUnorderedAccessViews(2,1,&nu,0);
    // "post": TAA output -> R10G10B10A2 tone-mapped t0
    c->CSSetShader(csEnc,0,0); c->CSSetShaderResources(0,1,&sOut); c->CSSetUnorderedAccessViews(0,1,&uLdr,0); c->Dispatch(W/8,H/8,1);
    { ID3D11ShaderResourceView* n1=0; ID3D11UnorderedAccessView* n2=0; c->CSSetShaderResources(0,1,&n1); c->CSSetUnorderedAccessViews(0,1,&n2,0); }
    // final pass constants in the ring
    c->Map(ring,0,D3D11_MAP_WRITE_NO_OVERWRITE,0,&m); float* fc=(float*)((char*)m.pData+off); memset(fc,0,112);
    fc[0]=W;fc[1]=H;fc[2]=1.0f/W;fc[3]=1.0f/H; fc[8]=OW;fc[9]=OH;fc[10]=1.0f/OW;fc[11]=1.0f/OH; fc[12]=1;fc[13]=3;fc[14]=1;fc[15]=1; ((uint32_t*)fc)[17]=0xC;
    c->Unmap(ring,0); UINT foff=off/16, fnum=16; off=(off+4096)%(1<<20);
    c->CSSetSamplers(0,1,&smp); c->PSSetSamplers(0,1,&smp);
    c->CSSetShader(csFin,0,0); ID3D11ShaderResourceView* fs[8]={sLdr,sUi,sLut,0,0,sB5,sB6,sB7}; c->CSSetShaderResources(0,8,fs);
    c1->CSSetConstantBuffers1(0,1,&ring,&foff,&fnum); c->CSSetUnorderedAccessViews(0,1,&uFin,0); c->Dispatch(OW/64,OH,1);
    { ID3D11ShaderResourceView* n1[8]={}; ID3D11UnorderedAccessView* n2=0; c->CSSetShaderResources(0,8,n1); c->CSSetUnorderedAccessViews(0,1,&n2,0); }
    c->Flush(); frames++; Sleep(8);
    static bool fpsSent=false; if(shotSent && !fpsSent && GetTickCount()-t0>15200){FILE* f=fopen("NFSHeatDLSS\\command.txt","wb"); fputs("fps\n",f); fclose(f); fpsSent=true;}
    if(snapSent && !shotSent && GetTickCount()-t0>10500){FILE* f=fopen("NFSHeatDLSS\\command.txt","wb"); fputs("on\nmenu\nshot\n",f); fclose(f); shotSent=true;}
    if(!snapSent && GetTickCount()-t0>7000){FILE* f=fopen("NFSHeatDLSS\\command.txt","wb"); fputs("off\n",f); fclose(f); snapSent=true;}
  }
  // read back output centre pixel: 7.0 = stand-in TAA ran, else DLSS wrote it
  D3D11_TEXTURE2D_DESC td={OW,OH,1,1,finFmt,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ}; ID3D11Texture2D* st; d->CreateTexture2D(&td,0,&st);
  c->CopyResource(st,fin); D3D11_MAPPED_SUBRESOURCE m; c->Map(st,0,D3D11_MAP_READ,0,&m);
  uint16_t* px=(uint16_t*)((char*)m.pData+(OH/2)*m.RowPitch)+(OW/2)*4; uint16_t* pu=(uint16_t*)((char*)m.pData+30*m.RowPitch)+30*4;
  if(sdr){ uint8_t* q=(uint8_t*)m.pData+(OH/2)*m.RowPitch+(OW/2)*4; uint8_t* qu=(uint8_t*)m.pData+30*m.RowPitch+30*4;
    printf("SDR frames %d, final centre %.3f %.3f %.3f (expect ~0.611 0.836 1.0), HUD pixel %.3f %.3f %.3f (expect 1)\n",frames,q[0]/255.,q[1]/255.,q[2]/255.,qu[0]/255.,qu[1]/255.,qu[2]/255.); return 0; }
  printf("frames %d, final centre %.3f %.3f %.3f (DLSS path expect ~0.417 0.833 1.5), HUD pixel %.3f %.3f %.3f\n",frames,Half(px[0]),Half(px[1]),Half(px[2]),Half(pu[0]),Half(pu[1]),Half(pu[2]));
  c->Unmap(st,0); return 0;
}
