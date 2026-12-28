// DeskLink core: finds the peer, keeps an encrypted UDP session, and decides which machine owns the input.
#pragma once
#include "crypto.h"
#include "clip.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
#else
#include <netinet/in.h>
typedef int sock_t;
#endif

enum Edge:uint8_t{RIGHT=0,LEFT=1,TOP=2,BOTTOM=3};
inline Edge opposite(Edge e){return Edge(e^1);}
struct DRect{double x,y,w,h;};

enum EvType:uint8_t{EV_ENTER=1,EV_LEAVE,EV_MOVE,EV_MOVEABS,EV_BTN,EV_WHEEL,EV_KEY,EV_RELEASE,EV_SETPOS,EV_STREAM,EV_IDR,EV_CLIP,EV_LOG,EV_ENDVIEW,EV_VERSION,EV_NET};
#pragma pack(push,1)
struct Ev{uint8_t type,flags;uint16_t code;int32_t x,y;};
#pragma pack(pop)
static_assert(sizeof(Ev)==12,"wire size");
enum{DOWN=1,REPEAT=2};              // EV_KEY / EV_BTN flags
enum{BTN_L=0,BTN_R=1,BTN_M=2,BTN_4=3,BTN_5=4};

static const int APP_VERSION=16;      // 16 = 1.6, shown on both computers
enum{NET_OFF=0,NET_ON=1,NET_OK=2,NET_FAILED=3,NET_RENEW=4}; // EV_NET: internet over the cable
uint64_t nowUs();
void logf(const char*fmt,...);      // implemented by each app

// What the core needs from the operating system.
struct Platform{
  virtual ~Platform(){}
  virtual std::vector<DRect> displays()=0;          // first one is the primary
  virtual double deltaScale(){return 1;}           // physical pixels per "normal" pixel
  virtual void moveTo(double x,double y,double dx,double dy)=0;  // injected cursor move
  virtual void button(int b,bool down)=0;
  virtual void wheel(int x,int y)=0;               // 1/120 notch; +y is up, +x is right
  virtual void key(int hid,bool down,bool repeat)=0;
  virtual void setCaptured(bool on)=0;             // hide and freeze the local cursor
  virtual void warp(double x,double y)=0;          // put the local cursor here
  virtual std::string clipDir(){return "";}        // where received files go; empty = no shared clipboard here
  virtual void setClip(Clip&&){}                   // comes from its own thread
  virtual void startStream(int maxW,int maxH,int fps){}
  virtual void stopStream(){}
  virtual void requestKeyframe(){}
  virtual void onVideo(std::vector<uint8_t>&&frame,bool key,uint64_t captureUs){} // time on OUR clock
  virtual void onAudio(const uint8_t*pcm,size_t n){}  // s16le stereo 48 kHz
  virtual void toggleViewer(){}
  virtual void internet(int what){}                // NET_*
  virtual void stateChanged(){}                    // connection or settings changed
};

struct Config{
  uint8_t key[32]={0};
  Edge peerSide=RIGHT;              // where the other computer sits
  bool swapMods=true;               // Cmd<->Ctrl between Mac and Windows
  bool edgeSwitch=true;
  uint16_t port=47800,peerPort=47800;
  bool loopbackOnly=false;          // tests
  std::string name;
  std::string onlyIface;            // tests: use just this network port
};

class Node{
public:
  Node(Platform&p,Config c);~Node();
  bool start();void stop();

  // Local hardware input. true = it belongs to the peer, swallow it.
  bool localMove(double x,double y,double dx,double dy);
  bool localButton(int b,bool down);
  bool localWheel(int x,int y);
  bool localKey(int hid,bool down,bool repeat);

  // Remote desktop viewer.
  void openViewer(int maxW,int maxH,int fps);void closeViewer();void setViewerFocus(bool f);
  void viewerMove(double nx,double ny);void viewerButton(int b,bool down);void viewerWheel(int x,int y);
  void askKeyframe();

  // Remote desktop host.
  void sendVideo(const uint8_t*d,size_t n,bool key,uint64_t captureUs);
  void sendAudio(const uint8_t*pcm,size_t n);

