// Windows actions that have no single Mac key: language switch, window snapping, Alt+F4, show desktop...
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#include <atomic>
#include "winactions.h"
static std::atomic<int>front{WinKeys::OTHER};static std::atomic<pid_t>frontPid{0};static std::atomic<long>cut{-1};
static void setFront(NSRunningApplication*a){NSString*b=a.bundleIdentifier?:@"";frontPid=a.processIdentifier;
  static NSArray*T=@[@"com.apple.Terminal",@"com.googlecode.iterm2",@"com.mitchellh.ghostty",@"net.kovidgoyal.kitty",@"org.alacritty",@"io.alacritty",@"com.github.wez.wezterm",@"dev.warp.Warp-Stable",@"co.zeit.hyper"];
  static NSArray*B=@[@"com.apple.Safari",@"com.google.Chrome",@"com.microsoft.edgemac",@"org.mozilla.firefox",@"com.brave.Browser",@"company.thebrowser.Browser",@"com.operasoftware.Opera",@"com.vivaldi.Vivaldi",@"org.chromium.Chromium"];
  front=[T containsObject:b]?WinKeys::TERMINAL:[B containsObject:b]?WinKeys::BROWSER:[b isEqual:@"com.apple.finder"]?WinKeys::FINDER:WinKeys::OTHER;}
WinKeys::App winFront(){return WinKeys::App(front.load());}
bool winCutPending(){return cut>=0&&cut==NSPasteboard.generalPasteboard.changeCount;}
static id attr(AXUIElementRef e,CFStringRef n){CFTypeRef v=nullptr;return e&&!AXUIElementCopyAttributeValue(e,n,&v)?CFBridgingRelease(v):nil;}
bool winTyping(){AXUIElementRef a=AXUIElementCreateApplication(frontPid);AXUIElementSetMessagingTimeout(a,.15f);id f=attr(a,kAXFocusedUIElementAttribute);bool t=false;
  if(f){AXUIElementSetMessagingTimeout((__bridge AXUIElementRef)f,.15f);NSString*r=attr((__bridge AXUIElementRef)f,kAXRoleAttribute);t=[@[@"AXTextField",@"AXTextArea",@"AXComboBox",@"AXSearchField"]containsObject:r?:@""];}CFRelease(a);return t;}
static void closeWindow(){pid_t p=frontPid;AXUIElementRef a=AXUIElementCreateApplication(p);AXUIElementSetMessagingTimeout(a,.5f);NSArray*ws=attr(a,kAXWindowsAttribute);id w=attr(a,kAXFocusedWindowAttribute);CFRelease(a);
  if(!w){NSBeep();return;} // never quit something that shows no window
  if(ws.count<=1&&front!=WinKeys::FINDER){[[NSRunningApplication runningApplicationWithProcessIdentifier:p]terminate];return;} // the app itself still asks about unsaved work
  id b=attr((__bridge AXUIElementRef)w,kAXCloseButtonAttribute);if(b)AXUIElementPerformAction((__bridge AXUIElementRef)b,kAXPressAction);}
static void tile(WinKeys::Act x){static NSMutableDictionary*old=[NSMutableDictionary new];AXUIElementRef a=AXUIElementCreateApplication(frontPid);AXUIElementSetMessagingTimeout(a,.5f);id wi=attr(a,kAXFocusedWindowAttribute);CFRelease(a);if(!wi)return;AXUIElementRef w=(__bridge AXUIElementRef)wi;
  CGRect r{};id p=attr(w,kAXPositionAttribute),s=attr(w,kAXSizeAttribute);if(!p||!s)return;AXValueGetValue((__bridge AXValueRef)p,kAXValueTypeCGPoint,&r.origin);AXValueGetValue((__bridge AXValueRef)s,kAXValueTypeCGSize,&r.size);
  double top=NSMaxY(NSScreen.screens.firstObject.frame);NSRect v=NSScreen.mainScreen.visibleFrame;for(NSScreen*q in NSScreen.screens){NSRect f=q.frame;if(NSPointInRect(NSMakePoint(CGRectGetMidX(r),top-CGRectGetMidY(r)),f))v=q.visibleFrame;}
  CGRect t=CGRectMake(v.origin.x,top-NSMaxY(v),v.size.width,v.size.height);NSNumber*key=@(CFHash(w));NSValue*o=old[key];
  if(x==WinKeys::TILE_DOWN){if(!o){AXUIElementSetAttributeValue(w,kAXMinimizedAttribute,kCFBooleanTrue);return;}t=NSRectToCGRect(o.rectValue);[old removeObjectForKey:key];}
  else{if(!o){if(old.count>200)[old removeAllObjects];old[key]=[NSValue valueWithRect:NSRectFromCGRect(r)];}if(x!=WinKeys::TILE_UP){t.size.width/=2;if(x==WinKeys::TILE_RIGHT)t.origin.x+=t.size.width;}}
  for(int i=0;i<2;i++){id np=CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint,&t.origin)),ns=CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize,&t.size));AXUIElementSetAttributeValue(w,kAXPositionAttribute,(__bridge CFTypeRef)np);AXUIElementSetAttributeValue(w,kAXSizeAttribute,(__bridge CFTypeRef)ns);}}
