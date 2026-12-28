#include "node.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#include <iphlpapi.h>
#include <bcrypt.h>
#include <mstcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR,12)
#endif
#define closesock closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#include <SystemConfiguration/SystemConfiguration.h>
#define closesock close
#endif
using namespace crypto;
typedef std::lock_guard<std::recursive_mutex> Lock;
enum{PING=1,PONG,INPUT_,ACK,VIDEO,AUDIO,CLIP_DATA,CLIP_ACK};
static const int CLIP_VER=16; // older copies only take short text
static const uint8_t BEACON=0xD1,DATA=0xD2,VERSION=1;
static const size_t MAXPAY=1400,EVMAX=100;
static const uint64_t DEAD_US=2000000,PATH_US=1200000;
#ifdef _WIN32
static const uint8_t OS=2;
#else
static const uint8_t OS=1;
#endif
#pragma pack(push,1)
struct BeaconPkt{uint8_t t,ver,os;uint64_t id;uint8_t nonce[16];char name[32];uint8_t mac[32];};
struct VHdr{uint32_t id;uint16_t idx,count;uint8_t key;uint64_t ts;};
#pragma pack(pop)

uint64_t nowUs(){return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
void randomBytes(void*p,size_t n){
#ifdef _WIN32
  if(BCryptGenRandom(nullptr,(PUCHAR)p,(ULONG)n,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)abort();
#else
  arc4random_buf(p,n);
#endif
}
static void realtime(){
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);
#else
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
#endif
}

Node::Node(Platform&p,Config c):pf(p),cfg(c){
#ifdef _WIN32
  WSADATA w;WSAStartup(MAKEWORD(2,2),&w);fd=INVALID_SOCKET;
#else
  fd=-1;
#endif
  randomBytes(&myId,8);newNonce();}
Node::~Node(){stop();}
void Node::newNonce(){randomBytes(myNonce.data(),16);}

bool Node::start(){
  fd=socket(AF_INET6,SOCK_DGRAM,IPPROTO_UDP);int one=1,big=8<<20;
  setsockopt(fd,IPPROTO_IPV6,IPV6_V6ONLY,(char*)&one,sizeof one);
  for(int b=big;b>=(1<<18);b/=2)if(!setsockopt(fd,SOL_SOCKET,SO_RCVBUF,(char*)&b,sizeof b))break;
  for(int b=big;b>=(1<<18);b/=2)if(!setsockopt(fd,SOL_SOCKET,SO_SNDBUF,(char*)&b,sizeof b))break;
  setsockopt(fd,IPPROTO_IPV6,IPV6_MULTICAST_LOOP,(char*)&one,sizeof one);
  sockaddr_in6 a{};a.sin6_family=AF_INET6;a.sin6_port=htons(cfg.port);a.sin6_addr=in6addr_any;
  if(bind(fd,(sockaddr*)&a,sizeof a)){logf("cannot open UDP port %d",cfg.port);closesock(fd);
#ifdef _WIN32
    fd=INVALID_SOCKET;
#else
    fd=-1;
#endif
    return false;}
#ifdef _WIN32
  DWORD tv=200,r;BOOL off=FALSE;WSAIoctl(fd,SIO_UDP_CONNRESET,&off,sizeof off,nullptr,0,&r,nullptr,nullptr);
#else
  timeval tv{0,200000};int st=NET_SERVICE_TYPE_RV;setsockopt(fd,SOL_SOCKET,SO_NET_SERVICE_TYPE,&st,sizeof st);
#endif
  setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,(char*)&tv,sizeof tv);
  ClipLink::Io io;io.send=[this](bool ack,const void*h,size_t hn,const void*d,size_t n){if(testLoss&&rand()%100<testLoss)return;sendData(ack?CLIP_ACK:CLIP_DATA,h,hn,d,n);};io.rtt=[this]{return rtt.load();};io.dir=[this]{return pf.clipDir();};io.deliver=[this](Clip&&c){pf.setClip(std::move(c));};io.changed=[this]{pf.stateChanged();};
  io.mbit=[this]{return onWire?std::min(mbps.load(),1000u)*(clip.live?.5:.8):clip.live?60.:200.;}; // leave room for the picture
  clip.start(io);
  run=true;rxT=std::thread([this]{rxLoop();});tickT=std::thread([this]{tickLoop();});return true;}
void Node::stop(){if(!run.exchange(false))return;tickT.join();rxT.join();{Lock g(mu);drop("stopped");}clip.stop();closesock(fd);}

