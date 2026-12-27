/* Stands in for the game: same DLLs, an invisible window, and a picture of the result. */
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <d3d11.h>
#include <dinput.h>
#include <math.h>
#include <stdio.h>
#include "megaloader.h"
static IDXGISwapChain *chain; static ID3D11Device *dev; static ID3D11DeviceContext *ctx; static IDirectInputDevice8A *kb; static BYTE *keys;
static ID3D11RenderTargetView *rtv;
static int fails;
#define CHECK(c) do{ if(!(c)){printf("FAILED line %d: %s\n",__LINE__,#c);fails++;} }while(0)
static BYTE seen[256], *away;
static void step(int n){ while(n--){ float bg[4]={0.2f,0.4f,0.8f,1}; ID3D11RenderTargetView *now=NULL;
  if(away&&*away){ GetForegroundWindow(); GetForegroundWindow(); } else IDirectInputDevice8_GetDeviceState(kb,256,seen);
  ID3D11DeviceContext_OMSetRenderTargets(ctx,1,&rtv,NULL); ID3D11DeviceContext_ClearRenderTargetView(ctx,rtv,bg);
  IDXGISwapChain_Present(chain,0,0);
  ID3D11DeviceContext_OMGetRenderTargets(ctx,1,&now,NULL); CHECK(now==rtv); if(now) ID3D11RenderTargetView_Release(now); Sleep(10);} }
static void tap(int k){ keys[k]=0x80; step(3); keys[k]=0; step(15); }
static int shot(const char *file){ ID3D11Texture2D *b,*c; D3D11_TEXTURE2D_DESC d; D3D11_MAPPED_SUBRESOURCE m; int light=0; UINT x,y; FILE *f=fopen(file,"wb");
  BITMAPFILEHEADER h={0}; BITMAPINFOHEADER i={0};
  IDXGISwapChain_GetBuffer(chain,0,&IID_ID3D11Texture2D,(void**)&b); ID3D11Texture2D_GetDesc(b,&d); d.Usage=D3D11_USAGE_STAGING; d.BindFlags=0; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ; d.MiscFlags=0;
  ID3D11Device_CreateTexture2D(dev,&d,NULL,&c); ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource*)c,(ID3D11Resource*)b); ID3D11DeviceContext_Map(ctx,(ID3D11Resource*)c,0,D3D11_MAP_READ,0,&m);
  h.bfType=0x4d42; h.bfOffBits=54; h.bfSize=54+d.Width*d.Height*4; i.biSize=40; i.biWidth=d.Width; i.biHeight=-(LONG)d.Height; i.biPlanes=1; i.biBitCount=32; fwrite(&h,14,1,f); fwrite(&i,40,1,f);
  for(y=0;y<d.Height;y++){ BYTE *r=(BYTE*)m.pData+y*m.RowPitch; for(x=0;x<d.Width;x++){ BYTE o[4]={r[x*4+2],r[x*4+1],r[x*4],255}; if(o[0]>240&&o[1]>240&&o[2]>240) light++; fwrite(o,4,1,f);} }
  fclose(f); ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource*)c,0); ID3D11Texture2D_Release(c); ID3D11Texture2D_Release(b); return light; }
