#include "win.h"
#include <windowsx.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mfapi.h>
#include <objbase.h>
#include <mmsystem.h>
#include <condition_variable>
#include <deque>
#include <cmath>
#include <cstdarg>
#include <cstdio>
static const ULONG_PTR MARK=0x444C4E4B;
enum{WM_TRAY=WM_APP+1,WM_STATE,WM_VIEW,WM_PARK,WM_CLIPSET,WM_STREAM,WM_SHOWMAIN};
static HWND ui,park,view,mainw;static HWND ctl[16];static Node*node;static bool ar;static std::wstring home;static HINSTANCE inst;
static const WCHAR*T(const WCHAR*en,const WCHAR*a){return ar?a:en;}
static std::wstring W(const std::string&s){int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);std::wstring w(n,0);MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),&w[0],n);return w;}
static std::string U(const std::wstring&w){int n=WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),nullptr,0,nullptr,nullptr);std::string s(n,0);WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),&s[0],n,nullptr,nullptr);return s;}
static void tell(const char*f,va_list a);
void logf(const char*f,...){{static std::mutex m;std::lock_guard<std::mutex>g(m);static FILE*o=nullptr;if(!o){std::wstring p=home+L"\\log.txt";WIN32_FILE_ATTRIBUTE_DATA a{};bool big=GetFileAttributesExW(p.c_str(),GetFileExInfoStandard,&a)&&a.nFileSizeLow>1000000;o=_wfopen(p.c_str(),big?L"w":L"a");}
  if(o){
  SYSTEMTIME t;GetLocalTime(&t);fprintf(o,"%04d-%02d-%02d %02d:%02d:%02d ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);va_list a;va_start(a,f);vfprintf(o,f,a);va_end(a);fputc('\n',o);fflush(o);}}
  va_list b;va_start(b,f);tell(f,b);va_end(b);}
static void tell(const char*f,va_list a){char b[512];vsnprintf(b,sizeof b,f,a);if(node)node->sendLog(b);} // the Mac log shows both sides

// scan code (set 1, +0x100 = extended) <-> USB HID usage
static const uint16_t KEYS[][2]={{0x1E,4},{0x30,5},{0x2E,6},{0x20,7},{0x12,8},{0x21,9},{0x22,10},{0x23,11},{0x17,12},{0x24,13},{0x25,14},{0x26,15},{0x32,16},{0x31,17},{0x18,18},{0x19,19},{0x10,20},{0x13,21},{0x1F,22},{0x14,23},{0x16,24},{0x2F,25},{0x11,26},{0x2D,27},{0x15,28},{0x2C,29},
{2,30},{3,31},{4,32},{5,33},{6,34},{7,35},{8,36},{9,37},{10,38},{11,39},{0x1C,40},{1,41},{0x0E,42},{0x0F,43},{0x39,44},{0x0C,45},{0x0D,46},{0x1A,47},{0x1B,48},{0x2B,49},{0x27,51},{0x28,52},{0x29,53},{0x33,54},{0x34,55},{0x35,56},{0x3A,57},
{0x3B,58},{0x3C,59},{0x3D,60},{0x3E,61},{0x3F,62},{0x40,63},{0x41,64},{0x42,65},{0x43,66},{0x44,67},{0x57,68},{0x58,69},{0x137,70},{0x46,71},{0x45,72},{0x152,73},{0x147,74},{0x149,75},{0x153,76},{0x14F,77},{0x151,78},{0x14D,79},{0x14B,80},{0x150,81},{0x148,82},
{0x145,83},{0x135,84},{0x37,85},{0x4A,86},{0x4E,87},{0x11C,88},{0x4F,89},{0x50,90},{0x51,91},{0x4B,92},{0x4C,93},{0x4D,94},{0x47,95},{0x48,96},{0x49,97},{0x52,98},{0x53,99},{0x56,100},{0x15D,101},
{0x64,104},{0x65,105},{0x66,106},{0x67,107},{0x68,108},{0x69,109},{0x6A,110},{0x6B,111},{0x73,0x87},{0x7D,0x89},{0x1D,0xE0},{0x2A,0xE1},{0x38,0xE2},{0x15B,0xE3},{0x11D,0xE4},{0x36,0xE5},{0x138,0xE6},{0x15C,0xE7}};
static uint8_t sc2hid[512];static uint16_t hid2sc[256];

struct Win:Platform{
  std::mutex dm;std::vector<DRect>d;ScreenHost host;AudioHost ah;AudioOut ao;Viewer vw;std::atomic<bool>viewing{false};int accX=0,accY=0;
  // SendInput waits for our own hook thread, and that thread may be waiting for the core lock,
  // so injection never runs on the thread that holds the lock.
  std::mutex im;std::condition_variable icv;std::deque<INPUT>iq;
  void injector(){SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);uint64_t bad=0;for(;;){std::vector<INPUT>v;{std::unique_lock<std::mutex>g(im);icv.wait(g,[&]{return !iq.empty();});v.assign(iq.begin(),iq.end());iq.clear();}
    if(SendInput((UINT)v.size(),v.data(),sizeof(INPUT))!=v.size()&&nowUs()-bad>5000000){bad=nowUs();logf("Windows blocked input (%lu)",GetLastError());}}}
  Win(){std::thread([this]{injector();}).detach();}
  void refresh(){std::vector<DRect>v;EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR m,HDC,LPRECT,LPARAM p)->BOOL{MONITORINFO i{};i.cbSize=sizeof i;GetMonitorInfoW(m,&i);RECT r=i.rcMonitor;DRect q{(double)r.left,(double)r.top,(double)(r.right-r.left),(double)(r.bottom-r.top)};auto&v=*(std::vector<DRect>*)p;if(i.dwFlags&MONITORINFOF_PRIMARY)v.insert(v.begin(),q);else v.push_back(q);return TRUE;},(LPARAM)&v);if(!v.empty()){std::lock_guard<std::mutex>g(dm);d=v;}}
  std::vector<DRect>displays()override{std::lock_guard<std::mutex>g(dm);return d.empty()?std::vector<DRect>{{0,0,1920,1080}}:d;}
  double deltaScale()override{static double s=GetDpiForSystem()/96.;return s;}
  void send(INPUT&i){{std::lock_guard<std::mutex>g(im);iq.push_back(i);}icv.notify_one();}
  void mouse(DWORD f,LONG x,LONG y,DWORD data){INPUT i{};i.type=INPUT_MOUSE;i.mi.dx=x;i.mi.dy=y;i.mi.mouseData=data;i.mi.dwFlags=f;i.mi.dwExtraInfo=MARK;send(i);}
  void moveTo(double x,double y,double,double)override{double vx=GetSystemMetrics(SM_XVIRTUALSCREEN),vy=GetSystemMetrics(SM_YVIRTUALSCREEN),w=GetSystemMetrics(SM_CXVIRTUALSCREEN),h=GetSystemMetrics(SM_CYVIRTUALSCREEN);
    mouse(MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_VIRTUALDESK,(LONG)((std::floor(x-vx)+.5)*65536/w),(LONG)((std::floor(y-vy)+.5)*65536/h),0);}
  void button(int b,bool k)override{if(GetSystemMetrics(SM_SWAPBUTTON)&&b<2)b^=1;static const DWORD D[3]={MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_MIDDLEDOWN};if(b<3)mouse(k?D[b]:D[b]<<1,0,0,0);else mouse(k?MOUSEEVENTF_XDOWN:MOUSEEVENTF_XUP,0,0,b==3?XBUTTON1:XBUTTON2);}
  void wheel(int x,int y)override{accX+=x;accY+=y;int a=accY/30*30,b=accX/30*30;accY-=a;accX-=b;if(a)mouse(MOUSEEVENTF_WHEEL,0,0,(DWORD)a);if(b)mouse(MOUSEEVENTF_HWHEEL,0,0,(DWORD)b);}
  void key(int h,bool k,bool)override{uint16_t s=hid2sc[h&255];if(!s)return;INPUT i{};i.type=INPUT_KEYBOARD;i.ki.dwExtraInfo=MARK;
    if(h==72||h==83){i.ki.wVk=h==72?VK_PAUSE:VK_NUMLOCK;i.ki.wScan=0x45;i.ki.dwFlags=h==83?KEYEVENTF_EXTENDEDKEY:0;}else{i.ki.wScan=s&0xFF;i.ki.dwFlags=KEYEVENTF_SCANCODE|(s&0x100?KEYEVENTF_EXTENDEDKEY:0);}
    if(!k)i.ki.dwFlags|=KEYEVENTF_KEYUP;send(i);}
  void setCaptured(bool on)override{if(on)SetCursorPos(GetSystemMetrics(SM_CXSCREEN)/2,GetSystemMetrics(SM_CYSCREEN)/2);PostMessageW(ui,WM_PARK,on,0);}
  void warp(double x,double y)override{SetCursorPos((int)x,(int)y);}
  void readClip(int tries){auto c=std::make_shared<Clip>();int r=readClipboard(ui,*c);if(r<0&&tries<10){SetTimer(ui,50+tries,60,nullptr);return;}if(r>0)node->localClip(c);} // another program may hold the clipboard for a moment
  std::string clipDir()override{PWSTR p=nullptr;std::string s;if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&p)))s=U(p)+"\\HorizonsConnect\\Clipboard";CoTaskMemFree(p);return s;}
  void setClip(Clip&&c)override{PostMessageW(ui,WM_CLIPSET,0,(LPARAM)new Clip(std::move(c)));}
  void startStream(int w,int h,int fps)override{PostMessageW(ui,WM_STREAM,fps,MAKELPARAM(std::min(w,65535),std::min(h,65535)));}
  void beginStream(int w,int h,int fps){SetThreadExecutionState(ES_DISPLAY_REQUIRED|ES_SYSTEM_REQUIRED);host.start(w,h,fps,[](double px){return node->videoBitrate(px);},[](std::vector<uint8_t>&&f,bool k,uint64_t ts){node->sendVideo(f.data(),f.size(),k,ts);});ah.start([](const uint8_t*p,size_t n){node->sendAudio(p,n);});}
  void stopStream()override{PostMessageW(ui,WM_STREAM,0,0);} // joined on the UI thread, never under the core lock
  void requestKeyframe()override{host.key=true;}
  void onVideo(std::vector<uint8_t>&&f,bool,uint64_t ts)override{if(viewing)vw.frame(std::move(f),ts);}
  void onAudio(const uint8_t*p,size_t n)override{if(viewing)ao.play(p,n);}
  std::mutex netm;
  void internet(int w)override{DWORD ix=node->linkIndex();std::thread([this,w,ix]{std::lock_guard<std::mutex>g(netm);
    if(w==NET_ON||w==NET_OFF){bool ok=shareInternet(w==NET_ON,ix);if(w==NET_ON)node->sendNet(ok?NET_OK:NET_FAILED);}
    else if(w==NET_RENEW){NET_LUID l;WCHAR a[IF_MAX_STRING_SIZE+1];if(ConvertInterfaceIndexToLuid(ix,&l)||ConvertInterfaceLuidToAlias(&l,a,IF_MAX_STRING_SIZE+1))return;logf("restarting the cable port so the Mac asks for an address");std::wstring q=std::wstring(L"interface set interface name=\"")+a+L"\" admin=";int sysrun(std::wstring,std::wstring);sysrun(L"netsh.exe",q+L"disabled");Sleep(1500);for(int i=0;i<3&&sysrun(L"netsh.exe",q+L"enabled");i++)Sleep(1000);}}).detach();}
  void toggleViewer()override{PostMessageW(ui,WM_VIEW,0,0);}void stateChanged()override{PostMessageW(ui,WM_STATE,0,0);}
};
static Win*os;

