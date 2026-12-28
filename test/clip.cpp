// Shared clipboard over loopback: text, pictures, files, folders, lost packets, broken links, and mouse delay meanwhile.
#include "../core/node.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
void logf(const char*f,...){va_list a;va_start(a,f);printf("   log: ");vprintf(f,a);puts("");va_end(a);}
static int bad=0;
#define CHECK(c,...) do{bool ok_=(c);printf("%s ",ok_?"ok  ":"FAIL");printf(__VA_ARGS__);puts("");if(!ok_)bad++;}while(0)
struct Fake:Platform{std::mutex m;Clip got;std::string dir;std::atomic<int>clips{0},moves{0},vids{0};std::atomic<uint64_t>lastMove{0};std::vector<DRect>displays()override{return{{0,0,1920,1080}};}
  void moveTo(double,double,double,double)override{lastMove=nowUs();moves++;}void button(int,bool)override{}void wheel(int,int)override{}void key(int,bool,bool)override{}void setCaptured(bool)override{}void warp(double,double)override{}
  void onVideo(std::vector<uint8_t>&&,bool,uint64_t)override{vids++;}
  std::string clipDir()override{return dir;}void setClip(Clip&&c)override{{std::lock_guard<std::mutex>g(m);got=std::move(c);}clips++;}};
