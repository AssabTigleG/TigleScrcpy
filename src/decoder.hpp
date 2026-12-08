#pragma once

#include <windows.h>

namespace TigleScrcpy {

struct VideoDecoder;

bool IsHevcDecoderAvailable();
VideoDecoder* CreateVideoDecoder(HWND hwnd, int initialWidth, int initialHeight, bool useHevc = false);
void DestroyVideoDecoder(VideoDecoder* dec);

bool DecodeAndPresentFrame(VideoDecoder* dec, const unsigned char* data, unsigned int size,
                           unsigned long long ptsUs, bool isConfig, bool isKeyFrame);

void ResizeVideoRenderer(VideoDecoder* dec, int clientWidth, int clientHeight);
void PresentLastFrame(VideoDecoder* dec);
void SetVideoDisplaySize(VideoDecoder* dec, int displayW, int displayH);
void GetVideoDimensions(const VideoDecoder* dec, int* outWidth, int* outHeight);
void GetVideoDestRect(const VideoDecoder* dec, int clientW, int clientH, RECT* outRect);
bool CopyFrameToClipboard(VideoDecoder* dec, HWND hwndOwner);

} // namespace TigleScrcpy
