#include "clip.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#include <CoreFoundation/CoreFoundation.h>
#endif
uint64_t nowUs();void logf(const char*fmt,...);
static const uint32_t W=4096;             // packets in flight
static const size_t C=1360,QUEUE=32<<20;  // bytes per packet; bytes waiting for the disk
static const uint64_t SPARE=500ull<<20;   // always leave this much disk space free
enum{REPLACED=1,NO_SPACE,NOT_HERE,BROKEN};
#pragma pack(push,1)
struct DHdr{uint32_t id,seq;};
struct AHdr{uint32_t id,next;uint8_t room,cancel;};
struct Entry{uint8_t type;uint16_t nlen;uint64_t size;int64_t mtime;}; // H total/count, t h r p formats, d folder, f file, E end
#pragma pack(pop)

// ---------- files, UTF-8 paths on both systems
struct Info{bool ok=false,dir=false,link=false;uint64_t size=0;int64_t mtime=0;};
#ifdef _WIN32
static const char SEP='\\';
static std::string composed(const std::string&s){return s;}
static std::wstring wide(const std::string&s){int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);std::wstring w(n,0);MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),&w[0],n);
  for(auto&c:w)if(c==L'/')c=L'\\';if(w.size()>2&&w[1]==L':')return L"\\\\?\\"+w;if(w.rfind(L"\\\\",0)==0&&w.rfind(L"\\\\?\\",0)!=0)return L"\\\\?\\UNC\\"+w.substr(2);return w;} // \\?\ allows paths over 260 characters
static std::string utf8(const WCHAR*w){int n=WideCharToMultiByte(CP_UTF8,0,w,-1,nullptr,0,nullptr,nullptr);std::string s(n>0?n:1,0);WideCharToMultiByte(CP_UTF8,0,w,-1,&s[0],n,nullptr,nullptr);s.pop_back();return s;}
static int64_t unixTime(FILETIME f){return (int64_t)(((uint64_t)f.dwHighDateTime<<32|f.dwLowDateTime)/10000000)-11644473600ll;}
static Info info(const std::string&p){Info i;WIN32_FILE_ATTRIBUTE_DATA a{};if(!GetFileAttributesExW(wide(p).c_str(),GetFileExInfoStandard,&a))return i;i.ok=true;i.dir=a.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY;
  i.link=i.dir&&(a.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT);
  if(i.link){WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW(wide(p).c_str(),&f);if(h!=INVALID_HANDLE_VALUE){FindClose(h);i.link=f.dwReserved0==IO_REPARSE_TAG_SYMLINK||f.dwReserved0==IO_REPARSE_TAG_MOUNT_POINT;}} // OneDrive folders are reparse points too, but real folders
  i.size=(uint64_t)a.nFileSizeHigh<<32|a.nFileSizeLow;i.mtime=unixTime(a.ftLastWriteTime);return i;}
static std::vector<std::string>list(const std::string&p){std::vector<std::string>v;WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW((wide(p)+L"\\*").c_str(),&f);if(h==INVALID_HANDLE_VALUE)return v;
  do{if(wcscmp(f.cFileName,L".")&&wcscmp(f.cFileName,L".."))v.push_back(utf8(f.cFileName));}while(FindNextFileW(h,&f));FindClose(h);return v;}
static FILE*openFile(const std::string&p,bool write){
  HANDLE h=CreateFileW(wide(p).c_str(),write?GENERIC_WRITE:GENERIC_READ,write?0:FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,write?CREATE_ALWAYS:OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);if(h==INVALID_HANDLE_VALUE)return nullptr;
  int fd=_open_osfhandle((intptr_t)h,write?0:0x0000/*_O_RDONLY*/);if(fd<0){CloseHandle(h);return nullptr;}return _fdopen(fd,write?"wb":"rb");}
