// Some encoders leave "max_num_reorder_frames" out of the H.264 header, and decoders then hold frames back.
// fixSps states that no frame is reordered. The input is one SPS NAL unit without its start code.
#pragma once
#include <cstdint>
#include <vector>
namespace h264{
struct Bits{std::vector<uint8_t>b;size_t p=0;bool bad=false;
  int bit(){if(p>=b.size()){bad=true;return 0;}return b[p++];}
  uint32_t u(int n){uint32_t v=0;while(n--)v=v<<1|bit();return v;}
  uint32_t ue(){int n=0;while(!bit()&&!bad&&n<32)n++;return bad?0:(uint32_t)((1ull<<n)-1+u(n));}
  void put(uint32_t v,int n){while(n--)b.push_back(v>>n&1);}
  void putUe(uint32_t v){v++;int n=0;while(v>>(n+1))n++;put(0,n);put(v,n+1);}};
inline bool fixSps(std::vector<uint8_t>&nal){
  Bits r;int z=0;for(size_t i=0;i<nal.size();i++){uint8_t x=nal[i];if(z>=2&&x==3){z=0;continue;}for(int k=7;k>=0;k--)r.b.push_back(x>>k&1);z=x?0:z+1;}
  if(r.u(8)%32!=7)return false;uint32_t prof=r.u(8);r.u(16);r.ue();
  if(prof==100||prof==110||prof==122||prof==244){if(r.ue()==3)r.u(1);r.ue();r.ue();r.u(1);if(r.u(1))return false;} // scaling lists: leave alone
  r.ue();uint32_t poc=r.ue();if(poc==0)r.ue();else if(poc==1){r.u(1);r.ue();r.ue();uint32_t n=r.ue();while(n--&&!r.bad)r.ue();}
  uint32_t refs=r.ue();r.u(1);r.ue();r.ue();if(!r.u(1))r.u(1);r.u(1);if(r.u(1)){r.ue();r.ue();r.ue();r.ue();}
  size_t cut=r.p;bool vui=r.u(1);
  if(vui){if(r.u(1)&&r.u(8)==255)r.u(32);if(r.u(1))r.u(1);if(r.u(1)){r.u(4);if(r.u(1))r.u(24);}if(r.u(1)){r.ue();r.ue();}if(r.u(1)){r.u(32);r.u(32);r.u(1);}
    bool hrd=false;for(int k=0;k<2;k++)if(r.u(1)){hrd=true;uint32_t c=r.ue()+1;r.u(8);while(c--&&!r.bad){r.ue();r.ue();r.u(1);}r.u(20);}if(hrd)r.u(1);r.u(1);cut=r.p;if(r.u(1))return false;} // already stated
  if(r.bad)return false;r.b.resize(cut);if(!vui){r.put(1,1);r.put(0,8);} // a VUI with nothing else in it: 4 info flags, timing, 2 HRD flags, pic_struct
  r.put(1,1);r.put(1,1);r.putUe(0);r.putUe(0);r.putUe(16);r.putUe(16);r.putUe(0);r.putUe(refs?refs:1);r.put(1,1);while(r.b.size()%8)r.b.push_back(0);
  std::vector<uint8_t>o;z=0;for(size_t i=0;i<r.b.size();i+=8){uint8_t x=0;for(int k=0;k<8;k++)x=(uint8_t)(x<<1|r.b[i+k]);if(z>=2&&x<=3){o.push_back(3);z=0;}o.push_back(x);z=x?0:z+1;}
  nal=o;return true;}
}
