#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <IOKit/hidsystem/IOHIDLib.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <ServiceManagement/ServiceManagement.h>
#include <SystemConfiguration/SystemConfiguration.h>
#include <dlfcn.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/stat.h>
#include <cmath>
#include "../core/node.h"
#include "keys.h"
#include "video.h"
#include "winactions.h"
static const int64_t MARK=0x444C4E4B; // tags the events we inject so the tap ignores them
static NSString*T(NSString*en,NSString*ar){static bool a=[NSLocale.preferredLanguages.firstObject hasPrefix:@"ar"];return a?ar:en;}
static bool loginMode; // running at the macOS sign-in window, as root, without any window
#define LOGIN_DIR @"/Library/Application Support/HorizonsConnect"
#define LOGIN_PLIST @"/Library/LaunchAgents/local.desklink.login.plist"
static NSString*support(){if(loginMode)return LOGIN_DIR;NSString*d=[NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory,NSUserDomainMask,YES).firstObject stringByAppendingPathComponent:@"DeskLink"];
  [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:nil];return d;}
void logf(const char*f,...){static std::mutex m;std::lock_guard<std::mutex>g(m);char b[1024];va_list a;va_start(a,f);vsnprintf(b,sizeof b,f,a);va_end(a);
  static FILE*o=nullptr;if(!o){NSString*p=[support() stringByAppendingPathComponent:@"log.txt"];struct stat st;o=fopen(p.UTF8String,!stat(p.UTF8String,&st)&&st.st_size>1000000?"w":"a");}
  time_t t=time(nullptr);char d[32];strftime(d,32,"%F %T",localtime(&t));if(o){fprintf(o,"%s %s\n",d,b);fflush(o);}}
static bool loadKey(uint8_t k[32]){NSString*p=[support() stringByAppendingPathComponent:@"desklink.key"];NSData*d=[NSData dataWithContentsOfFile:p];
  if(d.length!=32&&loginMode)return false;if(d.length!=32){randomBytes(k,32);d=[NSData dataWithBytes:k length:32];if(![d writeToFile:p atomically:YES])return false;chmod(p.UTF8String,0600);}
  memcpy(k,d.bytes,32);return true;}
static NSString*exportTo(NSString*dir){ // files for the Windows PC; returns an error or nil
  uint8_t k[32];if(!loadKey(k))return @"cannot create the pairing key";NSFileManager*fm=NSFileManager.defaultManager;NSString*d=[dir stringByAppendingPathComponent:@"HorizonsConnect-Windows"];
  NSError*e=nil;if(![fm createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:&e])return e.localizedDescription;
  NSString*src=[NSBundle.mainBundle pathForResource:@"HorizonsConnect" ofType:@"exe"],*dst=[d stringByAppendingPathComponent:@"HorizonsConnect.exe"];
  if(!src)return @"HorizonsConnect.exe is missing from the app";[fm removeItemAtPath:dst error:nil];if(![fm copyItemAtPath:src toPath:dst error:&e])return e.localizedDescription;
  NSString*kp=[d stringByAppendingPathComponent:@"horizons.key"];if(![[NSData dataWithBytes:k length:32]writeToFile:kp options:NSDataWritingAtomic error:&e])return e.localizedDescription;chmod(kp.UTF8String,0600);return nil;}

@interface App:NSObject<NSApplicationDelegate,NSMenuDelegate,NSWindowDelegate>@end
@interface View:NSView{@public AVSampleBufferDisplayLayer*video;NSButton*closeB;uint64_t showUntil;}@end
static std::atomic<bool>bootDone{false};
static App*app;static Node*node;static View*view;static NSWindow*win;
static CFMachPortRef tap;