static in6_addr group(){in6_addr g;inet_pton(AF_INET6,"ff02::d:e54",&g);return g;}
void Node::scanIfaces(){
  std::vector<Iface>v;
#ifdef _WIN32
  ULONG n=64*1024;std::vector<uint8_t>b(n);auto*a=(IP_ADAPTER_ADDRESSES*)b.data();
  ULONG r=GetAdaptersAddresses(AF_INET6,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_DNS_SERVER,nullptr,a,&n);
  if(r==ERROR_BUFFER_OVERFLOW){b.resize(n);a=(IP_ADAPTER_ADDRESSES*)b.data();r=GetAdaptersAddresses(AF_INET6,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_DNS_SERVER,nullptr,a,&n);}
  if(r==NO_ERROR)for(;a;a=a->Next)if(a->OperStatus==IfOperStatusUp&&a->Ipv6IfIndex&&(a->IfType==IF_TYPE_ETHERNET_CSMACD||a->IfType==IF_TYPE_IEEE80211))
    v.push_back({(uint32_t)a->Ipv6IfIndex,a->IfType!=IF_TYPE_IEEE80211,a->TransmitLinkSpeed==~0ull||!a->TransmitLinkSpeed?1000u:(uint32_t)std::max<uint64_t>(10,a->TransmitLinkSpeed/1000000)});
#else
  static std::map<std::string,bool>wifi;static uint64_t last=0;static std::mutex sm;std::lock_guard<std::mutex>sg(sm);
  if(!last||nowUs()-last>10000000){last=nowUs();wifi.clear();
    if(CFArrayRef all=SCNetworkInterfaceCopyAll()){for(CFIndex i=0;i<CFArrayGetCount(all);i++){
      auto f=(SCNetworkInterfaceRef)CFArrayGetValueAtIndex(all,i);CFStringRef nm=SCNetworkInterfaceGetBSDName(f),ty=SCNetworkInterfaceGetInterfaceType(f);char s[64];
      if(nm&&ty&&CFStringGetCString(nm,s,64,kCFStringEncodingUTF8))wifi[s]=CFEqual(ty,kSCNetworkInterfaceTypeIEEE80211);}CFRelease(all);}}
  ifaddrs*l=nullptr;if(!getifaddrs(&l)){std::map<std::string,uint32_t>sp;for(auto*i=l;i;i=i->ifa_next)if(i->ifa_addr&&i->ifa_addr->sa_family==AF_LINK&&i->ifa_data)sp[i->ifa_name]=((if_data*)i->ifa_data)->ifi_baudrate/1000000;
    for(auto*i=l;i;i=i->ifa_next){
    if(!i->ifa_addr||i->ifa_addr->sa_family!=AF_INET6||!(i->ifa_flags&IFF_RUNNING)||!(i->ifa_flags&IFF_MULTICAST))continue;
    std::string s=i->ifa_name;bool lo=i->ifa_flags&IFF_LOOPBACK;
    if((!cfg.onlyIface.empty()&&s!=cfg.onlyIface)||lo!=cfg.loopbackOnly||(!lo&&!wifi.count(s)&&s.rfind("bridge",0)!=0))continue;
    if(!IN6_IS_ADDR_LINKLOCAL(&((sockaddr_in6*)i->ifa_addr)->sin6_addr))continue;
    uint32_t ix=if_nametoindex(i->ifa_name);bool dup=false;for(auto&e:v)dup|=e.index==ix;
    if(!dup)v.push_back({ix,!wifi[s],sp[s]>=10?sp[s]:1000u});}freeifaddrs(l);}
#endif
  for(auto&i:v){ipv6_mreq m{};m.ipv6mr_multiaddr=group();m.ipv6mr_interface=i.index;setsockopt(fd,IPPROTO_IPV6,IPV6_JOIN_GROUP,(char*)&m,sizeof m);} // repeat joins fail harmlessly
  Lock g(mu);ifaces=v;}

void Node::beacon(){
  BeaconPkt b{};b.t=BEACON;b.ver=VERSION;b.os=OS;std::vector<Iface>v;std::map<uint32_t,sockaddr_in6>kn;
  {Lock g(mu);b.id=myId;memcpy(b.nonce,myNonce.data(),16);strncpy(b.name,cfg.name.c_str(),31);v=ifaces;kn=known;}
  hmac(cfg.key,&b,offsetof(BeaconPkt,mac),b.mac);
  for(auto&i:v){if(testPort&&i.index!=testPort)continue;sockaddr_in6 a{};a.sin6_family=AF_INET6;a.sin6_port=htons(cfg.peerPort);a.sin6_addr=group();a.sin6_scope_id=i.index;
    sendto(fd,(char*)&b,sizeof b,0,(sockaddr*)&a,sizeof a);
    auto k=kn.find(i.index);if(k!=kn.end())sendto(fd,(char*)&b,sizeof b,0,(sockaddr*)&k->second,sizeof k->second);}} // direct copy: does not depend on multicast

