#include <initguid.h>
#include "win.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <strmif.h>
#include <codecapi.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <algorithm>
#include <condition_variable>
#include <deque>
__CRT_UUID_DECL(ICodecAPI,0x901db4c7,0x31ce,0x41a2,0x85,0xdc,0x8f,0xa0,0xbf,0x41,0xb8,0xda)
using Microsoft::WRL::ComPtr;
#define TRY(x) do{HRESULT h_=(x);if(FAILED(h_)){logf("%s failed %08lx",#x,h_);return false;}}while(0)
static const GUID LOWLAT={0x9c27891a,0xed7a,0x40e1,{0x88,0xe8,0xb2,0x27,0x27,0xa0,0x24,0xee}}; // MF_LOW_LATENCY / AVLowLatencyMode

static bool device(IDXGIAdapter*a,ComPtr<ID3D11Device>&d,ComPtr<ID3D11DeviceContext>&c){
  D3D_FEATURE_LEVEL l[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
  TRY(D3D11CreateDevice(a,a?D3D_DRIVER_TYPE_UNKNOWN:D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT|D3D11_CREATE_DEVICE_VIDEO_SUPPORT,l,2,D3D11_SDK_VERSION,&d,nullptr,&c));
  ComPtr<ID3D11Multithread>m;if(SUCCEEDED(d.As(&m)))m->SetMultithreadProtected(TRUE);ComPtr<IDXGIDevice1>x;if(SUCCEEDED(d.As(&x))){x->SetMaximumFrameLatency(1);x->SetGPUThreadPriority(7);}return true;}

struct Conv{ // GPU colour conversion and scaling
  ComPtr<ID3D11VideoDevice>vd;ComPtr<ID3D11VideoContext>vc;ComPtr<ID3D11VideoProcessorEnumerator>en;ComPtr<ID3D11VideoProcessor>vp;
  bool init(ID3D11Device*d,ID3D11DeviceContext*c,int iw,int ih,int ow,int oh,bool toYuv){
    TRY(d->QueryInterface(IID_PPV_ARGS(vd.ReleaseAndGetAddressOf())));TRY(c->QueryInterface(IID_PPV_ARGS(vc.ReleaseAndGetAddressOf())));
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC k{};k.InputFrameFormat=D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;k.InputFrameRate={60,1};k.OutputFrameRate={60,1};k.InputWidth=iw;k.InputHeight=ih;k.OutputWidth=ow;k.OutputHeight=oh;k.Usage=D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
    TRY(vd->CreateVideoProcessorEnumerator(&k,en.ReleaseAndGetAddressOf()));TRY(vd->CreateVideoProcessor(en.Get(),0,vp.ReleaseAndGetAddressOf()));
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb{},yuv{};rgb.Nominal_Range=2;rgb.YCbCr_Matrix=1;yuv.YCbCr_Matrix=1;yuv.Nominal_Range=1;yuv.RGB_Range=0; // BT.709, video range
    vc->VideoProcessorSetStreamColorSpace(vp.Get(),0,toYuv?&rgb:&yuv);vc->VideoProcessorSetOutputColorSpace(vp.Get(),toYuv?&yuv:&rgb);
    vc->VideoProcessorSetStreamAutoProcessingMode(vp.Get(),0,FALSE);vc->VideoProcessorSetStreamFrameFormat(vp.Get(),0,D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);return true;}
  bool blt(ID3D11Texture2D*in,UINT slice,ID3D11Texture2D*out,const RECT*src,const RECT*dst){
    ComPtr<ID3D11VideoProcessorInputView>iv;ComPtr<ID3D11VideoProcessorOutputView>ov;D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC a{};a.ViewDimension=D3D11_VPIV_DIMENSION_TEXTURE2D;a.Texture2D.ArraySlice=slice;
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC b{};b.ViewDimension=D3D11_VPOV_DIMENSION_TEXTURE2D;
    TRY(vd->CreateVideoProcessorInputView(in,en.Get(),&a,&iv));TRY(vd->CreateVideoProcessorOutputView(out,en.Get(),&b,&ov));
    vc->VideoProcessorSetStreamSourceRect(vp.Get(),0,src!=nullptr,src);vc->VideoProcessorSetStreamDestRect(vp.Get(),0,dst!=nullptr,dst);
    D3D11_VIDEO_PROCESSOR_STREAM s{};s.Enable=TRUE;s.pInputSurface=iv.Get();TRY(vc->VideoProcessorBlt(vp.Get(),ov.Get(),0,1,&s));return true;}};

static int nalScan(const uint8_t*p,size_t n){int f=0;for(size_t i=0;i+3<n;i++)if(!p[i]&&!p[i+1]&&p[i+2]==1){int t=p[i+3]&31;if(t==7)f|=1;if(t==5)f|=2;if(t==1||t==5)break;}return f;} // 1 = has SPS, 2 = IDR

struct H264Enc{ // GPU encoder (NVENC / Quick Sync / AMF through Media Foundation), CPU encoder as a fallback
  ComPtr<IMFTransform>t;ComPtr<ICodecAPI>api;ComPtr<IMFMediaEventGenerator>evg;ComPtr<IMFDXGIDeviceManager>mgr;ComPtr<ID3D11Device>dev;ComPtr<ID3D11DeviceContext>ctx;ComPtr<ID3D11Texture2D>stage;
  bool async=false;int W=0,H=0;EncodedFn out;std::thread th;std::mutex m;std::condition_variable cv;int need=0;std::atomic<bool>run{false},failed{false};
  void set(const GUID&g,ULONG v){VARIANT x;VariantInit(&x);x.vt=VT_UI4;x.ulVal=v;if(api)api->SetValue(&g,&x);}
  void setB(const GUID&g,bool v){VARIANT x;VariantInit(&x);x.vt=VT_BOOL;x.boolVal=v?VARIANT_TRUE:VARIANT_FALSE;if(api)api->SetValue(&g,&x);}
  bool types(int fps,int br){ComPtr<IMFMediaType>o,i;TRY(MFCreateMediaType(&o));
    o->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);o->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264);o->SetUINT32(MF_MT_AVG_BITRATE,br);o->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);o->SetUINT32(MF_MT_MPEG2_PROFILE,100);
    MFSetAttributeSize(o.Get(),MF_MT_FRAME_SIZE,W,H);MFSetAttributeRatio(o.Get(),MF_MT_FRAME_RATE,fps,1);MFSetAttributeRatio(o.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1);
    auto col=[](IMFMediaType*x){x->SetUINT32(MF_MT_YUV_MATRIX,1);x->SetUINT32(MF_MT_VIDEO_PRIMARIES,2);x->SetUINT32(MF_MT_TRANSFER_FUNCTION,5);x->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,2);};col(o.Get());
    HRESULT h=t->SetOutputType(0,o.Get(),0);if(FAILED(h)){o->SetUINT32(MF_MT_MPEG2_PROFILE,77);h=t->SetOutputType(0,o.Get(),0);}if(FAILED(h)){logf("encoder rejected output type %08lx",h);return false;}
    TRY(MFCreateMediaType(&i));i->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);i->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12);i->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
    MFSetAttributeSize(i.Get(),MF_MT_FRAME_SIZE,W,H);MFSetAttributeRatio(i.Get(),MF_MT_FRAME_RATE,fps,1);MFSetAttributeRatio(i.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1);col(i.Get());
    TRY(t->SetInputType(0,i.Get(),0));return true;}
  bool tryOne(IMFActivate*a,bool hw,int fps,int br){
    WCHAR nm[128]=L"?";a->GetString(MFT_FRIENDLY_NAME_Attribute,nm,128,nullptr);t.Reset();api.Reset();evg.Reset();
    if(FAILED(a->ActivateObject(IID_PPV_ARGS(&t))))return false;ComPtr<IMFAttributes>at;async=false;
    if(SUCCEEDED(t->GetAttributes(&at))){UINT32 v=0;at->GetUINT32(MF_TRANSFORM_ASYNC,&v);async=v;if(v)at->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK,1);at->SetUINT32(LOWLAT,1);}
    if(hw&&FAILED(t->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,(ULONG_PTR)mgr.Get()))){logf("%ls belongs to another GPU",nm);return false;}
    t.As(&api);set(CODECAPI_AVEncCommonRateControlMode,eAVEncCommonRateControlMode_CBR);set(CODECAPI_AVEncCommonMeanBitRate,br);setB(LOWLAT,true);set(CODECAPI_AVEncMPVDefaultBPictureCount,0);set(CODECAPI_AVEncMPVGOPSize,1<<20);
    if(!types(fps,br))return false;if(async&&FAILED(t.As(&evg)))return false;if(!async)hw=false;gpu=hw;
    t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0);if(FAILED(t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0)))return false;
    logf("encoder: %ls (%s)",nm,hw?"GPU":"CPU, slower");return true;}
  bool gpu=false;
  bool start(ID3D11Device*d,ID3D11DeviceContext*c,int w,int h,int fps,int br,EncodedFn f){dev=d;ctx=c;W=w;H=h;out=f;UINT tok;TRY(MFCreateDXGIDeviceManager(&tok,&mgr));TRY(mgr->ResetDevice(d,tok));
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Video,MFVideoFormat_NV12},o{MFMediaType_Video,MFVideoFormat_H264};bool ok=false;
    for(int pass=0;pass<2&&!ok;pass++){IMFActivate**a=nullptr;UINT32 n=0;MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,(pass?MFT_ENUM_FLAG_SYNCMFT:MFT_ENUM_FLAG_HARDWARE)|MFT_ENUM_FLAG_SORTANDFILTER,&in,&o,&a,&n);
      for(UINT32 i=0;i<n;i++){if(!ok)ok=tryOne(a[i],!pass,fps,br);a[i]->Release();}CoTaskMemFree(a);}
    if(!ok){logf("no H.264 encoder works on this PC");return false;}
    run=true;if(async)th=std::thread([this]{SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);while(run){ComPtr<IMFMediaEvent>e;if(FAILED(evg->GetEvent(0,&e)))break;MediaEventType ty;e->GetType(&ty);
      if(ty==METransformNeedInput){{std::lock_guard<std::mutex>g(m);need++;}cv.notify_one();}else if(ty==METransformHaveOutput)pull();else if(ty==MEError){failed=true;cv.notify_one();break;}else if(ty==METransformDrainComplete)break;}});return true;}
  bool pull(){MFT_OUTPUT_STREAM_INFO si{};t->GetOutputStreamInfo(0,&si);MFT_OUTPUT_DATA_BUFFER b{};ComPtr<IMFSample>own;
    if(!(si.dwFlags&(MFT_OUTPUT_STREAM_PROVIDES_SAMPLES|MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))){ComPtr<IMFMediaBuffer>mb;if(FAILED(MFCreateSample(&own))||FAILED(MFCreateMemoryBuffer(std::max<DWORD>(si.cbSize,W*H*2),&mb)))return false;own->AddBuffer(mb.Get());b.pSample=own.Get();}
    DWORD st;HRESULT h=t->ProcessOutput(0,1,&b,&st);if(b.pEvents)b.pEvents->Release();
    if(h==MF_E_TRANSFORM_STREAM_CHANGE){ComPtr<IMFMediaType>x;if(SUCCEEDED(t->GetOutputAvailableType(0,0,&x)))t->SetOutputType(0,x.Get(),0);return true;}
    if(FAILED(h)){if(h!=MF_E_TRANSFORM_NEED_MORE_INPUT){logf("encode failed %08lx",h);failed=true;}return false;}
    ComPtr<IMFSample>s;if(own)s=own;else s.Attach(b.pSample);LONGLONG ts=0;s->GetSampleTime(&ts);ComPtr<IMFMediaBuffer>mb;BYTE*p;DWORD n;
    if(FAILED(s->ConvertToContiguousBuffer(&mb))||FAILED(mb->Lock(&p,nullptr,&n)))return true;int f=nalScan(p,n);std::vector<uint8_t>v;
    if((f&2)&&!(f&1)){ComPtr<IMFMediaType>x;UINT32 l=0;if(SUCCEEDED(t->GetOutputCurrentType(0,&x))&&SUCCEEDED(x->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER,&l))&&l){v.resize(l);x->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER,v.data(),l,nullptr);}}
    v.insert(v.end(),p,p+n);mb->Unlock();out(std::move(v),f&2,(uint64_t)(ts/10));return true;}
  bool encode(ID3D11Texture2D*nv12,bool key,uint64_t ts){
    if(async){std::unique_lock<std::mutex>g(m);if(!cv.wait_for(g,std::chrono::milliseconds(100),[&]{return need>0||failed;})||failed)return false;need--;}
    ComPtr<IMFSample>s;ComPtr<IMFMediaBuffer>b;TRY(MFCreateSample(&s));
    if(gpu)TRY(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D),nv12,0,FALSE,&b));
    else{if(!stage){D3D11_TEXTURE2D_DESC d;nv12->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;TRY(dev->CreateTexture2D(&d,nullptr,&stage));}
      ctx->CopyResource(stage.Get(),nv12);D3D11_MAPPED_SUBRESOURCE r;TRY(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&r));HRESULT h=MFCreateMemoryBuffer(W*H*3/2,&b);BYTE*p=nullptr;if(SUCCEEDED(h))h=b->Lock(&p,nullptr,nullptr);
      if(SUCCEEDED(h)){for(int y=0;y<H*3/2;y++)memcpy(p+y*W,(BYTE*)r.pData+y*r.RowPitch,W);b->Unlock();}ctx->Unmap(stage.Get(),0);if(FAILED(h))return false;}
    if(gpu){ComPtr<IMF2DBuffer>b2;DWORD l=0;if(SUCCEEDED(b.As(&b2)))b2->GetContiguousLength(&l);b->SetCurrentLength(l);}else b->SetCurrentLength(W*H*3/2);
    s->AddBuffer(b.Get());s->SetSampleTime((LONGLONG)ts*10);s->SetSampleDuration(166667);if(key)set(CODECAPI_AVEncVideoForceKeyFrame,1);
    TRY(t->ProcessInput(0,s.Get(),0));if(!async)while(pull()){}return true;}
  void stop(){if(!t)return;run=false;if(async){t->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM,0);t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0);ComPtr<IMFShutdown>s;if(SUCCEEDED(t.As(&s)))s->Shutdown();else if(evg)evg->QueueEvent(MEError,GUID{},E_ABORT,nullptr);}
    if(th.joinable())th.join();t.Reset();}
  ~H264Enc(){stop();}};