static bool makeDir(const std::string&p){return CreateDirectoryW(wide(p).c_str(),nullptr)||GetLastError()==ERROR_ALREADY_EXISTS;}
static void setTime(const std::string&p,int64_t t){HANDLE h=CreateFileW(wide(p).c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);if(h==INVALID_HANDLE_VALUE)return;uint64_t v=(uint64_t)(t+11644473600ll)*10000000;FILETIME f{(DWORD)v,(DWORD)(v>>32)};SetFileTime(h,nullptr,nullptr,&f);CloseHandle(h);}
static uint64_t freeSpace(const std::string&p){ULARGE_INTEGER a{};return GetDiskFreeSpaceExW(wide(p).c_str(),&a,nullptr,nullptr)?a.QuadPart:~0ull;}
static void removeOne(const std::string&p,bool dir){auto w=wide(p);SetFileAttributesW(w.c_str(),FILE_ATTRIBUTE_NORMAL);if(dir)RemoveDirectoryW(w.c_str());else DeleteFileW(w.c_str());}
#else
static const char SEP='/';
static std::string composed(const std::string&s){ // macOS may store é as two characters; Windows expects one
  CFStringRef a=CFStringCreateWithBytes(nullptr,(const UInt8*)s.data(),(CFIndex)s.size(),kCFStringEncodingUTF8,false);if(!a)return s;CFMutableStringRef m=CFStringCreateMutableCopy(nullptr,0,a);CFRelease(a);CFStringNormalize(m,kCFStringNormalizationFormC);
  std::string o((size_t)CFStringGetMaximumSizeForEncoding(CFStringGetLength(m),kCFStringEncodingUTF8)+1,0);bool ok=CFStringGetCString(m,&o[0],(CFIndex)o.size(),kCFStringEncodingUTF8);CFRelease(m);o.resize(strlen(o.c_str()));return ok?o:s;}
static Info info(const std::string&p){Info i;struct stat s;if(lstat(p.c_str(),&s))return i;bool l=S_ISLNK(s.st_mode);if(l&&stat(p.c_str(),&s))return i;i.dir=S_ISDIR(s.st_mode);if(!i.dir&&!S_ISREG(s.st_mode))return i;i.ok=true;i.link=l;i.size=(uint64_t)s.st_size;i.mtime=s.st_mtime;return i;}
static std::vector<std::string>list(const std::string&p){std::vector<std::string>v;if(DIR*d=opendir(p.c_str())){while(auto*e=readdir(d))if(strcmp(e->d_name,".")&&strcmp(e->d_name,".."))v.push_back(e->d_name);closedir(d);}return v;}
static FILE*openFile(const std::string&p,bool w){return fopen(p.c_str(),w?"wb":"rb");}
static bool makeDir(const std::string&p){return !mkdir(p.c_str(),0700)||errno==EEXIST;}
static void setTime(const std::string&p,int64_t t){timeval v[2]={{(time_t)t,0},{(time_t)t,0}};utimes(p.c_str(),v);}
static uint64_t freeSpace(const std::string&p){struct statvfs s;return statvfs(p.c_str(),&s)?~0ull:(uint64_t)s.f_bavail*s.f_frsize;}
static void removeOne(const std::string&p,bool dir){if(dir)rmdir(p.c_str());else unlink(p.c_str());}
#endif
void removeTree(const std::string&p){Info i=info(p);bool folder=i.ok&&i.dir&&!i.link;if(folder)for(auto&n:list(p))removeTree(p+SEP+n);removeOne(p,i.dir&&!(i.link&&SEP=='/'));} // never follows links
static std::string baseName(std::string p){while(p.size()>1&&(p.back()=='/'||p.back()==SEP))p.pop_back();size_t k=p.find_last_of(SEP=='\\'?"\\/":"/");return k==std::string::npos?p:p.substr(k+1);}

