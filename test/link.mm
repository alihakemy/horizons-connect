// Streams moving test pictures to the real peer while its viewer is open: link <seconds> [nopace]. Quit the app first.
#include "../mac/video.h"
#include "../core/node.h"
#include <cstdarg>
static uint64_t t0;void logf(const char*f,...){printf("%7.2fs ",(nowUs()-t0)/1e6);va_list a;va_start(a,f);vprintf(f,a);va_end(a);puts("");fflush(stdout);}
struct Q:Platform{std::atomic<bool>on{false};std::vector<DRect>displays()override{return{{0,0,1920,1080}};}void moveTo(double,double,double,double)override{}void button(int,bool)override{}void wheel(int,int)override{}
  void key(int,bool,bool)override{}void setCaptured(bool)override{}void warp(double,double)override{}void startStream(int w,int h,int f)override{logf("viewer is open: %dx%d %d fps",w,h,f);want=true;on=true;}void stopStream()override{on=false;}void requestKeyframe()override{want=true;}std::atomic<bool>want{true};
};
int main(int c,char**v){@autoreleasepool{t0=nowUs();Config k;NSString*p=[NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/DeskLink/desklink.key"];NSData*d=[NSData dataWithContentsOfFile:p];if(d.length!=32)return 1;memcpy(k.key,d.bytes,32);k.name="Mac";k.edgeSwitch=false;k.onlyIface="en0";
  const int W=1920,H=1080;std::vector<CVPixelBufferRef>pb(24);for(int z=0;z<24;z++){CVPixelBufferCreate(nullptr,W,H,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,(__bridge CFDictionaryRef)@{(id)kCVPixelBufferIOSurfacePropertiesKey:@{}},&pb[z]);CVPixelBufferLockBaseAddress(pb[z],0);auto*y=(uint8_t*)CVPixelBufferGetBaseAddressOfPlane(pb[z],0);size_t st=CVPixelBufferGetBytesPerRowOfPlane(pb[z],0);
    for(int j=0;j<H;j++)for(int i=0;i<W;i++){uint32_t q=(uint32_t)((i/3+z*37)*73856093u^(j/3+z*11)*19349663u);y[j*st+i]=16+(q>>13)%60+(i*3+z*40)%140;}memset(CVPixelBufferGetBaseAddressOfPlane(pb[z],1),128,CVPixelBufferGetBytesPerRowOfPlane(pb[z],1)*(H/2));CVPixelBufferUnlockBaseAddress(pb[z],0);}
  Q q;Node n(q,k);n.noPacing=c>2;if(!n.start())return 1;bool force=!getenv("REAL");std::atomic<uint64_t>bytes{0};std::atomic<int>frames{0};Encoder e;int S=atoi(v[1]),skip=0;bool st=false;uint64_t end=nowUs()+S*1000000ull;
  for(int i=0;nowUs()<end;i++){uint64_t due=nowUs()+16667;if(force&&n.connected()&&!q.on){n.testHost();q.on=true;}if(q.on){if(!st){st=true;e.start(W,H,60,n.videoBitrate((double)W*H),[&](std::vector<uint8_t>&&f,bool ky,uint64_t ts){bytes+=f.size();frames++;n.sendVideo(f.data(),f.size(),ky,ts);});}
      if(e.busy<2)e.encode(pb[i%24],q.want.exchange(false)||i%120==0,nowUs());else skip++;}int64_t w=(int64_t)(due-nowUs());if(w>0)usleep((unsigned)w);}
  uint32_t r=n.rttUs();logf("%s: %d frames sent, %d skipped, %.0f Mbit/s, viewer asked for a fresh frame %u times, reply time under load %.1f ms",n.noPacing?"old sending":"new sending",frames.load(),skip,bytes*8./1e6/S,n.keyAsks.load(),r/1e3);if(!st)logf("no viewer is open on the PC");q.on=false;e.stop();n.stop();}return 0;}