static LRESULT CALLBACK mouseHook(int c,WPARAM w,LPARAM l){auto*m=(MSLLHOOKSTRUCT*)l;if(c!=HC_ACTION||m->dwExtraInfo==MARK)return CallNextHookEx(nullptr,c,w,l);bool eat=false;
  switch(w){case WM_MOUSEMOVE:{POINT p;GetCursorPos(&p);eat=node->localMove(m->pt.x,m->pt.y,m->pt.x-p.x,m->pt.y-p.y);break;}
  case WM_LBUTTONDOWN:case WM_LBUTTONUP:eat=node->localButton(0,w==WM_LBUTTONDOWN);break;case WM_RBUTTONDOWN:case WM_RBUTTONUP:eat=node->localButton(1,w==WM_RBUTTONDOWN);break;case WM_MBUTTONDOWN:case WM_MBUTTONUP:eat=node->localButton(2,w==WM_MBUTTONDOWN);break;
  case WM_XBUTTONDOWN:case WM_XBUTTONUP:eat=node->localButton(HIWORD(m->mouseData)==XBUTTON1?3:4,w==WM_XBUTTONDOWN);break;
  case WM_MOUSEWHEEL:eat=node->localWheel(0,(short)HIWORD(m->mouseData));break;case WM_MOUSEHWHEEL:eat=node->localWheel((short)HIWORD(m->mouseData),0);break;}
  return eat?1:CallNextHookEx(nullptr,c,w,l);}
