#import "video.h"
#import <AudioToolbox/AudioToolbox.h>
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include "../core/h264.h"
#include "../core/node.h"
#include <algorithm>
#include <condition_variable>

static void encoded(void*ref,void*tsp,OSStatus st,VTEncodeInfoFlags,CMSampleBufferRef sb){
  auto*e=(Encoder*)ref;struct Done{Encoder*e;~Done(){e->busy--;}}done{e};if(st||!sb||!CMSampleBufferDataIsReady(sb))return;std::vector<uint8_t>o;static const uint8_t SC[4]={0,0,0,1};
  bool key=true;if(CFArrayRef a=CMSampleBufferGetSampleAttachmentsArray(sb,false))if(CFArrayGetCount(a)){auto d=(CFDictionaryRef)CFArrayGetValueAtIndex(a,0);CFTypeRef v=CFDictionaryGetValue(d,kCMSampleAttachmentKey_NotSync);key=!(v&&CFBooleanGetValue((CFBooleanRef)v));}
  CMBlockBufferRef bb=CMSampleBufferGetDataBuffer(sb);size_t n=CMBlockBufferGetDataLength(bb);o.reserve(n+256);
  if(key){auto f=CMSampleBufferGetFormatDescription(sb);size_t cnt=0;CMVideoFormatDescriptionGetH264ParameterSetAtIndex(f,0,nullptr,nullptr,&cnt,nullptr);
    for(size_t i=0;i<cnt;i++){const uint8_t*p;size_t l;if(!CMVideoFormatDescriptionGetH264ParameterSetAtIndex(f,i,&p,&l,nullptr,nullptr)){std::vector<uint8_t>ps(p,p+l);if((ps[0]&31)==7)h264::fixSps(ps);o.insert(o.end(),SC,SC+4);o.insert(o.end(),ps.begin(),ps.end());}}}
  size_t at=o.size();o.resize(at+n);CMBlockBufferCopyDataBytes(bb,0,n,o.data()+at);
  while(at+4<=o.size()){uint32_t l=(uint32_t)o[at]<<24|o[at+1]<<16|o[at+2]<<8|o[at+3];memcpy(&o[at],SC,4);at+=4+(size_t)l;}
  e->out(std::move(o),key,(uint64_t)tsp);}
bool Encoder::start(int w,int h,int fps,int br,EncodedFn f){out=f;
  // Measured on M2: the standard path is faster up to 1440p (6 vs 8 ms, no 30 ms spikes); above that it queues frames.
  NSDictionary*spec=(double)w*h>2560.*1600?@{(id)kVTVideoEncoderSpecification_EnableLowLatencyRateControl:@YES}:@{};
  OSStatus r=VTCompressionSessionCreate(nullptr,w,h,kCMVideoCodecType_H264,(__bridge CFDictionaryRef)spec,nullptr,nullptr,encoded,this,&s);
  if(r){logf("encoder option unavailable (%d), using the default",(int)r);r=VTCompressionSessionCreate(nullptr,w,h,kCMVideoCodecType_H264,nullptr,nullptr,nullptr,encoded,this,&s);}
  if(r){logf("encoder failed %d",(int)r);s=nullptr;return false;}
  auto set=[&](CFStringRef k,id v){VTSessionSetProperty(s,k,(__bridge CFTypeRef)v);};
  set(kVTCompressionPropertyKey_RealTime,@YES);set(kVTCompressionPropertyKey_AllowFrameReordering,@NO);
  set(kVTCompressionPropertyKey_ProfileLevel,(__bridge id)kVTProfileLevel_H264_High_AutoLevel);
  set(kVTCompressionPropertyKey_AverageBitRate,@(br));set(kVTCompressionPropertyKey_DataRateLimits,@[@(br/8*3/2/5),@0.2]);set(kVTCompressionPropertyKey_ExpectedFrameRate,@(fps));
  set(kVTCompressionPropertyKey_MaxKeyFrameInterval,@(1000000));set(kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality,@YES);
  set(kVTCompressionPropertyKey_ColorPrimaries,(__bridge id)kCMFormatDescriptionColorPrimaries_ITU_R_709_2);
  set(kVTCompressionPropertyKey_TransferFunction,(__bridge id)kCMFormatDescriptionTransferFunction_ITU_R_709_2);
  set(kVTCompressionPropertyKey_YCbCrMatrix,(__bridge id)kCMFormatDescriptionYCbCrMatrix_ITU_R_709_2);
  VTCompressionSessionPrepareToEncodeFrames(s);return true;}
