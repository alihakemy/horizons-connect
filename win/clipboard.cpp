// Reads and writes the Windows clipboard: text, HTML, RTF, pictures, files.
#include "win.h"
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
static std::string U8(const WCHAR*w,int n){int k=WideCharToMultiByte(CP_UTF8,0,w,n,nullptr,0,nullptr,nullptr);std::string s(k>0?k:0,0);if(k>0)WideCharToMultiByte(CP_UTF8,0,w,n,&s[0],k,nullptr,nullptr);return s;}
static std::wstring W16(const std::string&s){int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);std::wstring w(n,0);MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),&w[0],n);return w;}
template<class T>struct P{T*p=nullptr;~P(){if(p)p->Release();}T*operator->(){return p;}T**operator&(){return &p;}operator T*(){return p;}};
static UINT fmt(const WCHAR*n){return RegisterClipboardFormatW(n);}
static UINT fHtml(){static UINT f=fmt(L"HTML Format");return f;}static UINT fRtf(){static UINT f=fmt(L"Rich Text Format");return f;}static UINT fPng(){static UINT f=fmt(L"PNG");return f;}

static bool toPng(const std::string&img,std::string&out){ // any picture file (here: BMP) -> PNG
  P<IWICImagingFactory>f;P<IWICStream>in;P<IWICBitmapDecoder>d;P<IWICBitmapFrameDecode>fr;P<IWICFormatConverter>cv;P<IStream>mem;P<IWICBitmapEncoder>e;P<IWICBitmapFrameEncode>fe;
  if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_IWICImagingFactory,(void**)&f))||FAILED(f->CreateStream(&in))||FAILED(in->InitializeFromMemory((BYTE*)img.data(),(DWORD)img.size()))||FAILED(f->CreateDecoderFromStream(in,nullptr,WICDecodeMetadataCacheOnDemand,&d))||FAILED(d->GetFrame(0,&fr))||
    FAILED(f->CreateFormatConverter(&cv))||FAILED(cv->Initialize(fr,GUID_WICPixelFormat24bppBGR,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||FAILED(CreateStreamOnHGlobal(nullptr,TRUE,&mem))||FAILED(f->CreateEncoder(GUID_ContainerFormatPng,nullptr,&e))||
    FAILED(e->Initialize(mem,WICBitmapEncoderNoCache))||FAILED(e->CreateNewFrame(&fe,nullptr))||FAILED(fe->Initialize(nullptr)))return false;
  UINT w=0,h=0;cv->GetSize(&w,&h);WICPixelFormatGUID g=GUID_WICPixelFormat24bppBGR;if(FAILED(fe->SetSize(w,h))||FAILED(fe->SetPixelFormat(&g))||FAILED(fe->WriteSource(cv,nullptr))||FAILED(fe->Commit())||FAILED(e->Commit()))return false;
  STATSTG st{};HGLOBAL hg=nullptr;if(FAILED(mem->Stat(&st,STATFLAG_NONAME))||FAILED(GetHGlobalFromStream(mem,&hg)))return false;out.assign((const char*)GlobalLock(hg),(size_t)st.cbSize.QuadPart);GlobalUnlock(hg);return true;}
static bool toDib(const std::string&png,std::string&out){ // PNG -> 32-bit CF_DIB on white, for programs that do not know PNG
  P<IWICImagingFactory>f;P<IWICStream>in;P<IWICBitmapDecoder>d;P<IWICBitmapFrameDecode>fr;P<IWICFormatConverter>cv;UINT w=0,h=0;
  if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_IWICImagingFactory,(void**)&f))||FAILED(f->CreateStream(&in))||FAILED(in->InitializeFromMemory((BYTE*)png.data(),(DWORD)png.size()))||FAILED(f->CreateDecoderFromStream(in,nullptr,WICDecodeMetadataCacheOnDemand,&d))||FAILED(d->GetFrame(0,&fr))||
    FAILED(f->CreateFormatConverter(&cv))||FAILED(cv->Initialize(fr,GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||FAILED(cv->GetSize(&w,&h))||!w||!h||(uint64_t)w*h>200000000)return false;
  std::vector<uint8_t>px((size_t)w*h*4);if(FAILED(cv->CopyPixels(nullptr,w*4,(UINT)px.size(),px.data())))return false;BITMAPINFOHEADER b{};b.biSize=sizeof b;b.biWidth=(LONG)w;b.biHeight=(LONG)h;b.biPlanes=1;b.biBitCount=32;b.biSizeImage=(DWORD)px.size();
  out.resize(sizeof b+px.size());memcpy(&out[0],&b,sizeof b);for(UINT y=0;y<h;y++){auto*s=px.data()+(size_t)y*w*4;auto*o=(uint8_t*)&out[sizeof b+(size_t)(h-1-y)*w*4];for(UINT x=0;x<w;x++,s+=4,o+=4){int a=255-s[3];for(int k=0;k<3;k++)o[k]=(uint8_t)std::min(255,s[k]+a);o[3]=255;}}
  return true;}

