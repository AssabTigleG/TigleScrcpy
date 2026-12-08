#include "decoder.hpp"

#include <d3d11.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <objbase.h>

namespace TigleScrcpy {

namespace {

constexpr GUID kClsidH264Decoder = { 0x62CE7E72, 0x4C71, 0x4D20, { 0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D } };
constexpr GUID kIidIMFTransform    = { 0xBF94C121, 0x5B05, 0x4E6F, { 0x80, 0x00, 0xBA, 0x59, 0x89, 0x61, 0x41, 0x4D } };
constexpr GUID kIidIMF2DBuffer     = { 0x7DC9D5F9, 0x9ED9, 0x44EC, { 0x9B, 0xBF, 0x06, 0x00, 0xBB, 0x58, 0x9F, 0xBB } };
constexpr GUID kIidID3D11VideoDev  = { 0x10EC4D5B, 0x975A, 0x4689, { 0xB9, 0xE4, 0xD0, 0xAA, 0xC3, 0x0F, 0xE3, 0x33 } };
constexpr GUID kIidID3D11VideoCtx  = { 0x61F21C45, 0x3C0E, 0x4A74, { 0x9C, 0xEA, 0x67, 0x10, 0x0D, 0x9A, 0xD5, 0xE4 } };

constexpr GUID kMfMediaTypeVideo   = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
constexpr GUID kMfVideoFormatH264  = { 0x34363248, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
constexpr GUID kMfVideoFormatHEVC  = { 0x43564548, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
constexpr GUID kMfVideoFormatNV12  = { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
constexpr GUID kMftCategoryVidDec  = { 0xD6C02D4B, 0x6833, 0x45B4, { 0x97, 0x1A, 0x05, 0xA4, 0xB0, 0x4B, 0xAB, 0x91 } };

constexpr GUID kMfMtMajorType      = { 0x48EBA18E, 0xF8C9, 0x4687, { 0xBF, 0x11, 0x0A, 0x74, 0xC9, 0xF9, 0x6A, 0x8F } };
constexpr GUID kMfMtSubtype        = { 0xF7E34C9A, 0x42E8, 0x4714, { 0xB7, 0x4B, 0xCB, 0x29, 0xD7, 0x2C, 0x35, 0xE5 } };
constexpr GUID kMfMtFrameSize      = { 0x1652C33D, 0xD6B2, 0x4012, { 0xB8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xA3, 0x7D } };
constexpr GUID kMfMtInterlaceMode  = { 0xE2724BB8, 0xE676, 0x4806, { 0xB4, 0xB2, 0xA8, 0xD6, 0xEF, 0xB4, 0x4C, 0xCD } };
constexpr GUID kMfMtDefaultStride  = { 0x644B4E48, 0x1E02, 0x4516, { 0xB0, 0xEB, 0xF6, 0x5C, 0x43, 0x55, 0x00, 0x82 } };
constexpr GUID kMfLowLatency       = { 0x9C27891A, 0xED7A, 0x40E1, { 0x88, 0xE8, 0xB2, 0x27, 0x27, 0xA0, 0x24, 0xEE } };

bool GuidEq(const GUID& a, const GUID& b) {
    const auto* pa = reinterpret_cast<const unsigned int*>(&a);
    const auto* pb = reinterpret_cast<const unsigned int*>(&b);
    return pa[0] == pb[0] && pa[1] == pb[1] && pa[2] == pb[2] && pa[3] == pb[3];
}

constexpr unsigned int kMaxConfigSize = 4096;

} // namespace

struct VideoDecoder {
    HWND hwnd = nullptr;
    int videoW = 0;
    int videoH = 0;
    int displayW = 0;
    int displayH = 0;
    int stride = 0;
    int clientW = 0;
    int clientH = 0;
    bool mfStarted = false;
    bool comStarted = false;

    IMFTransform* mft = nullptr;
    IMFSample* outSample = nullptr;
    IMFMediaBuffer* outBuf = nullptr;
    DWORD outBufSize = 0;

    ID3D11Device* d3dDev = nullptr;
    ID3D11DeviceContext* d3dCtx = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    ID3D11VideoDevice* vidDev = nullptr;
    ID3D11VideoContext* vidCtx = nullptr;
    ID3D11VideoProcessorEnumerator* vpEnum = nullptr;
    ID3D11VideoProcessor* vp = nullptr;
    ID3D11VideoProcessorOutputView* vpOutView = nullptr;
    ID3D11Texture2D* nv12Tex = nullptr;
    ID3D11VideoProcessorInputView* vpInView = nullptr;
    int texW = 0;
    int texH = 0;
    bool hasFrame = false;

    unsigned char configData[kMaxConfigSize] = {};
    unsigned int configSize = 0;
    bool needConfigPrepend = false;

    CRITICAL_SECTION lock = {};
};

static bool SelectNv12OutputType(VideoDecoder* dec) {
    if (!dec->mft) return false;
    for (DWORD i = 0; ; ++i) {
        IMFMediaType* outType = nullptr;
        HRESULT hr = dec->mft->GetOutputAvailableType(0, i, &outType);
        if (FAILED(hr)) break;

        GUID sub = {};
        if (SUCCEEDED(outType->GetGUID(kMfMtSubtype, &sub)) && GuidEq(sub, kMfVideoFormatNV12)) {
            hr = dec->mft->SetOutputType(0, outType, 0);
            UINT64 fs = 0;
            if (SUCCEEDED(outType->GetUINT64(kMfMtFrameSize, &fs))) {
                int w = static_cast<int>(fs >> 32);
                int h = static_cast<int>(fs & 0xFFFFFFFFu);
                if (w > 0 && h > 0) {
                    dec->videoW = w;
                    dec->videoH = h;
                    if (dec->displayW <= 0 || dec->displayW > w) dec->displayW = w;
                    if (dec->displayH <= 0 || dec->displayH > h) dec->displayH = h;
                }
            }
            UINT32 st = 0;
            if (SUCCEEDED(outType->GetUINT32(kMfMtDefaultStride, &st)) && static_cast<int>(st) >= dec->videoW) {
                dec->stride = static_cast<int>(st);
            } else {
                dec->stride = dec->videoW;
            }
            outType->Release();
            return SUCCEEDED(hr);
        }
        outType->Release();
    }
    return false;
}

static void ReleaseVpOutputView(VideoDecoder* dec) {
    if (dec->vpOutView) { dec->vpOutView->Release(); dec->vpOutView = nullptr; }
}

static void ReleaseVpTextures(VideoDecoder* dec) {
    if (dec->vpInView) { dec->vpInView->Release(); dec->vpInView = nullptr; }
    if (dec->nv12Tex)  { dec->nv12Tex->Release();  dec->nv12Tex = nullptr; }
    ReleaseVpOutputView(dec);
    if (dec->vp)       { dec->vp->Release();       dec->vp = nullptr; }
    if (dec->vpEnum)   { dec->vpEnum->Release();   dec->vpEnum = nullptr; }
    dec->hasFrame = false;
}

static bool EnsureVpOutputView(VideoDecoder* dec) {
    if (dec->vpOutView) return true;
    if (!dec->vidDev || !dec->vpEnum || !dec->swapChain) return false;
    ID3D11Texture2D* backBuf = nullptr;
    if (FAILED(dec->swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf)))) {
        return false;
    }
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd = {};
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    HRESULT hr = dec->vidDev->CreateVideoProcessorOutputView(backBuf, dec->vpEnum, &ovd, &dec->vpOutView);
    backBuf->Release();
    return SUCCEEDED(hr);
}

static bool EnsureVideoProcessor(VideoDecoder* dec, int vw, int vh) {
    if (!dec->vidDev || !dec->swapChain || vw <= 0 || vh <= 0) return false;
    if (dec->vp && dec->texW == vw && dec->texH == vh) {
        return EnsureVpOutputView(dec);
    }

    ReleaseVpTextures(dec);

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc = {};
    desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    desc.InputWidth = static_cast<UINT>(vw);
    desc.InputHeight = static_cast<UINT>(vh);
    desc.OutputWidth = static_cast<UINT>(dec->clientW > 0 ? dec->clientW : vw);
    desc.OutputHeight = static_cast<UINT>(dec->clientH > 0 ? dec->clientH : vh);
    desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (FAILED(dec->vidDev->CreateVideoProcessorEnumerator(&desc, &dec->vpEnum))) return false;
    if (FAILED(dec->vidDev->CreateVideoProcessor(dec->vpEnum, 0, &dec->vp))) return false;

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = static_cast<UINT>(vw);
    td.Height = static_cast<UINT>(vh);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    if (FAILED(dec->d3dDev->CreateTexture2D(&td, nullptr, &dec->nv12Tex))) return false;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd = {};
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ivd.Texture2D.MipSlice = 0;
    if (FAILED(dec->vidDev->CreateVideoProcessorInputView(dec->nv12Tex, dec->vpEnum, &ivd, &dec->vpInView))) {
        return false;
    }

    if (!EnsureVpOutputView(dec)) return false;

    dec->texW = vw;
    dec->texH = vh;
    return true;
}

static void EnsureOutputSampleSize(VideoDecoder* dec, DWORD reqSize) {
    if (dec->outSample && dec->outBufSize >= reqSize) return;
    if (dec->outBuf) { dec->outBuf->Release(); dec->outBuf = nullptr; }
    if (dec->outSample) { dec->outSample->Release(); dec->outSample = nullptr; }

    MFCreateSample(&dec->outSample);
    MFCreateMemoryBuffer(reqSize, &dec->outBuf);
    if (dec->outSample && dec->outBuf) {
        dec->outSample->AddBuffer(dec->outBuf);
        dec->outBufSize = reqSize;
    }
}

void GetVideoDestRect(const VideoDecoder* dec, int clientW, int clientH, RECT* outRect) {
    if (!outRect) return;
    int dw = dec ? ((dec->displayW > 0) ? dec->displayW : dec->videoW) : 0;
    int dh = dec ? ((dec->displayH > 0) ? dec->displayH : dec->videoH) : 0;
    if (!dec || dw <= 0 || dh <= 0 || clientW <= 0 || clientH <= 0) {
        outRect->left = 0; outRect->top = 0;
        outRect->right = clientW; outRect->bottom = clientH;
        return;
    }
    long long numW = static_cast<long long>(clientH) * dw;
    long long numH = static_cast<long long>(clientW) * dh;
    int dstW = clientW;
    int dstH = clientH;
    if (numW < numH) {
        dstW = static_cast<int>(numW / dh);
    } else {
        dstH = static_cast<int>(numH / dw);
    }
    int ox = (clientW - dstW) / 2;
    int oy = (clientH - dstH) / 2;
    outRect->left = ox;
    outRect->top = oy;
    outRect->right = ox + dstW;
    outRect->bottom = oy + dstH;
}

static IMFTransform* CreateHevcDecoderMft() {
    MFT_REGISTER_TYPE_INFO inInfo = { kMfMediaTypeVideo, kMfVideoFormatHEVC };
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    UINT32 flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_LOCALMFT;
    if (FAILED(MFTEnumEx(kMftCategoryVidDec, flags, &inInfo, nullptr, &activates, &count)) || !activates) {
        return nullptr;
    }
    IMFTransform* mft = nullptr;
    for (UINT32 i = 0; i < count; ++i) {
        if (!mft && activates[i]) {
            activates[i]->ActivateObject(kIidIMFTransform, reinterpret_cast<void**>(&mft));
        }
        if (activates[i]) activates[i]->Release();
    }
    CoTaskMemFree(activates);
    return mft;
}

bool IsHevcDecoderAvailable() {
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
    MFT_REGISTER_TYPE_INFO inInfo = { kMfMediaTypeVideo, kMfVideoFormatHEVC };
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    UINT32 flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_LOCALMFT;
    bool found = false;
    if (SUCCEEDED(MFTEnumEx(kMftCategoryVidDec, flags, &inInfo, nullptr, &activates, &count)) && activates) {
        found = (count > 0);
        for (UINT32 i = 0; i < count; ++i) {
            if (activates[i]) activates[i]->Release();
        }
        CoTaskMemFree(activates);
    }
    if (mf) MFShutdown();
    if (com) CoUninitialize();
    return found;
}

VideoDecoder* CreateVideoDecoder(HWND hwnd, int initialWidth, int initialHeight, bool useHevc) {
    auto* dec = static_cast<VideoDecoder*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(VideoDecoder)));
    if (!dec) return nullptr;