static LRESULT CALLBACK keyHook(int c,WPARAM w,LPARAM l){auto*k=(KBDLLHOOKSTRUCT*)l;if(c!=HC_ACTION||k->dwExtraInfo==MARK)return CallNextHookEx(nullptr,c,w,l);static bool dn[256];
  DWORD s=k->scanCode;if(s>0xFF)return node->controlling()?1:CallNextHookEx(nullptr,c,w,l); // fake Ctrl that Windows adds for AltGr
  if(!s)s=MapVirtualKeyW(k->vkCode,MAPVK_VK_TO_VSC)&0xFF;int h=s==0x36?0xE5:sc2hid[s|(k->flags&LLKHF_EXTENDED?0x100:0)];bool down=!(k->flags&LLKHF_UP);bool rep=down&&dn[h];dn[h]=down;
  if(h&&node->localKey(h,down,rep))return 1;return CallNextHookEx(nullptr,c,w,l);}

static bool viewPos(LPARAM l,double&x,double&y){RECT r;GetClientRect(view,&r);double w=r.right,h=r.bottom,vw=os->vw.vw,vh=os->vw.vh;if(vw<1||vh<1||w<1||h<1)return false;double k=std::min(w/vw,h/vh);x=(GET_X_LPARAM(l)-(w-vw*k)/2)/(vw*k);y=(GET_Y_LPARAM(l)-(h-vh*k)/2)/(vh*k);return true;}
static LRESULT CALLBACK viewProc(HWND h,UINT m,WPARAM w,LPARAM l){double x,y;auto btn=[&](int b,bool d){if(d)SetCapture(h);else ReleaseCapture();if(viewPos(l,x,y))node->viewerMove(x,y);node->viewerButton(b,d);};
  switch(m){case WM_MOUSEMOVE:if(viewPos(l,x,y))node->viewerMove(x,y);return 0;case WM_LBUTTONDOWN:case WM_LBUTTONUP:btn(0,m==WM_LBUTTONDOWN);return 0;case WM_RBUTTONDOWN:case WM_RBUTTONUP:btn(1,m==WM_RBUTTONDOWN);return 0;case WM_MBUTTONDOWN:case WM_MBUTTONUP:btn(2,m==WM_MBUTTONDOWN);return 0;
  case WM_XBUTTONDOWN:case WM_XBUTTONUP:btn(HIWORD(w)==XBUTTON1?3:4,m==WM_XBUTTONDOWN);return TRUE;case WM_MOUSEWHEEL:node->viewerWheel(0,(short)HIWORD(w));return 0;case WM_MOUSEHWHEEL:node->viewerWheel((short)HIWORD(w),0);return 0;
  case WM_ACTIVATE:node->setViewerFocus(LOWORD(w)!=WA_INACTIVE);return 0;case WM_ERASEBKGND:return 1;case WM_SIZE:SetTimer(h,1,150,nullptr);return 0;case WM_TIMER:KillTimer(h,1);node->askKeyframe();return 0;case WM_CLOSE:PostMessageW(ui,WM_VIEW,0,0);return 0;}return DefWindowProcW(h,m,w,l);}
static void toggleView(){if(view){node->closeViewer();os->viewing=false;os->vw.stop();os->ao.stop();DestroyWindow(view);view=nullptr;return;}if(!node->connected())return;node->endHosting();
  POINT p;GetCursorPos(&p);MONITORINFO i{};i.cbSize=sizeof i;HMONITOR hm=MonitorFromPoint(p,MONITOR_DEFAULTTOPRIMARY);GetMonitorInfoW(hm,&i);RECT r=i.rcMonitor;MONITORINFOEXW ix{};ix.cbSize=sizeof ix;GetMonitorInfoW(hm,&ix);DEVMODEW dm{};dm.dmSize=sizeof dm;int hz=60;if(EnumDisplaySettingsW(ix.szDevice,ENUM_CURRENT_SETTINGS,&dm)&&dm.dmDisplayFrequency>1)hz=dm.dmDisplayFrequency;
  view=CreateWindowExW(0,L"HorizonsView",T(L"Horizons Connect — close with X or Ctrl+Alt+R",L"Horizons Connect — اقفل من X أو Ctrl+Alt+R"),WS_OVERLAPPEDWINDOW,r.left+(r.right-r.left)/8,r.top+(r.bottom-r.top)/8,(r.right-r.left)*3/4,(r.bottom-r.top)*3/4,nullptr,nullptr,inst,nullptr);os->vw.start(view,[]{node->askKeyframe();});os->viewing=true;node->openViewer(r.right-r.left,r.bottom-r.top,hz);ShowWindow(view,SW_SHOWMAXIMIZED);SetForegroundWindow(view);node->setViewerFocus(GetForegroundWindow()==view);}