static void derive(const uint8_t psk[32],uint64_t a,const uint8_t*na,uint64_t b,const uint8_t*nb,uint64_t from,uint8_t out[32]){
  uint8_t m[64]="DLK1 session";if(a>b){std::swap(a,b);std::swap(na,nb);}
  memcpy(m+12,&a,8);memcpy(m+20,na,16);memcpy(m+36,&b,8);memcpy(m+44,nb,16);uint8_t k[32];hmac(psk,m,60,k);hmac(k,&from,8,out);}

void Node::onBeacon(const uint8_t*d,size_t n,const sockaddr_in6&from){
  if(n!=sizeof(BeaconPkt))return;BeaconPkt b;memcpy(&b,d,n);if(b.ver!=VERSION||b.id==myId)return;
  uint8_t m[32];hmac(cfg.key,&b,offsetof(BeaconPkt,mac),m);if(!equal(m,b.mac,32))return;
  Lock g(mu);std::array<uint8_t,16>no;memcpy(no.data(),b.nonce,16);
  if(!ses||ses->peerId!=b.id||ses->peerNonce!=no){
    if(up)return; // a live session is only replaced after it times out
    auto s=std::make_shared<Session>();s->peerId=b.id;s->peerNonce=no;
    derive(cfg.key,myId,myNonce.data(),b.id,b.nonce,myId,s->tx);derive(cfg.key,myId,myNonce.data(),b.id,b.nonce,b.id,s->rx);
    ses=s;paths.clear();b.name[31]=0;peer=b.name;peerOs=b.os;}
  bool w=true;uint32_t sp=1000;for(auto&i:ifaces)if(i.index==from.sin6_scope_id){w=i.wired;sp=i.mbps;}
  known[from.sin6_scope_id]=from;paths[from.sin6_scope_id]={from,w,nowUs(),sp};pickPath();
  if(!ses->proven){uint64_t t=nowUs();sendData(PING,&t,8);}}

void Node::pickPath(){ // cable first, Wi-Fi only when there is no cable
  uint64_t t=nowUs();const Path*best=nullptr;
  for(auto&p:paths)if(t-p.second.seen<PATH_US&&(!best||(p.second.wired&&!best->wired)))best=&p.second;
  if(!best)return;if(haveDest&&onWire!=best->wired&&up)logf("link is now %s",best->wired?"cable":"Wi-Fi");
  bool ch=onWire!=best->wired;dest=best->addr;haveDest=true;onWire=best->wired;mbps=best->mbps;if(ch){bestRtt=~0u;pf.stateChanged();}}

bool Node::sendData(uint8_t kind,const void*h,size_t hn,const void*d,size_t n){
  std::shared_ptr<Session>s;sockaddr_in6 to;{Lock g(mu);if(!ses||!haveDest)return false;s=ses;to=dest;}
  uint8_t p[1500];uint64_t c=txCtr++;p[0]=DATA;memcpy(p+1,&c,8);p[9]=kind;memcpy(p+10,h,hn);if(n)memcpy(p+10+hn,d,n);
  if(testPort&&to.sin6_scope_id!=testPort)return false;
  size_t len=1+hn+n;uint8_t no[12]={0};memcpy(no+4,&c,8);seal(s->tx,no,p,9,p+9,len,p+9+len);
  for(int i=0;i<40;i++){if(sendto(fd,(char*)p,(int)(len+25),0,(sockaddr*)&to,sizeof to)>=0)return true;
#ifndef _WIN32
    if(errno==ENOBUFS){usleep(50);continue;}
#endif
    break;}
  return false;}

void Node::rxLoop(){realtime();uint8_t b[2048];
  while(run){sockaddr_in6 f{};socklen_t fl=sizeof f;auto n=recvfrom(fd,(char*)b,sizeof b,0,(sockaddr*)&f,&fl);
    if(n<=0||(testPort&&f.sin6_scope_id!=testPort))continue;if(b[0]==BEACON)onBeacon(b,n,f);else if(b[0]==DATA&&n>=26)onData(b,n,f);}}