void Encoder::encode(CVPixelBufferRef p,bool key,uint64_t ts){if(!s)return;
  NSDictionary*o=key?@{(id)kVTEncodeFrameOptionKey_ForceKeyFrame:@YES}:nil;
  busy++;if(VTCompressionSessionEncodeFrame(s,p,CMTimeMake((int64_t)nowUs(),1000000),kCMTimeInvalid,(__bridge CFDictionaryRef)o,(void*)ts,nullptr))busy--;}
void Encoder::stop(){if(!s)return;VTCompressionSessionCompleteFrames(s,kCMTimeInvalid);VTCompressionSessionInvalidate(s);CFRelease(s);s=nullptr;}

CMSampleBufferRef AnnexB::convert(const std::vector<uint8_t>&f){
  std::vector<uint8_t>o;o.reserve(f.size()+16);bool ch=false;size_t n=f.size(),i=0;
  auto next=[&](size_t p,size_t&sc)->size_t{for(;p+3<=n;p++){if(f[p]==0&&f[p+1]==0){if(f[p+2]==1){sc=3;return p;}if(p+4<=n&&f[p+2]==0&&f[p+3]==1){sc=4;return p;}}}sc=0;return n;};
  size_t sc;i=next(0,sc);
  while(i<n){size_t b=i+sc,sc2,e=next(b,sc2);if(e>b){int t=f[b]&31;
      if(t==7||t==8){auto&dst=t==7?sps:pps;std::vector<uint8_t>v(f.begin()+b,f.begin()+e);while(v.size()>1&&!v.back())v.pop_back();if(t==7)h264::fixSps(v);if(v!=dst){dst=v;ch=true;}}
      else if(t!=9){uint32_t l=__builtin_bswap32((uint32_t)(e-b));auto*lp=(uint8_t*)&l;o.insert(o.end(),lp,lp+4);o.insert(o.end(),f.begin()+b,f.begin()+e);}}
    i=e;sc=sc2;}
  if(ch&&!sps.empty()&&!pps.empty()){if(fmt)CFRelease(fmt);fmt=nullptr;const uint8_t*ps[2]={sps.data(),pps.data()};size_t ls[2]={sps.size(),pps.size()};
    CMVideoFormatDescriptionCreateFromH264ParameterSets(nullptr,2,ps,ls,4,&fmt);}
  if(!fmt||o.empty())return nullptr;
  CMBlockBufferRef bb=nullptr;if(CMBlockBufferCreateWithMemoryBlock(nullptr,nullptr,o.size(),nullptr,nullptr,0,o.size(),kCMBlockBufferAssureMemoryNowFlag,&bb))return nullptr;
  CMBlockBufferReplaceDataBytes(o.data(),bb,0,o.size());CMSampleBufferRef sb=nullptr;size_t sz=o.size();CMSampleTimingInfo ti{kCMTimeInvalid,CMTimeMake((int64_t)nowUs(),1000000),kCMTimeInvalid};
  CMSampleBufferCreateReady(nullptr,bb,fmt,1,1,&ti,1,&sz,&sb);CFRelease(bb);
  if(sb)if(CFArrayRef a=CMSampleBufferGetSampleAttachmentsArray(sb,true))CFDictionarySetValue((CFMutableDictionaryRef)CFArrayGetValueAtIndex(a,0),kCMSampleAttachmentKey_DisplayImmediately,kCFBooleanTrue);
  return sb;}