    InitializeCriticalSection(&dec->lock);
    dec->hwnd = hwnd;
    dec->videoW = (initialWidth > 0) ? initialWidth : 1080;
    dec->videoH = (initialHeight > 0) ? initialHeight : 1920;
    dec->displayW = dec->videoW;
    dec->displayH = dec->videoH;
    dec->stride = dec->videoW;

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    dec->clientW = (rc.right - rc.left > 0) ? (rc.right - rc.left) : 480;
    dec->clientH = (rc.bottom - rc.top > 0) ? (rc.bottom - rc.top) : 854;

    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        dec->comStarted = true;
    }
    if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET))) {
        dec->mfStarted = true;
    }

    DXGI_SWAP_CHAIN_DESC scd = {};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = static_cast<UINT>(dec->clientW);
    scd.BufferDesc.Height = static_cast<UINT>(dec->clientH);
    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                             D3D11_CREATE_DEVICE_VIDEO_SUPPORT, &fl, 1,
                                             D3D11_SDK_VERSION, &scd, &dec->swapChain,
                                             &dec->d3dDev, nullptr, &dec->d3dCtx))) {
        D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                      0, &fl, 1, D3D11_SDK_VERSION, &scd, &dec->swapChain,
                                      &dec->d3dDev, nullptr, &dec->d3dCtx);
    }

    if (dec->d3dDev && dec->d3dCtx) {
        dec->d3dDev->QueryInterface(kIidID3D11VideoDev, reinterpret_cast<void**>(&dec->vidDev));
        dec->d3dCtx->QueryInterface(kIidID3D11VideoCtx, reinterpret_cast<void**>(&dec->vidCtx));
    }
    if (dec->swapChain) {
        IDXGIFactory* dxgiFactory = nullptr;
        if (SUCCEEDED(dec->swapChain->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&dxgiFactory))) && dxgiFactory) {
            dxgiFactory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
            dxgiFactory->Release();
        }
    }

    if (useHevc) {
        dec->mft = CreateHevcDecoderMft();
    }
    if (!dec->mft) {
        useHevc = false;
        if (FAILED(CoCreateInstance(kClsidH264Decoder, nullptr, CLSCTX_INPROC_SERVER,
                                    kIidIMFTransform, reinterpret_cast<void**>(&dec->mft)))) {
            DestroyVideoDecoder(dec);
            return nullptr;
        }
    }

    IMFAttributes* attrs = nullptr;
    if (SUCCEEDED(dec->mft->GetAttributes(&attrs)) && attrs) {
        attrs->SetUINT32(kMfLowLatency, TRUE);
        attrs->Release();
    }

    IMFMediaType* inType = nullptr;
    MFCreateMediaType(&inType);
    if (inType) {
        inType->SetGUID(kMfMtMajorType, kMfMediaTypeVideo);
        inType->SetGUID(kMfMtSubtype, useHevc ? kMfVideoFormatHEVC : kMfVideoFormatH264);
        UINT64 fs = (static_cast<UINT64>(dec->videoW) << 32) | static_cast<UINT32>(dec->videoH);
        inType->SetUINT64(kMfMtFrameSize, fs);
        inType->SetUINT32(kMfMtInterlaceMode, 2); // Progressive
        dec->mft->SetInputType(0, inType, 0);
        inType->Release();
    }

    SelectNv12OutputType(dec);
    dec->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    dec->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return dec;
}