struct Mac:Platform{
  std::mutex dm;std::vector<DRect>d;CGEventSourceRef src;CGPoint pos{};bool btn[5]={0};uint64_t flags=0;int clicks=1;uint64_t clickAt=0;CGPoint clickPos{};int clickBtn=-1;
  uint8_t hid2mac[256];NSInteger clipCount=0;ScreenHost host;AudioOut audio;AnnexB annexb;IOPMAssertionID awake=0;double wx=0,wy=0;
  Mac(){memset(hid2mac,255,256);for(int i=0;i<128;i++)if(MAC2HID[i])hid2mac[MAC2HID[i]]=(uint8_t)i;refresh();
    src=loginMode?nullptr:CGEventSourceCreate(kCGEventSourceStateHIDSystemState);if(src)CGEventSourceSetLocalEventsSuppressionInterval(src,0);}
  void refresh(){uint32_t n=0;CGDirectDisplayID id[16];CGGetActiveDisplayList(16,id,&n);std::vector<DRect>v;for(uint32_t i=0;i<n;i++){CGRect r=CGDisplayBounds(id[i]);DRect q{r.origin.x,r.origin.y,r.size.width,r.size.height};if(id[i]==CGMainDisplayID())v.insert(v.begin(),q);else v.push_back(q);}
    if(!v.empty()){std::lock_guard<std::mutex>g(dm);d=v;}}
  std::vector<DRect>displays()override{std::lock_guard<std::mutex>g(dm);return d.empty()?std::vector<DRect>{{0,0,1920,1080}}:d;}
  // The sign-in window ignores mouse events made with CGEventCreateMouseEvent and events posted at the HID level.
  // The old CGPostMouseEvent, and keys posted at the session level, are what Chrome Remote Desktop uses there.
  void post(CGEventRef e){if(!e)return;CGEventSetIntegerValueField(e,kCGEventSourceUserData,MARK);CGEventPost(loginMode?kCGSessionEventTap:kCGHIDEventTap,e);CFRelease(e);}
  void loginMouse(){CGPoint p=pos;bool l=btn[0],r=btn[1],m=btn[2];dispatch_async(dispatch_get_main_queue(),^{static bool first=true;if(first)CGSetLocalEventsSuppressionInterval(0);CGError e=CGPostMouseEvent(p,true,3,l,r,m);
    if(first){first=false;dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{CGEventRef c=CGEventCreate(nullptr);CGPoint q=c?CGEventGetLocation(c):CGPointMake(-1,-1);if(c)CFRelease(c);
      logf("sign-in input: result %d, asked for %.0f,%.0f, pointer is at %.0f,%.0f",e,p.x,p.y,q.x,q.y);});}});}
  // Never reuse the flags macOS fills in: fn from an arrow key would stick to the next Cmd+C.
  void setFlags(CGEventRef e,int h=0){uint64_t x=h>=0x4F&&h<=0x52?0xA00000:(h>=0x3A&&h<=0x4E)||(h>=0x68&&h<=0x6F)?0x800000:(h>=0x53&&h<=0x63)||h==0x67?0x200000:0;CGEventSetFlags(e,(CGEventFlags)(flags|(caps?0x10000:0)|x|0x100));}
  void wake(){static uint64_t last=0;uint64_t t=nowUs();if(t-last>5000000){last=t;static IOPMAssertionID a=0;IOPMAssertionDeclareUserActivity(CFSTR("DeskLink input"),kIOPMUserActiveLocal,&a);}}
  void moveTo(double x,double y,double dx,double dy)override{wake();pos={x,y};if(loginMode)return loginMouse();CGEventType t=btn[0]?kCGEventLeftMouseDragged:btn[1]?kCGEventRightMouseDragged:(btn[2]||btn[3]||btn[4])?kCGEventOtherMouseDragged:kCGEventMouseMoved;
    CGEventRef e=CGEventCreateMouseEvent(src,t,pos,btn[0]?kCGMouseButtonLeft:btn[1]?kCGMouseButtonRight:kCGMouseButtonCenter);if(!e)return;
    CGEventSetIntegerValueField(e,kCGMouseEventDeltaX,lround(dx));CGEventSetIntegerValueField(e,kCGMouseEventDeltaY,lround(dy));setFlags(e);post(e);}
  void button(int b,bool k)override{btn[b]=k;wk.other();if(loginMode)return loginMouse();uint64_t t=nowUs();
    if(k){bool again=b==clickBtn&&t-clickAt<NSEvent.doubleClickInterval*1e6&&fabs(pos.x-clickPos.x)<5&&fabs(pos.y-clickPos.y)<5;clicks=again?clicks+1:1;clickAt=t;clickPos=pos;clickBtn=b;}
    CGEventType ty=b==0?(k?kCGEventLeftMouseDown:kCGEventLeftMouseUp):b==1?(k?kCGEventRightMouseDown:kCGEventRightMouseUp):(k?kCGEventOtherMouseDown:kCGEventOtherMouseUp);
    CGEventRef e=CGEventCreateMouseEvent(src,ty,pos,(CGMouseButton)b);if(!e)return;CGEventSetIntegerValueField(e,kCGMouseEventClickState,clicks);setFlags(e);post(e);}
  void wheel(int x,int y)override{static double ax=0,ay=0;ax-=x*.4;ay+=y*.4;int ix=(int)ax,iy=(int)ay;ax-=ix;ay-=iy;if(!ix&&!iy)return;
    CGEventRef e=CGEventCreateScrollWheelEvent(src,kCGScrollEventUnitPixel,2,iy,ix);if(e){setFlags(e);post(e);}}
  WinKeys wk;std::atomic<bool>winStyle{false};bool wkOn=false;
  void key(int h,bool k,bool rep)override{if(!wk.out){wk.out=[this](int h,bool k,bool r){macKey(h,k,r);};wk.act=winAct;wk.app=winFront;wk.typing=winTyping;wk.cutPending=winCutPending;wk.now=nowUs;}
    if(!wk.downs&&!wk.C()&&!wk.S()&&!wk.A()&&!wk.W())wkOn=winStyle&&!loginMode; // switch styles only while nothing is held
    if(!wkOn||h==0x39)return macKey(h,k,rep);if(h==0xE0||h==0xE3||h==0xE4||h==0xE7)h^=3; // the PC already swapped Ctrl and Win
    wk.key(h,k,rep);}
  // Caps Lock is remembered here: without a real keyboard macOS always answers that it is off, so it could never be turned off again.
  std::atomic<bool>caps{false};
  bool capsLight(int set){io_connect_t c=0;bool on=false;if(IOServiceOpen(IOServiceGetMatchingService(kIOMainPortDefault,IOServiceMatching(kIOHIDSystemClass)),mach_task_self(),kIOHIDParamConnectType,&c))return false;
    if(set>=0)IOHIDSetModifierLockState(c,1/*caps lock*/,set);IOHIDGetModifierLockState(c,1,&on);IOServiceClose(c);return on;}
  void setCaps(bool on){caps=on;capsLight(on);CGEventRef e=CGEventCreateKeyboardEvent(src,57,on);if(!e)return;CGEventSetType(e,kCGEventFlagsChanged);setFlags(e);post(e);}
  void syncCaps(){bool on=capsLight(-1);if(on)caps=true;else if(CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState)&kCGEventFlagMaskAlphaShift)setCaps(false);} // clears a Caps Lock that got stuck
  void macKey(int h,bool k,bool rep){if(h==0x39){if(k&&!rep)setCaps(!caps);return;}
    if(hid2mac[h]==255)return;
    static const uint64_t F[8]={0x40001,0x20002,0x80020,0x100008,0x42000,0x20004,0x80040,0x100010};
    if(h>=0xE0&&h<=0xE7){static bool dn[8];dn[h-0xE0]=k;uint64_t f=0;for(int i=0;i<8;i++)if(dn[i])f|=F[i];flags=f;}
    CGEventRef e=CGEventCreateKeyboardEvent(src,hid2mac[h],k);if(!e)return;setFlags(e,h);if(rep)CGEventSetIntegerValueField(e,kCGKeyboardEventAutorepeat,1);post(e);}
  void setCaptured(bool on)override{CGAssociateMouseAndMouseCursorPosition(!on);if(on)CGDisplayHideCursor(CGMainDisplayID());else CGDisplayShowCursor(CGMainDisplayID());}
  void warp(double x,double y)override{CGWarpMouseCursorPosition(CGPointMake(x,y));CGAssociateMouseAndMouseCursorPosition(true);}
  void pollClip(){NSPasteboard*p=NSPasteboard.generalPasteboard;if(p.changeCount==clipCount)return;clipCount=p.changeCount;
    if([p.types containsObject:@"org.nspasteboard.ConcealedType"]||[p.types containsObject:@"org.nspasteboard.TransientType"])return; // passwords stay here
    auto c=std::make_shared<Clip>();NSData*tiff=take(p,*c);send(c,tiff);}
  static NSData*take(NSPasteboard*p,Clip&x){Clip*c=&x;auto str=[&](NSData*d){return d?std::string((const char*)d.bytes,d.length):std::string();};
    for(NSURL*u in [p readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}]){const char*f=u.filePathURL.fileSystemRepresentation;if(f)c->files.push_back(f);}
    if(!c->files.empty())return nil;
    NSString*t=[p stringForType:NSPasteboardTypeString];c->text=t.UTF8String?:"";NSString*h=[p stringForType:NSPasteboardTypeHTML];c->html=h.UTF8String?:"";c->rtf=str([p dataForType:NSPasteboardTypeRTF]);
    bool link=t&&[t hasPrefix:@"http"]&&[t rangeOfCharacterFromSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].location==NSNotFound;NSData*tiff=nil; // Office adds a picture of the text: only send pictures that were copied as pictures
    if(!t.length||link){c->png=str([p dataForType:NSPasteboardTypePNG]);if(c->png.empty())tiff=[p dataForType:NSPasteboardTypeTIFF];}
    return tiff;}
  static void tiffToPng(NSData*t,Clip&c){NSData*d=[[NSBitmapImageRep imageRepWithData:t] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];if(d)c.png.assign((const char*)d.bytes,d.length);}
  void send(std::shared_ptr<Clip>c,NSData*tiff){static dispatch_queue_t q=dispatch_queue_create("clipboard",nullptr);dispatch_async(q,^{if(tiff)tiffToPng(tiff,*c);if(node&&!c->empty())node->localClip(c);});}
  std::string clipDir()override{return loginMode?"":[[NSSearchPathForDirectoriesInDomains(NSCachesDirectory,NSUserDomainMask,YES).firstObject stringByAppendingPathComponent:@"DeskLink/Clipboard"] fileSystemRepresentation];}
  static bool put(const Clip&c,NSPasteboard*p){[p clearContents];NSMutableArray*o=[NSMutableArray new];
    for(auto&f:c.files)[o addObject:[NSURL fileURLWithFileSystemRepresentation:f.c_str() isDirectory:NO relativeToURL:nil]];
    if(!o.count){NSPasteboardItem*i=[NSPasteboardItem new];auto add=[&](const std::string&s,NSPasteboardType t){if(!s.empty())[i setData:[NSData dataWithBytes:s.data() length:s.size()] forType:t];};add(c.text,NSPasteboardTypeString);add(c.html,NSPasteboardTypeHTML);add(c.rtf,NSPasteboardTypeRTF);add(c.png,NSPasteboardTypePNG);[o addObject:i];}
    return [p writeObjects:o];}
  void setClip(Clip&&x)override{if(loginMode)return;auto c=std::make_shared<Clip>(std::move(x));dispatch_async(dispatch_get_main_queue(),^{NSPasteboard*p=NSPasteboard.generalPasteboard;if(!put(*c,p))logf("clipboard: macOS refused the copy");clipCount=p.changeCount;});}
  void startStream(int w,int h,int fps)override{if(!awake)IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleDisplaySleep,kIOPMAssertionLevelOn,CFSTR("DeskLink remote desktop"),&awake);
    host.start(w,h,fps,[](double px){return node->videoBitrate(px);},[](std::vector<uint8_t>&&f,bool k,uint64_t ts){node->sendVideo(f.data(),f.size(),k,ts);},[](const uint8_t*p,size_t n){node->sendAudio(p,n);});}
  void stopStream()override{host.stop();if(awake){IOPMAssertionRelease(awake);awake=0;}}
  void requestKeyframe()override{host.keyframe();}
  void onVideo(std::vector<uint8_t>&&f,bool,uint64_t)override;
  void onAudio(const uint8_t*p,size_t n)override{if(win)audio.play(p,n);}
  void internet(int w)override{netReply=w;stateChanged();}
  std::atomic<int>netReply{0};
  void toggleViewer()override{if(loginMode)return;dispatch_async(dispatch_get_main_queue(),^{[app performSelector:@selector(toggleViewer:) withObject:nil];});}
  void stateChanged()override{if(loginMode)return;dispatch_async(dispatch_get_main_queue(),^{[app performSelector:@selector(refresh)];});}
};
static Mac*mac;
static void watchScreens(){CGDisplayRegisterReconfigurationCallback([](CGDirectDisplayID,CGDisplayChangeSummaryFlags f,void*){if(!(f&kCGDisplayBeginConfigurationFlag))mac->refresh();},nullptr);}

