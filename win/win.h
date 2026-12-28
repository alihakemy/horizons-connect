#pragma once
#include "../core/node.h"
#include <windows.h>
typedef std::function<void(std::vector<uint8_t>&&,bool key,uint64_t ts)> EncodedFn;
struct ScreenHost{std::thread t;std::atomic<bool>run{false},key{false};void start(int maxW,int maxH,int fps,std::function<int(double)>bitrate,EncodedFn f);void stop();};
struct Viewer{ // decodes and draws on its own thread
  std::thread t;std::atomic<bool>run{false};std::mutex m;struct F{std::vector<uint8_t>d;uint64_t ts,at;};std::vector<F>q;HANDLE ev=nullptr,ended=nullptr;std::atomic<int>vw{0},vh{0};
  void start(HWND w,std::function<void()>needKey);void frame(std::vector<uint8_t>&&f,uint64_t ts);void stop();};
struct AudioHost{std::thread t;std::atomic<bool>run{false};void start(std::function<void(const uint8_t*,size_t)>f);void stop();};
struct AudioOut{void play(const uint8_t*p,size_t n);void stop();};
int videoSelfTest();
int readClipboard(HWND ui,Clip&c);bool writeClipboard(HWND ui,const Clip&c);
bool shareInternet(bool on,DWORD cableIndex);