void Node::onData(uint8_t*p,size_t n,const sockaddr_in6&from){
  uint64_t c;memcpy(&c,p+1,8);std::shared_ptr<Session>s;{Lock g(mu);s=ses;}if(!s)return;
  const uint64_t W=64*64;if(c+W<=s->rxMax)return;auto&word=s->seen[(c/64)%64];
  if(c<=s->rxMax&&(word>>(c%64)&1))return; // replay
  uint8_t no[12]={0};memcpy(no+4,&c,8);size_t len=n-25;if(!open(s->rx,no,p,9,p+9,len,p+9+len))return;
  if(c>s->rxMax){uint64_t a=s->rxMax/64+1,e=c/64;if(e-a>=64&&e>=a)s->seen.fill(0);else for(;a<=e;a++)s->seen[a%64]=0;s->rxMax=c;}
  s->seen[(c/64)%64]|=1ull<<(c%64);
  uint64_t t=nowUs();const uint8_t*d=p+10;len--;uint8_t kind=p[9];
  if(kind==VIDEO){{Lock g(mu);lastRx=t;}onVideoPkt(d,len);return;}
  if(kind==CLIP_DATA||kind==CLIP_ACK){{Lock g(mu);if(s!=ses)return;lastRx=t;}if(kind==CLIP_DATA)clip.onData(d,len);else clip.onAck(d,len);return;}
  if(kind==AUDIO){{Lock g(mu);lastRx=t;}pf.onAudio(d,len);return;}
  Lock g(mu);if(s!=ses)return;lastRx=t;
  {auto i=paths.find(from.sin6_scope_id);if(i!=paths.end())i->second.seen=t;} // proven traffic keeps a path alive even if a beacon is lost
  if(!s->proven){s->proven=true;up=true;q.clear();qBase=rxNext=0;needKey=true;bestRtt=~0u;asmb.clear();nextFrame=0;
    logf("connected to %s over %s (%u Mbit/s)",peer.c_str(),onWire?"cable":"Wi-Fi",(unsigned)mbps);if(onWire&&mbps<1000)logf("the cable link is slower than 1000 Mbit/s: use a Cat5e or Cat6 cable for the best picture");
    uint64_t x=t;sendData(PING,&x,8);push({EV_VERSION,0,(uint16_t)APP_VERSION,0,0});if(OS==1)push({EV_SETPOS,(uint8_t)opposite(cfg.peerSide),0,0,0});
    if(viewer)push({EV_STREAM,1,(uint16_t)vF,vW,vH}); // an open viewer resumes by itself
    pf.stateChanged();}
  if(kind==PING&&len>=8){uint8_t r[16];memcpy(r,d,8);memcpy(r+8,&t,8);sendData(PONG,r,16);}
  else if(kind==PONG&&len>=16){uint64_t a,b;memcpy(&a,d,8);memcpy(&b,d+8,8);uint32_t r=(uint32_t)(t-a);rtt=rtt?(rtt*7+r)/8:r;
    if(r<=bestRtt){bestRtt=r;clockOff=(int64_t)b-(int64_t)(a+r/2);}else bestRtt+=bestRtt/64+1;}
  else if(kind==INPUT_&&len>=5){uint32_t base;memcpy(&base,d,4);size_t k=std::min<size_t>(d[4],(len-5)/12);
    if((int32_t)(base-rxNext)<=0)for(size_t i=0;i<k;i++){uint32_t sq=base+(uint32_t)i;if(sq!=rxNext)continue;Ev e;memcpy(&e,d+5+12*i,12);rxNext++;onEvent(e);if(ses!=s)return;}
    sendData(ACK,&rxNext,4);}
  else if(kind==ACK&&len>=4){uint32_t a;memcpy(&a,d,4);bool more=q.size()>EVMAX,moved=false;
    while(!q.empty()&&(int32_t)(a-qBase)>0){q.pop_front();qBase++;moved=true;}
    if(more&&moved&&!q.empty())flush();}}

void Node::push(const Ev&e){if(!up)return;
  if(e.type==EV_MOVE&&q.size()>EVMAX&&q.back().type==EV_MOVE){q.back().x+=e.x;q.back().y+=e.y;return;}
  q.push_back(e);if(q.size()<=EVMAX)flush();}
void Node::flush(){uint8_t b[5+12*EVMAX];size_t k=std::min(q.size(),EVMAX);memcpy(b,&qBase,4);b[4]=(uint8_t)k;
  for(size_t i=0;i<k;i++)memcpy(b+5+12*i,&q[i],12);lastSend=nowUs();sendData(INPUT_,b,5+12*k);}