@implementation View
-(instancetype)initWithFrame:(NSRect)r{self=[super initWithFrame:r];self.wantsLayer=YES;self.layer.backgroundColor=NSColor.blackColor.CGColor;video=[AVSampleBufferDisplayLayer new];video.videoGravity=AVLayerVideoGravityResizeAspect;[self.layer addSublayer:video];
  closeB=[NSButton buttonWithTitle:T(@"✕  Close this screen",@"✕  اقفل الشاشة") target:nil action:nil];closeB.bezelStyle=NSBezelStyleRounded;closeB.controlSize=NSControlSizeLarge;closeB.bezelColor=NSColor.systemRedColor;closeB.contentTintColor=NSColor.whiteColor;closeB.translatesAutoresizingMaskIntoConstraints=NO;closeB.refusesFirstResponder=YES;[self addSubview:closeB];
  [closeB.centerXAnchor constraintEqualToAnchor:self.centerXAnchor].active=YES;[closeB.topAnchor constraintEqualToAnchor:self.safeAreaLayoutGuide.topAnchor constant:10].active=YES;showUntil=nowUs()+6000000;return self;}
-(void)tick{closeB.hidden=nowUs()>showUntil;}
-(void)layout{[super layout];[CATransaction begin];[CATransaction setDisableActions:YES];video.frame=self.bounds;[CATransaction commit];}
-(BOOL)acceptsFirstResponder{return YES;}-(BOOL)acceptsFirstMouse:(NSEvent*)e{return YES;}
-(void)updateTrackingAreas{for(NSTrackingArea*a in self.trackingAreas)[self removeTrackingArea:a];[self addTrackingArea:[[NSTrackingArea alloc]initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingActiveInKeyWindow|NSTrackingInVisibleRect owner:self userInfo:nil]];[super updateTrackingAreas];}
-(void)at:(NSEvent*)e{NSPoint p=[self convertPoint:e.locationInWindow fromView:nil];NSRect r=self.bounds;if(p.y>r.size.height-70){showUntil=nowUs()+2500000;closeB.hidden=NO;} // move to the top edge to bring the button back
  if(mac->annexb.fmt){CMVideoDimensions z=CMVideoFormatDescriptionGetDimensions(mac->annexb.fmt);if(z.width)r=AVMakeRectWithAspectRatioInsideRect(CGSizeMake(z.width,z.height),r);}
  node->viewerMove((p.x-r.origin.x)/r.size.width,1-(p.y-r.origin.y)/r.size.height);}
-(void)mouseMoved:(NSEvent*)e{[self at:e];}-(void)mouseDragged:(NSEvent*)e{[self at:e];}-(void)rightMouseDragged:(NSEvent*)e{[self at:e];}-(void)otherMouseDragged:(NSEvent*)e{[self at:e];}
-(void)mouseDown:(NSEvent*)e{[self at:e];node->viewerButton(0,true);}-(void)mouseUp:(NSEvent*)e{[self at:e];node->viewerButton(0,false);}
-(void)rightMouseDown:(NSEvent*)e{[self at:e];node->viewerButton(1,true);}-(void)rightMouseUp:(NSEvent*)e{node->viewerButton(1,false);}
-(void)otherMouseDown:(NSEvent*)e{if(e.buttonNumber<5)node->viewerButton((int)e.buttonNumber,true);}-(void)otherMouseUp:(NSEvent*)e{if(e.buttonNumber<5)node->viewerButton((int)e.buttonNumber,false);}
-(void)scrollWheel:(NSEvent*)e{double k=e.hasPreciseScrollingDeltas?2.5:25;node->viewerWheel((int)lround(-e.scrollingDeltaX*k),(int)lround(e.scrollingDeltaY*k));}
-(void)keyDown:(NSEvent*)e{}
@end
void Mac::onVideo(std::vector<uint8_t>&&f,bool,uint64_t){View*v=view;if(!v)return;CMSampleBufferRef sb=annexb.convert(f);if(!sb)return;
  if(v->video.status==AVQueuedSampleBufferRenderingStatusFailed){[v->video flush];node->askKeyframe();}
  [v->video enqueueSampleBuffer:sb];CFRelease(sb);}

static CGEventRef onTap(CGEventTapProxy,CGEventType t,CGEventRef e,void*){
  if(t==kCGEventTapDisabledByTimeout||t==kCGEventTapDisabledByUserInput){CGEventTapEnable(tap,true);return e;}
  if(CGEventGetIntegerValueField(e,kCGEventSourceUserData)==MARK)return e;
  bool eat=false;
  switch(t){
  case kCGEventMouseMoved:case kCGEventLeftMouseDragged:case kCGEventRightMouseDragged:case kCGEventOtherMouseDragged:{CGPoint p=CGEventGetLocation(e);
    eat=node->localMove(p.x,p.y,CGEventGetDoubleValueField(e,kCGMouseEventDeltaX),CGEventGetDoubleValueField(e,kCGMouseEventDeltaY));break;}
  case kCGEventLeftMouseDown:eat=node->localButton(0,true);break;case kCGEventLeftMouseUp:eat=node->localButton(0,false);break;
  case kCGEventRightMouseDown:eat=node->localButton(1,true);break;case kCGEventRightMouseUp:eat=node->localButton(1,false);break;
  case kCGEventOtherMouseDown:case kCGEventOtherMouseUp:eat=node->localButton((int)CGEventGetIntegerValueField(e,kCGMouseEventButtonNumber),t==kCGEventOtherMouseDown);break;
  case kCGEventScrollWheel:{double y=CGEventGetIntegerValueField(e,kCGScrollWheelEventPointDeltaAxis1),x=CGEventGetIntegerValueField(e,kCGScrollWheelEventPointDeltaAxis2);
    if(!CGEventGetIntegerValueField(e,kCGScrollWheelEventIsContinuous)){y=CGEventGetIntegerValueField(e,kCGScrollWheelEventDeltaAxis1)*48;x=CGEventGetIntegerValueField(e,kCGScrollWheelEventDeltaAxis2)*48;}
    eat=node->localWheel((int)(-x*2.5),(int)(y*2.5));break;}
  case kCGEventKeyDown:case kCGEventKeyUp:{int c=(int)CGEventGetIntegerValueField(e,kCGKeyboardEventKeycode);if(c<128)eat=node->localKey(MAC2HID[c],t==kCGEventKeyDown,CGEventGetIntegerValueField(e,kCGKeyboardEventAutorepeat));break;}
  case kCGEventFlagsChanged:{int c=(int)CGEventGetIntegerValueField(e,kCGKeyboardEventKeycode);uint64_t f=CGEventGetFlags(e);if(c==57)mac->caps=(f&kCGEventFlagMaskAlphaShift)!=0;if(c>127||!MAC2HID[c])break;int h=MAC2HID[c];
    if(h==0x39){eat=node->localKey(h,true,false);node->localKey(h,false,false);break;}
    if(h<0xE0||h>0xE7)break;static const uint64_t B[8]={1,2,0x20,8,0x2000,4,0x40,0x10};eat=node->localKey(h,f&B[h-0xE0],false);break;}
  default:break;}
  return eat?nullptr:e;}