static int at_pixel(int x,int y){ static BYTE all[1280*720*4]; FILE *f; BYTE *p; shot("pixel.bmp"); f=fopen("pixel.bmp","rb"); fseek(f,54,SEEK_SET); if(fread(all,1,sizeof all,f)!=sizeof all) puts("short"); fclose(f); p=all+(y*1280+x)*4; return p[2]<<16|p[1]<<8|p[0]; }
static HANDLE other; static int beats; static void beat(void){ beats++; }
int main(void){  setvbuf(stdout, NULL, _IONBF, 0); DXGI_SWAP_CHAIN_DESC sd={0}; IDirectInput8A *di; HRESULT hr; ID3D11Texture2D *b; int n;
  HWND w=CreateWindowA("STATIC","host",WS_POPUP,0,0,1280,720,NULL,NULL,NULL,NULL);
  sd.BufferCount=1; sd.BufferDesc.Width=1280; sd.BufferDesc.Height=720; sd.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; sd.OutputWindow=w; sd.SampleDesc.Count=1; sd.Windowed=TRUE;
  hr=D3D11CreateDeviceAndSwapChain(NULL,D3D_DRIVER_TYPE_HARDWARE,NULL,D3D11_CREATE_DEVICE_SINGLETHREADED,NULL,0,D3D11_SDK_VERSION,&sd,&chain,&dev,NULL,&ctx);
  if(FAILED(hr)){ hr=D3D11CreateDeviceAndSwapChain(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,D3D11_SDK_VERSION,&sd,&chain,&dev,NULL,&ctx);} CHECK(SUCCEEDED(hr)); if(FAILED(hr)) return 1;
  IDXGISwapChain_GetBuffer(chain,0,&IID_ID3D11Texture2D,(void**)&b); ID3D11Device_CreateRenderTargetView(dev,(ID3D11Resource*)b,NULL,&rtv); ID3D11Texture2D_Release(b);
  CHECK(SUCCEEDED(DirectInput8Create(GetModuleHandle(NULL),0x800,&IID_IDirectInput8A,(void**)&di,NULL)));
  CHECK(SUCCEEDED(IDirectInput8_CreateDevice(di,&GUID_SysKeyboard,&kb,NULL))); IDirectInputDevice8_SetDataFormat(kb,&c_dfDIKeyboard);
  other=CreateFileA("Mods\\starting.tmp",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL); CHECK(other!=INVALID_HANDLE_VALUE);
  keys=(BYTE*)GetProcAddress(GetModuleHandleA("dinput8.dll"),"test_keys"); CHECK(keys!=NULL); if(!keys) return 1;
  step(5); n=shot("open.bmp"); printf("bright pixels, menu open: %d\n",n); CHECK(n>500);
  { int plain=n; keys[0x51]=0x80; step(3); n=shot("white.bmp"); printf("bright pixels, screen whited out: %d\n",n); CHECK(n>plain*5); keys[0x51]=0; step(15); n=shot("open.bmp"); printf("white gone: %d\n",n); CHECK(n==plain); }
  tap(0x48); tap(0x48); n=shot("count.bmp"); CHECK(n>500);
  tap(0x52); n=shot("closed.bmp"); printf("menu closed: %d\n",n); CHECK(n==0);
  tap(0x52); CHECK(shot("again.bmp")>500);
  /* the headset: nothing until SteamVR runs, then the same text in front of the eyes, and controllers the game doesn't see while a mod uses them */
  { HMODULE vr=LoadLibraryA("openvr_api.dll"); const MegaApi *api=*(const MegaApi**)GetProcAddress(GetModuleHandleA("dinput8.dll"),"test_api"); int e;
    typedef struct { DWORD number; unsigned __int64 pressed,touched; struct{float x,y;}axis[5]; } State; typedef BYTE (__thiscall *Get)(void*,DWORD,State*,DWORD);
    struct { DWORD token; int shown,pictures,w,h,bright; float width,z; State pad[2]; float head[3][4],sign[3][4]; int seen,moves; struct{int shown,w,h;DWORD first;float width,at[3];}corner[8]; } *f=(void*)GetProcAddress(vr,"fake"); void **game=((void*(__cdecl*)(const char*,int*))GetProcAddress(vr,"VR_GetGenericInterface"))("IVRSystem_019",&e); State s;
    #define ASK (memset(&s,0,sizeof s),(*(Get**)game)[34](game,2,&s,sizeof s))
    CHECK(api&&api->version==MEGA_API_VERSION&&!api->vr_buttons()); step(150); CHECK(f->shown&&f->pictures==1&&f->bright>300&&f->w>100&&f->width>.1f&&f->z<-1); step(5); CHECK(f->pictures==1); tap(0x52); CHECK(!f->shown); tap(0x52); CHECK(f->shown&&f->pictures==2);
    /* it floats: still for a small look away, then after him, upright and facing him, never jumping */
    { float a,c,was[3],most=0; int t,k; CHECK(!f->moves); tap(0x52); CHECK(!f->shown); f->seen=1; memset(f->head,0,48);
#define TURN(d) (a=(d)*3.14159265f/180, c=cosf(a), f->head[0][0]=c, f->head[0][2]=sinf(a), f->head[1][1]=1, f->head[2][0]=-sinf(a), f->head[2][2]=c)
      f->head[1][3]=1.6f; TURN(0); tap(0x52); CHECK(f->shown&&f->moves>3&&fabsf(f->sign[0][3])<.01f&&f->sign[2][3]<-1.7f&&f->sign[1][3]>1.1f&&f->sign[1][3]<1.2f&&f->sign[0][0]>.99f&&f->sign[1][1]>.96f&&f->sign[2][2]>.96f&&f->sign[1][2]>.2f);
      TURN(8); step(20); CHECK(fabsf(f->sign[0][3])<.01f); TURN(90); for(k=0;k<3;k++) was[k]=f->sign[k][3]; for(t=0;t<200;t++){ float d=0; step(1); for(k=0;k<3;k++){ d+=(f->sign[k][3]-was[k])*(f->sign[k][3]-was[k]); was[k]=f->sign[k][3]; } if(sqrtf(d)>most) most=sqrtf(d); }
      printf("the sign after turning left: %.2f %.2f %.2f, biggest step %.2f m\n",was[0],was[1],was[2],most); CHECK(was[0]<-1.7f&&fabsf(was[2])<.1f&&most>.01f&&most<.4f&&f->sign[0][2]>.96f&&f->sign[2][0]<-.99f&&fabsf(f->sign[1][0])<.001f&&f->sign[1][1]>.96f);
      f->head[1][3]=1.2f; step(200); CHECK(f->sign[1][3]<.8f&&f->sign[1][3]>.7f); CHECK(f->shown); f->pictures=2; }
    { unsigned pic[8]={0x80400000,0x80400000,0,0,0,0,0,0}; api->show_picture(TOP_RIGHT,pic,4,2,.05f); step(3); CHECK(f->corner[1].shown&&f->corner[1].w==4&&f->corner[1].h==2&&f->corner[1].first==0x8000007f&&f->corner[1].width>.1f&&f->corner[1].at[0]>.4f&&f->corner[1].at[1]>.4f&&f->corner[1].at[2]<-1); api->show_picture(TOP_RIGHT,NULL,0,0,0); step(3); CHECK(!f->corner[1].shown&&f->shown); api->show_picture(MIDDLE,pic,4,2,.5f); step(3); CHECK(f->corner[4].shown&&f->corner[4].at[0]==0&&f->corner[4].at[1]==0&&f->corner[4].at[2]<-1); api->show_picture(MIDDLE,NULL,0,0,0); step(3); CHECK(!f->corner[4].shown); api->show_picture(TOP_MIDDLE,pic,4,2,.05f); step(3); CHECK(f->corner[7].shown&&f->corner[7].at[0]==0&&f->corner[7].at[1]>.4f&&f->corner[7].at[2]<-1); api->show_picture(TOP_MIDDLE,NULL,0,0,0); step(3); CHECK(!f->corner[7].shown); api->show_picture(RIGHT_SIDE,pic,4,2,.05f); step(3); CHECK(f->corner[5].shown&&f->corner[5].at[0]>.4f&&f->corner[5].at[1]==0); api->show_picture(RIGHT_SIDE,NULL,0,0,0); step(3); CHECK(!f->corner[5].shown); }
    f->pad[1].axis[0].y=.9f; f->pad[1].pressed=1ull<<33; step(2); CHECK(api->vr_buttons()==(VR_UP|VR_TRIGGER)); CHECK(ASK&&s.pressed==1ull<<33&&s.axis[0].y>.8f);
    api->block_vr(1); step(2); CHECK(api->vr_buttons()==(VR_UP|VR_TRIGGER)); CHECK(ASK&&!s.pressed&&s.axis[0].y==0); api->block_vr(0); step(2); CHECK(ASK&&!s.pressed); f->pad[1].axis[0].y=0; f->pad[1].pressed=0; step(2); f->pad[1].pressed=128; CHECK(ASK&&s.pressed==128);
    step(2); CHECK(api->vr_buttons()==VR_LOWER); f->pad[0].pressed=f->pad[1].pressed=1ull<<32; step(2); CHECK(api->vr_buttons()==(VR_BOTH_STICKS|VR_OTHER)); f->token=2; step(2); CHECK(!api->vr_buttons()); tap(0x52); CHECK(f->pictures==2); }
  /* pictures in the corners: right place, right colors, and gone again */
  { const MegaApi *api=*(const MegaApi**)GetProcAddress(GetModuleHandleA("dinput8.dll"),"test_api"); static unsigned red[100*50],half[40*40]; int i; step(20); CHECK(at_pixel(60,40)==0x3366cc); for(i=0;i<5000;i++) red[i]=0xffff0000; for(i=0;i<1600;i++) half[i]=0x80008000;
    api->show_picture(TOP_LEFT,red,100,50,.1f); api->show_picture(TOP_RIGHT,half,40,40,.05f); step(2); shot("corners.bmp"); CHECK(at_pixel(32,18)==0xff0000&&at_pixel(175,89)==0xff0000&&at_pixel(177,50)==0x3366cc&&at_pixel(100,91)==0x3366cc&&at_pixel(30,18)==0x3366cc); { int c=at_pixel(1230,30); CHECK((c>>16)<30&&(c>>8&255)>170&&(c>>8&255)<190&&(c&255)>90&&(c&255)<110); } CHECK(at_pixel(1249,30)==0x3366cc&&at_pixel(1210,30)==0x3366cc);
    api->show_picture(RIGHT_SIDE,red,40,40,.05f); step(2); CHECK(at_pixel(1230,360)==0xff0000&&at_pixel(1230,330)==0x3366cc&&at_pixel(1230,390)==0x3366cc&&at_pixel(1200,360)==0x3366cc); api->show_picture(RIGHT_SIDE,NULL,0,0,0);
    api->show_picture(LEFT_SIDE,red,40,40,.05f); step(2); CHECK(at_pixel(50,360)==0xff0000&&at_pixel(50,330)==0x3366cc&&at_pixel(50,390)==0x3366cc&&at_pixel(80,360)==0x3366cc&&at_pixel(1230,360)==0x3366cc); api->show_picture(LEFT_SIDE,NULL,0,0,0);
    api->show_picture(TOP_MIDDLE,red,100,50,.1f); step(2); CHECK(at_pixel(640,60)==0xff0000&&at_pixel(570,53)==0xff0000&&at_pixel(710,118)==0xff0000&&at_pixel(640,48)==0x3366cc&&at_pixel(566,60)==0x3366cc&&at_pixel(640,360)==0x3366cc); api->show_picture(TOP_MIDDLE,NULL,0,0,0); step(2); CHECK(at_pixel(640,60)==0x3366cc);
    api->show_picture(TOP_LEFT,NULL,0,0,0); api->show_picture(9,red,1,1,1); step(2); CHECK(at_pixel(60,40)==0x3366cc&&at_pixel(1230,30)!=0x3366cc); api->show_picture(TOP_RIGHT,NULL,0,0,0); step(2); CHECK(at_pixel(1230,30)==0x3366cc); api->show_picture(MIDDLE,red,100,50,.1f); step(2); CHECK(at_pixel(640,360)==0xff0000&&at_pixel(570,330)==0xff0000&&at_pixel(710,390)==0xff0000&&at_pixel(566,360)==0x3366cc&&at_pixel(640,322)==0x3366cc); api->show_picture(MIDDLE,NULL,0,0,0); step(2); CHECK(at_pixel(640,360)==0x3366cc); }
  /* another window in front, as with a headset on: the game leaves the keyboard alone, but mods and their controllers still get every frame, once */
  { HMODULE d=GetModuleHandleA("dinput8.dll"); const MegaApi *api=*(const MegaApi**)GetProcAddress(d,"test_api"); GetForegroundWindow(); away=(BYTE*)GetProcAddress(d,"test_away"); CHECK(away!=NULL); beats=0; api->on_frame(beat); step(10); CHECK(beats==10); GetForegroundWindow(); CHECK(beats==10);
    *away=1; beats=0; keys[0x48]=0x80; step(50); CHECK(beats==50); CHECK(!api->key_held(0x48)); keys[0x48]=0; *away=0; step(20); }
  /* the crash marker: another program has it open for a while, and it still goes away */
  { step(60); CHECK(GetFileAttributesA("Mods\\starting.tmp")!=INVALID_FILE_ATTRIBUTES); CloseHandle(other); step(61); CHECK(GetFileAttributesA("Mods\\starting.tmp")==INVALID_FILE_ATTRIBUTES); }
  printf(fails?"%d FAILED\n":"ALL OK\n",fails); return fails; }
