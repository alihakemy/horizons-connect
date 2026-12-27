// SHA-256, HMAC and ChaCha20-Poly1305 (RFC 8439). Checked against the RFC vectors in test/test.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
namespace crypto {
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef unsigned __int128 u128;
inline u32 rd32(const u8*p){u32 v;memcpy(&v,p,4);return v;}
inline u64 rd64(const u8*p){u64 v;memcpy(&v,p,8);return v;}
inline void wr64(u8*p,u64 v){memcpy(p,&v,8);}
inline u32 rotr(u32 x,int n){return x>>n|x<<(32-n);}
inline u32 rotl(u32 x,int n){return x<<n|x>>(32-n);}

struct Sha256{
  u32 h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
  u8 buf[64]; u64 total=0;
  void block(const u8*p){
    static const u32 K[64]={0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    u32 w[64];
    for(int i=0;i<16;i++)w[i]=__builtin_bswap32(rd32(p+4*i));
    for(int i=16;i<64;i++){u32 a=w[i-15],b=w[i-2];
      w[i]=w[i-16]+(rotr(a,7)^rotr(a,18)^a>>3)+w[i-7]+(rotr(b,17)^rotr(b,19)^b>>10);}
    u32 s[8];memcpy(s,h,32);
    for(int i=0;i<64;i++){
      u32 t1=s[7]+(rotr(s[4],6)^rotr(s[4],11)^rotr(s[4],25))+((s[4]&s[5])^(~s[4]&s[6]))+K[i]+w[i];
      u32 t2=(rotr(s[0],2)^rotr(s[0],13)^rotr(s[0],22))+((s[0]&s[1])^(s[0]&s[2])^(s[1]&s[2]));
      s[7]=s[6];s[6]=s[5];s[5]=s[4];s[4]=s[3]+t1;s[3]=s[2];s[2]=s[1];s[1]=s[0];s[0]=t1+t2;}
    for(int i=0;i<8;i++)h[i]+=s[i];
  }
  void add(const void*d,size_t n){const u8*p=(const u8*)d;
    while(n){size_t o=total%64,k=64-o<n?64-o:n;memcpy(buf+o,p,k);total+=k;p+=k;n-=k;if(total%64==0)block(buf);}}
  void done(u8 out[32]){u64 bits=total*8;u8 x=0x80;add(&x,1);x=0;while(total%64!=56)add(&x,1);
    u64 be=__builtin_bswap64(bits);add(&be,8);
    for(int i=0;i<8;i++){u32 v=__builtin_bswap32(h[i]);memcpy(out+4*i,&v,4);}}
};
inline void hmac(const u8 key[32],const void*d,size_t n,u8 out[32]){
  u8 k[64]={0};memcpy(k,key,32);for(auto&b:k)b^=0x36;
  Sha256 a;a.add(k,64);a.add(d,n);a.done(out);
  for(auto&b:k)b^=0x36^0x5c;Sha256 c;c.add(k,64);c.add(out,32);c.done(out);
}
inline bool equal(const u8*a,const u8*b,size_t n){u8 r=0;while(n--)r|=*a++^*b++;return r==0;}

// L blocks at once; plain loops the compiler turns into SIMD.
template<int L> inline void chachaBlocks(const u8 key[32],const u8 nonce[12],u32 ctr,u8*out){
  u32 in[16]={0x61707865,0x3320646e,0x79622d32,0x6b206574};
  memcpy(in+4,key,32);in[12]=ctr;memcpy(in+13,nonce,12);
  u32 x[16][L];
  for(int i=0;i<16;i++)for(int j=0;j<L;j++)x[i][j]=in[i]+(i==12?j:0);
  auto qr=[&](int a,int b,int c,int d){
    for(int j=0;j<L;j++){x[a][j]+=x[b][j];x[d][j]=rotl(x[d][j]^x[a][j],16);}
    for(int j=0;j<L;j++){x[c][j]+=x[d][j];x[b][j]=rotl(x[b][j]^x[c][j],12);}
    for(int j=0;j<L;j++){x[a][j]+=x[b][j];x[d][j]=rotl(x[d][j]^x[a][j],8);}
    for(int j=0;j<L;j++){x[c][j]+=x[d][j];x[b][j]=rotl(x[b][j]^x[c][j],7);}};
  for(int r=0;r<10;r++){qr(0,4,8,12);qr(1,5,9,13);qr(2,6,10,14);qr(3,7,11,15);qr(0,5,10,15);qr(1,6,11,12);qr(2,7,8,13);qr(3,4,9,14);}
  for(int j=0;j<L;j++)for(int i=0;i<16;i++){u32 v=x[i][j]+in[i]+(i==12?j:0);memcpy(out+64*j+4*i,&v,4);}
}
inline void chacha(const u8 key[32],const u8 nonce[12],u32 ctr,u8*d,size_t n){
  u8 ks[512];
  while(n){size_t k;
    if(n>64){chachaBlocks<8>(key,nonce,ctr,ks);ctr+=8;k=n<512?n:512;}
    else{chachaBlocks<1>(key,nonce,ctr,ks);ctr++;k=n;}
    for(size_t i=0;i<k;i++)d[i]^=ks[i];
    d+=k;n-=k;}
}
struct Poly{ // 44-bit limbs (poly1305-donna-64)
  u64 r0,r1,r2,s1,s2,h0=0,h1=0,h2=0,p0,p1; static const u64 M=0xfffffffffff,M2=0x3ffffffffff;
  Poly(const u8 k[32]){u64 a=rd64(k),b=rd64(k+8);
    r0=a&0xffc0fffffff;r1=(a>>44|b<<20)&0xfffffc0ffff;r2=(b>>24)&0x00ffffffc0f;s1=r1*20;s2=r2*20;p0=rd64(k+16);p1=rd64(k+24);}
  void block(const u8*m){u64 a=rd64(m),b=rd64(m+8);
    h0+=a&M;h1+=(a>>44|b<<20)&M;h2+=((b>>24)&M2)|(1ull<<40);
    u128 d0=(u128)h0*r0+(u128)h1*s2+(u128)h2*s1,d1=(u128)h0*r1+(u128)h1*r0+(u128)h2*s2,d2=(u128)h0*r2+(u128)h1*r1+(u128)h2*r0;
    u64 c=(u64)(d0>>44);h0=(u64)d0&M;d1+=c;c=(u64)(d1>>44);h1=(u64)d1&M;d2+=c;c=(u64)(d2>>42);h2=(u64)d2&M2;
    h0+=c*5;c=h0>>44;h0&=M;h1+=c;}
  void addPadded(const u8*m,size_t n){for(;n>=16;m+=16,n-=16)block(m);if(n){u8 t[16]={0};memcpy(t,m,n);block(t);}}
  void done(u8 tag[16]){
    u64 c=h1>>44;h1&=M;h2+=c;c=h2>>42;h2&=M2;h0+=c*5;c=h0>>44;h0&=M;h1+=c;c=h1>>44;h1&=M;h2+=c;c=h2>>42;h2&=M2;h0+=c*5;c=h0>>44;h0&=M;h1+=c;
    u64 g0=h0+5;c=g0>>44;g0&=M;u64 g1=h1+c;c=g1>>44;g1&=M;u64 g2=h2+c-(1ull<<42);
    c=(g2>>63)-1;g0&=c;g1&=c;g2&=c;c=~c;h0=(h0&c)|g0;h1=(h1&c)|g1;h2=(h2&c)|g2;
    h0+=p0&M;c=h0>>44;h0&=M;h1+=((p0>>44|p1<<20)&M)+c;c=h1>>44;h1&=M;h2+=((p1>>24)&M2)+c;h2&=M2;
    wr64(tag,h0|h1<<44);wr64(tag+8,h1>>20|h2<<24);}
};
inline void tagFor(const u8 key[32],const u8 nonce[12],const u8*ad,size_t an,const u8*c,size_t n,u8 tag[16]){
  u8 b[64];chachaBlocks<1>(key,nonce,0,b);Poly p(b);p.addPadded(ad,an);p.addPadded(c,n);
  u8 l[16];wr64(l,an);wr64(l+8,n);p.block(l);p.done(tag);}
inline void seal(const u8 key[32],const u8 nonce[12],const u8*ad,size_t an,u8*d,size_t n,u8 tag[16]){
  chacha(key,nonce,1,d,n);tagFor(key,nonce,ad,an,d,n,tag);}
inline bool open(const u8 key[32],const u8 nonce[12],const u8*ad,size_t an,u8*d,size_t n,const u8 tag[16]){
  u8 t[16];tagFor(key,nonce,ad,an,d,n,t);if(!equal(t,tag,16))return false;chacha(key,nonce,1,d,n);return true;}
}