void DestroyVideoDecoder(VideoDecoder* dec) {
    if (!dec) return;
    EnterCriticalSection(&dec->lock);
    ReleaseVpTextures(dec);
    if (dec->outBuf)    dec->outBuf->Release();
    if (dec->outSample) dec->outSample->Release();
    if (dec->mft) {
        dec->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        dec->mft->Release();
    }
    if (dec->vidCtx)    dec->vidCtx->Release();
    if (dec->vidDev)    dec->vidDev->Release();
    if (dec->swapChain) dec->swapChain->Release();
    if (dec->d3dCtx)    dec->d3dCtx->Release();
    if (dec->d3dDev)    dec->d3dDev->Release();
    if (dec->mfStarted) MFShutdown();
    if (dec->comStarted) CoUninitialize();
    LeaveCriticalSection(&dec->lock);
    DeleteCriticalSection(&dec->lock);
    HeapFree(GetProcessHeap(), 0, dec);
}

static void RenderCurrentTexture(VideoDecoder* dec) {
    if (!dec || !dec->vidCtx || !dec->vp || !dec->vpInView || !dec->swapChain) return;
    if (!EnsureVpOutputView(dec)) return;

    int cropW = (dec->displayW > 0 && dec->displayW <= dec->videoW) ? dec->displayW : dec->videoW;
    int cropH = (dec->displayH > 0 && dec->displayH <= dec->videoH) ? dec->displayH : dec->videoH;

    RECT dstRect = {};
    GetVideoDestRect(dec, dec->clientW, dec->clientH, &dstRect);
    RECT srcRect = { 0, 0, cropW, cropH };
    RECT tgtRect = { 0, 0, dec->clientW, dec->clientH };

    D3D11_VIDEO_COLOR bg = {};
    bg.RGBA.A = 1.0f;
    dec->vidCtx->VideoProcessorSetOutputBackgroundColor(dec->vp, FALSE, &bg);
    dec->vidCtx->VideoProcessorSetOutputTargetRect(dec->vp, TRUE, &tgtRect);
    dec->vidCtx->VideoProcessorSetStreamSourceRect(dec->vp, 0, TRUE, &srcRect);
    dec->vidCtx->VideoProcessorSetStreamDestRect(dec->vp, 0, TRUE, &dstRect);

    D3D11_VIDEO_PROCESSOR_STREAM stream = {};
    stream.Enable = TRUE;
    stream.pInputSurface = dec->vpInView;
    dec->vidCtx->VideoProcessorBlt(dec->vp, dec->vpOutView, 0, 1, &stream);
    dec->swapChain->Present(0, 0);
}

