// Two nodes on this machine's loopback, with a fake OS behind each.
#include "../core/node.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cmath>
void logf(const char*f,...){va_list a;va_start(a,f);printf("   log: ");vprintf(f,a);puts("");va_end(a);}
static int bad=0;
#define CHECK(c,...) do{bool ok_=(c);printf("%s ",ok_?"ok  ":"FAIL");printf(__VA_ARGS__);puts("");if(!ok_)bad++;}while(0)
struct Fake:Platform{std::vector<DRect>d{{0,0,1920,1080}};std::atomic<int>moves{0},btn{0},clips{0},vids{0},toggles{0},idr{0};std::atomic<uint64_t>lastMove{0},vbytes{0};
  std::mutex m;std::vector<std::pair<int,bool>>keys;double x=0,y=0,wx=0,wy=0;bool cap=false;Clip got;std::string dir;std::atomic<bool>stream{false};std::atomic<int64_t>vlat{0};double scale=1;
  std::vector<DRect>displays()override{return d;}double deltaScale()override{return scale;}
  void moveTo(double a,double b,double,double)override{x=a;y=b;lastMove=nowUs();moves++;}
  void button(int,bool k)override{btn+=k?1:-1;}void wheel(int,int)override{}
  void key(int h,bool k,bool)override{std::lock_guard<std::mutex>g(m);keys.push_back({h,k});}
  void setCaptured(bool c)override{cap=c;}void warp(double a,double b)override{wx=a;wy=b;}
  std::string clipDir()override{return dir;}void setClip(Clip&&c)override{{std::lock_guard<std::mutex>g(m);got=std::move(c);}clips++;}
  void startStream(int,int,int)override{stream=true;}void stopStream()override{stream=false;}void requestKeyframe()override{idr++;}void toggleViewer()override{toggles++;}
  void onVideo(std::vector<uint8_t>&&f,bool,uint64_t ts)override{vids++;vbytes+=f.size();vlat+=(int64_t)(nowUs()-ts);}};