static DWORD reg(const WCHAR*n,DWORD def){DWORD v=def,s=4;RegGetValueW(HKEY_CURRENT_USER,L"Software\\HorizonsConnect",n,RRF_RT_REG_DWORD,nullptr,&v,&s);return v;}
static void regSet(const WCHAR*n,DWORD v){RegSetKeyValueW(HKEY_CURRENT_USER,L"Software\\HorizonsConnect",n,REG_DWORD,&v,4);}
static int sys(std::wstring exe,std::wstring args){WCHAR s[MAX_PATH];GetSystemDirectoryW(s,MAX_PATH);std::wstring p=std::wstring(s)+L"\\"+exe,c=L"\""+p+L"\" "+args;STARTUPINFOW si{};si.cb=sizeof si;PROCESS_INFORMATION pi{};if(!CreateProcessW(p.c_str(),&c[0],nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))return -1;WaitForSingleObject(pi.hProcess,20000);DWORD r=1;GetExitCodeProcess(pi.hProcess,&r);CloseHandle(pi.hProcess);CloseHandle(pi.hThread);return (int)r;}
int sysrun(std::wstring e,std::wstring a){return sys(e,a);}
static void tray(DWORD op){NOTIFYICONDATAW n{};n.cbSize=sizeof n;n.hWnd=ui;n.uID=1;n.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;n.uCallbackMessage=WM_TRAY;bool up=node&&node->connected();n.hIcon=up?LoadIconW(inst,MAKEINTRESOURCEW(2)):LoadIconW(nullptr,(LPCWSTR)IDI_WARNING);
  std::wstring t=up?L"Horizons Connect: "+W(node->peerName())+(node->wired()?T(L" (cable)",L" (كابل)"):L" (Wi-Fi)"):T(L"Horizons Connect: looking for the other computer",L"Horizons Connect: بيدوّر على الجهاز التاني");wcsncpy(n.szTip,t.c_str(),127);Shell_NotifyIconW(op,&n);}
static void shortcut(const std::wstring&dst);
static void removeAll(){if(MessageBoxW(ui,T(L"Remove Horizons Connect from this PC?",L"تمسح Horizons Connect من الجهاز ده؟"),L"Horizons Connect",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;std::thread([]{shareInternet(false,0);}).join();shortcut(L"");removeTree(os->clipDir());sys(L"schtasks.exe",L"/delete /tn HorizonsConnect /f");sys(L"netsh.exe",L"advfirewall firewall delete rule name=HorizonsConnect");DeleteFileW((home+L"\\horizons.key").c_str());RegDeleteKeyW(HKEY_CURRENT_USER,L"Software\\HorizonsConnect");
  for(auto*f:{L"\\HorizonsConnect.exe",L"\\log.txt",L"\\task.xml",L""})MoveFileExW((home+f).c_str(),nullptr,MOVEFILE_DELAY_UNTIL_REBOOT);DestroyWindow(ui);}
static void menu(){HMENU m=CreatePopupMenu(),s=CreatePopupMenu();Config c=node->config();bool up=node->connected();WCHAR b[256];swprintf(b,256,L"%ls — %ls — %.1f ms",W(node->peerName()).c_str(),node->wired()?T(L"cable",L"كابل"):L"Wi-Fi",node->rttUs()/1000.);
  AppendMenuW(m,MF_GRAYED,0,up?b:T(L"Looking for the other computer…",L"بيدوّر على الجهاز التاني…"));AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,(up||view)?MF_STRING:MF_GRAYED,1,T(L"Remote desktop\tCtrl+Alt+R",L"افتح شاشة الجهاز التاني\tCtrl+Alt+R"));AppendMenuW(m,c.edgeSwitch?MF_CHECKED:0,2,T(L"Cross at the screen edge\tCtrl+Alt+L",L"التنقل من حافة الشاشة\tCtrl+Alt+L"));
  const WCHAR*nm[4]={T(L"Right",L"يمين"),T(L"Left",L"شمال"),T(L"Above",L"فوق"),T(L"Below",L"تحت")};for(int i=0;i<4;i++)AppendMenuW(s,c.peerSide==i?MF_CHECKED:0,10+i,nm[i]);AppendMenuW(m,MF_POPUP,(UINT_PTR)s,T(L"The other computer is on the",L"مكان الجهاز التاني"));
  AppendMenuW(m,c.swapMods?MF_CHECKED:0,3,T(L"Swap Ctrl and ⌘ between Windows and Mac",L"بدّل Ctrl مع ⌘ بين الويندوز والماك"));AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,0,4,T(L"Show log",L"افتح السجل"));AppendMenuW(m,0,5,T(L"Uninstall…",L"امسح البرنامج…"));AppendMenuW(m,0,6,T(L"Quit",L"خروج"));
  POINT p;GetCursorPos(&p);SetForegroundWindow(ui);int r=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,ui,nullptr);DestroyMenu(m);
  if(r==1)toggleView();else if(r==2)node->setEdgeSwitch(!c.edgeSwitch);else if(r==3){node->setSwapMods(!c.swapMods);PostMessageW(ui,WM_STATE,0,0);}else if(r>=10)node->setPeerSide(Edge(r-10));else if(r==4)ShellExecuteW(nullptr,L"open",L"notepad.exe",(L"\""+home+L"\\log.txt\"").c_str(),nullptr,SW_SHOWNORMAL);else if(r==5)removeAll();else if(r==6)DestroyWindow(ui);}