void Node::tickLoop(){realtime();uint64_t tb=0,ti=0,tp=0;
  while(run){uint64_t t=nowUs();
    if(t-ti>1000000||!ti){ti=t;scanIfaces();}
    if(t-tb>300000||!tb){tb=t;beacon();}
    {Lock g(mu);
      if(up&&nowUs()-lastRx>DEAD_US)drop("no answer");
      if(up){if(t-tp>100000){tp=t;pickPath();sendData(PING,&t,8);}
        if(!q.empty()&&t-lastSend>10000)flush();}clip.live=viewer||hostStreaming;}
    clip.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));}}

void Node::drop(const char*why){
  if(up){logf("disconnected: %s",why);releaseInjected();}
  bool was=up;up=false;clip.linkDown();peerVer=0;beingControlled=false;q.clear();for(auto&h:held)h=false;
  if(captured)uncapture(.5);
  if(hostStreaming.exchange(false))pf.stopStream();
  ses.reset();paths.clear();haveDest=false;rtt=0;newNonce();if(was)pf.stateChanged();}

// ---------- geometry
bool Node::inside(const std::vector<DRect>&v,double x,double y){for(auto&r:v)if(x>=r.x&&x<r.x+r.w&&y>=r.y&&y<r.y+r.h)return true;return false;}
static DRect uni(const std::vector<DRect>&v){double a=1e9,b=1e9,c=-1e9,d=-1e9;for(auto&r:v){a=std::min(a,r.x);b=std::min(b,r.y);c=std::max(c,r.x+r.w);d=std::max(d,r.y+r.h);}return{a,b,c-a,d-b};}
double Node::normAt(Edge e,double x,double y){DRect u=uni(pf.displays());double n=e<=LEFT?(y-u.y)/u.h:(x-u.x)/u.w;return std::min(1.,std::max(0.,n));}
void Node::edgePoint(Edge e,double n,double&x,double&y){
  auto v=pf.displays();DRect u=uni(v);double px=u.x+n*u.w,py=u.y+n*u.h,best=1e18;x=u.x;y=u.y;
  for(auto&r:v){double cx=std::min(std::max(px,r.x),r.x+r.w-1),cy=std::min(std::max(py,r.y),r.y+r.h-1),ex,ey,off,gap;
    if(e<=LEFT){ex=e==RIGHT?r.x+r.w-2:r.x+1;ey=cy;off=std::fabs(cy-py);gap=e==RIGHT?u.x+u.w-(r.x+r.w):r.x-u.x;}
    else{ey=e==BOTTOM?r.y+r.h-2:r.y+1;ex=cx;off=std::fabs(cx-px);gap=e==BOTTOM?u.y+u.h-(r.y+r.h):r.y-u.y;}
    double s=gap+off*4;if(s<best){best=s;x=ex;y=ey;}}}
static bool toward(Edge e,double dx,double dy){return e==RIGHT?dx>0:e==LEFT?dx<0:e==TOP?dy<0:dy>0;}

// ---------- local input
bool Node::localMove(double x,double y,double dx,double dy){
  Lock g(mu);
  if(captured){double k=16/pf.deltaScale();push({EV_MOVE,0,0,(int32_t)std::lround(dx*k),(int32_t)std::lround(dy*k)});return true;}
  if(!up||!cfg.edgeSwitch||(viewer&&viewFocus)||(hostStreaming&&nowUs()-peerInput<1000000)||beingControlled||!toward(cfg.peerSide,dx,dy))return false;
  for(bool b:locBtns)if(b)return false;
  auto v=pf.displays();DRect u=uni(v);x=std::min(std::max(x,u.x),u.x+u.w-1);y=std::min(std::max(y,u.y),u.y+u.h-1);
  Edge e=cfg.peerSide;double nx=x+(e==RIGHT?1:e==LEFT?-1:0),ny=y+(e==BOTTOM?1:e==TOP?-1:0);
  if(inside(v,nx,ny))return false;
  sendClipboard();captured=true;pf.setCaptured(true);
  push({EV_ENTER,(uint8_t)opposite(e),0,(int32_t)(normAt(e,x,y)*65535),0});pf.stateChanged();return true;}
bool Node::localButton(int b,bool down){Lock g(mu);if(b<0||b>7)return false;
  if(captured){heldBtns[b]=down;push({EV_BTN,(uint8_t)(down?DOWN:0),(uint16_t)b,0,0});return true;}
  if(!down&&heldBtns[b]){heldBtns[b]=false;return true;}
  locBtns[b]=down;return false;}