void ResizeVideoRenderer(VideoDecoder* dec, int clientWidth, int clientHeight) {
    if (!dec || clientWidth <= 0 || clientHeight <= 0) return;
    EnterCriticalSection(&dec->lock);
    dec->clientW = clientWidth;
    dec->clientH = clientHeight;
    if (dec->swapChain) {
        ReleaseVpOutputView(dec);
        dec->swapChain->ResizeBuffers(0, static_cast<UINT>(clientWidth), static_cast<UINT>(clientHeight),
                                      DXGI_FORMAT_UNKNOWN, 0);
        if (dec->hasFrame) {
            RenderCurrentTexture(dec);
        }
    }
    LeaveCriticalSection(&dec->lock);
}

void PresentLastFrame(VideoDecoder* dec) {
    if (!dec) return;
    EnterCriticalSection(&dec->lock);
    if (dec->hasFrame) {
        RenderCurrentTexture(dec);
    }
    LeaveCriticalSection(&dec->lock);
}

bool CopyFrameToClipboard(VideoDecoder* dec, HWND hwndOwner) {
    if (!dec || !dec->swapChain || !dec->d3dDev || !dec->d3dCtx || !dec->hasFrame) return false;
    EnterCriticalSection(&dec->lock);

    // Re-render current NV12 texture into backbuffer before reading (DXGI_SWAP_EFFECT_DISCARD invalidates post-Present)
    if (dec->vidCtx && dec->vp && dec->vpInView && EnsureVpOutputView(dec)) {
        int cropW = (dec->displayW > 0 && dec->displayW <= dec->videoW) ? dec->displayW : dec->videoW;
        int cropH = (dec->displayH > 0 && dec->displayH <= dec->videoH) ? dec->displayH : dec->videoH;
        RECT dstRect = {};
        GetVideoDestRect(dec, dec->clientW, dec->clientH, &dstRect);
        RECT srcRect = { 0, 0, cropW, cropH };
        RECT tgtRect = { 0, 0, dec->clientW, dec->clientH };
        D3D11_VIDEO_COLOR bg = {};
        bg.RGBA.A = 1.0f;
        dec->vidCtx->VideoProcessorSetOutputBackgroundColor(dec->vp, FALSE, &bg);
        dec->vidCtx->VideoProcessorSetOutputTargetRect(dec->vp, TRUE, &tgtRect);
        dec->vidCtx->VideoProcessorSetStreamSourceRect(dec->vp, 0, TRUE, &srcRect);
        dec->vidCtx->VideoProcessorSetStreamDestRect(dec->vp, 0, TRUE, &dstRect);
        D3D11_VIDEO_PROCESSOR_STREAM stream = {};
        stream.Enable = TRUE;
        stream.pInputSurface = dec->vpInView;
        dec->vidCtx->VideoProcessorBlt(dec->vp, dec->vpOutView, 0, 1, &stream);
    }

    ID3D11Texture2D* backBuf = nullptr;
    if (FAILED(dec->swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) || !backBuf) {
        LeaveCriticalSection(&dec->lock);
        return false;
    }

    D3D11_TEXTURE2D_DESC td = {};
    backBuf->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.MiscFlags = 0;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(dec->d3dDev->CreateTexture2D(&td, nullptr, &staging)) || !staging) {
        backBuf->Release();
        LeaveCriticalSection(&dec->lock);
        return false;
    }

    dec->d3dCtx->CopyResource(staging, backBuf);
    backBuf->Release();

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    HBITMAP hDdb = nullptr;
    if (SUCCEEDED(dec->d3dCtx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData) {
        RECT vrc = {};
        GetVideoDestRect(dec, static_cast<int>(td.Width), static_cast<int>(td.Height), &vrc);
        if (vrc.left < 0) vrc.left = 0;
        if (vrc.top < 0) vrc.top = 0;
        if (vrc.right > static_cast<int>(td.Width)) vrc.right = static_cast<int>(td.Width);
        if (vrc.bottom > static_cast<int>(td.Height)) vrc.bottom = static_cast<int>(td.Height);

        int cw = vrc.right - vrc.left;
        int ch = vrc.bottom - vrc.top;
        if (cw > 0 && ch > 0) {
            SIZE_T pxBytes = static_cast<SIZE_T>(cw) * static_cast<SIZE_T>(ch) * 4;
            auto* px = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, pxBytes));
            if (px) {
                const auto* srcBase = static_cast<const unsigned char*>(mapped.pData);
                int rowBytes = cw * 4;
                for (int y = 0; y < ch; ++y) {
                    const unsigned char* srcRow = srcBase + (static_cast<size_t>(vrc.top + y) * mapped.RowPitch) + (static_cast<size_t>(vrc.left) * 4);
                    unsigned char* dstRow = px + static_cast<size_t>(y) * rowBytes;
                    for (int x = 0; x < cw; ++x) {
                        dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
                        dstRow[x * 4 + 3] = 0xFF;
                    }
                }

                BITMAPINFO bmi = {};
                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bmi.bmiHeader.biWidth = cw;
                bmi.bmiHeader.biHeight = -ch;
                bmi.bmiHeader.biPlanes = 1;
                bmi.bmiHeader.biBitCount = 32;
                bmi.bmiHeader.biCompression = BI_RGB;

                HDC hdcScreen = GetDC(nullptr);
                if (hdcScreen) {
                    hDdb = CreateCompatibleBitmap(hdcScreen, cw, ch);
                    if (hDdb) {
                        SetDIBits(hdcScreen, hDdb, 0, static_cast<UINT>(ch), px, &bmi, DIB_RGB_COLORS);
                    }
                    ReleaseDC(nullptr, hdcScreen);
                }
                HeapFree(GetProcessHeap(), 0, px);
            }
        }
        dec->d3dCtx->Unmap(staging, 0);
    }
    staging->Release();
    LeaveCriticalSection(&dec->lock);

    if (!hDdb) return false;
    bool ok = false;
    for (int i = 0; i < 3; ++i) {
        if (OpenClipboard(hwndOwner)) {
            EmptyClipboard();
            ok = (SetClipboardData(CF_BITMAP, hDdb) != nullptr);
            CloseClipboard();
            break;
        }
        Sleep(10);
    }
    if (!ok) DeleteObject(hDdb);
    return ok;
}