std::string safeName(const std::string&rel){std::string o;size_t a=0;
  while(a<=rel.size()){size_t b=rel.find('/',a);if(b==std::string::npos)b=rel.size();std::string s=rel.substr(a,b-a);a=b+1;if(s.empty()||s=="."||s=="..")return "";
#ifdef _WIN32
    for(auto&c:s)if((unsigned char)c<32||strchr("<>:\"\\|?*",c))c='_';while(!s.empty()&&(s.back()=='.'||s.back()==' '))s.back()='_';
    std::string u=s.substr(0,s.find('.'));for(auto&c:u)c=(char)toupper((unsigned char)c);static const std::set<std::string>R={"CON","PRN","AUX","NUL"};if(R.count(u)||(u.size()==4&&(!u.compare(0,3,"COM")||!u.compare(0,3,"LPT"))&&isdigit((unsigned char)u[3])))s="_"+s;
#else
    for(auto&c:s)if(c==0||c==':')c='_';
#endif
    if(!o.empty())o+=SEP;o+=s;}
  return o;}
std::string htmlToWindows(const std::string&h){const char*F="Version:0.9\r\nStartHTML:%010d\r\nEndHTML:%010d\r\nStartFragment:%010d\r\nEndFragment:%010d\r\n";static const std::string A="<html><body>\r\n<!--StartFragment-->",B="<!--EndFragment-->\r\n</body></html>";
  char b[160];int n=snprintf(b,sizeof b,F,0,0,0,0),s=n+(int)A.size(),e=s+(int)h.size();snprintf(b,sizeof b,F,n,e+(int)B.size(),s,e);return b+A+h+B;}
std::string htmlFromWindows(const std::string&c){auto at=[&](const char*k)->long{size_t p=c.find(k);return p==std::string::npos||p>400?-1:atol(c.c_str()+p+strlen(k));};
  long s=at("StartFragment:"),e=at("EndFragment:");if(s<0||e<=s||(size_t)e>c.size())return "";return "<meta charset=\"utf-8\">"+c.substr(s,e-s);}
size_t dibPixelOffset(const uint8_t*d,size_t n){if(n<40)return 0;uint32_t hs,comp,used;uint16_t bpp;memcpy(&hs,d,4);memcpy(&bpp,d+14,2);memcpy(&comp,d+16,4);memcpy(&used,d+32,4);if(hs<40||hs>n||used>256)return 0;
  size_t o=hs;if(hs==40&&comp==3)o+=12;if(hs==40&&comp==6)o+=16;if(bpp<=8)o+=4*(used?used:1u<<bpp);else o+=4*used;return o<n?o:0;}

// ---------- life cycle
void ClipLink::start(Io i){io=i;win.resize(W);ring.resize(W);quit=false;tt=std::thread([this]{txLoop();});rt=std::thread([this]{rxLoop();});}
void ClipLink::stop(){{std::lock_guard<std::mutex>g(m);if(quit)return;quit=true;}tcv.notify_all();rcv.notify_all();tt.join();rt.join();}
void ClipLink::offer(std::shared_ptr<Clip>c){{std::lock_guard<std::mutex>g(m);if(!c||c->empty()||(out&&*out->c==*c&&c->files.empty()))return;
    out=std::make_shared<Out>();out->c=c;out->old=!up; // copied before the connection: only goes along when the user does
    if(have&&!over&&!cancel){cancel=REPLACED;ackDue=true;}}tcv.notify_all();rcv.notify_all();}
void ClipLink::go(){{std::lock_guard<std::mutex>g(m);if(!out||out->sent)return;out->go=true;out->old=false;}tcv.notify_all();}
void ClipLink::linkUp(){{std::lock_guard<std::mutex>g(m);up=true;have=false;gen++;}tcv.notify_all();rcv.notify_all();}
void ClipLink::linkDown(){{std::lock_guard<std::mutex>g(m);up=false;have=false;gen++;if(out&&!sending&&!out->sent)out->old=true;}tcv.notify_all();rcv.notify_all();}
ClipStatus ClipLink::status(){std::lock_guard<std::mutex>g(m);ClipStatus s;if(receiving&&rxTotal){s.what=s.RECEIVING;s.done=rxDone;s.total=rxTotal;s.files=rxFiles;}else if(sending&&out&&out->total){s.what=s.SENDING;s.done=std::min<uint64_t>(txDone,out->total);s.total=out->total;s.files=out->files;}return s;}

