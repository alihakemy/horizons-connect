// Shares this PC's internet with the Mac over the cable (Windows Internet Connection Sharing).
#include "win.h"
#include <initguid.h>
#include <iphlpapi.h>
#include <netcon.h>
#include <objbase.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
static const GUID C_SHARE={0x5C63C1AD,0x3956,0x4FF8,{0x84,0x86,0x40,0x03,0x47,0x58,0x31,0x5B}},I_SHARE={0xC08956B7,0x1CD3,0x11D1,{0xB1,0xC5,0x00,0x80,0x5F,0xC1,0x27,0x0E}},I_CONN={0xC08956A1,0x1CD3,0x11D1,{0xB1,0xC5,0x00,0x80,0x5F,0xC1,0x27,0x0E}},I_ENUMV={0x00020404,0,0,{0xC0,0,0,0,0,0,0,0x46}};
static bool adapterGuid(DWORD index,GUID&g){NET_LUID l;return !ConvertInterfaceIndexToLuid(index,&l)&&!ConvertInterfaceLuidToGuid(&l,&g);}
// on: cable = port the Mac is on. off: undo only what this program enabled (remembered in the registry).
bool shareInternet(bool on,DWORD cable){
  HRESULT ci=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);bool ok=false;{
  GUID priv{},pub{};WCHAR saved[2][64]={L"",L""};const WCHAR*K=L"Software\\HorizonsConnect";for(int i=0;i<2;i++){DWORD n=sizeof saved[i];RegGetValueW(HKEY_CURRENT_USER,K,i?L"icsPublic":L"icsCable",RRF_RT_REG_SZ,nullptr,saved[i],&n);}
  if(on){DWORD pi=0;sockaddr_in a{};a.sin_family=AF_INET;a.sin_addr.s_addr=0x08080808;if(GetBestInterfaceEx((sockaddr*)&a,&pi)||pi==cable||!adapterGuid(pi,pub)||!adapterGuid(cable,priv)){logf("internet sharing: this PC has no internet of its own to share");goto out;}}
  else{if(!saved[0][0]){ok=true;goto out;}CLSIDFromString(saved[0],&priv);CLSIDFromString(saved[1],&pub);}
  {ComPtr<INetSharingManager>m;ComPtr<INetSharingEveryConnectionCollection>c;ComPtr<IUnknown>u;ComPtr<IEnumVARIANT>e;HRESULT h=CoCreateInstance(C_SHARE,nullptr,CLSCTX_ALL,I_SHARE,(void**)m.GetAddressOf());
    if(SUCCEEDED(h))h=m->get_EnumEveryConnection(&c);if(SUCCEEDED(h))h=c->get__NewEnum(&u);if(SUCCEEDED(h))h=u->QueryInterface(I_ENUMV,(void**)e.GetAddressOf());if(FAILED(h)){logf("internet sharing is not available on this Windows (%08lx)",h);goto out;}
    ComPtr<INetSharingConfiguration>cp,cc;bool other=false;VARIANT v;VariantInit(&v);
    while(e->Next(1,&v,nullptr)==S_OK){ComPtr<INetConnection>n;ComPtr<INetConnectionProps>p;ComPtr<INetSharingConfiguration>s;BSTR b=nullptr;GUID g{};VARIANT_BOOL en=VARIANT_FALSE;
      if(v.vt==VT_UNKNOWN&&v.punkVal&&SUCCEEDED(v.punkVal->QueryInterface(I_CONN,(void**)n.GetAddressOf()))&&SUCCEEDED(m->get_NetConnectionProps(n.Get(),&p))&&SUCCEEDED(p->get_Guid(&b))&&SUCCEEDED(CLSIDFromString(b,&g))&&SUCCEEDED(m->get_INetSharingConfigurationForINetConnection(n.Get(),&s))){
        s->get_SharingEnabled(&en);if(IsEqualGUID(g,pub))cp=s;else if(IsEqualGUID(g,priv))cc=s;else if(en)other=true;}
      if(b)SysFreeString(b);VariantClear(&v);}
    if(!on){if(cc)cc->DisableSharing();if(cp)cp->DisableSharing();RegDeleteKeyValueW(HKEY_CURRENT_USER,K,L"icsCable");RegDeleteKeyValueW(HKEY_CURRENT_USER,K,L"icsPublic");logf("internet sharing is off");ok=true;goto out;}
    if(other){logf("internet sharing: this PC already shares another connection, leaving it alone");goto out;}
    if(!cp||!cc){logf("internet sharing: network adapter not found");goto out;}
    VARIANT_BOOL e1=VARIANT_FALSE,e2=VARIANT_FALSE;cp->get_SharingEnabled(&e1);cc->get_SharingEnabled(&e2);
    if(!e1||!e2){WCHAR s1[64],s2[64];StringFromGUID2(priv,s1,64);StringFromGUID2(pub,s2,64);RegSetKeyValueW(HKEY_CURRENT_USER,K,L"icsCable",REG_SZ,s1,(DWORD)(wcslen(s1)+1)*2);RegSetKeyValueW(HKEY_CURRENT_USER,K,L"icsPublic",REG_SZ,s2,(DWORD)(wcslen(s2)+1)*2);
      if(!e1)h=cp->EnableSharing(ICSSHARINGTYPE_PUBLIC);if(SUCCEEDED(h)&&!e2)h=cc->EnableSharing(ICSSHARINGTYPE_PRIVATE);
      if(FAILED(h)){logf("internet sharing failed (%08lx)",h);cp->DisableSharing();cc->DisableSharing();RegDeleteKeyValueW(HKEY_CURRENT_USER,K,L"icsCable");RegDeleteKeyValueW(HKEY_CURRENT_USER,K,L"icsPublic");goto out;}}
    logf("internet sharing is on");ok=true;}
  out:;}
  if(SUCCEEDED(ci))CoUninitialize();return ok;}