static std::string bytes(UINT f){std::string s;if(HANDLE h=IsClipboardFormatAvailable(f)?GetClipboardData(f):nullptr)if(auto*p=(const char*)GlobalLock(h)){s.assign(p,GlobalSize(h));GlobalUnlock(h);}return s;}
int readClipboard(HWND ui,Clip&c){ // 1 = something to send, 0 = nothing, -1 = busy, try again
  if(GetClipboardOwner()==ui)return 0;if(!OpenClipboard(ui))return -1;static UINT no=fmt(L"ExcludeClipboardContentFromMonitorProcessing"),ig=fmt(L"Clipboard Viewer Ignore");std::string bmp;
  if(!IsClipboardFormatAvailable(no)&&!IsClipboardFormatAvailable(ig)){ // passwords stay here
    if(HANDLE h=IsClipboardFormatAvailable(CF_HDROP)?GetClipboardData(CF_HDROP):nullptr){auto d=(HDROP)h;UINT n=DragQueryFileW(d,0xFFFFFFFF,nullptr,0);for(UINT i=0;i<n;i++){std::wstring w(DragQueryFileW(d,i,nullptr,0)+1,0);w.resize(DragQueryFileW(d,i,&w[0],(UINT)w.size()));if(!w.empty())c.files.push_back(U8(w.data(),(int)w.size()));}}
    if(c.files.empty()){
      std::string t=bytes(CF_UNICODETEXT);std::wstring w((const WCHAR*)t.data(),wcsnlen((const WCHAR*)t.data(),t.size()/2));size_t j=0;for(size_t i=0;i<w.size();i++)if(!(w[i]=='\r'&&i+1<w.size()&&w[i+1]=='\n'))w[j++]=w[i];w.resize(j);c.text=U8(w.data(),(int)w.size());
      c.html=htmlFromWindows(bytes(fHtml()));c.rtf=bytes(fRtf());while(!c.rtf.empty()&&!c.rtf.back())c.rtf.pop_back();
      bool link=!c.text.compare(0,4,"http")&&c.text.find_first_of(" \n\t")==std::string::npos; // Office adds a picture of the text: only send pictures that were copied as pictures
      if(c.text.empty()||link){c.png=bytes(fPng());if(c.png.compare(0,4,"\x89PNG"))c.png.clear();if(c.png.empty())bmp=bytes(CF_DIB);}}}
  CloseClipboard();
  if(!bmp.empty())if(size_t o=dibPixelOffset((const uint8_t*)bmp.data(),bmp.size())){BITMAPFILEHEADER h{};h.bfType=0x4D42;h.bfSize=(DWORD)(sizeof h+bmp.size());h.bfOffBits=(DWORD)(sizeof h+o);if(!toPng(std::string((char*)&h,sizeof h)+bmp,c.png))logf("clipboard: could not read the picture");}
  return !c.empty();}
static bool set(UINT f,const void*d,size_t n,size_t zero=0){HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,n+zero);if(!g)return false;memcpy(GlobalLock(g),d,n);GlobalUnlock(g);if(SetClipboardData(f,g))return true;GlobalFree(g);return false;}
bool writeClipboard(HWND ui,const Clip&c){std::string dib;if(!c.png.empty()&&!toDib(c.png,dib))logf("clipboard: could not convert the picture");
  bool open=false;for(int i=0;i<25&&!(open=OpenClipboard(ui));i++)Sleep(20);if(!open){logf("clipboard: another program keeps the clipboard busy");return false;}EmptyClipboard();bool ok=true;
  if(!c.files.empty()){DROPFILES h{};h.pFiles=sizeof h;h.fWide=TRUE;std::string b((char*)&h,sizeof h);for(auto&f:c.files){std::wstring w=W16(f);b.append((const char*)w.c_str(),(w.size()+1)*2);}ok=set(CF_HDROP,b.data(),b.size(),2);DWORD copy=DROPEFFECT_COPY;set(fmt(L"Preferred DropEffect"),&copy,4);}
  else{if(!c.text.empty()){std::wstring t;for(WCHAR x:W16(c.text)){if(x=='\n')t+=L'\r';t+=x;}ok&=set(CF_UNICODETEXT,t.data(),t.size()*2,2);}
    if(!c.html.empty()){std::string h=htmlToWindows(c.html);ok&=set(fHtml(),h.data(),h.size(),1);}if(!c.rtf.empty())ok&=set(fRtf(),c.rtf.data(),c.rtf.size(),1);
    if(!c.png.empty())ok&=set(fPng(),c.png.data(),c.png.size());if(!dib.empty())ok&=set(CF_DIB,dib.data(),dib.size());}
  CloseClipboard();if(!ok)logf("clipboard: Windows refused the copy");return ok;}