bool Node::localWheel(int x,int y){Lock g(mu);if(!captured)return false;push({EV_WHEEL,0,0,x,y});return true;}
int Node::mapMod(int h){if(!cfg.swapMods||peerOs==OS)return h;switch(h){case 0xE0:return 0xE3;case 0xE3:return 0xE0;case 0xE4:return 0xE7;case 0xE7:return 0xE4;}return h;}
bool Node::localKey(int hid,bool down,bool repeat){
  if(hid<=0||hid>255)return false;Lock g(mu);
  if(hid>=0xE0&&hid<=0xE7){if(down)mods|=1<<(hid-0xE0);else mods&=~(1<<(hid-0xE0));}
  bool hot=(mods&0x11)&&(mods&0x44)&&(hid==0x15||hid==0x1B||hid==0x0F); // Ctrl+Alt+R / X / L
  if(hot&&down){if(!repeat){bool showing=hostStreaming;returnControl();if(hid!=0x0F)endHosting();if((hid==0x15&&!showing)||(hid==0x1B&&viewer))pf.toggleViewer();else if(hid==0x0F)setEdgeSwitch(!cfg.edgeSwitch);}return true;}
  if(!down&&held[hid]){held[hid]=false;push({EV_KEY,0,(uint16_t)mapMod(hid),0,0});return true;}
  if(!down||!(captured||(up&&viewer&&viewFocus)))return false;
  held[hid]=true;push({EV_KEY,(uint8_t)(DOWN|(repeat?REPEAT:0)),(uint16_t)mapMod(hid),0,0});return true;}
void Node::releaseHeld(){for(int i=0;i<256;i++)if(held[i]){held[i]=false;push({EV_KEY,0,(uint16_t)mapMod(i),0,0});}
  for(int i=0;i<8;i++)if(heldBtns[i])push({EV_BTN,0,(uint16_t)i,0,0});}
void Node::uncapture(double norm){captured=false;double x,y;edgePoint(cfg.peerSide,norm,x,y);pf.setCaptured(false);pf.warp(x,y);
  for(auto&h:held)h=false;pf.stateChanged();}
void Node::returnControl(){Lock g(mu);if(captured){releaseHeld();push({EV_RELEASE,0,0,0,0});uncapture(.5);}
  else if(viewer)releaseHeld();}
void Node::setEdgeSwitch(bool b){Lock g(mu);cfg.edgeSwitch=b;if(!b&&captured)returnControl();pf.stateChanged();}
void Node::setPeerSide(Edge e){Lock g(mu);returnControl();cfg.peerSide=e;push({EV_SETPOS,(uint8_t)opposite(e),0,0,0});pf.stateChanged();}
void Node::localClip(std::shared_ptr<Clip>c){clip.offer(c);Lock g(mu);lastClip=c;}
void Node::sendClipboard(){if(!up)return;if(peerVer>=CLIP_VER){lastClip.reset();clip.go();return;}
  if(!lastClip)return;std::string s=lastClip->text;lastClip.reset();if(s.empty()||s.size()>256*1024)return;
  for(size_t i=0;i<s.size();i+=8){size_t k=std::min<size_t>(8,s.size()-i);Ev e{EV_CLIP,(uint8_t)k,(uint16_t)((i==0?1:0)|(i+k==s.size()?2:0)),0,0};memcpy(&e.x,s.data()+i,k);
    q.push_back(e);}if(up)flush();}

// ---------- input from the peer
void Node::releaseInjected(){for(int i=0;i<256;i++)if(injKeys[i]){injKeys[i]=false;pf.key(i,false,false);}
  for(int i=0;i<8;i++)if(injBtns[i]){injBtns[i]=false;pf.button(i,false);}}