struct Pool{std::vector<ComPtr<ID3D11Texture2D>>v;size_t i=0;bool init(ID3D11Device*d,int w,int h){v.clear();for(int k=0;k<6;k++){D3D11_TEXTURE2D_DESC t{};t.Width=w;t.Height=h;t.MipLevels=t.ArraySize=1;t.Format=DXGI_FORMAT_NV12;t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;ComPtr<ID3D11Texture2D>x;
      HRESULT hr=d->CreateTexture2D(&t,nullptr,&x);if(FAILED(hr)){t.BindFlags=D3D11_BIND_RENDER_TARGET;TRY(d->CreateTexture2D(&t,nullptr,&x));}v.push_back(x);}return true;}
  ID3D11Texture2D*next(){return v[i++%v.size()].Get();}};

static bool hostOnce(ScreenHost*H,int mw,int mh,int fps,std::function<int(double)>bitrate,EncodedFn out){
  ComPtr<IDXGIFactory1>fac;TRY(CreateDXGIFactory1(IID_PPV_ARGS(&fac)));ComPtr<IDXGIAdapter1>ad;ComPtr<IDXGIOutput>op;DXGI_OUTPUT_DESC od{};
  for(UINT i=0;!op&&fac->EnumAdapters1(i,ad.ReleaseAndGetAddressOf())==S_OK;i++){ComPtr<IDXGIOutput>o;for(UINT j=0;ad->EnumOutputs(j,o.ReleaseAndGetAddressOf())==S_OK;j++){o->GetDesc(&od);if(od.AttachedToDesktop&&od.DesktopCoordinates.left==0&&od.DesktopCoordinates.top==0){op=o;break;}}}
  if(!op){logf("no active screen to show");return false;}
  ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;if(!device(ad.Get(),d,c))return false;ComPtr<IDXGIOutput1>o1;TRY(op.As(&o1));ComPtr<IDXGIOutputDuplication>dup;TRY(o1->DuplicateOutput(d.Get(),&dup));
  DXGI_OUTDUPL_DESC dd;dup->GetDesc(&dd);int w=dd.ModeDesc.Width,h=dd.ModeDesc.Height;if(dd.Rotation==DXGI_MODE_ROTATION_ROTATE90||dd.Rotation==DXGI_MODE_ROTATION_ROTATE270){logf("rotated screens are shown sideways");}
  double k=std::min({1.,std::max(mw,640)/(double)w,std::max(mh,360)/(double)h,3840./w,2160./h});int W=(int)(w*k)&~1,HH=(int)(h*k)&~1;if((double)W*HH>2560.*1600)fps=std::min(fps,60);
  Conv cv;if(!cv.init(d.Get(),c.Get(),w,h,W,HH,true))return false;Pool pool;if(!pool.init(d.Get(),W,HH))return false;
  H264Enc e;if(!e.start(d.Get(),c.Get(),W,HH,fps,bitrate((double)W*HH),out))return false;logf("streaming %dx%d at %d fps",W,HH,fps);
  ComPtr<ID3D11Texture2D>last;bool have=false,dirty=false;uint64_t sent=0,cap=0,gap=1000000/fps*9/10;H->key=true;
  while(H->run){uint64_t t=nowUs();UINT wait=dirty?(UINT)(t-sent>=gap?0:(gap-(t-sent))/1000+1):8;DXGI_OUTDUPL_FRAME_INFO fi{};ComPtr<IDXGIResource>r;HRESULT hr=dup->AcquireNextFrame(wait,&fi,&r);
    if(hr==S_OK){if(fi.LastPresentTime.QuadPart||!have){ComPtr<ID3D11Texture2D>x;r.As(&x);
        if(!last){D3D11_TEXTURE2D_DESC q;x->GetDesc(&q);q.MiscFlags=0;q.CPUAccessFlags=0;q.Usage=D3D11_USAGE_DEFAULT;q.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;if(FAILED(d->CreateTexture2D(&q,nullptr,&last)))return false;}
        c->CopyResource(last.Get(),x.Get());have=dirty=true;cap=nowUs();}dup->ReleaseFrame();}
    else if(hr!=DXGI_ERROR_WAIT_TIMEOUT){logf("screen changed (%08lx), restarting capture",hr);return true;}
    if(e.failed)return false;if(!have||(!dirty&&!H->key)||(dirty&&!H->key&&nowUs()-sent<gap))continue;
    auto*n=pool.next();if(!cv.blt(last.Get(),0,n,nullptr,nullptr))return false;c->Flush();bool key=H->key.exchange(false);if(!dirty)cap=nowUs();if(!e.encode(n,key,cap)){if(key)H->key=true;if(e.failed)return false;continue;}
    dirty=false;sent=nowUs();}
  return true;}