enum{C_STATUS,C_DETAIL,C_VIEW,C_EDGE,C_SWAP,C_SIDEL,C_SIDE,C_HELP,C_LOG,C_QUIT,C_STOP};
static std::wstring clipLine;
static void updateMain(){if(!mainw)return;Config c=node->config();bool up=node->connected();static std::wstring lastS,lastD;std::wstring st=up?std::wstring(T(L"●  Connected to ",L"●  متصل بـ "))+W(node->peerName()):T(L"○  Looking for the other computer…",L"○  بيدوّر على الجهاز التاني…");WCHAR d[400]=L"";
  if(up)swprintf(d,200,L"%ls  ·  %u Mbit/s  ·  %.1f ms  ·  Mac %d.%d",node->wired()?T(L"Cable",L"كابل"):L"Wi-Fi",(unsigned)node->linkMbps(),node->rttUs()/1000.,node->peerVersion()/10,node->peerVersion()%10);else wcscpy(d,T(L"Connect the network cable and open Horizons Connect on the Mac.",L"وصّل كابل النت وافتح Horizons Connect على الماك."));
  if(!clipLine.empty()){wcscat(d,L"\n");wcsncat(d,clipLine.c_str(),399-wcslen(d));}
  if(st!=lastS)SetWindowTextW(ctl[C_STATUS],(lastS=st).c_str());if(lastD!=d)SetWindowTextW(ctl[C_DETAIL],(lastD=d).c_str());EnableWindow(ctl[C_VIEW],up||view);SetWindowTextW(ctl[C_VIEW],view?T(L"Close the other computer's screen",L"اقفل شاشة الجهاز التاني"):T(L"Open the other computer's screen",L"افتح شاشة الجهاز التاني"));EnableWindow(ctl[C_STOP],node->streaming());SendMessageW(ctl[C_EDGE],BM_SETCHECK,c.edgeSwitch,0);SendMessageW(ctl[C_SWAP],BM_SETCHECK,c.swapMods,0);if(!SendMessageW(ctl[C_SIDE],CB_GETDROPPEDSTATE,0,0))SendMessageW(ctl[C_SIDE],CB_SETCURSEL,c.peerSide,0);}
static LRESULT CALLBACK mainProc(HWND h,UINT m,WPARAM w,LPARAM l){static HFONT big;switch(m){
  case WM_CTLCOLORSTATIC:{HDC dc=(HDC)w;SetBkMode(dc,TRANSPARENT);if((HWND)l==ctl[C_STATUS])SetTextColor(dc,node->connected()?RGB(0,130,60):RGB(170,90,0));return (LRESULT)GetSysColorBrush(COLOR_WINDOW);}
  case WM_TIMER:updateMain();return 0;case WM_CLOSE:ShowWindow(h,SW_HIDE);KillTimer(h,1);return 0;
  case WM_COMMAND:{Config c=node->config();switch(LOWORD(w)){case 100+C_VIEW:toggleView();break;case 100+C_EDGE:node->setEdgeSwitch(!c.edgeSwitch);break;case 100+C_SWAP:node->setSwapMods(!c.swapMods);PostMessageW(ui,WM_STATE,0,0);break;
    case 100+C_SIDE:if(HIWORD(w)==CBN_SELCHANGE)node->setPeerSide(Edge(SendMessageW(ctl[C_SIDE],CB_GETCURSEL,0,0)&3));break;case 100+C_LOG:ShellExecuteW(nullptr,L"open",L"notepad.exe",(L"\""+home+L"\\log.txt\"").c_str(),nullptr,SW_SHOWNORMAL);break;case 100+C_STOP:node->endHosting();break;case 100+C_QUIT:DestroyWindow(ui);return 0;}updateMain();return 0;}
  case WM_CREATE:{double z=GetDpiForWindow(h)/96.;auto S=[&](int v){return (int)(v*z);};HFONT f=CreateFontW(-S(15),0,0,0,400,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");big=CreateFontW(-S(21),0,0,0,600,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    auto mk=[&](int i,const WCHAR*cl,const WCHAR*t,DWORD st,int x,int y,int wd,int ht){ctl[i]=CreateWindowExW(0,cl,t,WS_CHILD|WS_VISIBLE|st,S(x),S(y),S(wd),S(ht),h,(HMENU)(INT_PTR)(100+i),inst,nullptr);SendMessageW(ctl[i],WM_SETFONT,(WPARAM)(i==C_STATUS?big:f),TRUE);};
    mk(C_STATUS,L"STATIC",L"",0,24,20,412,32);mk(C_DETAIL,L"STATIC",L"",0,24,54,412,42);mk(C_VIEW,L"BUTTON",T(L"Open the other computer's screen",L"افتح شاشة الجهاز التاني"),WS_TABSTOP|BS_DEFPUSHBUTTON,24,104,412,42);
    mk(C_SIDEL,L"STATIC",T(L"The other computer is on the:",L"مكان الجهاز التاني:"),0,24,168,220,24);mk(C_SIDE,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST,256,164,180,200);for(auto*t:{T(L"Right",L"يمين"),T(L"Left",L"شمال"),T(L"Above",L"فوق"),T(L"Below",L"تحت")})SendMessageW(ctl[C_SIDE],CB_ADDSTRING,0,(LPARAM)t);
    mk(C_EDGE,L"BUTTON",T(L"Move the mouse across the screen edge",L"تنقّل بالماوس من حافة الشاشة"),WS_TABSTOP|BS_CHECKBOX,24,204,412,26);mk(C_SWAP,L"BUTTON",T(L"Swap Ctrl and Command between Windows and Mac",L"بدّل Ctrl مع Command بين الويندوز والماك"),WS_TABSTOP|BS_CHECKBOX,24,236,412,26);
    mk(C_HELP,L"STATIC",T(L"Ctrl+Alt+R  opens or closes the other screen\nCtrl+Alt+X  returns control here\nCtrl+Alt+L  turns edge crossing on or off",L"Ctrl+Alt+R  فتح وقفل شاشة الجهاز التاني\nCtrl+Alt+X  رجوع التحكم هنا\nCtrl+Alt+L  تشغيل ووقف التنقل من الحافة"),0,24,280,412,70);mk(C_LOG,L"BUTTON",T(L"Show log",L"افتح السجل"),WS_TABSTOP,24,364,120,32);mk(C_QUIT,L"BUTTON",T(L"Quit",L"خروج"),WS_TABSTOP,336,364,100,32);mk(C_STOP,L"BUTTON",T(L"Stop showing this PC",L"وقف عرض الشاشة دي"),WS_TABSTOP,152,364,176,32);return 0;}}
  return DefWindowProcW(h,m,w,l);}
static void showMain(){if(!mainw){WNDCLASSW wc{};wc.hInstance=inst;wc.lpfnWndProc=mainProc;wc.lpszClassName=L"HorizonsMain";wc.hIcon=LoadIconW(inst,MAKEINTRESOURCEW(2));wc.hCursor=LoadCursorW(nullptr,(LPCWSTR)IDC_ARROW);wc.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);RegisterClassW(&wc);
    double z=GetDpiForSystem()/96.;DWORD st=WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,ex=ar?WS_EX_LAYOUTRTL:0;RECT r{0,0,(int)(460*z),(int)(414*z)};AdjustWindowRectExForDpi(&r,st,FALSE,ex,GetDpiForSystem());int w=r.right-r.left,h=r.bottom-r.top;mainw=CreateWindowExW(ex,L"HorizonsMain",(L"Horizons Connect "+std::to_wstring(APP_VERSION/10)+L"."+std::to_wstring(APP_VERSION%10)).c_str(),st,(GetSystemMetrics(SM_CXSCREEN)-w)/2,(GetSystemMetrics(SM_CYSCREEN)-h)/2,w,h,nullptr,nullptr,inst,nullptr);}
  updateMain();SetTimer(mainw,1,1000,nullptr);ShowWindow(mainw,SW_SHOWNORMAL);SetForegroundWindow(mainw);}