// ---------- screen + sound capture
@interface Grab:NSObject<SCStreamOutput,SCStreamDelegate>{@public Encoder enc;CVPixelBufferRef last;bool wantKey,dead,late,broken;std::atomic<int>got;CGDirectDisplayID disp;CGSize size;uint64_t began;std::function<void(const uint8_t*,size_t)>audio;SCStream*stream;dispatch_queue_t vq,aq;}@end
@implementation Grab
// At most two frames in flight: when the cable is slower than the screen, skip frames instead of falling behind.
-(void)push{if(dead||!last)return;if(enc.busy>=2){if(!late){late=true;__weak Grab*w=self;dispatch_after(dispatch_time(DISPATCH_TIME_NOW,4*NSEC_PER_MSEC),vq,^{Grab*g=w;if(g){g->late=false;[g push];}});}return;}bool k=wantKey;wantKey=false;enc.encode(last,k,nowUs());}
-(void)stream:(SCStream*)s didOutputSampleBuffer:(CMSampleBufferRef)sb ofType:(SCStreamOutputType)t{
  if(dead)return;
  if(t==SCStreamOutputTypeScreen){CVPixelBufferRef p=CMSampleBufferGetImageBuffer(sb);if(!p)return;got++;
    if(last)CVPixelBufferRelease(last);last=CVPixelBufferRetain(p);[self push];return;}
  if(t!=SCStreamOutputTypeAudio)return;
  size_t need=0;CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sb,&need,nullptr,0,nullptr,nullptr,0,nullptr);if(!need)return;
  std::vector<uint8_t>mem(need);auto*l=(AudioBufferList*)mem.data();CMBlockBufferRef bb=nullptr;
  if(CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sb,nullptr,l,need,nullptr,nullptr,0,&bb))return;
  CMItemCount n=CMSampleBufferGetNumSamples(sb);std::vector<int16_t>o(n*2);bool any=false;
  for(int c=0;c<2;c++){UInt32 bi=l->mNumberBuffers>1?c:0,nc=l->mBuffers[bi].mNumberChannels;auto*f=(const float*)l->mBuffers[bi].mData;UInt32 off=nc>1?c:0;
    if(l->mBuffers[bi].mDataByteSize<n*nc*4)continue;
    for(CMItemCount i=0;i<n;i++){float v=std::max(-1.f,std::min(1.f,f[i*nc+off]));any|=v!=0;o[2*i+c]=(int16_t)(v*32767);}}
  CFRelease(bb);if(any)audio((uint8_t*)o.data(),o.size()*2);}
-(void)stream:(SCStream*)s didStopWithError:(NSError*)e{logf("screen capture stopped: %s",e.localizedDescription.UTF8String);broken=true;}
@end
static Grab*cur;static dispatch_queue_t hostQ(){static dispatch_queue_t q=dispatch_queue_create("desklink.host",dispatch_queue_attr_make_with_qos_class(nil,QOS_CLASS_USER_INTERACTIVE,0));return q;}
static uint64_t gen,tried;static std::function<void()>again; // set while someone is watching
static CGSize mainSize(){return CGDisplayBounds(CGMainDisplayID()).size;}
static bool br100(int bitrate){return bitrate<=30000000;} // slow link: 60 frames a second at most
static void teardown(){Grab*g=cur;cur=nil;if(!g)return;SCStream*s=g->stream;
  dispatch_sync(g->vq,^{g->dead=true;g->enc.stop();if(g->last)CVPixelBufferRelease(g->last);g->last=nullptr;});
  [s stopCaptureWithCompletionHandler:^(NSError*){(void)g;}];}