template<class F>bool wait(F f,int ms=5000){for(int i=0;i<ms;i++){if(f())return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}return f();}
static std::string T;static int sh(const std::string&s){return system(("cd '"+T+"' && "+s).c_str());}
int main(int argc,char**argv){srand(1);bool small=argc>1;if(small)ClipLink::BIG=22000000; // small: for the sanitizers
  setvbuf(stdout,nullptr,_IONBF,0);
  {std::string h="<b>مرحبا</b> hi",w=htmlToWindows(h);CHECK(htmlFromWindows(w)=="<meta charset=\"utf-8\">"+h,"HTML survives the Windows layout");CHECK(w.substr((size_t)atol(w.c_str()+w.find("StartHTML:")+10),6)=="<html>","HTML offsets are right");CHECK(htmlFromWindows("StartFragment:5 EndFragment:999999").empty(),"broken HTML refused");
   CHECK(safeName("a/../b").empty()&&safeName("/etc/x").empty()&&safeName("..").empty()&&safeName("a//b").empty()&&safeName("مجلد/ملف.txt")=="مجلد/ملف.txt","dangerous paths refused");
   uint8_t d[60]={40};d[14]=24;CHECK(dibPixelOffset(d,60)==40,"DIB 24-bit");d[14]=32;d[16]=3;CHECK(dibPixelOffset(d,60)==52,"DIB with masks");d[14]=8;CHECK(!dibPixelOffset(d,60),"short DIB refused");}
  char tb[]="/tmp/hclipXXXXXX";T=mkdtemp(tb);sh("mkdir src in; cd src; mkdir -p 'My Folder/sub/empty' 'مجلد'; echo hello > 'My Folder/a b.txt'; echo x > 'مجلد/ملف.txt'; : > 'My Folder/sub/zero'; ln -s .. 'My Folder/loop'; head -c 3000001 /dev/urandom > 'My Folder/sub/r.bin'; for i in $(seq 1 500); do echo $i > \"My Folder/sub/$i.txt\"; done; head -c "+std::string(small?"8000000":"40000000")+" /dev/urandom > one.bin; mkdir other; cp one.bin other/one.bin; echo cafe > $(printf 'cafe\\xcc\\x81.txt'); touch -t 202001020304 one.bin");
  Fake a,b;Config ca,cb;ca.loopbackOnly=cb.loopbackOnly=true;for(int i=0;i<32;i++)ca.key[i]=cb.key[i]=i*5+3;int P=48000+getpid()%800*2;ca.port=cb.peerPort=P;ca.peerPort=cb.port=P+1;cb.peerSide=LEFT;b.dir=T+"/in/x/clips";a.dir=T+"/back";
  Node A(a,ca);auto B=std::make_unique<Node>(b,cb);A.start();
  auto files=[&](std::vector<std::string>v){auto c=std::make_shared<Clip>();for(auto&s:v)c->files.push_back(T+"/src/"+s);return c;};auto text=[](std::string s){auto c=std::make_shared<Clip>();c->text=s;return c;};
  A.localClip(text("old"));B->start();wait([&]{return A.peerVersion()&&B->peerVersion();});usleep(300000);CHECK(b.clips==0,"what was copied before connecting stays here");
  {auto c=text("hello مرحبا");c->html="<b>hello</b>";c->rtf="{\\rtf1 hello}";c->png=std::string(3000000,'p');A.localClip(c);CHECK(wait([&]{return b.clips==1;})&&b.got==*c,"text, HTML, RTF and a picture");}
  {B->localClip(text("back"));CHECK(wait([&]{return a.clips==1;})&&a.got.text=="back","and the other direction");}
  int n=b.clips;A.localClip(files({"My Folder","مجلد","one.bin","other/one.bin","cafe\xcc\x81.txt"}));CHECK(wait([&]{return b.clips==n+1;},25000)&&b.got.files.size()==5,"files and folders arrive");
  auto same=[&]{std::string d=b.got.files[0].substr(0,b.got.files[0].rfind('/'));return !sh("rm -f 'src/My Folder/loop'; diff -r 'src/My Folder' '"+d+"/My Folder' && diff -r src/مجلد '"+d+"/مجلد' && cmp src/one.bin '"+d+"/one.bin'");};CHECK(same(),"contents are identical");
  CHECK(b.got.files[3].substr(b.got.files[3].rfind('/')+1)=="one 2.bin","two files with the same name both survive");{struct stat s,t;stat((T+"/src/one.bin").c_str(),&s);stat(b.got.files[2].c_str(),&t);CHECK(s.st_mtime==t.st_mtime,"file date kept");}
  for(int L:{2,10}){A.testLoss=B->testLoss=L;n=b.clips;uint64_t t=nowUs(),r=A.clipResent();A.localClip(files({"My Folder","مجلد","one.bin"}));bool ok=wait([&]{return b.clips==n+1;},50000);double s=(nowUs()-t)/1e6;CHECK(ok&&same(),"%d%% of packets lost: still identical, %.0f MB/s, %llu resent",L,(small?11:43)/s,(unsigned long long)(A.clipResent()-r));}A.testLoss=B->testLoss=0;
  {n=b.clips;A.localClip(files({"one.bin"}));usleep(150000);A.localClip(text("newer"));CHECK(wait([&]{return b.clips==n+1;})&&b.got.text=="newer","a newer copy replaces one on the way");}
  {n=b.clips;int k=a.clips;A.localClip(files({"one.bin"}));usleep(150000);B->localClip(text("mine"));CHECK(wait([&]{return a.clips==k+1;})&&a.got.text=="mine","copying on the receiving side wins");usleep(700000);CHECK(b.clips==n,"and the cancelled files do not replace it");}
  {n=b.clips;A.localClip(files({"one.bin"}));usleep(200000);B.reset();b.dir=T+"/in/x/clips";wait([&]{return !A.connected();});B=std::make_unique<Node>(b,cb);B->start();CHECK(wait([&]{return b.clips==n+1;},12000)&&b.got.files.size()==1,"cable pulled halfway: starts again by itself");}
  sh("mkdir src/big; for i in 1 2 3; do cp src/one.bin src/big/$i; done");
  {n=b.clips;A.localClip(files({"big"}));usleep(1200000);CHECK(b.clips==n&&A.clipStatus().what==0,"over 100 MB waits");A.localMove(1919,500,5,0);bool rec=false;std::vector<double>lat;int stuck=0;
   while(b.clips==n&&stuck<200){rec|=B->clipStatus().what==ClipStatus::RECEIVING;int m=b.moves;uint64_t s=nowUs();A.localMove(0,0,1,0);while(b.moves==m&&nowUs()-s<100000){}if(b.moves==m)stuck++;lat.push_back((double)(nowUs()-s));usleep(700);}
   std::sort(lat.begin(),lat.end());CHECK(b.clips==n+1&&rec,"and goes when the pointer crosses, with progress");CHECK(lat[lat.size()*99/100]<5000,"mouse during the transfer: median %.0f us, 99%% %.0f us, %zu moves",lat[lat.size()/2],lat[lat.size()*99/100],lat.size());A.returnControl();}
  {A.localClip(files({"nothing-here"}));usleep(300000);CHECK(b.clips==n+1,"a missing file sends nothing");}
  {b.dir="";n=b.clips;A.localClip(text("secret"));usleep(400000);CHECK(b.clips==n,"a computer without a clipboard folder takes nothing");}
  CHECK(!sh("test $(ls in/x/clips | wc -l) -le 3"),"old received copies are cleaned up");CHECK(!sh("test -d src/big && test -f src/one.bin"),"originals untouched");
  B.reset();A.stop();removeTree(T);CHECK(access(T.c_str(),F_OK),"tree removal works");printf("%s\n",bad?"FAILED":"ALL PASSED");return bad;}