// ---------- sending
void ClipLink::walkInto(Out&o,const std::string&p,const std::string&n,int depth){Info i=info(p);if(!i.ok||depth>60||o.items.size()>300000){o.skipped++;return;}
  if(!i.dir){o.items.push_back({p,n,false,i.size,i.mtime});o.total+=i.size;o.files++;return;}
  if(i.link&&depth){o.skipped++;return;} // a link to a folder could loop
  o.items.push_back({p,n,true,0,i.mtime});for(auto&k:list(p))if(k!=".DS_Store")walkInto(o,p+SEP+k,n+"/"+composed(k),depth+1);}
void ClipLink::walk(Out&o){std::set<std::string>used;for(auto&p:o.c->files){std::string b=composed(baseName(p)),n=b;for(int k=2;!used.insert(n).second;k++){size_t d=b.rfind('.');std::string t=" "+std::to_string(k);n=d&&d!=std::string::npos?b.substr(0,d)+t+b.substr(d):b+t;}walkInto(o,p,n,0);}
  o.total+=o.c->text.size()+o.c->html.size()+o.c->rtf.size()+o.c->png.size();o.big=o.total>BIG;}
void ClipLink::txLoop(){std::unique_lock<std::mutex>g(m);
  while(!quit){auto o=out;if(!o||!up||o->sent||o->old||(o->big&&!o->go&&!live)){tcv.wait_for(g,std::chrono::milliseconds(o&&o->big?200:1000));continue;}
    if(!o->walked){g.unlock();Out t;t.c=o->c;walk(t);g.lock();o->items=std::move(t.items);o->total=t.total;o->files=t.files;o->skipped=t.skipped;o->big=t.big;o->walked=true;
      if(o->items.empty()&&!o->c->files.empty()){o->sent=true;logf("clipboard: cannot read the copied files");}
      else if(o->big&&!o->go&&!live)logf("clipboard: %.0f MB copied, sending it when you move to the other computer",o->total/1e6);continue;}
    sending=true;txDone=0;refused=0;txId++;base=nxt=hi=0;peerRoom=true;buf.clear();for(auto&s:win)s=Slot();uint64_t t0=nowUs();g.unlock();io.changed();bool ok=transmit(o);double s=(nowUs()-t0)/1e6;
    if(ok&&o->files)logf("clipboard: sent %u files, %.1f MB in %.1f s (%.0f MB/s)%s",o->files,o->total/1e6,s,o->total/1e6/s,o->skipped?", some could not be read":"");
    g.lock();if(ok)o->sent=true;else if(refused&&out==o){o->sent=true;if(refused==NO_SPACE){g.unlock();logf("clipboard: the other computer does not have enough free disk space for %.0f MB",o->total/1e6);g.lock();}}
    sending=false;g.unlock();io.changed();g.lock();}}