void ScreenHost::start(int w,int h,int fps,std::function<int(double)>bitrate,EncodedFn f){stop();run=true;t=std::thread([=,this]{SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
  while(run){bool ok=hostOnce(this,w,h,fps,bitrate,f);for(int i=0;i<(ok?1:10)&&run;i++)Sleep(100);}});}
void ScreenHost::stop(){run=false;if(t.joinable())t.join();}

struct H264Dec{ComPtr<IMFTransform>t;RECT crop{};int W=0,H=0;
  bool outType(){ComPtr<IMFMediaType>x;for(DWORD i=0;SUCCEEDED(t->GetOutputAvailableType(0,i,x.ReleaseAndGetAddressOf()));i++){GUID g;x->GetGUID(MF_MT_SUBTYPE,&g);if(g!=MFVideoFormat_NV12)continue;TRY(t->SetOutputType(0,x.Get(),0));
      UINT32 w=0,h=0;MFGetAttributeSize(x.Get(),MF_MT_FRAME_SIZE,&w,&h);W=w;H=h;crop={0,0,(LONG)w,(LONG)h};MFVideoArea a{};if(SUCCEEDED(x->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,(UINT8*)&a,sizeof a,nullptr))&&a.Area.cx>0)crop={a.OffsetX.value,a.OffsetY.value,a.OffsetX.value+a.Area.cx,a.OffsetY.value+a.Area.cy};return true;}return false;}
  bool init(ID3D11Device*d){UINT tok;ComPtr<IMFDXGIDeviceManager>m;TRY(CoCreateInstance(CLSID_CMSH264DecoderMFT,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&t)));ComPtr<IMFAttributes>a;if(SUCCEEDED(t->GetAttributes(&a)))a->SetUINT32(LOWLAT,1);
    TRY(MFCreateDXGIDeviceManager(&tok,&m));TRY(m->ResetDevice(d,tok));TRY(t->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,(ULONG_PTR)m.Get()));
    ComPtr<IMFMediaType>i;TRY(MFCreateMediaType(&i));i->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);i->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_H264);i->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_MixedInterlaceOrProgressive);TRY(t->SetInputType(0,i.Get(),0));
    outType();t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0);t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0);return true;}
  bool decode(const std::vector<uint8_t>&f,std::function<void(ID3D11Texture2D*,UINT)>show){ComPtr<IMFSample>s;ComPtr<IMFMediaBuffer>b;BYTE*p;TRY(MFCreateSample(&s));TRY(MFCreateMemoryBuffer((DWORD)f.size(),&b));TRY(b->Lock(&p,nullptr,nullptr));memcpy(p,f.data(),f.size());b->Unlock();b->SetCurrentLength((DWORD)f.size());s->AddBuffer(b.Get());s->SetSampleTime((LONGLONG)nowUs()*10);
    HRESULT h=t->ProcessInput(0,s.Get(),0);if(FAILED(h)&&h!=MF_E_NOTACCEPTING){logf("decode input %08lx",h);return false;}
    for(;;){MFT_OUTPUT_DATA_BUFFER o{};DWORD st;h=t->ProcessOutput(0,1,&o,&st);if(o.pEvents)o.pEvents->Release();if(h==MF_E_TRANSFORM_STREAM_CHANGE){if(!outType())return false;continue;}if(h==MF_E_TRANSFORM_NEED_MORE_INPUT)return true;if(FAILED(h)){logf("decode %08lx",h);return false;}
      ComPtr<IMFSample>r;r.Attach(o.pSample);ComPtr<IMFMediaBuffer>mb;ComPtr<IMFDXGIBuffer>db;ComPtr<ID3D11Texture2D>x;UINT sl=0;if(!r||FAILED(r->GetBufferByIndex(0,&mb))||FAILED(mb.As(&db))||FAILED(db->GetResource(IID_PPV_ARGS(&x)))){logf("decoder is not using the GPU");return false;}db->GetSubresourceIndex(&sl);show(x.Get(),sl);}}};