void SetVideoDisplaySize(VideoDecoder* dec, int displayW, int displayH) {
    if (!dec || displayW <= 0 || displayH <= 0) return;
    EnterCriticalSection(&dec->lock);
    dec->displayW = displayW;
    dec->displayH = displayH;
    LeaveCriticalSection(&dec->lock);
}

void GetVideoDimensions(const VideoDecoder* dec, int* outWidth, int* outHeight) {
    if (!dec) return;
    if (outWidth) *outWidth = (dec->displayW > 0) ? dec->displayW : dec->videoW;
    if (outHeight) *outHeight = (dec->displayH > 0) ? dec->displayH : dec->videoH;
}

bool DecodeAndPresentFrame(VideoDecoder* dec, const unsigned char* data, unsigned int size,
                           unsigned long long ptsUs, bool isConfig, bool isKeyFrame) {
    if (!dec || !dec->mft || !data || size == 0) return false;

    if (isConfig) {
        if (size <= kMaxConfigSize) {
            memcpy(dec->configData, data, size);
            dec->configSize = size;
            dec->needConfigPrepend = true;
        }
        return true;
    }

    EnterCriticalSection(&dec->lock);

    unsigned int totalSize = size;
    bool prepend = (isKeyFrame || dec->needConfigPrepend) && dec->configSize > 0;
    if (prepend) {
        totalSize += dec->configSize;
        dec->needConfigPrepend = false;
    }

    IMFMediaBuffer* inBuf = nullptr;
    IMFSample* inSample = nullptr;
    if (SUCCEEDED(MFCreateMemoryBuffer(totalSize, &inBuf)) && SUCCEEDED(MFCreateSample(&inSample))) {
        BYTE* dst = nullptr;
        if (SUCCEEDED(inBuf->Lock(&dst, nullptr, nullptr))) {
            if (prepend) {
                memcpy(dst, dec->configData, dec->configSize);
                memcpy(dst + dec->configSize, data, size);
            } else {
                memcpy(dst, data, size);
            }
            inBuf->Unlock();
            inBuf->SetCurrentLength(totalSize);
            inSample->AddBuffer(inBuf);
            inSample->SetSampleTime(static_cast<LONGLONG>(ptsUs) * 10);
            dec->mft->ProcessInput(0, inSample, 0);
        }
    }
    if (inBuf) inBuf->Release();
    if (inSample) inSample->Release();

    for (;;) {
        MFT_OUTPUT_STREAM_INFO osi = {};
        dec->mft->GetOutputStreamInfo(0, &osi);
        DWORD req = (osi.cbSize > 0) ? osi.cbSize : static_cast<DWORD>(dec->videoW * dec->videoH * 3 / 2 + 4096);
        EnsureOutputSampleSize(dec, req);
        if (!dec->outSample || !dec->outBuf) break;

        dec->outBuf->SetCurrentLength(0);
        MFT_OUTPUT_DATA_BUFFER odb = {};
        odb.pSample = dec->outSample;
        DWORD status = 0;
        HRESULT hr = dec->mft->ProcessOutput(0, 1, &odb, &status);
        if (odb.pEvents) odb.pEvents->Release();

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            SelectNv12OutputType(dec);
            ReleaseVpTextures(dec);
            continue;
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || FAILED(hr)) {
            break;
        }

        IMFMediaBuffer* resBuf = nullptr;
        if (SUCCEEDED(dec->outSample->ConvertToContiguousBuffer(&resBuf)) && resBuf) {
            BYTE* nv12 = nullptr;
            DWORD len = 0;
            if (SUCCEEDED(resBuf->Lock(&nv12, nullptr, &len)) && nv12 && len >= static_cast<DWORD>(dec->videoW * dec->videoH * 3 / 2)) {
                if (EnsureVideoProcessor(dec, dec->videoW, dec->videoH) && dec->vidCtx && dec->vpOutView && dec->vpInView) {
                    UINT rowPitch = static_cast<UINT>((dec->stride >= dec->videoW) ? dec->stride : dec->videoW);
                    dec->d3dCtx->UpdateSubresource(dec->nv12Tex, 0, nullptr, nv12, rowPitch, 0);
                    dec->hasFrame = true;
                    RenderCurrentTexture(dec);
                }
                resBuf->Unlock();
            }
            resBuf->Release();
        }
    }

    LeaveCriticalSection(&dec->lock);
    return true;
}

} // namespace TigleScrcpy