bool ClipLink::transmit(const std::shared_ptr<Out>&o){
  auto entry=[&](char t,const std::string&n,uint64_t size,int64_t tm){Entry e{(uint8_t)t,(uint16_t)n.size(),size,tm};return n.size()<60000&&put(o,&e,sizeof e)&&put(o,n.data(),n.size());};
  auto fmt=[&](char t,const std::string&d){return d.empty()||(entry(t,"",d.size(),0)&&put(o,d.data(),d.size()));};
  const Clip&c=*o->c;if(!entry('H',"",o->total,o->files)||!fmt('t',c.text)||!fmt('h',c.html)||!fmt('r',c.rtf)||!fmt('p',c.png))return false;
  std::vector<uint8_t>b(256<<10);
  for(auto&i:o->items){if(i.dir){if(!entry('d',i.name,0,i.mtime))return false;continue;}
    FILE*f=openFile(i.path,false);if(!f){logf("clipboard: cannot read one of the files");o->skipped++;continue;}
    bool good=entry('f',i.name,i.size,i.mtime);uint8_t whole=1;
    for(uint64_t left=i.size;good&&left;){size_t n=(size_t)std::min<uint64_t>(left,b.size()),r=whole?fread(b.data(),1,n,f):0;if(r<n){whole=0;memset(b.data()+r,0,n-r);}good=put(o,b.data(),n);left-=n;} // the file shrank while it was read: the other side throws it away
    fclose(f);if(!good||!put(o,&whole,1))return false;}
  if(!entry('E',"",o->skipped,0)||(!buf.empty()&&!chunk(o)))return false;
  for(;;){{std::lock_guard<std::mutex>g(m);if(dead(o))return false;if(base==nxt)return true;}pump(true);}}
bool ClipLink::put(const std::shared_ptr<Out>&o,const void*d,size_t n){auto*p=(const uint8_t*)d;while(n){size_t k=std::min(n,C-buf.size());buf.insert(buf.end(),p,p+k);p+=k;n-=k;if(buf.size()==C&&!chunk(o))return false;}return true;}
bool ClipLink::chunk(const std::shared_ptr<Out>&o){uint32_t s;
  for(;;){{std::lock_guard<std::mutex>g(m);if(dead(o))return false;if(nxt-base<W&&peerRoom){s=nxt++;Slot&x=win[s%W];x.d.swap(buf);x.ok=false;x.at=nowUs();buf.clear();break;}}pump(true);}
  txDone+=C;xmit(s);if(!(s&63))pump(false);return true;}
void ClipLink::xmit(uint32_t s){DHdr h;std::vector<uint8_t>d;{std::lock_guard<std::mutex>g(m);h={txId,s};Slot&x=win[s%W];if((int32_t)(s-base)<0||x.ok)return;d=x.d;}
  double cap=std::max(2.,io.mbit());uint64_t t=nowUs();if(rate<=0||rate>cap)rate=cap;
  if(t-rateAt>50000){if(nSent>50){if(nLost*8>nSent)rate=std::max(cap*.1,rate*.8);else rate=std::min(cap,rate*1.1);}rateAt=t;nSent=nLost=0;}
  if(paceAt<t-std::min<uint64_t>(t,1500))paceAt=t-1500;if(paceAt>t+100)std::this_thread::sleep_for(std::chrono::microseconds(paceAt-t));
  paceAt+=(uint64_t)((d.size()+90)*8/rate)+0;nSent++;{std::lock_guard<std::mutex>g(m);win[s%W].at=nowUs();}
  io.send(false,&h,sizeof h,d.data(),d.size());}
void ClipLink::pump(bool wait){std::vector<uint32_t>lost;uint64_t rt=std::min(io.rtt(),200000u);{std::unique_lock<std::mutex>g(m);
    auto scan=[&]{uint64_t t=nowUs();for(uint32_t s=base;s!=nxt&&lost.size()<256;s++){Slot&x=win[s%W];if(x.ok||x.at>t)continue;uint64_t age=t-x.at;if(age>std::max<uint64_t>(40000,rt*4)||((int32_t)(hi-s)>32&&age>3000+rt*3/2))lost.push_back(s);}};
    scan();if(lost.empty()&&wait){tcv.wait_for(g,std::chrono::milliseconds(1));scan();}}
  for(uint32_t s:lost){nLost++;resent++;xmit(s);}}
