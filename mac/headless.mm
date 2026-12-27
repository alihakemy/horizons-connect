// A Mac without a monitor has nothing to show or capture, so give it a virtual 1920x1080 screen until a real one appears.
// CGVirtualDisplay is not a documented macOS API: everything is looked up at run time and skipped when missing.
#import <Cocoa/Cocoa.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <objc/message.h>
#include "video.h"
void logf(const char*f,...);
static id screen;static CGDirectDisplayID vid;static IOPMAssertionID noSleep;
static bool real(CGDirectDisplayID d){uint32_t v=CGDisplayVendorNumber(d);return d!=vid&&v&&v!=0xFFFFFFFF&&v!=0x756E6B6E/*'unkn'*/;}
static SEL S(const char*s){return sel_registerName(s);}
static void makeMain(){if(!vid||CGMainDisplayID()==vid)return;CGDirectDisplayID l[16];uint32_t n=0;CGGetActiveDisplayList(16,l,&n);CGDisplayConfigRef c;if(CGBeginDisplayConfiguration(&c))return;
  CGConfigureDisplayOrigin(c,vid,0,0);int32_t x=1920;for(uint32_t i=0;i<n;i++)if(l[i]!=vid){CGConfigureDisplayOrigin(c,l[i],x,0);x+=(int32_t)CGDisplayBounds(l[i]).size.width;}
  CGError e=CGCompleteDisplayConfiguration(c,kCGConfigureForAppOnly);if(e)logf("virtual screen: cannot make it the main screen (%d)",e);}
static bool create(){Class D=NSClassFromString(@"CGVirtualDisplayDescriptor"),V=NSClassFromString(@"CGVirtualDisplay"),M=NSClassFromString(@"CGVirtualDisplayMode"),T=NSClassFromString(@"CGVirtualDisplaySettings");if(!D||!V||!M||!T)return false;
  @try{id d=[[D alloc]init];[d setValue:@"Horizons Connect" forKey:@"name"];[d setValue:@1920 forKey:@"maxPixelsWide"];[d setValue:@1080 forKey:@"maxPixelsHigh"];
    ((void(*)(id,SEL,CGSize))objc_msgSend)(d,S("setSizeInMillimeters:"),CGSizeMake(527,296));[d setValue:@0x4843 forKey:@"vendorID"];[d setValue:@1 forKey:@"productID"];[d setValue:@1 forKey:@"serialNum"];[d setValue:dispatch_get_main_queue() forKey:@"queue"];
    id v=((id(*)(id,SEL,id))objc_msgSend)([V alloc],S("initWithDescriptor:"),d);if(!v)return false;
    id m=((id(*)(id,SEL,unsigned,unsigned,double))objc_msgSend)([M alloc],S("initWithWidth:height:refreshRate:"),1920,1080,60.);id s=[[T alloc]init];[s setValue:@0 forKey:@"hiDPI"];[s setValue:@[m] forKey:@"modes"];
    if(!((BOOL(*)(id,SEL,id))objc_msgSend)(v,S("applySettings:"),s))return false;screen=v;vid=[[v valueForKey:@"displayID"]unsignedIntValue];return vid!=0;
  }@catch(NSException*e){logf("virtual screen: %s",e.reason.UTF8String);screen=nil;vid=0;return false;}}
void headlessStop(){screen=nil;vid=0;if(noSleep){IOPMAssertionRelease(noSleep);noSleep=0;}}
void headlessTick(bool force){static int missing;static bool failed;uint32_t n=0;CGDirectDisplayID l[16];if(CGGetOnlineDisplayList(16,l,&n))return;bool any=false;for(uint32_t i=0;i<n;i++)any|=real(l[i]);
  if(any&&!force){missing=0;failed=false;if(vid||noSleep){logf("a screen is connected");headlessStop();}return;}
  if(screen){makeMain();return;}if(failed||++missing<4)return; // about 2 s, so a screen that is only waking up does not count
  if(!noSleep)IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep,kIOPMAssertionLevelOn,CFSTR("Horizons Connect without a screen"),&noSleep); // asleep, it could not be reached
  for(uint32_t i=0;i<n;i++)logf("placeholder screen: vendor %x model %x",CGDisplayVendorNumber(l[i]),CGDisplayModelNumber(l[i]));
  if(create())logf("no screen is connected: using a virtual 1920x1080 screen");else{failed=true;logf("no screen is connected and a virtual one could not be made");}}