void ScreenHost::start(int mw,int mh,int fps,std::function<int(double)>bitrate,EncodedFn video,std::function<void(const uint8_t*,size_t)>audio){
  dispatch_async(hostQ(),^{teardown();uint64_t my=++gen;tried=nowUs();again=[=]{ScreenHost().start(mw,mh,fps,bitrate,video,audio);};
  [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent*c,NSError*e){dispatch_async(hostQ(),^{
    if(my!=gen)return;if(!c){logf("cannot capture the screen (allow Screen Recording): %s",e.localizedDescription.UTF8String);return;}
    SCDisplay*d=nil;for(SCDisplay*x in c.displays)if(x.displayID==CGMainDisplayID())d=x;if(!d)return;
    CGDisplayModeRef m=CGDisplayCopyDisplayMode(d.displayID);double w=CGDisplayModeGetPixelWidth(m),h=CGDisplayModeGetPixelHeight(m);CGDisplayModeRelease(m);
    double k=std::min({1.,std::max(mw,640)/w,std::max(mh,360)/h,3840/w,2160/h});int W=(int)(w*k)&~1,H=(int)(h*k)&~1,hz=(int)lround([NSScreen mainScreen].maximumFramesPerSecond),F=std::min({fps,hz>0?hz:60,(double)W*H>2560.*1600||br100(bitrate((double)W*H))?60:120});
    Grab*g=[Grab new];g->wantKey=true;g->disp=d.displayID;g->size=mainSize();g->began=nowUs();g->audio=audio;auto qa=dispatch_queue_attr_make_with_qos_class(nil,QOS_CLASS_USER_INTERACTIVE,0);
    g->vq=dispatch_queue_create("desklink.video",qa);g->aq=dispatch_queue_create("desklink.audio",qa);
    int br=bitrate((double)W*H);if(!g->enc.start(W,H,F,br,video))return;
    SCStreamConfiguration*f=[SCStreamConfiguration new];f.width=W;f.height=H;f.minimumFrameInterval=CMTimeMake(1,F);f.queueDepth=4;f.showsCursor=NO;
    f.pixelFormat=kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;f.colorMatrix=kCGDisplayStreamYCbCrMatrix_ITU_R_709_2;f.colorSpaceName=kCGColorSpaceITUR_709;
    f.capturesAudio=YES;f.excludesCurrentProcessAudio=YES;f.sampleRate=48000;f.channelCount=2;
    g->stream=[[SCStream alloc]initWithFilter:[[SCContentFilter alloc]initWithDisplay:d excludingWindows:@[]] configuration:f delegate:g];
    [g->stream addStreamOutput:g type:SCStreamOutputTypeScreen sampleHandlerQueue:g->vq error:nil];
    [g->stream addStreamOutput:g type:SCStreamOutputTypeAudio sampleHandlerQueue:g->aq error:nil];cur=g;
    [g->stream startCaptureWithCompletionHandler:^(NSError*e2){if(e2)logf("screen capture failed: %s",e2.localizedDescription.UTF8String);else logf("streaming %dx%d at %d fps, up to %d Mbit/s",W,H,F,br/1000000);}];});}];});}
void ScreenHost::stop(){dispatch_async(hostQ(),^{gen++;again=nullptr;teardown();});}
// Start again when the screen was changed, unplugged or never gave a picture.
void ScreenHost::check(){dispatch_async(hostQ(),^{static int fails;Grab*g=cur;if(g&&g->got)fails=0;if(!again||nowUs()-tried<(3000000ull<<fails))return;CGSize z=mainSize();
  if(g&&!g->broken&&g->got&&g->disp==CGMainDisplayID()&&CGSizeEqualToSize(z,g->size))return;if(g&&!g->broken&&!g->got)logf("no picture from the screen, starting the capture again");if(fails<4)fails++;auto f=again;f();});}
int ScreenHost::frames(){__block int n=0;dispatch_sync(hostQ(),^{if(cur)n=cur->got;});return n;}
void ScreenHost::keyframe(){dispatch_async(hostQ(),^{Grab*g=cur;if(!g)return;dispatch_async(g->vq,^{if(g->dead)return;g->wantKey=true;[g push];});});}

// ---------- sound playback: small ring, about 15 ms deep
static int16_t ring[1<<15];static std::atomic<uint32_t>rd{0},wr{0};static bool primed;static AudioUnit au;static std::mutex aum;
static OSStatus render(void*,AudioUnitRenderActionFlags*,const AudioTimeStamp*,UInt32,UInt32 n,AudioBufferList*l){
  auto*o=(int16_t*)l->mBuffers[0].mData;uint32_t r=rd,have=wr-r,need=n*2;if(!primed&&have>=need+1440)primed=true;
  if(have>9600+need){r=wr-need-1440;have=need+1440;}
  if(!primed||have<need){primed=false;memset(o,0,n*4);rd=r;return 0;}
  for(uint32_t i=0;i<need;i++)o[i]=ring[(r+i)&32767];rd=r+need;return 0;}
void AudioOut::play(const uint8_t*p,size_t n){std::lock_guard<std::mutex>g(aum);
  if(!au){AudioComponentDescription d{kAudioUnitType_Output,kAudioUnitSubType_DefaultOutput,kAudioUnitManufacturer_Apple,0,0};
    if(AudioComponentInstanceNew(AudioComponentFindNext(nullptr,&d),&au)){au=nullptr;return;}
    AudioStreamBasicDescription f{48000,kAudioFormatLinearPCM,kAudioFormatFlagIsSignedInteger|kAudioFormatFlagIsPacked,4,1,4,2,16,0};AURenderCallbackStruct cb{render,nullptr};
    AudioUnitSetProperty(au,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Input,0,&f,sizeof f);AudioUnitSetProperty(au,kAudioUnitProperty_SetRenderCallback,kAudioUnitScope_Input,0,&cb,sizeof cb);
    AudioUnitInitialize(au);AudioOutputUnitStart(au);}
  uint32_t w=wr;for(size_t i=0;i+1<n;i+=2,w++)memcpy(&ring[w&32767],p+i,2);wr=w;}