void ClipLink::onAck(const uint8_t*p,size_t n){AHdr a;if(n<sizeof a)return;memcpy(&a,p,sizeof a);p+=sizeof a;n-=sizeof a;{std::lock_guard<std::mutex>g(m);if(a.id!=txId||!sending)return;if(a.cancel){refused=a.cancel;}
    else{peerRoom=a.room;if(a.next-base<=nxt-base){while(base!=a.next){win[base%W].ok=true;base++;}if((int32_t)(a.next-hi)>0)hi=a.next;
      for(size_t i=0;i<n*8;i++)if(p[i/8]>>(i%8)&1){uint32_t s=a.next+(uint32_t)i;if(s-base<nxt-base){win[s%W].ok=true;if((int32_t)(s-hi)>0)hi=s;}}}}}
  tcv.notify_all();}

// ---------- receiving
void ClipLink::onData(const uint8_t*p,size_t n){DHdr h;if(n<=sizeof h||n>sizeof h+C)return;memcpy(&h,p,sizeof h);p+=sizeof h;n-=sizeof h;bool ack=false,wake=false;
  {std::lock_guard<std::mutex>g(m);if(quit||!up)return;
    if(!have||(int32_t)(h.id-rxId)>0){have=true;over=false;cancel=0;rxId=h.id;next=0;sinceAck=0;gen++;for(auto&r:ring)r.clear();ready.clear();queued=0;wake=true;}
    else if(h.id!=rxId)return;
    uint32_t off=h.seq-next;if(cancel)ack=true;
    else if(off<W&&ring[h.seq%W].empty()){ring[h.seq%W].assign(p,p+n);if(off==0)while(!ring[next%W].empty()){queued+=ring[next%W].size();ready.push_back(std::move(ring[next%W]));ring[next%W].clear();next++;wake=true;}
      ackDue=true;if(++sinceAck>=32)ack=true;}
    else ack=true;}
  if(wake)rcv.notify_all();if(ack)sendAck();}
void ClipLink::sendAck(){AHdr a;uint8_t bits[W/8]={0};size_t len=0;{std::lock_guard<std::mutex>g(m);if(!have)return;ackDue=false;sinceAck=0;a={rxId,next,(uint8_t)(queued<QUEUE),(uint8_t)cancel};
    if(!cancel)for(uint32_t i=0;i<W;i++)if(!ring[(next+i)%W].empty()){bits[i/8]|=1<<(i%8);len=i/8+1;}}
  io.send(true,&a,sizeof a,bits,len);}
void ClipLink::tick(){bool a;{std::lock_guard<std::mutex>g(m);a=ackDue||(have&&!over&&queued>=QUEUE/2);}if(a)sendAck();}
bool ClipLink::rd(uint64_t g0,void*o,size_t n){auto*q=(uint8_t*)o;
  while(n){if(pos==cur.size()){std::unique_lock<std::mutex>g(m);bool in=rcv.wait_for(g,std::chrono::seconds(30),[&]{return quit||gen!=g0||cancel||!ready.empty();});if(!in||quit||gen!=g0||cancel)return false;cur=std::move(ready.front());ready.pop_front();queued-=cur.size();pos=0;}
    size_t k=std::min(n,cur.size()-pos);memcpy(q,cur.data()+pos,k);q+=k;pos+=k;n-=k;}
  return true;}