NSString*winNextLanguage(){NSArray*l=CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)@{(__bridge id)kTISPropertyInputSourceCategory:(__bridge id)kTISCategoryKeyboardInputSource,(__bridge id)kTISPropertyInputSourceIsSelectCapable:@YES},false));
  if(!l.count)return nil;TISInputSourceRef c=TISCopyCurrentKeyboardInputSource();NSUInteger i=0;NSString*ci=(__bridge NSString*)TISGetInputSourceProperty(c,kTISPropertyInputSourceID);
  for(NSUInteger k=0;k<l.count;k++)if([(__bridge NSString*)TISGetInputSourceProperty((__bridge TISInputSourceRef)l[k],kTISPropertyInputSourceID) isEqual:ci])i=k;CFRelease(c);
  TISInputSourceRef n=(__bridge TISInputSourceRef)l[(i+1)%l.count];TISSelectInputSource(n);return (__bridge NSString*)TISGetInputSourceProperty(n,kTISPropertyLocalizedName);}
static void open(NSString*b){NSURL*u=[NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:b];if(u)[NSWorkspace.sharedWorkspace openApplicationAtURL:u configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];}
static void missionControl(NSArray*args){NSTask*t=[NSTask new];t.executableURL=[NSURL fileURLWithPath:@"/System/Applications/Mission Control.app/Contents/MacOS/Mission Control"];t.arguments=args;[t launchAndReturnError:nil];}
void winAct(WinKeys::Act x){dispatch_async(dispatch_get_main_queue(),^{switch(x){
  case WinKeys::LANGUAGE:winNextLanguage();break;case WinKeys::DESKTOP:missionControl(@[@"1"]);break;case WinKeys::OVERVIEW:missionControl(@[]);break;
  case WinKeys::FILES:[NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:NSHomeDirectory()]];break;case WinKeys::SETTINGS:open(@"com.apple.systempreferences");break;case WinKeys::TASKS:open(@"com.apple.ActivityMonitor");break;
  case WinKeys::CLOSE:closeWindow();break;case WinKeys::TILE_LEFT:case WinKeys::TILE_RIGHT:case WinKeys::TILE_UP:case WinKeys::TILE_DOWN:tile(x);break;
  case WinKeys::RIGHTCLICK:{CGEventRef c=CGEventCreate(nullptr);CGPoint p=CGEventGetLocation(c);CFRelease(c);for(CGEventType t:{kCGEventRightMouseDown,kCGEventRightMouseUp}){CGEventRef e=CGEventCreateMouseEvent(nullptr,t,p,kCGMouseButtonRight);CGEventSetIntegerValueField(e,kCGEventSourceUserData,WIN_MARK);CGEventPost(kCGHIDEventTap,e);CFRelease(e);}break;}
  case WinKeys::CUT_NOTE:{cut=-1;long was=NSPasteboard.generalPasteboard.changeCount;dispatch_after(dispatch_time(DISPATCH_TIME_NOW,400*NSEC_PER_MSEC),dispatch_get_main_queue(),^{long n=NSPasteboard.generalPasteboard.changeCount;if(n!=was)cut=n;});break;} // the next Ctrl+V in Finder moves the files
  default:break;}});}
void winActionsStart(){setFront(NSWorkspace.sharedWorkspace.frontmostApplication);[NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidActivateApplicationNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification*n){setFront(n.userInfo[NSWorkspaceApplicationKey]);}];}