static void shortcut(const std::wstring&dst){PWSTR p=nullptr;if(FAILED(SHGetKnownFolderPath(FOLDERID_CommonPrograms,0,nullptr,&p)))return;std::wstring f=std::wstring(p)+L"\\Horizons Connect.lnk";CoTaskMemFree(p);if(dst.empty()){DeleteFileW(f.c_str());return;}
  IShellLinkW*s=nullptr;IPersistFile*pf=nullptr;if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_IShellLinkW,(void**)&s))){s->SetPath(dst.c_str());if(SUCCEEDED(s->QueryInterface(IID_IPersistFile,(void**)&pf))){pf->Save(f.c_str(),TRUE);pf->Release();}s->Release();}}
static bool clipSlow; // a transfer took long enough to tell the user when it is done
static void clipTick(){ClipStatus s=node->clipStatus();static int was=-1;static bool on=false;bool big=s.what&&s.total>5000000;int pc=big?(int)(s.done*100/s.total):-1;if(s.what==ClipStatus::RECEIVING&&s.total>100000000)clipSlow=true;if(pc==was)return;was=pc;
  if(big){on=true;WCHAR b[200];swprintf(b,200,s.what==ClipStatus::SENDING?T(L"Sending what you copied: %d%% of %.0f MB",L"بيبعت اللي نسخته: %d%% من %.0f ميجا"):T(L"Receiving a copy: %d%% of %.0f MB. Paste when it finishes.",L"بيستلم نسخة: %d%% من %.0f ميجا. الصق لما يخلص."),pc,s.total/1e6);clipLine=b;NOTIFYICONDATAW n{};n.cbSize=sizeof n;n.hWnd=ui;n.uID=1;n.uFlags=NIF_TIP;wcsncpy(n.szTip,b,127);Shell_NotifyIconW(NIM_MODIFY,&n);}
  else if(on){on=false;clipLine.clear();tray(NIM_MODIFY);}updateMain();}
