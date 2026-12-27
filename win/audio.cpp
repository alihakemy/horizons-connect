#include "win.h"
#include <initguid.h>
#include <algorithm>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
static const CLSID ENUM_CLSID=__uuidof(MMDeviceEnumerator);
static WAVEFORMATEX fmt(){WAVEFORMATEX f{};f.wFormatTag=WAVE_FORMAT_PCM;f.nChannels=2;f.nSamplesPerSec=48000;f.wBitsPerSample=16;f.nBlockAlign=4;f.nAvgBytesPerSec=192000;return f;}
static HRESULT client(ComPtr<IAudioClient>&c,DWORD flags,REFERENCE_TIME buf){ComPtr<IMMDeviceEnumerator>e;ComPtr<IMMDevice>d;HRESULT h;
  if(FAILED(h=CoCreateInstance(ENUM_CLSID,nullptr,CLSCTX_ALL,IID_PPV_ARGS(&e))))return h;if(FAILED(h=e->GetDefaultAudioEndpoint(eRender,eConsole,&d)))return h;
  if(FAILED(h=d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,(void**)c.ReleaseAndGetAddressOf())))return h;auto f=fmt();
  return c->Initialize(AUDCLNT_SHAREMODE_SHARED,flags|0x80000000/*AUTOCONVERTPCM*/|0x08000000/*SRC_DEFAULT_QUALITY*/,buf,0,&f,nullptr);}
void AudioHost::start(std::function<void(const uint8_t*,size_t)>f){stop();run=true;t=std::thread([this,f]{
  while(run){ComPtr<IAudioClient>c;ComPtr<IAudioCaptureClient>cap;HRESULT h=client(c,AUDCLNT_STREAMFLAGS_LOOPBACK,1000000);
    if(SUCCEEDED(h))h=c->GetService(IID_PPV_ARGS(&cap));if(SUCCEEDED(h))h=c->Start();
    if(FAILED(h)){logf("sound capture unavailable %08lx",h);for(int i=0;i<30&&run;i++)Sleep(100);continue;}
    while(run){UINT32 n=0;h=cap->GetNextPacketSize(&n);if(FAILED(h))break;if(!n){Sleep(3);continue;}
      BYTE*p;DWORD fl;h=cap->GetBuffer(&p,&n,&fl,nullptr,nullptr);if(FAILED(h))break;if(!(fl&AUDCLNT_BUFFERFLAGS_SILENT))f(p,n*4);cap->ReleaseBuffer(n);}
    c->Stop();}});}
void AudioHost::stop(){run=false;if(t.joinable())t.join();}
static std::mutex am;static ComPtr<IAudioClient>oc;static ComPtr<IAudioRenderClient>orc;static UINT32 osz;static uint64_t retryAt;
void AudioOut::play(const uint8_t*p,size_t n){std::lock_guard<std::mutex>g(am);UINT32 fr=(UINT32)(n/4),pad=0;
  if(!oc){if(nowUs()<retryAt)return;HRESULT h=client(oc,0,1000000);if(SUCCEEDED(h))h=oc->GetService(IID_PPV_ARGS(orc.ReleaseAndGetAddressOf()));if(SUCCEEDED(h))h=oc->GetBufferSize(&osz);if(SUCCEEDED(h))h=oc->Start();
    if(FAILED(h)){logf("sound output unavailable %08lx",h);oc.Reset();orc.Reset();retryAt=nowUs()+3000000;return;}}
  if(FAILED(oc->GetCurrentPadding(&pad))){oc.Reset();orc.Reset();return;}
  if(pad>2880||pad+fr>osz)return; // over 60 ms behind: skip to catch up
  BYTE*b;UINT32 lead=pad==0?std::min<UINT32>(720,osz-fr):0; // 15 ms cushion after a gap
  if(FAILED(orc->GetBuffer(fr+lead,&b)))return;memset(b,0,lead*4);memcpy(b+lead*4,p,fr*4);orc->ReleaseBuffer(fr+lead,0);}
void AudioOut::stop(){std::lock_guard<std::mutex>g(am);if(oc)oc->Stop();orc.Reset();oc.Reset();}