static bool viewLoop(Viewer*v,HWND wnd,std::function<void()>needKey){
  ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;if(!device(nullptr,d,c))return false;ComPtr<IDXGIDevice>xd;ComPtr<IDXGIAdapter>ad;ComPtr<IDXGIFactory5>f;TRY(d.As(&xd));TRY(xd->GetAdapter(&ad));TRY(ad->GetParent(IID_PPV_ARGS(&f)));
  BOOL tear=FALSE;f->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tear,sizeof tear);UINT fl=tear?DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0;
  DXGI_SWAP_CHAIN_DESC1 sd{};sd.Format=DXGI_FORMAT_B8G8R8A8_UNORM;sd.SampleDesc.Count=1;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=2;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;sd.Flags=fl;ComPtr<IDXGISwapChain1>sc;TRY(f->CreateSwapChainForHwnd(d.Get(),wnd,&sd,nullptr,nullptr,&sc));f->MakeWindowAssociation(wnd,DXGI_MWA_NO_ALT_ENTER);
  H264Dec dec;if(!dec.init(d.Get()))return false;Conv cv;int cw=0,ch=0,iw=0,ih=0,nIn=0,nShow=0;double net=0,wt=0,dt=0,worst=0;uint64_t rep=nowUs();
  while(v->run){WaitForSingleObject(v->ev,100);std::vector<Viewer::F>q;{std::lock_guard<std::mutex>g(v->m);q.swap(v->q);}
    if(nowUs()-rep>5000000){if(nIn)logf("viewer: %d frames in 5 s, %d shown, network %.1f ms, wait %.1f ms, decode+draw %.1f ms, slowest %.1f ms",nIn,nShow,net/nIn/1e3,wt/nIn/1e3,dt/nIn/1e3,worst/1e3);nIn=nShow=0;net=wt=dt=worst=0;rep=nowUs();}
    for(size_t i=0;i<q.size();i++){bool newest=i+1==q.size(),bad=false;uint64_t b0=nowUs();nIn++;net+=(double)(int64_t)(q[i].at-q[i].ts);wt+=b0-q[i].at;
      bool ok=dec.decode(q[i].d,[&](ID3D11Texture2D*x,UINT sl){if(!newest)return;RECT r;GetClientRect(wnd,&r);int w=r.right,h=r.bottom;if(w<8||h<8)return;
        if(w!=cw||h!=ch||iw!=dec.W||ih!=dec.H){if(w!=cw||h!=ch){c->ClearState();c->Flush();sc->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,fl);}cw=w;ch=h;iw=dec.W;ih=dec.H;if(!cv.init(d.Get(),c.Get(),iw,ih,w,h,false)){bad=true;return;}}
        int vw=dec.crop.right-dec.crop.left,vh=dec.crop.bottom-dec.crop.top;v->vw=vw;v->vh=vh;double k=std::min(w/(double)vw,h/(double)vh);int dw=(int)(vw*k),dh=(int)(vh*k);RECT dst{(w-dw)/2,(h-dh)/2,(w-dw)/2+dw,(h-dh)/2+dh};
        ComPtr<ID3D11Texture2D>bb;if(FAILED(sc->GetBuffer(0,IID_PPV_ARGS(&bb)))||!cv.blt(x,sl,bb.Get(),&dec.crop,&dst)){bad=true;return;}sc->Present(0,tear?DXGI_PRESENT_ALLOW_TEARING:0);nShow++;});double sp=(double)(nowUs()-b0);dt+=sp;worst=std::max(worst,sp);
      if(FAILED(d->GetDeviceRemovedReason()))return false;if(!ok||bad){dec.t->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0);needKey();break;}}}
  return true;}