static LRESULT CALLBACK uiProc(HWND h,UINT m,WPARAM w,LPARAM l){static UINT tb=RegisterWindowMessageW(L"TaskbarCreated");if(m==tb){tray(NIM_ADD);return 0;}
  switch(m){case WM_TRAY:if(l==WM_RBUTTONUP)menu();else if(l==WM_LBUTTONUP)showMain();return 0;case WM_SHOWMAIN:showMain();return 0;case WM_STATE:{tray(NIM_MODIFY);updateMain();Config c=node->config();regSet(L"side",c.peerSide);regSet(L"edge",c.edgeSwitch);regSet(L"swap",c.swapMods);return 0;}
  case WM_VIEW:toggleView();return 0;case WM_DISPLAYCHANGE:os->refresh();return 0;case WM_CLIPBOARDUPDATE:os->readClip(0);return 0;
  case WM_STREAM:if(w)os->beginStream(LOWORD(l),HIWORD(l),(int)w);else{os->host.stop();os->ah.stop();}return 0;
  case WM_PARK:if(w&&node->controlling()){SetWindowPos(park,HWND_TOPMOST,GetSystemMetrics(SM_CXSCREEN)/2-32,GetSystemMetrics(SM_CYSCREEN)/2-32,64,64,SWP_NOACTIVATE|SWP_SHOWWINDOW);}else ShowWindow(park,SW_HIDE);return 0;
  case WM_CLIPSET:{auto*c=(Clip*)l;bool ok=writeClipboard(ui,*c);if(ok&&!c->files.empty()&&clipSlow){clipSlow=false;NOTIFYICONDATAW n{};n.cbSize=sizeof n;n.hWnd=ui;n.uID=1;n.uFlags=NIF_INFO;n.dwInfoFlags=NIIF_INFO|NIIF_NOSOUND;wcscpy(n.szInfoTitle,L"Horizons Connect");wcscpy(n.szInfo,T(L"The copied files have arrived. You can paste them now.",L"الملفات المنسوخة وصلت. تقدر تلصقها دلوقتي."));Shell_NotifyIconW(NIM_MODIFY,&n);}delete c;return 0;}
  case WM_TIMER:if(w>=50&&w<60){KillTimer(h,w);os->readClip((int)w-49);}else if(w==2)clipTick();return 0;
  case WM_CLOSE:DestroyWindow(h);return 0;case WM_DESTROY:tray(NIM_DELETE);PostQuitMessage(0);return 0;}return DefWindowProcW(h,m,w,l);}
static LRESULT CALLBACK parkProc(HWND h,UINT m,WPARAM w,LPARAM l){if(m==WM_SETCURSOR){SetCursor(nullptr);return TRUE;}return DefWindowProcW(h,m,w,l);}
static bool readKey(const std::wstring&p,uint8_t k[32]){FILE*f=_wfopen(p.c_str(),L"rb");if(!f)return false;size_t n=fread(k,1,32,f);fclose(f);return n==32;}

static bool writeKey(const std::wstring&p,const uint8_t k[32]){uint8_t o[32];if(readKey(p,o)&&!memcmp(o,k,32))return true;FILE*f=_wfopen(p.c_str(),L"wb");if(!f)return false;size_t n=fwrite(k,1,32,f);return fclose(f)==0&&n==32;}
static int install(const std::wstring&self,const std::wstring&dir,const std::wstring&dst){ // copy to Program Files, open the firewall for the local link, start at sign-in
  auto fail=[&](const WCHAR*m){MessageBoxW(nullptr,m,L"Horizons Connect",MB_ICONERROR);return 1;};uint8_t k[32];std::wstring src=self.substr(0,self.rfind(L'\\'));
  if(!readKey(src+L"\\horizons.key",k)&&!readKey(dir+L"\\horizons.key",k)&&!readKey(dir.substr(0,dir.rfind(L'\\'))+L"\\DeskLink\\desklink.key",k))return fail( // an installed copy already has the key
    T(L"horizons.key must be in the same folder as HorizonsConnect.exe. Copy the whole folder from the Mac.",L"لازم ملف horizons.key يكون جنب HorizonsConnect.exe. انقل الفولدر كله من الماك."));
  if(HWND o=FindWindowW(L"HorizonsUI",nullptr)){PostMessageW(o,WM_CLOSE,0,0);for(int i=0;i<50&&FindWindowW(L"HorizonsUI",nullptr);i++)Sleep(100);Sleep(700);}
  // this program was called DeskLink before: stop and remove that copy so the two do not share the port
  if(HWND o=FindWindowW(L"DeskLinkUI",nullptr)){PostMessageW(o,WM_CLOSE,0,0);for(int i=0;i<50&&FindWindowW(L"DeskLinkUI",nullptr);i++)Sleep(100);Sleep(1000);}
  std::wstring od=dir.substr(0,dir.rfind(L'\\'))+L"\\DeskLink";if(GetFileAttributesW((od+L"\\DeskLink.exe").c_str())!=INVALID_FILE_ATTRIBUTES){sys(L"schtasks.exe",L"/delete /tn DeskLink /f");sys(L"netsh.exe",L"advfirewall firewall delete rule name=DeskLink");
    for(auto*f:{L"\\DeskLink.exe",L"\\desklink.key",L"\\log.txt",L"\\task.xml"})if(!DeleteFileW((od+f).c_str()))MoveFileExW((od+f).c_str(),nullptr,MOVEFILE_DELAY_UNTIL_REBOOT);RemoveDirectoryW(od.c_str());RegDeleteKeyW(HKEY_CURRENT_USER,L"Software\\DeskLink");}
  CreateDirectoryW(dir.c_str(),nullptr);if(!CopyFileW(self.c_str(),dst.c_str(),FALSE)||!writeKey(dir+L"\\horizons.key",k))return fail(T(L"Could not copy Horizons Connect to Program Files.",L"ماقدرتش أنسخ Horizons Connect في Program Files."));
  shortcut(dst);RegDeleteKeyValueW(HKEY_CURRENT_USER,L"Software\\HorizonsConnect",L"seen");
  sys(L"icacls.exe",L"\""+dir+L"\\horizons.key\" /inheritance:r /grant *S-1-5-32-544:F *S-1-5-18:F");
  sys(L"netsh.exe",L"advfirewall firewall delete rule name=HorizonsConnect");if(sys(L"netsh.exe",L"advfirewall firewall add rule name=HorizonsConnect dir=in action=allow protocol=udp localport=47800 remoteip=localsubnet,fe80::/10 profile=any program=\""+dst+L"\""))logf("firewall rule failed");
  WCHAR u[256],dm[256];DWORD n=256;GetEnvironmentVariableW(L"USERNAME",u,n);GetEnvironmentVariableW(L"USERDOMAIN",dm,n);std::wstring who=std::wstring(dm)+L"\\"+u,e;for(WCHAR c:who)e+=c==L'&'?L"&amp;":c==L'<'?L"&lt;":std::wstring(1,c);
  std::wstring x=L"\xFEFF<?xml version=\"1.0\" encoding=\"UTF-16\"?><Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\"><Triggers><LogonTrigger><Enabled>true</Enabled><UserId>"+e+L"</UserId></LogonTrigger></Triggers><Principals><Principal id=\"A\"><UserId>"+e+L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals><Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings><Actions Context=\"A\"><Exec><Command>\""+dst+L"\"</Command></Exec></Actions></Task>";
  std::wstring xp=dir+L"\\task.xml";if(FILE*f=_wfopen(xp.c_str(),L"wb")){fwrite(x.data(),2,x.size(),f);fclose(f);}
  int r=sys(L"schtasks.exe",L"/create /tn HorizonsConnect /xml \""+xp+L"\" /f");if(r)logf("start at sign-in failed (%d)",r);
  if(r||sys(L"schtasks.exe",L"/run /tn HorizonsConnect"))ShellExecuteW(nullptr,L"open",dst.c_str(),nullptr,dir.c_str(),SW_SHOWNORMAL);
  MessageBoxW(nullptr,T(L"Horizons Connect 1.6 is installed and starts with Windows. Look for it near the clock. You can now delete the folder you copied: it contains your private key.",L"Horizons Connect 1.6 اتسطّب وهيشتغل مع الويندوز. هتلاقيه جنب الساعة. امسح الفولدر اللي نقلته لأن فيه مفتاح الربط الخاص بيك."),L"Horizons Connect",MB_ICONINFORMATION);return 0;}