void Node::onEvent(const Ev&e){
  bool ok=beingControlled||(hostStreaming&&!captured);if(e.type>=EV_MOVEABS&&e.type<=EV_KEY)peerInput=nowUs();
  switch(e.type){
  case EV_ENTER:if(captured)uncapture(.5);releaseInjected();beingControlled=true;enterEdge=Edge(e.flags&3);edgePoint(enterEdge,e.x/65535.,rx,ry);pf.moveTo(rx,ry,0,0);pf.stateChanged();break;
  case EV_LEAVE:if(captured){uncapture(e.x/65535.);}break;
  case EV_MOVE:if(beingControlled){double k=pf.deltaScale()/16,dx=e.x*k,dy=e.y*k,nx=rx+dx,ny=ry+dy;auto v=pf.displays();
      if(!inside(v,nx,ny)){DRect c=v[0];double bd=1e18;for(auto&r:v){double qx=std::min(std::max(nx,r.x),r.x+r.w-1),qy=std::min(std::max(ny,r.y),r.y+r.h-1),dd=(qx-nx)*(qx-nx)+(qy-ny)*(qy-ny);if(dd<bd){bd=dd;c=r;}}
        double qx=std::min(std::max(nx,c.x),c.x+c.w-1),qy=std::min(std::max(ny,c.y),c.y+c.h-1);
        bool btn=false;for(bool b:injBtns)btn|=b;Edge E=enterEdge;
        bool over=E==RIGHT?nx>qx:E==LEFT?nx<qx:E==TOP?ny<qy:ny>qy;
        if(over&&toward(E,dx,dy)&&!btn){sendClipboard();releaseInjected();beingControlled=false;push({EV_LEAVE,0,0,(int32_t)(normAt(E,qx,qy)*65535),0});pf.stateChanged();break;}
        nx=qx;ny=qy;}
      rx=nx;ry=ny;pf.moveTo(rx,ry,dx,dy);}break;
  case EV_MOVEABS:if(hostStreaming&&!captured){DRect r=pf.displays()[0];double nx=r.x+e.x/65535.*(r.w-1),ny=r.y+e.y/65535.*(r.h-1);double dx=nx-rx,dy=ny-ry;rx=nx;ry=ny;pf.moveTo(nx,ny,dx,dy);}break;
  case EV_BTN:if(ok&&e.code<5&&(injBtns[e.code]||(e.flags&DOWN))){injBtns[e.code]=e.flags&DOWN;pf.button(e.code,e.flags&DOWN);}break;
  case EV_WHEEL:if(ok)pf.wheel(e.x,e.y);break;
  case EV_KEY:if(ok&&e.code<256&&(injKeys[e.code]||(e.flags&DOWN))){injKeys[e.code]=e.flags&DOWN;pf.key(e.code,e.flags&DOWN,e.flags&REPEAT);}break;
  case EV_RELEASE:releaseInjected();if(beingControlled){beingControlled=false;pf.stateChanged();}break;
  case EV_SETPOS:if(cfg.peerSide!=Edge(e.flags&3)){cfg.peerSide=Edge(e.flags&3);pf.stateChanged();}break;
  case EV_STREAM:releaseInjected();if(e.flags&1){if(captured)returnControl();beingControlled=false;hostStreaming=true;pf.startStream(e.x,e.y,std::min<int>(std::max<int>(e.code,30),120));}
    else if(hostStreaming.exchange(false))pf.stopStream();pf.stateChanged();break;
  case EV_IDR:keyAsks++;if(hostStreaming)pf.requestKeyframe();break;
  case EV_CLIP:if(e.code&1)clipIn.clear();if(clipIn.size()<256*1024)clipIn.append((const char*)&e.x,std::min<int>(e.flags,8));if(e.code&2){Clip c;c.text.swap(clipIn);pf.setClip(std::move(c));}break;
  case EV_LOG:if(e.code&1)logIn.clear();if(logIn.size()<600)logIn.append((const char*)&e.x,std::min<int>(e.flags,8));if(e.code&2){for(auto&c:logIn)if((unsigned char)c<32)c=' ';logf("[%s] %s",peer.c_str(),logIn.c_str());logIn.clear();}break;
  case EV_ENDVIEW:if(viewer)pf.toggleViewer();break;
  case EV_VERSION:peerVer=e.code;if(peerVer>=CLIP_VER)clip.linkUp();logf("the other computer runs version %d.%d",e.code/10,e.code%10);pf.stateChanged();break;
  case EV_NET:pf.internet(e.flags);break;}}
void Node::endHosting(){Lock g(mu);if(!hostStreaming.exchange(false))return;pf.stopStream();releaseInjected();push({EV_ENDVIEW,0,0,0,0});pf.stateChanged();}
void Node::sendNet(int w){Lock g(mu);push({EV_NET,(uint8_t)w,0,0,0});}
void Node::sendLog(const std::string&s){Lock g(mu);if(!up||s.empty()||s[0]=='[')return;size_t n=std::min<size_t>(s.size(),500);
  for(size_t i=0;i<n;i+=8){size_t k=std::min<size_t>(8,n-i);Ev e{EV_LOG,(uint8_t)k,(uint16_t)((i==0?1:0)|(i+k==n?2:0)),0,0};memcpy(&e.x,s.data()+i,k);q.push_back(e);}flush();}