  void localClip(std::shared_ptr<Clip>c); // the user copied something here
  ClipStatus clipStatus(){return clip.status();}
  uint64_t clipResent()const{return clip.resent;}
  void sendLog(const std::string&line); // shows up in the peer's log
  void testHost(){hostStreaming=true;}
  std::atomic<int>testLoss{0};          // tests: percent of clipboard packets to lose
  bool noPacing=false;                  // tests
  std::atomic<uint32_t>keyAsks{0};      // how often the viewer lost a frame
  void endHosting();                    // stop showing this screen on the peer
  void sendNet(int what);
  int peerVersion()const{return peerVer;}
  uint32_t linkIndex(){std::lock_guard<std::recursive_mutex>g(mu);return dest.sin6_scope_id;}
  void setPeerSide(Edge e);
  void setSwapMods(bool b){std::lock_guard<std::recursive_mutex>g(mu);cfg.swapMods=b;}
  void setEdgeSwitch(bool b);
  void returnControl();
  Config config(){std::lock_guard<std::recursive_mutex>g(mu);return cfg;}
  void testOnlyPort(uint32_t index){testPort=index;} // tests: behave as if every other port went down
  bool connected()const{return up;}
  bool wired()const{return onWire;}
  uint32_t linkMbps()const{return mbps;}
  int videoBitrate(double pixels)const{int want=pixels>2560.*1600?100000000:60000000;return onWire?std::min(want,(int)std::min(mbps.load(),1000u)*300000):20000000;} // at most 30% of the cable, so frames never queue
  bool controlling()const{return captured;}
  bool controlled(){std::lock_guard<std::recursive_mutex>g(mu);return beingControlled;}
  bool streaming()const{return hostStreaming;}
  uint32_t rttUs()const{return rtt;}
  std::string peerName(){std::lock_guard<std::recursive_mutex>g(mu);return peer;}
  std::atomic<uint64_t> framesLost{0};
private:
  struct Session{uint8_t tx[32],rx[32];uint64_t peerId=0;std::array<uint8_t,16>peerNonce{};
    uint64_t rxMax=0;std::array<uint64_t,64>seen{};bool proven=false;};
  struct Path{sockaddr_in6 addr;bool wired;uint64_t seen;uint32_t mbps;};
  struct Iface{uint32_t index;bool wired;uint32_t mbps;};
  Platform&pf;Config cfg;std::recursive_mutex mu;
  sock_t fd;std::thread rxT,tickT;std::atomic<bool>run{false},up{false},captured{false},hostStreaming{false},onWire{false};
  std::atomic<uint32_t>testPort{0};std::atomic<int>peerVer{0};std::atomic<uint64_t>txCtr{1};std::atomic<uint32_t>rtt{0},mbps{1000};
  uint64_t myId;std::array<uint8_t,16>myNonce;std::string peer;int peerOs=0;
  std::shared_ptr<Session>ses;std::map<uint32_t,Path>paths;sockaddr_in6 dest{};bool haveDest=false;
  std::vector<Iface>ifaces;uint64_t lastRx=0;int64_t clockOff=0;uint32_t bestRtt=~0u;
  // reliable, ordered input stream
  std::deque<Ev>q;uint32_t qBase=0,rxNext=0;uint64_t lastSend=0;
  // input ownership
  bool beingControlled=false;Edge enterEdge=LEFT;double rx=0,ry=0;
  bool held[256]={0},injKeys[256]={0},injBtns[8]={0},locBtns[8]={0},heldBtns[8]={0};uint8_t mods=0;
  bool viewer=false,viewFocus=false;int vW=0,vH=0,vF=0;std::string clipIn;ClipLink clip;std::shared_ptr<Clip>lastClip;
  // video reassembly
  struct Asm{uint32_t id=0;uint16_t count=0,got=0;bool key=false;uint64_t ts=0;std::vector<uint8_t>d;std::vector<bool>have;size_t last=0;};
  std::map<uint32_t,Asm>asmb;uint32_t nextFrame=0;bool needKey=true;uint64_t lastIdrAsk=0;std::atomic<uint32_t>txFrame{1};
  std::mutex vmu;

  uint64_t paceAt=0,peerInput=0;std::string logIn;std::map<uint32_t,sockaddr_in6>known;
  void rxLoop();void tickLoop();void scanIfaces();void beacon();void onBeacon(const uint8_t*,size_t,const sockaddr_in6&);
  void onData(uint8_t*,size_t,const sockaddr_in6&);void onEvent(const Ev&);void onVideoPkt(const uint8_t*,size_t);
  bool sendData(uint8_t kind,const void*h,size_t hn,const void*d=nullptr,size_t n=0);
  void push(const Ev&);void flush();void pickPath();void newNonce();void drop(const char*why);
  void releaseInjected();void releaseHeld();void uncapture(double norm);void sendClipboard();
  int mapMod(int hid);bool inside(const std::vector<DRect>&,double x,double y);
  void edgePoint(Edge e,double norm,double&x,double&y);double normAt(Edge e,double x,double y);
};
void randomBytes(void*p,size_t n);