static bool startTap(){if(tap)return true;CGEventMask m=0;for(int t:{(int)kCGEventMouseMoved,(int)kCGEventLeftMouseDragged,(int)kCGEventRightMouseDragged,(int)kCGEventOtherMouseDragged,(int)kCGEventLeftMouseDown,(int)kCGEventLeftMouseUp,(int)kCGEventRightMouseDown,(int)kCGEventRightMouseUp,(int)kCGEventOtherMouseDown,(int)kCGEventOtherMouseUp,(int)kCGEventScrollWheel,(int)kCGEventKeyDown,(int)kCGEventKeyUp,(int)kCGEventFlagsChanged})m|=CGEventMaskBit(t);
  tap=CGEventTapCreate(kCGHIDEventTap,kCGHeadInsertEventTap,kCGEventTapOptionDefault,m,onTap,nullptr);if(!tap)return false;
  std::thread([]{pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);CFRunLoopSourceRef s=CFMachPortCreateRunLoopSource(nullptr,tap,0);CFRunLoopAddSource(CFRunLoopGetCurrent(),s,kCFRunLoopCommonModes);CGEventTapEnable(tap,true);CFRunLoopRun();}).detach();
  logf("keyboard and mouse access is on");return true;}

@implementation App{NSStatusItem*item;NSTimer*timer;id activity;NSWindow*mw;NSTextField*st,*dt,*permL;NSButton*vb,*stopB,*eb,*sb,*kb,*lb,*nb,*bb,*p1,*p2;NSTextField*nt,*ct;int netAsked,netColor;bool netRenewed;uint64_t netAt;NSPopUpButton*side;}
-(NSTextField*)text:(NSString*)s size:(CGFloat)z bold:(BOOL)b{NSTextField*t=[NSTextField wrappingLabelWithString:s];t.font=b?[NSFont boldSystemFontOfSize:z]:[NSFont systemFontOfSize:z];t.selectable=NO;t.preferredMaxLayoutWidth=400;return t;}
-(void)buildWindow{bool rtl=[NSLocale.preferredLanguages.firstObject hasPrefix:@"ar"];
  st=[self text:@"" size:20 bold:YES];dt=[self text:@"" size:13 bold:NO];dt.textColor=NSColor.secondaryLabelColor;ct=[self text:@"" size:12 bold:NO];ct.hidden=YES;
  vb=[NSButton buttonWithTitle:T(@"Open the other computer's screen",@"افتح شاشة الجهاز التاني") target:self action:@selector(toggleViewer:)];vb.controlSize=NSControlSizeLarge;vb.keyEquivalent=@"\r";
  permL=[self text:T(@"This Mac still needs your permission:",@"الماك لسه محتاج موافقتك:") size:13 bold:YES];
  p1=[NSButton buttonWithTitle:T(@"Allow mouse and keyboard…",@"اسمح بالماوس والكيبورد…") target:self action:@selector(perm:)];p2=[NSButton buttonWithTitle:T(@"Allow showing this Mac's screen…",@"اسمح بعرض شاشة الماك…") target:self action:@selector(perm2:)];
  side=[NSPopUpButton new];[side addItemsWithTitles:@[T(@"Right",@"يمين"),T(@"Left",@"شمال"),T(@"Above",@"فوق"),T(@"Below",@"تحت")]];side.target=self;side.action=@selector(sidePick:);NSStackView*row=[NSStackView stackViewWithViews:@[[self text:T(@"The other computer is on the:",@"مكان الجهاز التاني:") size:13 bold:NO],side]];
  eb=[NSButton checkboxWithTitle:T(@"Move the mouse across the screen edge",@"تنقّل بالماوس من حافة الشاشة") target:self action:@selector(edge:)];kb=[NSButton checkboxWithTitle:T(@"Windows shortcuts when the PC controls this Mac",@"اختصارات الويندوز لما الويندوز يتحكم في الماك") target:self action:@selector(winKeys:)];sb=[NSButton checkboxWithTitle:T(@"Swap ⌘ and Ctrl between Mac and Windows",@"بدّل ⌘ مع Ctrl بين الماك والويندوز") target:self action:@selector(swap:)];lb=[NSButton checkboxWithTitle:T(@"Start at login",@"يشتغل مع بداية الجهاز") target:self action:@selector(login:)];
  nb=[NSButton buttonWithTitle:@"" target:self action:@selector(netToggle:)];nb.controlSize=NSControlSizeLarge;nb.image=[NSImage imageWithSystemSymbolName:@"network" accessibilityDescription:nil];nb.imagePosition=NSImageLeading;nt=[self text:@"" size:12 bold:NO];nt.textColor=NSColor.secondaryLabelColor;
  bb=[NSButton checkboxWithTitle:T(@"Work before sign-in (asks for this Mac's password)",@"اشتغل قبل تسجيل الدخول (هيطلب باسورد الماك)") target:self action:@selector(bootToggle:)];
  stopB=[NSButton buttonWithTitle:T(@"Stop showing this Mac's screen",@"وقف عرض شاشة الماك") target:self action:@selector(stopHost:)];
  NSTextField*h=[self text:T(@"⌃⌥R  opens or closes the other screen\n⌃⌥X  returns control here\n⌃⌥L  turns edge crossing on or off",@"⌃⌥R  فتح وقفل شاشة الجهاز التاني\n⌃⌥X  رجوع التحكم هنا\n⌃⌥L  تشغيل ووقف التنقل من الحافة") size:12 bold:NO];h.textColor=NSColor.secondaryLabelColor;
  NSButton*x=[NSButton buttonWithTitle:T(@"Save files for the Windows PC…",@"احفظ ملفات جهاز الويندوز…") target:self action:@selector(exportWin:)],*g=[NSButton buttonWithTitle:T(@"Show log",@"افتح السجل") target:self action:@selector(showLog:)];NSStackView*row2=[NSStackView stackViewWithViews:@[x,g]];
  NSStackView*v=[NSStackView stackViewWithViews:@[st,dt,ct,vb,stopB,nb,nt,permL,p1,p2,row,eb,sb,kb,lb,bb,h,row2]];v.orientation=NSUserInterfaceLayoutOrientationVertical;v.alignment=NSLayoutAttributeLeading;v.spacing=12;v.edgeInsets=NSEdgeInsetsMake(24,24,24,24);v.detachesHiddenViews=YES;
  [v.widthAnchor constraintEqualToConstant:448].active=YES;
  if(rtl)for(NSView*q in @[v,row,row2,st,dt,permL,h,eb,sb,lb,bb,nb,nt,side])q.userInterfaceLayoutDirection=NSUserInterfaceLayoutDirectionRightToLeft;
  if(rtl)for(NSTextField*q in @[st,dt,ct,permL,h,nt]){q.alignment=NSTextAlignmentRight;q.baseWritingDirection=NSWritingDirectionRightToLeft;}
  for(NSView*q in @[st,dt,ct,vb,nb,h])[q.widthAnchor constraintEqualToConstant:400].active=YES;
  mw=[[NSWindow alloc]initWithContentRect:NSMakeRect(0,0,448,500) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];mw.title=[NSString stringWithFormat:@"Horizons Connect %d.%d",APP_VERSION/10,APP_VERSION%10];mw.releasedWhenClosed=NO;mw.contentView=v;[self refresh];[mw setContentSize:v.fittingSize];[mw center];
  NSMenu*bar=[NSMenu new],*am=[NSMenu new];[bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu=am;[am addItemWithTitle:T(@"Show window",@"اظهر الشباك") action:@selector(showMain:) keyEquivalent:@"0"].target=self;[am addItemWithTitle:T(@"Close window",@"اقفل الشباك") action:@selector(performClose:) keyEquivalent:@"w"];[am addItem:NSMenuItem.separatorItem];[am addItemWithTitle:T(@"Quit Horizons Connect",@"خروج من Horizons Connect") action:@selector(terminate:) keyEquivalent:@"q"];NSApp.mainMenu=bar;}
-(void)showMain:(id)x{[self refresh];[NSApp activateIgnoringOtherApps:YES];[mw makeKeyAndOrderFront:nil];}
-(BOOL)applicationShouldHandleReopen:(NSApplication*)a hasVisibleWindows:(BOOL)f{if(!win)[self showMain:nil];return NO;}
-(void)stopHost:(id)x{node->endHosting();}
static bool cableHasInternetAddress(){bool r=false;ifaddrs*l=nullptr;if(!getifaddrs(&l)){for(auto*i=l;i;i=i->ifa_next)if(i->ifa_addr&&i->ifa_addr->sa_family==AF_INET&&if_nametoindex(i->ifa_name)==node->linkIndex()){uint32_t a=ntohl(((sockaddr_in*)i->ifa_addr)->sin_addr.s_addr);if(a>>16!=0xA9FE)r=true;}freeifaddrs(l);}return r;}
-(void)netToggle:(id)x{NSUserDefaults*u=NSUserDefaults.standardUserDefaults;[u setBool:![u boolForKey:@"net"] forKey:@"net"];netRenewed=false;[self refreshWindow];}
-(void)netTick{ // ticked: the PC shares its internet with this Mac; unticked: it stops
  bool opt=[NSUserDefaults.standardUserDefaults boolForKey:@"net"],up=node->connected()&&node->wired();uint64_t t=nowUs();
  if(!up){if(t-netAt>45000000)netAsked=-1;return;} // -1: not known what the PC is doing
  if(node->peerVersion()<13)return;
  if(netAsked==2&&t-netAt>45000000&&!cableHasInternetAddress())netAsked=0;
  if(opt&&netAsked<=0){netAsked=1;netAt=t;mac->netReply=0;node->sendNet(NET_ON);logf("asking the PC to share its internet");}
  else if(netAsked&&!opt){netAsked=0;mac->netReply=0;node->sendNet(NET_OFF);logf("internet over the cable is off");}
  else if(netAsked==1&&mac->netReply==NET_OK&&t-netAt>12000000){if(cableHasInternetAddress())logf("this Mac has an internet address on the cable");else if(!netRenewed){netRenewed=true;node->sendNet(NET_RENEW);}netAsked=2;netAt=t;}}
static NSString*bootScript(bool on,int side){NSString*sh;
  if(on){NSString*tmp=[NSTemporaryDirectory() stringByAppendingPathComponent:@"local.desklink.login.plist"];
    NSDictionary*d=@{@"Label":@"local.desklink.login",@"ProgramArguments":@[LOGIN_DIR@"/Horizons Connect.app/Contents/MacOS/HorizonsConnect",@"--login"],@"LimitLoadToSessionType":@"LoginWindow",@"RunAtLoad":@YES,@"KeepAlive":@YES,@"ProcessType":@"Interactive"};if(![d writeToFile:tmp atomically:YES])return nil;
    auto q=[](NSString*s){return [NSString stringWithFormat:@"'%@'",[s stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"]];};
    sh=[NSString stringWithFormat:@"set -e; D=%@; mkdir -p \"$D\"; rm -rf \"$D/Horizons Connect.app\"; ditto %@ \"$D/Horizons Connect.app\"; install -m 600 -o root -g wheel %@ \"$D/desklink.key\"; printf %d > \"$D/side\"; chown -R root:wheel \"$D\"; chmod 755 \"$D\"; chmod -R go-w \"$D\"; install -m 644 -o root -g wheel %@ %@",q(LOGIN_DIR),q(NSBundle.mainBundle.bundlePath),q([support() stringByAppendingPathComponent:@"desklink.key"]),side,q(tmp),q(LOGIN_PLIST)];}
  else sh=[NSString stringWithFormat:@"rm -f '%@'; rm -rf '%@'",LOGIN_PLIST,LOGIN_DIR];
  NSString*esc=[[sh stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"] stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];return [NSString stringWithFormat:@"do shell script \"%@\" with prompt \"%@\" with administrator privileges",esc,on?@"Horizons Connect wants to start before sign-in.":@"Horizons Connect wants to stop starting before sign-in."];} // macOS asks for the password itself
static bool bootOld(){static bool old=[NSFileManager.defaultManager fileExistsAtPath:LOGIN_PLIST]&&![NSFileManager.defaultManager contentsEqualAtPath:LOGIN_DIR@"/Horizons Connect.app/Contents/MacOS/HorizonsConnect" andPath:NSBundle.mainBundle.executablePath];return old&&!bootDone;}
-(void)bootToggle:(id)x{bool on=bootOld()||![NSFileManager.defaultManager fileExistsAtPath:LOGIN_PLIST];[self refreshWindow];NSString*as=bootScript(on,(int)node->config().peerSide);if(!as)return;NSTask*t=[NSTask new];t.executableURL=[NSURL fileURLWithPath:@"/usr/bin/osascript"];
  t.arguments=@[@"-e",as];
  t.terminationHandler=^(NSTask*k){if(!k.terminationStatus)bootDone=true;logf(k.terminationStatus?"start before sign-in was not changed":"start before sign-in is now %s",on?"on":"off");dispatch_async(dispatch_get_main_queue(),^{[self refreshWindow];});};NSError*e=nil;if(![t launchAndReturnError:&e])logf("%s",e.localizedDescription.UTF8String);}
-(void)sidePick:(id)x{node->setPeerSide(Edge(side.indexOfSelectedItem&3));}
-(void)refreshWindow{if(!mw)return;Config c=node->config();bool up=node->connected();st.stringValue=up?[NSString stringWithFormat:@"%@ %s",T(@"● Connected to",@"● متصل بـ"),node->peerName().c_str()]:T(@"○ Looking for the other computer…",@"○ بيدوّر على الجهاز التاني…");st.textColor=up?NSColor.systemGreenColor:NSColor.systemOrangeColor;
  dt.stringValue=up?[NSString stringWithFormat:@"%@  ·  %u Mbit/s  ·  %.1f ms  ·  %@",node->wired()?T(@"Cable",@"كابل"):@"Wi-Fi",node->linkMbps(),node->rttUs()/1000.,node->peerVersion()>=16/* older copies cannot share files */?[NSString stringWithFormat:@"Windows %d.%d",node->peerVersion()/10,node->peerVersion()%10]:T(@"⚠︎ update the Windows copy",@"⚠︎ حدّث نسخة الويندوز")]:T(@"Connect the network cable and open Horizons Connect on the Windows PC.",@"وصّل كابل النت وافتح Horizons Connect على الويندوز.");
  vb.enabled=up||win;vb.title=win?T(@"Close the other computer's screen",@"اقفل شاشة الجهاز التاني"):T(@"Open the other computer's screen",@"افتح شاشة الجهاز التاني");bool opt=[NSUserDefaults.standardUserDefaults boolForKey:@"net"];nb.title=opt?T(@"Stop internet over the cable",@"وقف النت عبر الكابل"):T(@"Get internet from the PC over the cable",@"شغّل النت من الويندوز عبر الكابل");nb.enabled=up||opt;bb.state=[NSFileManager.defaultManager fileExistsAtPath:LOGIN_PLIST];bb.title=bootOld()?T(@"⚠︎ Work before sign-in: click to update it",@"⚠︎ اشتغل قبل تسجيل الدخول: دوس عشان يتحدّث"):T(@"Work before sign-in (asks for this Mac's password)",@"اشتغل قبل تسجيل الدخول (هيطلب باسورد الماك)");
  int wasNet=netColor;nt.stringValue=!opt?@"":!up?T(@"Waiting for the PC…",@"في انتظار الويندوز…"):netAsked<=0?(node->peerVersion()<13?T(@"Needs version 1.3 on Windows.",@"محتاج نسخة 1.3 على الويندوز."):T(@"Connecting…",@"بيوصّل…")):mac->netReply==NET_FAILED?T(@"✕ Windows could not share its internet. See the log.",@"✕ الويندوز ماقدرش يشارك النت. بص في السجل."):cableHasInternetAddress()?T(@"● Internet is on over the cable",@"● النت شغال عبر الكابل"):T(@"Connecting…",@"بيوصّل…");
  netColor=[nt.stringValue hasPrefix:@"●"]?1:[nt.stringValue hasPrefix:@"✕"]?2:0;if(netColor!=wasNet)nt.textColor=netColor==1?NSColor.systemGreenColor:netColor==2?NSColor.systemRedColor:NSColor.secondaryLabelColor;
  if(stopB.hidden==node->streaming()||nt.hidden!=(nt.stringValue.length==0)){stopB.hidden=!node->streaming();nt.hidden=nt.stringValue.length==0;[mw setContentSize:mw.contentView.fittingSize];}eb.state=c.edgeSwitch;sb.state=c.swapMods;kb.state=mac->winStyle;lb.state=SMAppService.mainAppService.status==SMAppServiceStatusEnabled;[side selectItemAtIndex:c.peerSide];bool a=tap!=nullptr,b=CGPreflightScreenCaptureAccess();if(p1.hidden!=a||p2.hidden!=b||permL.hidden!=(a&&b)){p1.hidden=a;p2.hidden=b;permL.hidden=a&&b;[mw setContentSize:mw.contentView.fittingSize];}}
-(void)applicationDidFinishLaunching:(NSNotification*)n{
  activity=[NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep|NSActivityLatencyCritical reason:@"Low-latency input"];NSEvent.mouseCoalescingEnabled=NO;
  // lets a background app hide the cursor
  typedef int(*Conn)(void);typedef int(*Prop)(int,int,CFStringRef,CFTypeRef);auto c=(Conn)dlsym(RTLD_DEFAULT,"_CGSDefaultConnection");auto p=(Prop)dlsym(RTLD_DEFAULT,"CGSSetConnectionProperty");if(c&&p)p(c(),c(),CFSTR("SetsCursorInBackground"),kCFBooleanTrue);
  NSUserDefaults*u=NSUserDefaults.standardUserDefaults;[u registerDefaults:@{@"side":@0,@"swap":@YES,@"edge":@YES,@"net":@NO,@"winkeys":@YES}];
  Config cfg;if(!loadKey(cfg.key)){logf("no pairing key");}cfg.peerSide=Edge([u integerForKey:@"side"]&3);cfg.swapMods=[u boolForKey:@"swap"];cfg.edgeSwitch=[u boolForKey:@"edge"];cfg.name=NSHost.currentHost.localizedName.UTF8String?:"Mac";
  // a newer copy replaces the one that is running
  NSArray*old=[NSRunningApplication runningApplicationsWithBundleIdentifier:NSBundle.mainBundle.bundleIdentifier?:@""];for(NSRunningApplication*r in old)if(r.processIdentifier!=getpid()){[r terminate];for(int i=0;i<60&&kill(r.processIdentifier,0)==0;i++)usleep(50000);}
  mac=new Mac;node=new Node(*mac,cfg);bool ok=false;for(int i=0;i<40&&!(ok=node->start());i++)usleep(250000);if(!ok){ // the sign-in copy may still be letting go of the port
    NSAlert*a=[NSAlert new];a.messageText=T(@"Horizons Connect is already running.",@"Horizons Connect شغال بالفعل.");[a runModal];[NSApp terminate:nil];return;}
  watchScreens();winActionsStart();mac->syncCaps();mac->winStyle=[u boolForKey:@"winkeys"];
  item=[NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];item.menu=[NSMenu new];item.menu.delegate=self;[self refresh];
  if(!AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)@{(__bridge id)kAXTrustedCheckOptionPrompt:@YES}))logf("waiting for Accessibility permission");
  if(!CGPreflightScreenCaptureAccess())CGRequestScreenCaptureAccess();
  if(![u boolForKey:@"loginAsked"]){[u setBool:YES forKey:@"loginAsked"];NSError*e=nil;if(![SMAppService.mainAppService registerAndReturnError:&e])logf("start at login failed: %s",e.localizedDescription.UTF8String);}
  NSString*here=NSBundle.mainBundle.bundlePath;SMAppService*ls=SMAppService.mainAppService;if(ls.status==SMAppServiceStatusEnabled&&![[u stringForKey:@"loginPath"] isEqual:here]){[ls unregisterAndReturnError:nil];[ls registerAndReturnError:nil];}[u setObject:here forKey:@"loginPath"];
  NSAppleEventDescriptor*ev=NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;bool atLogin=ev.eventID==kAEOpenApplication&&[ev paramDescriptorForKeyword:keyAEPropData].enumCodeValue==keyAELaunchedAsLogInItem;netAsked=-1;[self buildWindow];if([u boolForKey:@"testViewer"])[NSTimer scheduledTimerWithTimeInterval:3 repeats:NO block:^(NSTimer*){[self toggleViewer:nil];[NSTimer scheduledTimerWithTimeInterval:9 repeats:NO block:^(NSTimer*){logf("test: %s",win?"viewer open, pressing its close button":"viewer did not open");if(view)[view->closeB performClick:nil];[NSTimer scheduledTimerWithTimeInterval:2 repeats:NO block:^(NSTimer*){logf("test: viewer is %s",win?"STILL OPEN":"closed");}];}];}];if(!atLogin)[self showMain:nil];
  timer=[NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer*){[view tick];[self netTick];headlessTick(false);mac->host.check();if(!tap&&AXIsProcessTrusted()&&startTap())[self refresh];[self title];}];mac->clipCount=NSPasteboard.generalPasteboard.changeCount-1;[NSTimer scheduledTimerWithTimeInterval:.12 repeats:YES block:^(NSTimer*){mac->pollClip();}];logf("started");}
-(void)refresh{bool up=node->connected();item.button.image=[NSImage imageWithSystemSymbolName:up?(node->controlling()?@"cursorarrow.motionlines":@"rectangle.connected.to.line.below"):@"cable.connector.slash" accessibilityDescription:@"Horizons Connect"];if(!item.button.image)item.button.title=up?@"DL ●":@"DL ○";
  Config c=node->config();NSUserDefaults*u=NSUserDefaults.standardUserDefaults;[u setInteger:c.peerSide forKey:@"side"];[u setBool:c.edgeSwitch forKey:@"edge"];[u setBool:c.swapMods forKey:@"swap"];if(!up&&win)[self title];[self refreshWindow];}
-(void)clipTick{ClipStatus s=node->clipStatus();bool big=s.what&&s.total>5000000;int pc=big?(int)(s.done*100/s.total):-1;static int was=-1;if(pc==was)return;was=pc;item.button.title=big?[NSString stringWithFormat:@" %d%%",pc]:@"";
  ct.stringValue=!big?@"":[NSString stringWithFormat:s.what==ClipStatus::SENDING?T(@"Sending what you copied: %d%% of %.0f MB",@"بيبعت اللي نسخته: %d%% من %.0f ميجا"):T(@"Receiving a copy: %d%% of %.0f MB. Paste when it finishes.",@"بيستلم نسخة: %d%% من %.0f ميجا. الصق لما يخلص."),pc,s.total/1e6];if(ct.hidden==big){ct.hidden=!big;[mw setContentSize:mw.contentView.fittingSize];}}
-(void)title{[self clipTick];if(mw.visible)[self refreshWindow];if(win)win.title=node->connected()?[NSString stringWithFormat:@"%s — %.1f ms — ⌃⌥R",node->peerName().c_str(),node->rttUs()/1000.]:T(@"Waiting for the other computer…",@"في انتظار الجهاز التاني…");}
-(NSMenuItem*)add:(NSString*)t sel:(SEL)s to:(NSMenu*)m on:(BOOL)on{NSMenuItem*i=[m addItemWithTitle:t action:s keyEquivalent:@""];i.target=self;i.state=on?NSControlStateValueOn:NSControlStateValueOff;return i;}
-(void)menuNeedsUpdate:(NSMenu*)m{[m removeAllItems];Config c=node->config();bool up=node->connected();
  NSString*s=up?[NSString stringWithFormat:@"%@ %s — %@ — %.1f ms",T(@"Connected:",@"متصل:"),node->peerName().c_str(),node->wired()?T(@"cable",@"كابل"):@"Wi-Fi",node->rttUs()/1000.]:T(@"Looking for the other computer…",@"بيدوّر على الجهاز التاني…");[m addItemWithTitle:s action:nil keyEquivalent:@""];
  if(!tap)[self add:T(@"⚠︎ Allow keyboard and mouse control…",@"⚠︎ اسمح بالتحكم في الماوس والكيبورد…") sel:@selector(perm:) to:m on:NO];
  if(!CGPreflightScreenCaptureAccess())[self add:T(@"⚠︎ Allow showing this Mac's screen…",@"⚠︎ اسمح بعرض شاشة الماك…") sel:@selector(perm2:) to:m on:NO];
  [self add:T(@"Show window",@"اظهر الشباك") sel:@selector(showMain:) to:m on:NO];[m addItem:NSMenuItem.separatorItem];NSMenuItem*r=[self add:T(@"Remote desktop  (⌃⌥R)",@"افتح شاشة الجهاز التاني  (⌃⌥R)") sel:@selector(toggleViewer:) to:m on:win!=nil];if(!up&&!win){r.action=nil;}
  [self add:T(@"Cross at the screen edge  (⌃⌥L)",@"التنقل من حافة الشاشة  (⌃⌥L)") sel:@selector(edge:) to:m on:c.edgeSwitch];
  NSMenu*sm=[NSMenu new];NSString*names[4]={T(@"Right",@"يمين"),T(@"Left",@"شمال"),T(@"Above",@"فوق"),T(@"Below",@"تحت")};for(int i=0;i<4;i++)[self add:names[i] sel:@selector(side:) to:sm on:c.peerSide==i].tag=i;
  [m addItemWithTitle:T(@"The other computer is on the",@"مكان الجهاز التاني") action:nil keyEquivalent:@""].submenu=sm;
  [self add:T(@"Swap ⌘ and Ctrl between Mac and Windows",@"بدّل ⌘ مع Ctrl بين الماك والويندوز") sel:@selector(swap:) to:m on:c.swapMods];
  [self add:T(@"Windows shortcuts when the PC controls this Mac",@"اختصارات الويندوز لما الويندوز يتحكم في الماك") sel:@selector(winKeys:) to:m on:mac->winStyle];
  [self add:T(@"Start at login",@"يشتغل مع بداية الجهاز") sel:@selector(login:) to:m on:SMAppService.mainAppService.status==SMAppServiceStatusEnabled];
  [m addItem:NSMenuItem.separatorItem];[self add:T(@"Save files for the Windows PC…",@"احفظ ملفات جهاز الويندوز…") sel:@selector(exportWin:) to:m on:NO];[self add:T(@"Show log",@"افتح السجل") sel:@selector(showLog:) to:m on:NO];[self add:T(@"Quit",@"خروج") sel:@selector(quit:) to:m on:NO];}
-(void)perm:(id)x{[NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"]];}
-(void)perm2:(id)x{[NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"]];}
-(void)edge:(id)x{node->setEdgeSwitch(!node->config().edgeSwitch);}-(void)side:(NSMenuItem*)i{node->setPeerSide(Edge(i.tag));}-(void)winKeys:(id)x{mac->winStyle=!mac->winStyle;[NSUserDefaults.standardUserDefaults setBool:mac->winStyle forKey:@"winkeys"];[self refresh];}-(void)swap:(id)x{node->setSwapMods(!node->config().swapMods);[self refresh];}
-(void)login:(id)x{SMAppService*s=SMAppService.mainAppService;NSError*e=nil;BOOL ok=s.status==SMAppServiceStatusEnabled?[s unregisterAndReturnError:&e]:[s registerAndReturnError:&e];if(!ok)logf("login item: %s",e.localizedDescription.UTF8String);}
-(void)showLog:(id)x{[NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:[support() stringByAppendingPathComponent:@"log.txt"]]];}-(void)quit:(id)x{[NSApp terminate:nil];}
-(void)exportWin:(id)x{[NSApp activateIgnoringOtherApps:YES];NSOpenPanel*p=[NSOpenPanel openPanel];p.canChooseDirectories=YES;p.canChooseFiles=NO;p.canCreateDirectories=YES;p.message=T(@"Choose a USB drive or folder.",@"اختار فلاشة أو فولدر.");if([p runModal]!=NSModalResponseOK)return;
  NSString*e=exportTo(p.URL.path);NSAlert*a=[NSAlert new];a.messageText=e?:T(@"Saved. On Windows, copy the HorizonsConnect-Windows folder to the PC and open HorizonsConnect.exe. The folder contains your private pairing key, so do not share it.",@"اتحفظ. انقل فولدر HorizonsConnect-Windows للويندوز وافتح HorizonsConnect.exe. الفولدر فيه مفتاح الربط الخاص بيك، فماتشاركوش مع حد.");[a runModal];}
-(void)toggleViewer:(id)x{if(win){[win close];return;}node->endHosting();if(!node->connected())return;
  NSScreen*s=NSScreen.mainScreen;NSSize z=[s convertRectToBacking:s.frame].size;win=[[NSWindow alloc]initWithContentRect:NSInsetRect(s.visibleFrame,80,60) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable|NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];
  win.releasedWhenClosed=NO;win.delegate=self;win.collectionBehavior=NSWindowCollectionBehaviorFullScreenPrimary;view=[[View alloc]initWithFrame:win.contentView.bounds];view->closeB.target=self;view->closeB.action=@selector(toggleViewer:);win.contentView=view;
  node->openViewer((int)z.width,(int)z.height,(int)s.maximumFramesPerSecond);[NSApp activateIgnoringOtherApps:YES];[win makeKeyAndOrderFront:nil];[win makeFirstResponder:view];[win toggleFullScreen:nil];[self title];}
-(void)windowDidBecomeKey:(NSNotification*)n{node->setViewerFocus(true);}-(void)windowDidResignKey:(NSNotification*)n{node->setViewerFocus(false);}
-(void)windowWillClose:(NSNotification*)n{node->closeViewer();view=nil;win.delegate=nil;win=nil;mac->audio.stop();[self refresh];}
-(void)applicationWillTerminate:(NSNotification*)n{if(node){node->returnControl();node->closeViewer();node->stop();}}
@end
static int headlessTest(){ // pretend there is no monitor: virtual screen, picture from it, then back to normal
  [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyAccessory];static ScreenHost h;static std::atomic<int>out{0};static CGDirectDisplayID was=CGMainDisplayID();static int t=0;logf("test: main screen %u",was);
  [NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer*){t++;if(t<24){headlessTick(true);h.check();}
    if(t==1)h.start(1920,1080,60,[](double){return 60000000;},[](std::vector<uint8_t>&&,bool,uint64_t){out++;},[](const uint8_t*,size_t){});
    if(t==23){CGRect r=CGDisplayBounds(CGMainDisplayID());logf("test: main screen %u (%.0fx%.0f), captured %d, encoded %d",CGMainDisplayID(),r.size.width,r.size.height,h.frames(),out.load());}
    if(t==24){headlessTick(false);out=0;}if(t>24)h.check();if(t==36){logf("test: back on screen %u, captured %d, encoded %d",CGMainDisplayID(),h.frames(),out.load());h.stop();}if(t==37)exit(0);}];
  [NSApp run];return 0;}
static int keyTest(){ // types into its own window as the PC would and checks the text
  NSApplication*a=NSApplication.sharedApplication;[a setActivationPolicy:NSApplicationActivationPolicyRegular];static Mac m;m.winStyle=true;winActionsStart();m.syncCaps();static NSWindow*w=[[NSWindow alloc]initWithContentRect:NSMakeRect(300,300,420,120) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];static NSTextView*v=[[NSTextView alloc]initWithFrame:NSMakeRect(0,0,420,120)];
  NSMenu*bar=[NSMenu new],*ed=[[NSMenu alloc]initWithTitle:@"Edit"];[bar addItemWithTitle:@"Edit" action:nil keyEquivalent:@""].submenu=ed;[ed addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];[ed addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];a.mainMenu=bar;
  w.title=@"Horizons Connect keyboard test";w.contentView=v;[w makeKeyAndOrderFront:nil];[w makeFirstResponder:v];[a activateIgnoringOtherApps:YES];v.string=@"one two three";v.selectedRange=NSMakeRange(13,0);
  static std::vector<std::vector<int>>steps={{0xE3,0x50},{0x4A},{0xE1,0x4D},{0xE3,0x4A},{0xE3,0x4F},{0xE3,4},{0xE3,6},{0xE2,0xE1},{0xE2,0xE1},{0x4D},{4},{0x39},{5},{0x39},{6},{0x39},{7},{0x39},{8}};static const char*N[]={"Ctrl+Left","Home","Shift+End","Ctrl+Home","Ctrl+Right","Ctrl+A","Ctrl+C","Alt+Shift","Alt+Shift","End","a","Caps","b","Caps","c","Caps","d","Caps","e"};static size_t i=0;
  [NSTimer scheduledTimerWithTimeInterval:.35 repeats:YES block:^(NSTimer*){static int warm=0;if(warm++<3)return;if(i){NSRange r=v.selectedRange;TISInputSourceRef c=TISCopyCurrentKeyboardInputSource();logf("test: %s -> selection %d+%d, language %s%s",N[i-1],(int)r.location,(int)r.length,((__bridge NSString*)TISGetInputSourceProperty(c,kTISPropertyLocalizedName)).UTF8String,w.keyWindow?"":" (test window is not in front)");CFRelease(c);}
    if(i==steps.size()){logf("test: typed %s",v.string.UTF8String);exit(0);}if(!w.keyWindow){logf("test: stopped, the test window is not in front");exit(1);}auto&s=steps[i++];for(int h:s)m.key(h,true,false);for(size_t k=s.size();k--;)m.key(s[k],false,false);}];
  [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent*(NSEvent*e){logf("test: got key %d flags %lx chars %s, menu %d",e.keyCode,(unsigned long)e.modifierFlags,e.charactersIgnoringModifiers.UTF8String,(e.modifierFlags&NSEventModifierFlagCommand)?[NSApp.mainMenu performKeyEquivalent:e]:-1);return e;}];
  [a run];return 0;}
static int clipTest(){ // on a private pasteboard: the user's own clipboard is not touched
  NSPasteboard*p=[NSPasteboard pasteboardWithUniqueName];int bad=0;auto ck=[&](bool ok,const char*n){printf("%s %s\n",ok?"ok  ":"FAIL",n);bad+=!ok;};
  {Clip a,b;a.text="hello مرحبا";a.html="<b>hello</b>";a.rtf="{\\rtf1 hello}";ck(Mac::put(a,p),"write text");Mac::take(p,b);ck(a==b,"text, HTML and RTF come back the same");}
  NSString*d=[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString],*f=[d stringByAppendingPathComponent:@"ملف a b.txt"];[NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil];[@"x" writeToFile:f atomically:YES encoding:NSUTF8StringEncoding error:nil];
  {Clip a,b;a.files={f.fileSystemRepresentation,d.fileSystemRepresentation};ck(Mac::put(a,p),"write files");Mac::take(p,b);ck(b.files.size()==2&&[NSFileManager.defaultManager fileExistsAtPath:@(b.files[0].c_str())]&&[@(b.files[1].c_str()) isEqual:@(a.files[1].c_str())],"files come back");ck(b.text.empty(),"no file names as text");}
  {NSBitmapImageRep*r=[[NSBitmapImageRep alloc]initWithBitmapDataPlanes:nil pixelsWide:20 pixelsHigh:10 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];[p clearContents];[p setData:r.TIFFRepresentation forType:NSPasteboardTypeTIFF];Clip a,b;NSData*t=Mac::take(p,a);if(t)Mac::tiffToPng(t,a);ck(!a.png.compare(1,3,"PNG"),"a copied picture becomes PNG");ck(Mac::put(a,p),"write picture");NSImage*i=[[NSImage alloc]initWithPasteboard:p];ck(i&&i.size.width==20,"apps can paste the picture");}
  [NSFileManager.defaultManager removeItemAtPath:d error:nil];[p releaseGlobally];puts(bad?"FAILED":"ALL PASSED");return bad;}
static int inputTest(){loginMode=false;logf("test: input as at the sign-in window");loginMode=true;static Mac m;CGEventRef c=CGEventCreate(nullptr);static CGPoint p=CGEventGetLocation(c);CFRelease(c);static CGPoint q;static bool shift;double d=p.x>100?-40:40;
  m.moveTo(p.x+d,p.y,d,0);dispatch_after(dispatch_time(DISPATCH_TIME_NOW,200*NSEC_PER_MSEC),dispatch_get_main_queue(),^{CGEventRef e=CGEventCreate(nullptr);q=CGEventGetLocation(e);CFRelease(e);m.key(0xE1,true,false);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{shift=CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState)&kCGEventFlagMaskShift;m.key(0xE1,false,false);m.moveTo(p.x,p.y,-d,0);
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW,200*NSEC_PER_MSEC),dispatch_get_main_queue(),^{loginMode=false;logf("test: pointer moved %.0f of %.0f, key %s",q.x-p.x,d,shift?"arrived":"did not arrive");exit(0);});});});
  [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyProhibited];[NSApp run];return 0;}