bool ClipLink::receive(uint64_t g0,Clip&c,std::string&dir){
  auto stop=[&](int why){{std::lock_guard<std::mutex>g(m);if(gen==g0&&!cancel){cancel=why;ackDue=true;}}return false;};
  Entry e;if(!rd(g0,&e,sizeof e)||e.type!='H'||e.nlen)return stop(BROKEN);std::string root=io.dir();if(root.empty())return stop(NOT_HERE);
  rxDone=0;rxFiles=(uint32_t)e.mtime;rxTotal=e.size;receiving=true;io.changed();uint32_t bad=0;std::vector<uint8_t>b(256<<10);std::vector<std::pair<std::string,int64_t>>dirs;
  if(e.mtime||e.size>(256u<<20)){ // files: keep the last few received copies, the user may still be pasting them
    size_t k=0;while((k=root.find(SEP,k+1))!=std::string::npos)makeDir(root.substr(0,k));makeDir(root);auto v=list(root);std::sort(v.begin(),v.end());for(size_t i=0;i+2<v.size();i++)removeTree(root+SEP+v[i]);
    if(e.size+SPARE>freeSpace(root)){logf("clipboard: not enough free disk space here for %.0f MB",e.size/1e6);return stop(NO_SPACE);}}
  auto folder=[&]{if(!dir.empty())return true;char t[32];snprintf(t,sizeof t,"%016llu",(unsigned long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    size_t k=0;while((k=root.find(SEP,k+1))!=std::string::npos)makeDir(root.substr(0,k));makeDir(root);dir=root+SEP+t;return makeDir(dir);};
  auto top=[&](const std::string&n){if(n.find(SEP)==std::string::npos)c.files.push_back(dir+SEP+n);};
  for(;;){if(!rd(g0,&e,sizeof e))return stop(BROKEN);std::string n(e.nlen,0);if(e.nlen&&!rd(g0,&n[0],e.nlen))return stop(BROKEN);
    switch(e.type){
    case 't':case 'h':case 'r':case 'p':{if(e.size>(256u<<20))return stop(BROKEN);std::string&s=e.type=='t'?c.text:e.type=='h'?c.html:e.type=='r'?c.rtf:c.png;s.resize((size_t)e.size);if(!rd(g0,&s[0],s.size()))return stop(BROKEN);rxDone+=e.size;break;}
    case 'd':{n=safeName(n);if(n.empty()||!folder())return stop(BROKEN);if(makeDir(dir+SEP+n)){top(n);int64_t tm=e.mtime;dirs.push_back({dir+SEP+n,tm});}else bad++;break;}
    case 'f':{n=safeName(n);if(n.empty()||!folder())return stop(BROKEN);std::string p=dir+SEP+n;FILE*f=openFile(p,true);if(f)setvbuf(f,nullptr,_IOFBF,1<<20);bool ok=f!=nullptr;
      for(uint64_t left=e.size;left;){size_t k=(size_t)std::min<uint64_t>(left,b.size());if(!rd(g0,b.data(),k)){if(f)fclose(f);return stop(BROKEN);}if(ok&&fwrite(b.data(),1,k,f)!=k)ok=false;left-=k;rxDone+=k;}
      if(f&&fclose(f))ok=false;uint8_t whole;if(!rd(g0,&whole,1))return stop(BROKEN);if(ok&&whole){setTime(p,e.mtime);top(n);}else{if(f)removeOne(p,false);bad++;}break;}
    case 'E':for(auto i=dirs.rbegin();i!=dirs.rend();++i)setTime(i->first,i->second);bad+=(uint32_t)e.size;if(bad)logf("clipboard: %u files could not be copied",bad);return true;
    default:return stop(BROKEN);}}}
void ClipLink::rxLoop(){uint64_t seen=0;for(;;){uint64_t g0;{std::unique_lock<std::mutex>g(m);rcv.wait(g,[&]{return quit||(have&&gen!=seen);});if(quit)return;g0=seen=gen;}
    cur.clear();pos=0;Clip c;std::string dir;uint64_t t0=nowUs();bool ok=receive(g0,c,dir);
    if(ok){std::lock_guard<std::mutex>g(m);ok=gen==g0&&!cancel;if(ok){over=true;out.reset();}} // what was copied here before is now replaced
    double s=(nowUs()-t0)/1e6;if(!ok&&!dir.empty())removeTree(dir);
    if(ok&&!c.files.empty())logf("clipboard: %u files ready to paste, %.1f MB in %.1f s",rxFiles.load(),rxTotal/1e6,s);
    if(ok&&!c.empty())io.deliver(std::move(c));receiving=false;io.changed();}}