// ---------- remote desktop
void Node::openViewer(int w,int h,int fps){Lock g(mu);returnControl();if(!up)return;sendClipboard();viewer=true;vW=w;vH=h;vF=fps;
  {std::lock_guard<std::mutex>v(vmu);needKey=true;asmb.clear();lastIdrAsk=nowUs();}push({EV_STREAM,1,(uint16_t)fps,w,h});}
void Node::closeViewer(){Lock g(mu);if(!viewer)return;releaseHeld();viewer=viewFocus=false;push({EV_STREAM,0,0,0,0});}
void Node::setViewerFocus(bool f){Lock g(mu);if(viewer&&viewFocus&&!f)releaseHeld();viewFocus=f;}
void Node::viewerMove(double x,double y){Lock g(mu);if(viewer&&!beingControlled)push({EV_MOVEABS,0,0,(int32_t)(std::min(1.,std::max(0.,x))*65535),(int32_t)(std::min(1.,std::max(0.,y))*65535)});}
void Node::viewerButton(int b,bool d){Lock g(mu);if(viewer&&!(beingControlled&&d))push({EV_BTN,(uint8_t)(d?DOWN:0),(uint16_t)b,0,0});}
void Node::viewerWheel(int x,int y){Lock g(mu);if(viewer&&!beingControlled)push({EV_WHEEL,0,0,x,y});}
void Node::askKeyframe(){Lock g(mu);if(viewer)push({EV_IDR,0,0,0,0});}

void Node::sendVideo(const uint8_t*d,size_t n,bool key,uint64_t ts){
  if(!n||!hostStreaming)return;const size_t C=MAXPAY-sizeof(VHdr);VHdr h{txFrame++,0,(uint16_t)((n+C-1)/C),(uint8_t)key,ts};
  if((n+C-1)/C>60000)return;
  // Spread the packets just under the link speed. macOS drops packets that queue for over 5 ms, and one lost packet freezes the picture.
  double us=(MAXPAY+90)*8/(std::min(mbps.load(),1000u)*(onWire?.85:.4));double at=(double)std::max(paceAt,nowUs()-1500);
  for(size_t o=0;o<n;o+=C,h.idx++){double t=(double)nowUs();if(at>t+100&&!noPacing)std::this_thread::sleep_for(std::chrono::microseconds((int)(at-t)));else if(at<t-1500)at=t-1500;at+=us;paceAt=(uint64_t)at;sendData(VIDEO,&h,sizeof h,d+o,std::min(C,n-o));}}
void Node::sendAudio(const uint8_t*p,size_t n){if(!hostStreaming)return;for(size_t o=0;o<n;o+=1280)sendData(AUDIO,p+o,std::min<size_t>(1280,n-o));}

void Node::onVideoPkt(const uint8_t*d,size_t n){
  if(n<=sizeof(VHdr))return;VHdr h;memcpy(&h,d,sizeof h);d+=sizeof h;n-=sizeof h;const size_t C=MAXPAY-sizeof(VHdr);
  if(!h.count||h.idx>=h.count||n>C)return;bool ask=false;std::vector<std::pair<std::vector<uint8_t>,std::pair<bool,uint64_t>>>ready;
  {std::lock_guard<std::mutex>g(vmu);
    if(nextFrame&&(int32_t)(h.id-nextFrame)<0)return;
    auto&a=asmb[h.id];if(!a.count){a.id=h.id;a.count=h.count;a.key=h.key;a.ts=h.ts;a.d.resize(h.count*C);a.have.resize(h.count);}
    if(h.count!=a.count||a.have[h.idx])return;a.have[h.idx]=true;a.got++;memcpy(a.d.data()+h.idx*C,d,n);if(h.idx+1==h.count)a.last=h.idx*C+n;
    if(a.got==a.count){
      if(!needKey&&h.id!=nextFrame){ // an earlier frame lost a packet
        framesLost++;if(!a.key)needKey=true;}
      if(needKey&&!a.key){asmb.erase(asmb.begin(),std::next(asmb.find(h.id)));nextFrame=h.id+1;}
      else{a.d.resize(a.last);ready.push_back({std::move(a.d),{a.key,a.ts}});needKey=false;asmb.erase(asmb.begin(),std::next(asmb.find(h.id)));nextFrame=h.id+1;}}
    if(asmb.size()>8){asmb.erase(asmb.begin());framesLost++;needKey=true;}
    if(needKey&&nowUs()-lastIdrAsk>50000){lastIdrAsk=nowUs();ask=true;}}
  if(ask)askKeyframe();
  int64_t off;{Lock g(mu);off=clockOff;}
  for(auto&f:ready)pf.onVideo(std::move(f.first),f.second.first,(uint64_t)((int64_t)f.second.second-off));}
