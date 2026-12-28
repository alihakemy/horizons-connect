// Shared clipboard: sends copied text, formatted text, pictures, files and folders to the other computer.
// It has its own reliable, paced packet stream, so a big file never holds up the mouse, keyboard or picture.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct Clip{std::string text,html,rtf,png;std::vector<std::string>files; // everything UTF-8; files are full paths on this computer
  bool empty()const{return text.empty()&&html.empty()&&rtf.empty()&&png.empty()&&files.empty();}
  bool operator==(const Clip&o)const{return text==o.text&&html==o.html&&rtf==o.rtf&&png==o.png&&files==o.files;}};
struct ClipStatus{enum{IDLE,SENDING,RECEIVING};int what=IDLE;uint64_t done=0,total=0;uint32_t files=0;};

class ClipLink{
public:
  struct Io{
    std::function<void(bool ack,const void*h,size_t hn,const void*d,size_t n)>send; // one encrypted packet, may get lost
    std::function<double()>mbit;                 // how fast it may send now
    std::function<uint32_t()>rtt;
    std::function<std::string()>dir;             // folder for received files; empty = this computer takes no clipboard
    std::function<void(Clip&&)>deliver;          // a whole clipboard has arrived
    std::function<void()>changed;};
  inline static uint64_t BIG=100u<<20;          // bigger copies wait until the user goes to the other computer
  void start(Io);void stop();
  void offer(std::shared_ptr<Clip>c);            // the user copied something here
  void go();                                     // the user is moving to the other computer
  std::atomic<bool>live{false};                  // a remote screen is open, so big copies go at once
  void linkUp();void linkDown();
  void onData(const uint8_t*,size_t);void onAck(const uint8_t*,size_t);void tick();
  ClipStatus status();
  std::atomic<uint64_t>resent{0};
private:
  struct Item{std::string path,name;bool dir;uint64_t size;int64_t mtime;};
  struct Out{std::shared_ptr<Clip>c;bool old=false,big=false,go=false,sent=false,walked=false;std::vector<Item>items;uint64_t total=0;uint32_t files=0,skipped=0;};
  struct Slot{std::vector<uint8_t>d;uint64_t at=0;bool ok=false;};
  Io io;std::mutex m;std::condition_variable tcv,rcv;std::thread tt,rt;bool quit=true,up=false; // never call io while holding m
  // sending
  std::shared_ptr<Out>out;uint32_t txId=0,base=0,nxt=0,hi=0;int refused=0;bool peerRoom=true;std::vector<Slot>win;std::vector<uint8_t>buf;uint64_t paceAt=0,rateAt=0;double rate=0;uint32_t nSent=0,nLost=0;
  std::atomic<uint64_t>txDone{0},rxDone{0},rxTotal{0};std::atomic<uint32_t>rxFiles{0};std::atomic<bool>sending{false},receiving{false};
  // receiving
  bool have=false,over=false;int cancel=0;uint32_t rxId=0,next=0,sinceAck=0;uint64_t gen=0;bool ackDue=false;std::vector<std::vector<uint8_t>>ring;std::deque<std::vector<uint8_t>>ready;size_t queued=0;
  std::vector<uint8_t>cur;size_t pos=0;
  void txLoop();void rxLoop();void walk(Out&);void walkInto(Out&,const std::string&path,const std::string&name,int depth);
  bool transmit(const std::shared_ptr<Out>&);bool dead(const std::shared_ptr<Out>&o)const{return quit||!up||out!=o||refused;}
  bool put(const std::shared_ptr<Out>&,const void*,size_t);bool chunk(const std::shared_ptr<Out>&);void xmit(uint32_t seq);void pump(bool wait);
  bool rd(uint64_t g,void*,size_t);bool receive(uint64_t g,Clip&,std::string&dir);void sendAck();
};

// Helpers, shared with the tests.
std::string safeName(const std::string&rel);                 // makes a received path harmless; empty = refuse
std::string htmlToWindows(const std::string&html);           // the "HTML Format" clipboard layout
std::string htmlFromWindows(const std::string&cf);
size_t dibPixelOffset(const uint8_t*dib,size_t n);           // where the pixels start in a CF_DIB; 0 = invalid
void removeTree(const std::string&path);