void AudioOut::stop(){std::lock_guard<std::mutex>g(aum);if(au){AudioOutputUnitStop(au);AudioComponentInstanceDispose(au);au=nullptr;}rd=wr.load();primed=false;}

// ---------- encoder/decoder timing with moving test pictures, no permissions needed
int videoSelfTest(){int bad=0;int sizes[3][2]={{1920,1080},{2560,1440},{3840,2160}};
  for(auto&z:sizes){int W=z[0],H=z[1];const int N=120;NSDictionary*at=@{(id)kCVPixelBufferIOSurfacePropertiesKey:@{}};std::vector<CVPixelBufferRef>pb(8);
    for(int k=0;k<8;k++){CVPixelBufferCreate(nullptr,W,H,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,(__bridge CFDictionaryRef)at,&pb[k]);CVPixelBufferLockBaseAddress(pb[k],0);
      auto*y=(uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb[k],0);size_t st=CVPixelBufferGetBytesPerRowOfPlane(pb[k],0);for(int j=0;j<H;j++)for(int i=0;i<W;i++)y[j*st+i]=16+(((i+k*24)/9*7+j/14*31)%200);
      memset(CVPixelBufferGetBaseAddressOfPlane(pb[k],1),128,CVPixelBufferGetBytesPerRowOfPlane(pb[k],1)*(H/2));CVPixelBufferUnlockBaseAddress(pb[k],0);}
    auto decP=std::make_shared<std::vector<double>>();auto&dec=*decP;auto encT=std::make_shared<std::vector<double>>();auto mu=std::make_shared<std::mutex>();AnnexB*ab=new AnnexB;auto dsP=std::make_shared<VTDecompressionSessionRef>(nullptr);auto&ds=*dsP;size_t bytes=0;size_t*bp=&bytes;int keys=0;int*kp=&keys;
    Encoder e;if(!e.start(W,H,60,W>2560?100000000:60000000,[=](std::vector<uint8_t>&&f,bool key,uint64_t ts){uint64_t t=nowUs();std::lock_guard<std::mutex>g(*mu);encT->push_back((t-ts)/1e3);*bp+=f.size();*kp+=key;
      CMSampleBufferRef sb=ab->convert(f);if(!sb)return;if(!*dsP)VTDecompressionSessionCreate(nullptr,ab->fmt,nullptr,nullptr,nullptr,dsP.get());auto dv=decP;
      VTDecompressionSessionDecodeFrameWithOutputHandler(*dsP,sb,kVTDecodeFrame_1xRealTimePlayback,nullptr,^(OSStatus s,VTDecodeInfoFlags,CVImageBufferRef im,CMTime,CMTime){if(!s&&im)dv->push_back((nowUs()-t)/1e3);});CFRelease(sb);}))return 1;
    uint64_t t0=nowUs();for(int i=0;i<N;i++){e.encode(pb[i%8],i==0||i==60,nowUs());uint64_t due=t0+(i+1)*16667,n=nowUs();if(due>n)usleep((unsigned)(due-n));}
    e.stop();if(ds){VTDecompressionSessionWaitForAsynchronousFrames(ds);VTDecompressionSessionInvalidate(ds);CFRelease(ds);}
    auto med=[](std::vector<double>v,double q){if(v.empty())return -1.;std::sort(v.begin(),v.end());return v[(size_t)((v.size()-1)*q)];};
    printf("%dx%d: encode %.1f ms (95%% %.1f), decode %.1f ms (95%% %.1f), %zu/%zu/%d frames, %d keyframes, %.0f Mbit/s\n",W,H,med(*encT,.5),med(*encT,.95),med(dec,.5),med(dec,.95),encT->size(),dec.size(),N,keys,bytes*8./2e6);
    if(dec.size()<N-2||keys<2)bad++;for(auto p:pb)CVPixelBufferRelease(p);delete ab;}
  return bad;}
