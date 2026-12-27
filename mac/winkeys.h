// Makes a Windows keyboard behave like Windows while it controls a Mac: keys come in as pressed on the PC, Mac keys go out.
#pragma once
#include <cstdint>
#include <functional>
struct WinKeys{
  enum App{OTHER,TERMINAL,FINDER,BROWSER};
  enum Act{NONE,LANGUAGE,DESKTOP,OVERVIEW,FILES,SETTINGS,TASKS,CLOSE,RIGHTCLICK,TILE_LEFT,TILE_RIGHT,TILE_UP,TILE_DOWN,CUT_NOTE};
  enum{CTL=1,SH=2,OPT=4,CMD=8}; // Mac modifiers, same order as HID E0..E3
  std::function<void(int,bool,bool)>out;std::function<void(Act)>act;std::function<App()>app;std::function<bool()>typing;std::function<bool()>cutPending;std::function<uint64_t()>now;
  // held PC keys
  bool c[2]={},s[2]={},a[2]={},w[2]={};int mods=0,downs=0;uint8_t to[256]={};bool used=true,switcher=false;uint64_t since=0;
  bool C()const{return c[0]||c[1];}bool S()const{return s[0]||s[1];}bool A()const{return a[0]||a[1];}bool W()const{return w[0]||w[1];}
  void set(int m){for(int i=0;i<4;i++)if((mods&~m)>>i&1)out(0xE0+i,false,false);for(int i=0;i<4;i++)if((m&~mods)>>i&1)out(0xE0+i,true,false);mods=m;}
  int base(){int m=S()?SH:0;if(switcher)return m|CMD;if(C())m|=app()==TERMINAL?CTL:CMD;if(A())m|=OPT;return m;}
  void tap(int m,int k){set(m);out(k,true,false);out(k,false,false);}
  void other(){used=true;} // a mouse click also makes Win or Alt+Shift more than a tap
  void key(int h,bool down,bool rep){
    if(h>=0xE0&&h<=0xE7){bool*g[4]={c,s,a,w};bool&b=g[h&3][h>>2&1];if(b==down)return;
      bool win=W()&&!C()&&!S()&&!A(),lang=A()&&S()&&!C()&&!W();
      if(down){if(!C()&&!S()&&!A()&&!W()){used=false;since=now();}b=true;}
      else{bool quick=!used&&now()-since<700000;b=false;if((h&3)==2&&!A())switcher=false;
        if(quick&&(win||lang)){used=true;set(0);if(lang)act(LANGUAGE);else tap(CMD,0x2C);}}
      if(!downs||switcher)set(base());return;}
    if(!down){if(!to[h])return;if(to[h]!=0xFF)out(to[h],false,false);to[h]=0;if(downs)downs--;if(!downs)set(base());return;}
    if(rep||to[h]){if(to[h]&&to[h]!=0xFF)out(to[h],true,true);return;}
    used=true;int m=base(),k=h;Act x=NONE;map(h,m,k,x);downs++;
    if(x&&x!=CUT_NOTE){to[h]=0xFF;set(0);act(x);return;}
    set(m);to[h]=(uint8_t)k;out(k,true,false);if(x)act(x);}
  void map(int h,int&m,int&k,Act&x){
    enum{K_A=4,K_C=6,K_D=7,K_E=8,K_F=9,K_H=0xB,K_I=0xC,K_J=0xD,K_L=0xF,K_M=0x10,K_O=0x12,K_Q=0x14,K_R=0x15,K_S=0x16,K_V=0x19,K_W=0x1A,K_X=0x1B,K_Y=0x1C,K_Z=0x1D,N3=0x20,N4=0x21,ENTER=0x28,ESC=0x29,BACK=0x2A,TAB=0x2B,SPACE=0x2C,LB=0x2F,RB=0x30,DOT=0x37,F2=0x3B,F3=0x3C,F4=0x3D,F5=0x3E,F10=0x43,F11=0x44,F12=0x45,PRT=0x46,INS=0x49,HOME=0x4A,PGUP=0x4B,DEL=0x4C,END=0x4D,PGDN=0x4E,RIGHT=0x4F,LEFT=0x50,DOWN=0x51,UP=0x52,KPENTER=0x58,MENU=0x65};
    if(switcher)return;bool ct=C(),al=A(),wi=W();int sh=S()?SH:0;App p=app();auto go=[&](int mm,int kk){m=mm;k=kk;};
    if(h==PRT)return go(wi?CMD|SH:CMD|SH|CTL,al?N4:N3); // Win: to a file, alone: to the clipboard, Alt: choose an area
    if(h==MENU||(h==F10&&sh&&!ct&&!al&&!wi)){x=RIGHTCLICK;return;}
    if(wi){
      if(ct&&(h==LEFT||h==RIGHT))return go(CTL,h);
      switch(h){case K_D:case K_M:x=DESKTOP;return;case TAB:x=OVERVIEW;return;case K_E:x=FILES;return;case K_I:x=SETTINGS;return;case SPACE:x=LANGUAGE;return;
        case LEFT:x=TILE_LEFT;return;case RIGHT:x=TILE_RIGHT;return;case UP:x=TILE_UP;return;case DOWN:x=TILE_DOWN;return;
        case K_L:return go(CTL|CMD,K_Q);case DOT:return go(CTL|CMD,SPACE);case K_R:case K_Q:return go(CMD,SPACE);case K_S:return sh?go(CMD|SH|CTL,N4):go(CMD,SPACE);}
      return go(CTL|sh|(al?OPT:0),h);} // the way to send the Mac's own Control key
    if(al&&!ct){
      if(h==TAB){switcher=true;return go(CMD|sh,TAB);}
      if(h==F4){x=CLOSE;return;}
      if(p==BROWSER||p==FINDER){if(h==LEFT)return go(CMD,LB);if(h==RIGHT)return go(CMD,RB);}
      if(p==FINDER){if(h==UP)return go(CMD,UP);if(h==ENTER||h==KPENTER)return go(CMD,K_I);}
      if(p==BROWSER&&h==K_D)return go(CMD,K_L);return;}
    if(ct){
      if(al)return;
      if(h==ESC){if(sh)x=TASKS;else go(CMD,SPACE);return;}
      if(h==TAB)return go(CTL|sh,TAB);if(h==PGDN)return go(CTL,TAB);if(h==PGUP)return go(CTL|SH,TAB);
      if(p==TERMINAL){if(h==K_V)return go(CMD,K_V);if(sh&&h>=K_A&&h<=K_Z)return go(CMD,h);if(h==LEFT||h==RIGHT)return go(OPT,h);return;} // Ctrl+C stops a program, as on Windows
      if(h==LEFT||h==RIGHT||h==UP||h==DOWN||h==BACK||h==DEL)return go(OPT|sh,h);
      if(h==HOME)return go(CMD|sh,UP);if(h==END)return go(CMD|sh,DOWN);if(h==INS)return go(CMD,K_C);if(h==F4)return go(CMD,K_W);
      if(h==K_Y)return go(CMD|SH,K_Z);
      if(h==K_H&&!sh)return p==BROWSER?go(CMD,K_Y):go(CMD|OPT,K_F); // plain Cmd+H would hide the app
      if(p==BROWSER){if(h==F5)return go(CMD|SH,K_R);if(sh&&(h==K_I||h==K_J))return go(CMD|OPT,h);if(h==K_J)return go(CMD|SH,K_J);}
      if(p==FINDER&&!sh&&(h==K_X||h==K_V)&&!typing()){if(h==K_X){x=CUT_NOTE;return go(CMD,K_C);}if(cutPending())return go(CMD|OPT,K_V);}
      return;}
    if(h==F11)return go(CTL|CMD,K_F);if(h==INS&&sh)return go(CMD,K_V);
    if(p==TERMINAL){if(h==HOME)return go(CTL,K_A);if(h==END)return go(CTL,K_E);return;}
    if(p==FINDER){if(h==F2)return go(0,ENTER);if(h==F3)return go(CMD,K_F);
      if((h==ENTER||h==KPENTER||h==DEL||h==BACK)&&!typing()){if(h==DEL)return go(CMD|(sh?OPT:0),BACK);if(h==BACK)return go(CMD,LB);return go(CMD,K_O);}
      if((h==HOME||h==END)&&!typing())return;}
    if(h==HOME||h==END)return go(CMD|sh,h==HOME?LEFT:RIGHT);
    if(p==BROWSER){if(h==F5)return go(CMD,K_R);if(h==F3)return go(CMD|sh,0xA);if(h==F12)return go(CMD|OPT,K_I);}}
};