static int runAtLoginWindow(){ // active only while nobody is signed in
  loginMode=true;Config cfg;if(!loadKey(cfg.key)){logf("sign-in copy: no key");sleep(60);return 1;}cfg.name=NSHost.currentHost.localizedName.UTF8String?:"Mac";NSString*sd=[NSString stringWithContentsOfFile:LOGIN_DIR@"/side" encoding:NSUTF8StringEncoding error:nil];cfg.peerSide=Edge(sd.intValue&3);
  [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyProhibited];mac=new Mac;node=new Node(*mac,cfg);static bool on=false;watchScreens();static IOPMAssertionID up=0;IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep,kIOPMAssertionLevelOn,CFSTR("Horizons Connect at the sign-in window"),&up);
  [NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer*){uid_t uid=0;NSString*u=CFBridgingRelease(SCDynamicStoreCopyConsoleUser(nullptr,&uid,nullptr));bool want=!u.length||[u isEqual:@"loginwindow"];
    if(want&&!on){on=node->start();if(on)logf("waiting at the sign-in window (input access: %s)",AXIsProcessTrusted()?"yes":"no");}else if(!want&&on){on=false;node->stop();headlessStop();logf("someone signed in, handing over");}if(on){headlessTick(false);mac->host.check();mac->refresh();}}]; // no event tap here: it would take our own CGPostMouseEvent moves for a local mouse
  [NSApp run];return 0;}
int main(int c,char**v){@autoreleasepool{
  if(c==2&&!strcmp(v[1],"--login")){if(geteuid())return 1;return runAtLoginWindow();}
  if(c==2&&!strcmp(v[1],"--keytest"))return keyTest();
  if(c==2&&!strcmp(v[1],"--cliptest"))return clipTest();
  if(c==2&&!strcmp(v[1],"--inputtest"))return inputTest();
  if(c==2&&!strcmp(v[1],"--headlesstest"))return headlessTest();
  if(c==2&&!strcmp(v[1],"--selftest"))return videoSelfTest();
  if(c==3&&!strcmp(v[1],"--boot-script")){puts(bootScript(!strcmp(v[2],"on"),0).UTF8String);return 0;}
  if(c==3&&!strcmp(v[1],"--export")){NSString*e=exportTo(@(v[2]));if(e)fprintf(stderr,"%s\n",e.UTF8String);return e?1:0;}
  NSApplication*a=NSApplication.sharedApplication;app=[App new];a.delegate=app;[a setActivationPolicy:NSApplicationActivationPolicyRegular];[a run];}return 0;}