void Viewer::start(HWND w,std::function<void()>k){stop();ev=CreateEvent(nullptr,FALSE,FALSE,nullptr);ended=CreateEvent(nullptr,TRUE,FALSE,nullptr);run=true;t=std::thread([=,this]{SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);while(run){viewLoop(this,w,k);if(run){Sleep(500);k();}}SetEvent(ended);});}
void Viewer::frame(std::vector<uint8_t>&&f,uint64_t ts){if(!run)return;{std::lock_guard<std::mutex>g(m);q.push_back({std::move(f),ts,nowUs()});}SetEvent(ev);}
void Viewer::stop(){if(!run.exchange(false))return;SetEvent(ev);
  // the drawing thread may need this thread to answer window messages, so keep answering while it finishes
  while(MsgWaitForMultipleObjects(1,&ended,FALSE,50,QS_SENDMESSAGE)!=WAIT_OBJECT_0){MSG x;PeekMessageW(&x,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);}
  t.join();CloseHandle(ev);CloseHandle(ended);ev=ended=nullptr;q.clear();vw=vh=0;}

int videoSelfTest(){ // moving bars -> GPU encoder -> GPU decoder; results go to log.txt
  ComPtr<ID3D11Device>d;ComPtr<ID3D11DeviceContext>c;if(!device(nullptr,d,c))return 1;const int W=1920,H=1080,N=120;Conv cv;Pool p;if(!cv.init(d.Get(),c.Get(),W,H,W,H,true)||!p.init(d.Get(),W,H))return 1;
  std::vector<uint32_t>px(W*H);std::vector<ComPtr<ID3D11Texture2D>>src;for(int k=0;k<8;k++){for(int y=0;y<H;y++)for(int x=0;x<W;x++)px[y*W+x]=0xFF000000|(((x+k*24)/9*7+y/14*31)%256*0x010203);D3D11_TEXTURE2D_DESC t{};t.Width=W;t.Height=H;t.MipLevels=t.ArraySize=1;t.Format=DXGI_FORMAT_B8G8R8A8_UNORM;t.SampleDesc.Count=1;t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;D3D11_SUBRESOURCE_DATA s{px.data(),W*4,0};ComPtr<ID3D11Texture2D>x;if(FAILED(d->CreateTexture2D(&t,&s,&x)))return 1;src.push_back(x);}
  std::mutex m;std::vector<std::vector<uint8_t>>fr;std::vector<double>lat;H264Enc e;if(!e.start(d.Get(),c.Get(),W,H,60,60000000,[&](std::vector<uint8_t>&&f,bool,uint64_t ts){std::lock_guard<std::mutex>g(m);lat.push_back((nowUs()-ts)/1e3);fr.push_back(std::move(f));}))return 1;
  for(int i=0;i<N;i++){auto*n=p.next();cv.blt(src[i%8].Get(),0,n,nullptr,nullptr);c->Flush();e.encode(n,i==0||i==60,nowUs());Sleep(16);}Sleep(200);e.stop();
  H264Dec dec;if(!dec.init(d.Get()))return 1;int shown=0;uint64_t t0=nowUs();for(auto&f:fr)dec.decode(f,[&](ID3D11Texture2D*,UINT){shown++;});std::sort(lat.begin(),lat.end());
  logf("self-test 1080p: %zu encoded, %d decoded of %d; encode median %.1f ms; decode %.1f ms each",fr.size(),shown,N,lat.empty()?-1:lat[lat.size()/2],fr.empty()?-1:(nowUs()-t0)/1e3/fr.size());return shown<N-2;}
