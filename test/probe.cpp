// Connects to the real peer without touching mouse or keyboard: probe <seconds> [port name, e.g. en0]. Quit the app first.
#include "../core/node.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
static uint64_t t0;
void logf(const char*f,...){printf("%7.2fs ",(nowUs()-t0)/1e6);va_list a;va_start(a,f);vprintf(f,a);va_end(a);puts("");fflush(stdout);}
struct Quiet:Platform{std::vector<DRect>displays()override{return{{0,0,1920,1080}};}void moveTo(double,double,double,double)override{}void button(int,bool)override{}void wheel(int,int)override{}void key(int,bool,bool)override{}void setCaptured(bool)override{}void warp(double,double)override{}};
#include <net/if.h>
int main(int c,char**v){t0=nowUs();Config k;std::string p=std::string(getenv("HOME"))+"/Library/Application Support/DeskLink/desklink.key";FILE*f=fopen(p.c_str(),"rb");if(!f||fread(k.key,1,32,f)!=32)return 1;fclose(f);k.name="Mac";k.edgeSwitch=false;bool cut=c>2&&std::string(v[2])=="wifi-off";if(c>2&&!cut)k.onlyIface=v[2]; // wifi-off: starts on all ports, then keeps en0 only
  Quiet q;Node n(q,k);if(!n.start())return 1;int up=0,N=atoi(v[1])*10;uint32_t worst=0;int gap=0,longest=0;for(int i=0;i<N;i++){if(cut&&i==60){logf("--- Wi-Fi off");n.testOnlyPort(if_nametoindex("en0"));}if(i>30){gap=n.connected()?0:gap+1;longest=std::max(longest,gap);}std::this_thread::sleep_for(std::chrono::milliseconds(100));if(n.connected()){up++;if(n.rttUs()>worst&&i>20)worst=n.rttUs();}}
  logf("longest interruption %.1f s",longest/10.);logf("connected %d%% of the time, %s, reply %.1f ms, worst %.1f ms",up*100/N,n.wired()?"cable":"Wi-Fi",n.rttUs()/1e3,worst/1e3);n.stop();}
