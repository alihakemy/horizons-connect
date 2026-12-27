#pragma once
#import <AVFoundation/AVFoundation.h>
#import <VideoToolbox/VideoToolbox.h>
#include <atomic>
#include <functional>
#include <vector>
typedef std::function<void(std::vector<uint8_t>&&,bool key,uint64_t ts)> EncodedFn;
struct Encoder{ // low-latency H.264 on the media engine, Annex-B out
  VTCompressionSessionRef s=nullptr;EncodedFn out;std::atomic<int>busy{0};
  bool start(int w,int h,int fps,int bitrate,EncodedFn f);void encode(CVPixelBufferRef,bool key,uint64_t ts);void stop();~Encoder(){stop();}};
struct AnnexB{ // Annex-B frame -> CMSampleBuffer
  CMVideoFormatDescriptionRef fmt=nullptr;std::vector<uint8_t>sps,pps;
  CMSampleBufferRef convert(const std::vector<uint8_t>&);~AnnexB(){if(fmt)CFRelease(fmt);}};
struct ScreenHost{void start(int maxW,int maxH,int fps,std::function<int(double)>bitrate,EncodedFn video,std::function<void(const uint8_t*,size_t)>audio);void stop();void keyframe();void check();int frames();};
void headlessTick(bool force);void headlessStop(); // virtual screen while no monitor is connected
struct AudioOut{void play(const uint8_t*,size_t);void stop();};
int videoSelfTest();