int WINAPI wWinMain(HINSTANCE hi,HINSTANCE,PWSTR cmd,int){
  inst=hi;ar=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_ARABIC;WCHAR b[MAX_PATH];GetModuleFileNameW(nullptr,b,MAX_PATH);std::wstring self=b;home=self.substr(0,self.rfind(L'\\'));CO_MTA_USAGE_COOKIE ck;CoIncrementMTAUsage(&ck);MFStartup(MF_VERSION,MFSTARTUP_LITE);
  if(wcsstr(cmd,L"--selftest")){int r=videoSelfTest();logf("self-test %s",r?"FAILED":"passed");return r;}
  PWSTR pf=nullptr;SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,nullptr,&pf);std::wstring dir=std::wstring(pf?pf:L"C:\\Program Files")+L"\\Horizons Connect",dst=dir+L"\\HorizonsConnect.exe";CoTaskMemFree(pf);if(_wcsicmp(self.c_str(),dst.c_str()))return install(self,dir,dst);
  CreateMutexW(nullptr,FALSE,L"Local\\HorizonsRunning");if(GetLastError()==ERROR_ALREADY_EXISTS){AllowSetForegroundWindow(ASFW_ANY);if(HWND o=FindWindowW(L"HorizonsUI",nullptr))PostMessageW(o,WM_SHOWMAIN,0,0);return 0;}SetPriorityClass(GetCurrentProcess(),HIGH_PRIORITY_CLASS);timeBeginPeriod(1);
  for(auto&k:KEYS){sc2hid[k[0]]=(uint8_t)k[1];hid2sc[k[1]]=k[0];}hid2sc[50]=0x2B;
  Config c;if(!readKey(home+L"\\horizons.key",c.key)){MessageBoxW(nullptr,L"horizons.key is missing. Install Horizons Connect again.",L"Horizons Connect",MB_ICONERROR);return 1;}c.peerSide=Edge(reg(L"side",LEFT)&3);c.edgeSwitch=reg(L"edge",1);c.swapMods=reg(L"swap",1);WCHAR cn[64];DWORD n=64;GetComputerNameW(cn,&n);c.name=U(cn);
  WNDCLASSW wc{};wc.hInstance=hi;wc.lpfnWndProc=uiProc;wc.lpszClassName=L"HorizonsUI";RegisterClassW(&wc);wc.lpfnWndProc=parkProc;wc.lpszClassName=L"HorizonsPark";RegisterClassW(&wc);wc.lpfnWndProc=viewProc;wc.lpszClassName=L"HorizonsView";wc.hIcon=LoadIconW(hi,MAKEINTRESOURCEW(2));wc.hCursor=LoadCursorW(nullptr,(LPCWSTR)IDC_ARROW);wc.hbrBackground=(HBRUSH)GetStockObject(BLACK_BRUSH);RegisterClassW(&wc);
  os=new Win;os->refresh();ui=CreateWindowExW(WS_EX_TOOLWINDOW,L"HorizonsUI",L"Horizons Connect",WS_POPUP,0,0,0,0,nullptr,nullptr,hi,nullptr);park=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"HorizonsPark",L"",WS_POPUP,0,0,64,64,nullptr,nullptr,hi,nullptr);SetLayeredWindowAttributes(park,0,1,LWA_ALPHA);
  node=new Node(*os,c);if(!node->start()){MessageBoxW(nullptr,L"UDP port 47800 is in use.",L"Horizons Connect",MB_ICONERROR);return 1;}tray(NIM_ADD);AddClipboardFormatListener(ui);SetTimer(ui,2,400,nullptr);logf("started");if(!reg(L"seen",0)){regSet(L"seen",1);showMain();}
  std::thread([]{SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);HHOOK a=SetWindowsHookExW(WH_MOUSE_LL,mouseHook,inst,0),k=SetWindowsHookExW(WH_KEYBOARD_LL,keyHook,inst,0);if(!a||!k)logf("cannot read keyboard/mouse (%lu)",GetLastError());MSG m;while(GetMessageW(&m,nullptr,0,0)>0){}}).detach();
  MSG m;while(GetMessageW(&m,nullptr,0,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}
  node->returnControl();if(view)toggleView();node->stop();os->host.stop();os->ah.stop();ExitProcess(0);}
