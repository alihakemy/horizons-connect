// clang++ -std=c++17 test/winkeys.cpp -o build/winkeys && build/winkeys
#include "../mac/winkeys.h"
#include <cstdio>
#include <string>
#include <vector>
static std::string got;static WinKeys::App app;static bool typing,cut;static uint64_t t=1;static int bad;static int held;
static std::string name(int h){char b[8];snprintf(b,8,"%02X",h);return b;}
static void run(const char*what,std::vector<int>k,const char*want){ // press in order, release in reverse
  got="";WinKeys w;int m=0;held=0;w.app=[]{return app;};w.typing=[]{return typing;};w.cutPending=[]{return cut;};w.now=[]{return t+=1000;};
  w.out=[&](int h,bool d,bool){held+=d?1:-1;if(h>=0xE0){int b=1<<(h-0xE0);m=d?m|b:m&~b;return;}if(d){if(!got.empty())got+=" ";if(m&1)got+="^";if(m&4)got+="~";if(m&2)got+="+";if(m&8)got+="@";got+=name(h);}};
  w.act=[&](WinKeys::Act a){if(!got.empty())got+=" ";got+="act"+std::to_string(a);};
  for(int h:k)w.key(h,true,false);for(size_t i=k.size();i--;)w.key(k[i],false,false);
  bool ok=got==want&&!held&&!m;if(!ok){bad++;}printf("%s %s: %s%s%s\n",ok?"ok  ":"FAIL",what,got.c_str(),ok?"":" wanted ",ok?"":want);}
int main(){enum{C=0xE0,S=0xE1,A=0xE2,W=0xE3};using K=WinKeys;auto in=[](K::App a,bool ty=false,bool cu=false){app=a;typing=ty;cut=cu;};
  in(K::OTHER);run("letter",{4},"04");run("Shift+letter",{S,4},"+04");run("Ctrl+C",{C,6},"@06");run("right Ctrl+V",{0xE4,0x19},"@19");run("Ctrl+Shift+Z",{C,S,0x1D},"+@1D");run("Ctrl+Y redo",{C,0x1C},"+@1D");
  run("Ctrl+Left word",{C,0x50},"~50");run("Ctrl+Shift+Right",{C,S,0x4F},"~+4F");run("Home",{0x4A},"@50");run("Shift+End",{S,0x4D},"+@4F");run("Ctrl+Home",{C,0x4A},"@52");run("Ctrl+Backspace",{C,0x2A},"~2A");
  run("Ctrl+Tab",{C,0x2B},"^2B");run("Ctrl+F4",{C,0x3D},"@1A");run("Ctrl+H replace",{C,0xB},"~@09");run("F11 full screen",{0x44},"^@09");run("Alt+F4",{A,0x3D},"act7");
  run("Alt+Tab",{A,0x2B},"@2B");run("Alt+Shift+Tab",{A,S,0x2B},"+@2B");run("Alt+Shift language",{A,S},"act1");run("Shift+Alt language",{S,A},"act1");run("Win+Space language",{W,0x2C},"act1");
  run("Win start",{W},"@2C");run("Win+D",{W,7},"act2");run("Win+Tab",{W,0x2B},"act3");run("Win+E",{W,8},"act4");run("Win+I",{W,0xC},"act5");run("Ctrl+Shift+Esc",{C,S,0x29},"act6");run("Win+Left",{W,0x50},"act9");run("Win+Up",{W,0x52},"act11");
  run("Win+L",{W,0xF},"^@14");run("Win+.",{W,0x37},"^@2C");run("Win+Shift+S",{W,S,0x16},"^+@21");run("PrintScreen",{0x46},"^+@20");run("Win+PrintScreen",{W,0x46},"+@20");run("Menu key",{0x65},"act8");run("Shift+Insert",{S,0x49},"@19");run("Win+Ctrl+Right desktop",{W,C,0x4F},"^4F");run("F5 elsewhere",{0x3E},"3E");
  in(K::TERMINAL);run("terminal Ctrl+C",{C,6},"^06");run("terminal Ctrl+V",{C,0x19},"@19");run("terminal Ctrl+Shift+C",{C,S,6},"@06");run("terminal Home",{0x4A},"^04");
  in(K::BROWSER);run("browser F5",{0x3E},"@15");run("browser Ctrl+F5",{C,0x3E},"+@15");run("browser Alt+Left",{A,0x50},"@2F");run("browser Ctrl+H",{C,0xB},"@1C");run("browser F12",{0x45},"~@0C");
  in(K::FINDER);run("Finder Enter",{0x28},"@12");run("Finder F2",{0x3B},"28");run("Finder Delete",{0x4C},"@2A");run("Finder Shift+Delete",{S,0x4C},"~@2A");run("Finder Backspace",{0x2A},"@2F");run("Finder Ctrl+X",{C,0x1B},"@06 act13");run("Finder Ctrl+V copy",{C,0x19},"@19");
  in(K::FINDER,false,true);run("Finder Ctrl+V move",{C,0x19},"~@19");in(K::FINDER,true,true);run("Finder renaming Enter",{0x28},"28");run("Finder renaming Delete",{0x4C},"4C");run("Finder renaming Ctrl+V",{C,0x19},"@19");
  // Alt stays down over several Tabs; keys released after their modifier; a click while Win is held
  in(K::OTHER);{std::string o;K w;w.app=[]{return app;};w.typing=w.cutPending=[]{return false;};w.now=[]{return t;};w.act=[&](K::Act a){o+="act"+std::to_string(a);};w.out=[&](int h,bool d,bool){o+=(d?"+":"-")+name(h)+" ";};
    auto chk=[&](const char*n,const char*want){bool ok=o==want;bad+=!ok;printf("%s %s: %s\n",ok?"ok  ":"FAIL",n,o.c_str());o="";};
    for(int h:{(int)A,0x2B}){w.key(h,true,false);}w.key(0x2B,false,false);w.key(0x2B,true,false);w.key(0x2B,false,false);w.key(A,false,false);chk("Alt+Tab+Tab","+E2 -E2 +E3 +2B -2B +2B -2B -E3 ");
    w.key(C,true,false);w.key(6,true,false);w.key(C,false,false);w.key(6,false,false);chk("Ctrl released first","+E3 +06 -06 -E3 ");
    w.key(W,true,false);w.other();w.key(W,false,false);chk("Win with a click","");
    w.key(0x4F,true,false);w.key(0x4F,true,true);w.key(0x4F,false,false);chk("repeat","+4F +4F -4F ");}
  puts(bad?"FAILED":"ALL PASSED");return bad!=0;}