template<class F>bool wait(F f,int ms=3000){for(int i=0;i<ms;i++){if(f())return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}return f();}
static void hex(const char*s,uint8_t*o){for(;*s;s+=2){unsigned v;sscanf(s,"%2x",&v);*o++=(uint8_t)v;}}
int main(){
  using namespace crypto;
  {uint8_t o[32],e[32];Sha256 s;s.add("abc",3);s.done(o);hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",e);CHECK(!memcmp(o,e,32),"SHA-256 vector");
   uint8_t k[32],n[12],ad[12],tag[16],et[16],ec[16];hex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f",k);hex("070000004041424344454647",n);hex("50515253c0c1c2c3c4c5c6c7",ad);
   char t[]="Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";size_t L=strlen(t);
   seal(k,n,ad,12,(uint8_t*)t,L,tag);hex("1ae10b594f09e26a7e902ecbd0600691",et);hex("d31a8d34648e60db7b86afbc53ef7ec2",ec);CHECK(!memcmp(tag,et,16)&&!memcmp(t,ec,16),"ChaCha20-Poly1305 RFC 8439 vector");
   t[5]^=1;CHECK(!crypto::open(k,n,ad,12,(uint8_t*)t,L,tag),"tampered packet rejected");
   std::vector<uint8_t>b(1400);uint64_t s0=nowUs();for(int i=0;i<100000;i++)seal(k,n,ad,9,b.data(),1400,tag);double us=nowUs()-s0;printf("     encryption speed %.0f MB/s\n",140e6/us);}
  Fake a,b;Config ca,cb;ca.loopbackOnly=cb.loopbackOnly=true;ca.name="A";cb.name="B";for(int i=0;i<32;i++)ca.key[i]=cb.key[i]=i*7+1;
  ca.port=cb.peerPort=47911;ca.peerPort=cb.port=47912;cb.peerSide=LEFT;b.d={{0,0,2560,1440}};
  Node A(a,ca);auto B=std::make_unique<Node>(b,cb);uint64_t t0=nowUs();CHECK(A.start()&&B->start(),"start");
  CHECK(wait([&]{return A.connected()&&B->connected();}),"found each other and connected in %.0f ms",(nowUs()-t0)/1e3);
  {Fake z;Config cz=cb;cz.port=47913;cz.key[0]^=1;Node Z(z,cz);Z.start();std::this_thread::sleep_for(std::chrono::milliseconds(900));CHECK(!Z.connected()&&A.connected(),"wrong key cannot connect");}
  {auto c=std::make_shared<Clip>();c->text=std::string(100000,'x')+"مرحبا";wait([&]{return A.peerVersion()&&B->peerVersion();});b.dir="/nonexistent";uint64_t t=nowUs();A.localClip(c);CHECK(wait([&]{return b.clips==1;})&&b.got.text==c->text,"copied text arrives at once (%.1f ms)",(nowUs()-t)/1e3);}
  A.localMove(1000,500,5,0);CHECK(!a.cap,"middle of the screen stays local");
  A.localButton(0,true);A.localMove(1919,540,5,0);CHECK(!a.cap,"dragging does not cross");A.localButton(0,false);
  CHECK(A.localMove(1919,540,5,0)&&a.cap,"crosses at the right edge");
  CHECK(wait([&]{return b.moves>0;})&&b.x<5&&fabs(b.y-720)<3,"enters the peer at its left edge (%.0f,%.0f)",b.x,b.y);
  std::vector<double>lat;for(int i=0;i<2000;i++){int m=b.moves;uint64_t s=nowUs();A.localMove(0,0,i%2?1:2,0);while(b.moves==m&&nowUs()-s<100000){}lat.push_back((double)(b.lastMove-s));std::this_thread::sleep_for(std::chrono::microseconds(500));}
  std::sort(lat.begin(),lat.end());printf("     mouse delivery: median %.0f us, 99%% %.0f us, worst %.0f us\n",lat[1000],lat[1980],lat[1999]);CHECK(lat[1980]<2000,"99%% of moves under 2 ms");
  CHECK(fabs(b.x-3001)<3||b.x==2559,"no motion lost (x=%.0f)",b.x);
  CHECK(!A.localKey(0x04,false,false),"key-up of a locally pressed key stays local");
  A.localKey(0xE1,true,false);for(int i=0;i<500;i++){A.localKey(4+i%26,true,false);A.localKey(4+i%26,false,false);}
  CHECK(wait([&]{std::lock_guard<std::mutex>g(b.m);return b.keys.size()==1001;}),"1001 key events all arrive");
  {bool o=true;for(int i=0;i<500;i++)o&=b.keys[1+2*i]==std::make_pair(4+i%26,true)&&b.keys[2+2*i]==std::make_pair(4+i%26,false);CHECK(o,"keys in order");}
  A.localMove(0,0,-4000,0);CHECK(wait([&]{return !a.cap;}),"comes back through the left edge");CHECK(a.wx>1900&&fabs(a.wy-540)<4,"cursor returns to the same height (%.0f,%.0f)",a.wx,a.wy);
  CHECK(wait([&]{std::lock_guard<std::mutex>g(b.m);return b.keys.back()==std::make_pair(0xE1,false);}),"held Shift released on leaving");
  A.localKey(0xE1,false,false);
  A.localMove(1919,100,5,0);wait([&]{return B->controlled();});A.localKey(0xE0,true,false);A.localKey(0xE2,true,false);A.localKey(0x1B,true,false);CHECK(!a.cap&&wait([&]{return !B->controlled();}),"Ctrl+Alt+X returns control at once");
  A.localKey(0xE0,false,false);A.localKey(0xE2,false,false);
  A.openViewer(1920,1080,60);CHECK(wait([&]{return (bool)b.stream;}),"remote desktop starts");
  std::vector<uint8_t>f(300000);uint64_t s=nowUs(),snd=0;for(int i=0;i<120;i++){uint64_t q0=nowUs();B->sendVideo(f.data(),i%60?100000:300000,i%60==0,nowUs());snd+=nowUs()-q0;std::this_thread::sleep_for(std::chrono::milliseconds(8));}printf("     send call %.2f ms avg, rtt %u us\n",snd/120e3,A.rttUs());
  wait([&]{return a.vids==120;},500);CHECK(a.vids>=118,"%d of 120 video frames, %.2f ms average delivery, %.0f Mbit/s, lost %llu",(int)a.vids,a.vlat/1e3/std::max(1,(int)a.vids),a.vbytes*8./(nowUs()-s),(unsigned long long)A.framesLost);
  A.viewerMove(.5,.5);CHECK(wait([&]{return fabs(b.x-1279)<2;}),"viewer pointer maps to the middle");A.viewerButton(0,true);wait([&]{return b.btn==1;});A.closeViewer();CHECK(wait([&]{return !b.stream&&b.btn==0;}),"closing stops the stream and releases the button");
  A.localMove(1919,540,5,0);CHECK(a.cap,"captured again");t0=nowUs();B.reset();CHECK(wait([&]{return !a.cap&&!A.connected();},4000),"cable pulled: local mouse back after %.1f s",(nowUs()-t0)/1e6);
  t0=nowUs();B=std::make_unique<Node>(b,cb);B->start();CHECK(wait([&]{return A.connected()&&B->connected();},6000),"reconnects by itself in %.0f ms",(nowUs()-t0)/1e3);
  A.openViewer(1920,1080,60);wait([&]{return (bool)b.stream;});B->endHosting();CHECK(wait([&]{return a.toggles==1&&!b.stream;}),"the viewed computer can end the viewing");A.closeViewer();
  A.openViewer(1920,1080,60);wait([&]{return (bool)b.stream;});A.localKey(0xE0,true,false);A.localKey(0xE2,true,false);A.localKey(0x1B,true,false);A.localKey(0x1B,false,false);A.localKey(0xE0,false,false);A.localKey(0xE2,false,false);CHECK(a.toggles==2,"Ctrl+Alt+X closes the viewer");A.closeViewer();wait([&]{return !b.stream;});
  CHECK(A.peerVersion()==APP_VERSION,"version is exchanged");
  A.openViewer(1920,1080,60);wait([&]{return (bool)b.stream;});B.reset();b.stream=false;wait([&]{return !A.connected();},4000);B=std::make_unique<Node>(b,cb);B->start();CHECK(wait([&]{return (bool)b.stream;},6000),"open remote desktop resumes after a reconnect");
  B.reset();A.stop();printf("%s\n",bad?"FAILED":"ALL PASSED");return bad;}
