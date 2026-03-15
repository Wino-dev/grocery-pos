/**
 * barcode_reader_api
 *
 * Pure C++ 1D Barcode Reader (EAN-13 / UPC-A / Code-128)
 * - Camera: Windows DirectShow (OS-level COM API, no third-party libs)
 *
 * Compile in Code::Blocks
 *
 * Go to Project → Build Options → Linker settings → Link libraries → Add the following:
 *
 * ole32
 * oleaut32
 * strmiids
 * uuid
 *
 * Usage:
 *   std::string code = readBarcodeFromCamera();
 *   std::cout << code << std::endl;
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dshow.h>
#include <strmif.h>
#include <uuids.h>
#include <amvideo.h>
#include <initguid.h>

#include <conio.h>

#include <iostream>
#include <string>
#include <vector>
#include <array>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <stdexcept>
#include <chrono>
#include <thread>

#define STARTING_INDEX 0
#define UP_ARROW_KEY_INT 72
#define DOWN_ARROW_KEY_INT 80
#define GO_UP 0
#define GO_DOWN 1
#define ENTER_KEY_PRESSED 13

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

// ─────────────────────────────────────────────────────────────────────────────
// Minimal COM smart pointer (no ATL/WRL)
// ─────────────────────────────────────────────────────────────────────────────
template<typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    explicit ComPtr(T* raw) : p(raw) {}
    ~ComPtr() { if (p) p->Release(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : p(o.p) { o.p = nullptr; }
    T** operator&() { return &p; }
    T*  operator->() { return p; }
    T*  get() { return p; }
    explicit operator bool() const { return p != nullptr; }
    void reset() { if (p) { p->Release(); p = nullptr; } }
};

// ─────────────────────────────────────────────────────────────────────────────
// ISampleGrabberCB / ISampleGrabber (redefined; qedit.h is often absent)
// ─────────────────────────────────────────────────────────────────────────────
DEFINE_GUID(IID_ISampleGrabberCB,
    0x0579154A,0x2B53,0x4994,0xB0,0xD0,0xE7,0x73,0x14,0x8E,0xFF,0x85);
DEFINE_GUID(IID_ISampleGrabber,
    0x6B652FFF,0x11FE,0x4FCE,0x92,0xAD,0x02,0x66,0xB5,0xD7,0xC7,0x8F);
DEFINE_GUID(CLSID_SampleGrabber,
    0xC1F400A0,0x3F08,0x11D3,0x9F,0x0B,0x00,0x60,0x08,0x03,0x9E,0x37);
DEFINE_GUID(CLSID_NullRenderer,
    0xC1F400A4,0x3F08,0x11D3,0x9F,0x0B,0x00,0x60,0x08,0x03,0x9E,0x37);

MIDL_INTERFACE("0579154A-2B53-4994-B0D0-E773148EFF85")
ISampleGrabberCB : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample*) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE*, long)   = 0;
};

MIDL_INTERFACE("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")
ISampleGrabber : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL)                      = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE*)    = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL)                = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long*, long*)        = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample**)      = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB*, long)  = 0;
};

static void FreeMediaType(AM_MEDIA_TYPE& mt) {
    if (mt.cbFormat && mt.pbFormat) { CoTaskMemFree(mt.pbFormat); mt.pbFormat = nullptr; mt.cbFormat = 0; }
    if (mt.pUnk) { mt.pUnk->Release(); mt.pUnk = nullptr; }
}

// ─────────────────────────────────────────────────────────────────────────────
// Shared frame (filled by callback, consumed by main thread)
// ─────────────────────────────────────────────────────────────────────────────
struct SharedFrame {
    CRITICAL_SECTION   cs;
    std::vector<BYTE>  data;
    int width = 0, height = 0;
    bool ready = false;
    SharedFrame()  { InitializeCriticalSection(&cs); }
    ~SharedFrame() { DeleteCriticalSection(&cs); }
};

// ─────────────────────────────────────────────────────────────────────────────
// ISampleGrabberCB implementation
// ─────────────────────────────────────────────────────────────────────────────
class FrameGrabber : public ISampleGrabberCB {
public:
    explicit FrameGrabber(SharedFrame& sf) : sf_(sf), refs_(1) {}

    ULONG   STDMETHODCALLTYPE AddRef()  override { return InterlockedIncrement(&refs_); }
    ULONG   STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ISampleGrabberCB) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE* buf, long len) override {
        EnterCriticalSection(&sf_.cs);
        sf_.data.assign(buf, buf + len);
        sf_.ready = true;
        LeaveCriticalSection(&sf_.cs);
        return S_OK;
    }
private:
    SharedFrame& sf_;
    LONG refs_;
};

// ─────────────────────────────────────────────────────────────────────────────
// GrayFrame + DirectShow camera wrapper
// ─────────────────────────────────────────────────────────────────────────────
struct GrayFrame { std::vector<uint8_t> pixels; int width = 0, height = 0; };

class DSCamera {
public:
    explicit DSCamera(int deviceIndex = 0, int wantW = 640, int wantH = 480) {
        HRESULT hr;

        // ── Filter Graph ─────────────────────────────────────────────────────
        hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IGraphBuilder, (void**)&graph_.p);
        if (FAILED(hr)) throw std::runtime_error("FilterGraph CoCreateInstance failed");

        hr = graph_->QueryInterface(IID_IMediaControl, (void**)&ctrl_.p);
        if (FAILED(hr)) throw std::runtime_error("IMediaControl QI failed");

        // ── Enumerate capture devices ────────────────────────────────────────
        ComPtr<ICreateDevEnum> devEnum;
        hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                              IID_ICreateDevEnum, (void**)&devEnum.p);
        if (FAILED(hr)) throw std::runtime_error("SystemDeviceEnum failed");

        ComPtr<IEnumMoniker> enumMon;
        hr = devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &enumMon.p, 0);
        if (hr != S_OK) throw std::runtime_error("No video capture devices found");

        ComPtr<IMoniker> moniker;
        for (int idx = 0; enumMon->Next(1, &moniker.p, nullptr) == S_OK; ++idx) {
            if (idx == deviceIndex) break;
            moniker.reset();
        }
        if (!moniker) throw std::runtime_error("Camera device index out of range");

        // ── Bind capture filter ──────────────────────────────────────────────
        ComPtr<IBaseFilter> capFilter;
        hr = moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&capFilter.p);
        if (FAILED(hr)) throw std::runtime_error("BindToObject failed");
        graph_->AddFilter(capFilter.get(), L"Capture");

        // ── Optional: set resolution via IAMStreamConfig ─────────────────────
        ComPtr<ICaptureGraphBuilder2> cgb;
        hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                              IID_ICaptureGraphBuilder2, (void**)&cgb.p);
        if (SUCCEEDED(hr)) {
            cgb->SetFiltergraph(graph_.get());
            ComPtr<IAMStreamConfig> sc;
            cgb->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
                               capFilter.get(), IID_IAMStreamConfig, (void**)&sc.p);
            if (sc) {
                int cnt = 0, size = 0;
                sc->GetNumberOfCapabilities(&cnt, &size);
                for (int i = 0; i < cnt; ++i) {
                    VIDEO_STREAM_CONFIG_CAPS caps;
                    AM_MEDIA_TYPE* mt = nullptr;
                    if (FAILED(sc->GetStreamCaps(i, &mt, (BYTE*)&caps))) continue;
                    if (mt->formattype == FORMAT_VideoInfo && mt->pbFormat) {
                        auto* vh = (VIDEOINFOHEADER*)mt->pbFormat;
                        if (std::abs(vh->bmiHeader.biWidth  - wantW) < 64 &&
                            std::abs(vh->bmiHeader.biHeight - wantH) < 64)
                            sc->SetFormat(mt);
                    }
                    FreeMediaType(*mt); CoTaskMemFree(mt);
                }
            }
        }

        // ── Sample Grabber filter ────────────────────────────────────────────
        ComPtr<IBaseFilter> grabFilter;
        hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IBaseFilter, (void**)&grabFilter.p);
        if (FAILED(hr)) throw std::runtime_error("SampleGrabber CoCreateInstance failed");

        hr = grabFilter->QueryInterface(IID_ISampleGrabber, (void**)&grabber_.p);
        if (FAILED(hr)) throw std::runtime_error("ISampleGrabber QI failed");

        // Force RGB24
        AM_MEDIA_TYPE mt{};
        mt.majortype  = MEDIATYPE_Video;
        mt.subtype    = MEDIASUBTYPE_RGB24;
        mt.formattype = FORMAT_VideoInfo;
        grabber_->SetMediaType(&mt);
        grabber_->SetOneShot(FALSE);
        grabber_->SetBufferSamples(FALSE);
        graph_->AddFilter(grabFilter.get(), L"SampleGrabber");

        // ── Null Renderer ────────────────────────────────────────────────────
        ComPtr<IBaseFilter> nullFilter;
        hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IBaseFilter, (void**)&nullFilter.p);
        if (FAILED(hr)) throw std::runtime_error("NullRenderer CoCreateInstance failed");
        graph_->AddFilter(nullFilter.get(), L"NullRenderer");

        // ── Connect: Capture -> SampleGrabber -> NullRenderer ────────────────
        if (!cgb) throw std::runtime_error("CaptureGraphBuilder2 unavailable");
        hr = cgb->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
                               capFilter.get(), grabFilter.get(), nullFilter.get());
        if (FAILED(hr)) throw std::runtime_error("RenderStream failed");

        // ── Register callback ────────────────────────────────────────────────
        cb_ = new FrameGrabber(shared_);
        grabber_->SetCallback(cb_, 1); // 1 = BufferCB

        // ── Read actual dimensions ───────────────────────────────────────────
        AM_MEDIA_TYPE connMT{};
        if (SUCCEEDED(grabber_->GetConnectedMediaType(&connMT)) &&
            connMT.formattype == FORMAT_VideoInfo && connMT.pbFormat) {
            auto* vh = (VIDEOINFOHEADER*)connMT.pbFormat;
            shared_.width  = vh->bmiHeader.biWidth;
            shared_.height = std::abs(vh->bmiHeader.biHeight);
        }
        FreeMediaType(connMT);

        ctrl_->Run();
    }

    ~DSCamera() {
        if (ctrl_) ctrl_->Stop();
        if (cb_)   cb_->Release();
    }

    GrayFrame captureGray(int timeoutMs = 3000) {
        // Clear stale frame flag
        EnterCriticalSection(&shared_.cs);
        shared_.ready = false;
        LeaveCriticalSection(&shared_.cs);

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            EnterCriticalSection(&shared_.cs);
            bool r = shared_.ready;
            LeaveCriticalSection(&shared_.cs);
            if (r) break;
            if (std::chrono::steady_clock::now() > deadline)
                throw std::runtime_error("Timeout waiting for camera frame");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        EnterCriticalSection(&shared_.cs);
        std::vector<BYTE> raw = shared_.data;
        int W = shared_.width, H = shared_.height;
        LeaveCriticalSection(&shared_.cs);

        // DirectShow RGB24 is bottom-up, BGR order, stride padded to 4 bytes
        GrayFrame gf;
        gf.width  = W;
        gf.height = H;
        gf.pixels.resize((size_t)(W * H));

        int stride = ((W * 3 + 3) / 4) * 4;
        for (int y = 0; y < H; ++y) {
            int srcRow = H - 1 - y; // flip
            const BYTE* rp = raw.data() + (size_t)(srcRow * stride);
            for (int x = 0; x < W; ++x) {
                uint8_t b = rp[x*3+0], g = rp[x*3+1], r2 = rp[x*3+2];
                gf.pixels[(size_t)(y*W+x)] =
                    (uint8_t)(0.299f*r2 + 0.587f*g + 0.114f*b);
            }
        }
        return gf;
    }

private:
    ComPtr<IGraphBuilder>  graph_;
    ComPtr<IMediaControl>  ctrl_;
    ComPtr<ISampleGrabber> grabber_;
    SharedFrame            shared_;
    FrameGrabber*          cb_ = nullptr;
};

// ─────────────────────────────────────────────────────────────────────────────
// Image helpers
// ─────────────────────────────────────────────────────────────────────────────
static std::vector<bool> binarize(const uint8_t* row, int len) {
    const int W = std::max(1, len / 20);
    std::vector<bool> out((size_t)len);
    for (int i = 0; i < len; ++i) {
        int lo = std::max(0, i-W), hi = std::min(len-1, i+W);
        int sum = 0;
        for (int j = lo; j <= hi; ++j) sum += row[j];
        out[(size_t)i] = row[i] < (sum / (hi-lo+1) - 8);
    }
    return out;
}

static std::vector<int> runLengths(const std::vector<bool>& bits, bool& startsBlack) {
    if (bits.empty()) return {};
    std::vector<int> runs;
    bool cur = bits[0]; startsBlack = cur; int cnt = 1;
    for (size_t i = 1; i < bits.size(); ++i) {
        if (bits[i] == cur) ++cnt;
        else { runs.push_back(cnt); cnt = 1; cur = bits[i]; }
    }
    runs.push_back(cnt);
    return runs;
}

// ─────────────────────────────────────────────────────────────────────────────
// EAN-13 / UPC-A Decoder
// ─────────────────────────────────────────────────────────────────────────────
static const int L_CODE[10][4] = {
    {3,2,1,1},{2,2,2,1},{2,1,2,2},{1,4,1,1},{1,1,3,2},
    {1,2,3,1},{1,1,1,4},{1,3,1,2},{1,2,1,3},{3,1,1,2}
};
static const int G_CODE[10][4] = {
    {1,1,2,3},{1,2,2,2},{2,2,1,2},{1,1,4,1},{2,3,1,1},
    {1,3,2,1},{4,1,1,1},{2,1,3,1},{3,1,2,1},{2,1,1,3}
};
static const int R_CODE[10][4] = {
    {3,2,1,1},{2,2,2,1},{2,1,2,2},{1,4,1,1},{1,1,3,2},
    {1,2,3,1},{1,1,1,4},{1,3,1,2},{1,2,1,3},{3,1,1,2}
};
static const int PARITY_TABLE[10][6] = {
    {0,0,0,0,0,0},{0,0,1,0,1,1},{0,0,1,1,0,1},{0,0,1,1,1,0},
    {0,1,0,0,1,1},{0,1,1,0,0,1},{0,1,1,1,0,0},{0,1,0,1,0,1},
    {0,1,0,1,1,0},{0,1,1,0,1,0}
};

static std::array<int,4> norm4(const int* r, double unit) {
    std::array<int,4> n{};
    int sum = 0;
    for (int i = 0; i < 4; ++i) { n[i] = (int)std::round(r[i]/unit); sum += n[i]; }
    int diff = 7 - sum;
    if (diff) {
        int best = 0;
        for (int i=1;i<4;++i) if (n[i]>n[best]) best=i;
        n[best] += diff;
    }
    return n;
}

static int matchDigit(const std::array<int,4>& n, const int code[][4]) {
    for (int d = 0; d < 10; ++d) {
        bool ok = true;
        for (int i = 0; i < 4; ++i) if (n[i] != code[d][i]) { ok=false; break; }
        if (ok) return d;
    }
    return -1;
}

static bool ean13Check(const std::array<int,13>& d) {
    int s = 0;
    for (int i=0;i<12;++i) s += d[i] * (i%2==0?1:3);
    return ((10-(s%10))%10) == d[12];
}

static std::string tryDecodeEAN13(const std::vector<int>& runs, bool startsBlack) {
    if (runs.size() < 59) return "";
    for (size_t gi = startsBlack?0:1; gi+58 < runs.size(); gi+=2) {
        const int* g = runs.data()+gi;
        double unit = (g[0]+g[1]+g[2])/3.0;
        if (unit < 1.0) continue;
        if (std::abs(g[0]-unit)>unit*0.5) continue;
        if (std::abs(g[1]-unit)>unit*0.5) continue;
        if (std::abs(g[2]-unit)>unit*0.5) continue;

        size_t pos = gi+3;
        std::array<int,6> ld{}, pb{};
        bool ok = true;
        for (int d=0;d<6&&ok;++d,pos+=4) {
            if (pos+3>=runs.size()){ok=false;break;}
            auto n = norm4(runs.data()+pos, unit);
            double nu = (runs[pos]+runs[pos+1]+runs[pos+2]+runs[pos+3])/7.0;
            unit = unit*0.7+nu*0.3;
            int dl = matchDigit(n,L_CODE), dg = matchDigit(n,G_CODE);
            if (dl>=0){ld[d]=dl;pb[d]=0;}
            else if(dg>=0){ld[d]=dg;pb[d]=1;}
            else ok=false;
        }
        if (!ok) continue;

        int fd=-1;
        for(int f=0;f<10;++f){
            bool m=true;
            for(int i=0;i<6;++i) if(pb[i]!=PARITY_TABLE[f][i]){m=false;break;}
            if(m){fd=f;break;}
        }
        if(fd<0) continue;

        if(pos+4>=runs.size()) continue;
        bool cg=true;
        for(int ci=0;ci<5&&cg;++ci)
            if(std::abs(runs[pos+ci]-unit)>unit*0.6) cg=false;
        if(!cg) continue;
        pos+=5;

        std::array<int,6> rd{};
        for(int d=0;d<6&&ok;++d,pos+=4){
            if(pos+3>=runs.size()){ok=false;break;}
            auto n = norm4(runs.data()+pos,unit);
            double nu=(runs[pos]+runs[pos+1]+runs[pos+2]+runs[pos+3])/7.0;
            unit=unit*0.7+nu*0.3;
            int dr=matchDigit(n,R_CODE);
            if(dr>=0) rd[d]=dr; else ok=false;
        }
        if(!ok) continue;

        std::array<int,13> digits{};
        digits[0]=fd;
        for(int i=0;i<6;++i) digits[i+1]=ld[i];
        for(int i=0;i<6;++i) digits[i+7]=rd[i];
        if(!ean13Check(digits)) continue;

        std::string res;
        for(int x:digits) res+=(char)('0'+x);
        return res;
    }
    return "";
}

// ─────────────────────────────────────────────────────────────────────────────
// Code-128 Decoder
// ─────────────────────────────────────────────────────────────────────────────
static const int C128[107][6] = {
    {2,1,2,2,2,2},{2,2,2,1,2,2},{2,2,2,2,2,1},{1,2,1,2,2,3},
    {1,2,1,3,2,2},{1,3,1,2,2,2},{1,2,2,2,1,3},{1,2,2,3,1,2},
    {1,3,2,2,1,2},{2,2,1,2,1,3},{2,2,1,3,1,2},{2,3,1,2,1,2},
    {1,1,2,2,3,2},{1,2,2,1,3,2},{1,2,2,2,3,1},{1,1,3,2,2,2},
    {1,2,3,1,2,2},{1,2,3,2,2,1},{2,2,3,2,1,1},{2,2,1,1,3,2},
    {2,2,1,2,3,1},{2,1,3,2,1,2},{2,2,3,1,1,2},{3,1,2,1,3,1},
    {3,1,1,2,2,2},{3,2,1,1,2,2},{3,2,1,2,2,1},{3,1,2,2,1,2},
    {3,2,2,1,1,2},{3,2,2,2,1,1},{2,1,2,1,2,3},{2,1,2,3,2,1},
    {2,3,2,1,2,1},{1,1,1,3,2,3},{1,3,1,1,2,3},{1,3,1,3,2,1},
    {1,1,2,3,1,3},{1,3,2,1,1,3},{1,3,2,3,1,1},{2,1,1,3,1,3},
    {2,3,1,1,1,3},{2,3,1,3,1,1},{1,1,2,1,3,3},{1,1,2,3,3,1},
    {1,3,2,1,3,1},{1,1,3,1,2,3},{1,1,3,3,2,1},{1,3,3,1,2,1},
    {3,1,3,1,2,1},{2,1,1,3,3,1},{2,3,1,1,3,1},{2,1,3,1,1,3},
    {2,1,3,3,1,1},{2,1,3,1,3,1},{3,1,1,1,2,3},{3,1,1,3,2,1},
    {3,3,1,1,2,1},{3,1,2,1,1,3},{3,1,2,3,1,1},{3,3,2,1,1,1},
    {3,1,4,1,1,1},{2,2,1,4,1,1},{4,3,1,1,1,1},{1,1,1,2,2,4},
    {1,1,1,4,2,2},{1,2,1,1,2,4},{1,2,1,4,2,1},{1,4,1,1,2,2},
    {1,4,1,2,2,1},{1,1,2,2,1,4},{1,1,2,4,1,2},{1,2,2,1,1,4},
    {1,2,2,4,1,1},{1,4,2,1,1,2},{1,4,2,2,1,1},{2,4,1,2,1,1},
    {2,2,1,1,1,4},{4,1,3,1,1,1},{2,4,1,1,1,2},{1,3,4,1,1,1},
    {1,1,1,2,4,2},{1,2,1,1,4,2},{1,2,1,2,4,1},{1,1,4,2,1,2},
    {1,2,4,1,1,2},{1,2,4,2,1,1},{4,1,1,2,1,2},{4,2,1,1,1,2},
    {4,2,1,2,1,1},{2,1,2,1,4,1},{2,1,4,1,2,1},{4,1,2,1,2,1},
    {1,1,1,1,4,3},{1,1,1,3,4,1},{1,3,1,1,4,1},{1,1,4,1,1,3},
    {1,1,4,3,1,1},{4,1,1,1,1,3},{4,1,1,3,1,1},{1,1,3,1,4,1},
    {1,1,4,1,3,1},{3,1,1,1,4,1},{4,1,1,1,3,1},{2,1,1,4,1,2},
    {2,1,1,2,1,4},{2,1,1,2,3,2},{2,3,3,1,1,1}
};

static int matchC128(const int* r, double unit) {
    std::array<int,6> n{};
    for (int i=0;i<6;++i) n[i]=(int)std::round(r[i]/unit);
    for (int v=0;v<107;++v) {
        bool ok=true;
        for(int i=0;i<6;++i) if(n[i]!=C128[v][i]){ok=false;break;}
        if(ok) return v;
    }
    return -1;
}

static std::string tryDecodeCode128(const std::vector<int>& runs, bool startsBlack) {
    if (runs.size() < 7) return "";
    for (size_t gi = startsBlack?0:1; gi+6<runs.size(); gi+=2) {
        double unit=0;
        for(int i=0;i<6;++i) unit+=runs[gi+i];
        unit/=11.0;
        if(unit<1.0) continue;
        int startSym = matchC128(runs.data()+gi, unit);
        if(startSym!=103&&startSym!=104&&startSym!=105) continue;

        int codeSet = startSym-103;
        std::vector<int> vals;
        vals.push_back(startSym);
        size_t pos=gi+6;
        bool ok=true;
        while(ok && pos+5<runs.size()) {
            double nu=0; for(int i=0;i<6;++i) nu+=runs[pos+i]; nu/=11.0;
            unit=unit*0.6+nu*0.4;
            int sym=matchC128(runs.data()+pos,unit);
            if(sym<0){ok=false;break;}
            if(sym==106) break;
            vals.push_back(sym); pos+=6;
        }
        if(!ok||vals.size()<3) continue;

        int check=vals.back();
        long long sum=vals[0];
        for(size_t i=1;i+1<vals.size();++i) sum+=(long long)i*vals[i];
        if(sum%103!=check) continue;

        std::string result;
        for(size_t i=1;i+1<vals.size();++i) {
            int v=vals[i];
            if(v==99){codeSet=2;continue;}
            if(v==100){codeSet=1;continue;}
            if(v==101){codeSet=0;continue;}
            if(v==102) continue;
            if(codeSet==2) {
                char buf[3]; snprintf(buf,sizeof(buf),"%02d",v);
                result+=buf;
            } else {
                if(codeSet==1&&v<96) result+=(char)(v+32);
                else if(codeSet==0){
                    if(v<64) result+=(char)(v+32);
                    else if(v<96) result+=(char)(v-64);
                }
            }
        }
        if(!result.empty()) return result;
    }
    return "";
}

// ─────────────────────────────────────────────────────────────────────────────
// Scan a single GrayFrame across ~20 horizontal lines
// ─────────────────────────────────────────────────────────────────────────────
static std::string scanFrame(const GrayFrame& frame) {
    const int nRows = 20;
    for (int ri = 0; ri < nRows; ++ri) {
        int row = frame.height / (nRows+1) * (ri+1);
        const uint8_t* rp = frame.pixels.data() + (size_t)(row * frame.width);
        auto bits = binarize(rp, frame.width);
        bool sb = false;
        auto runs = runLengths(bits, sb);
        if (runs.empty()) continue;
        std::string res = tryDecodeEAN13(runs, sb);
        if (!res.empty()) return res;
        res = tryDecodeCode128(runs, sb);
        if (!res.empty()) return res;
    }
    return "";
}

// ─────────────────────────────────────────────────────────────────────────────
// Public API
// ─────────────────────────────────────────────────────────────────────────────

/**
 * readBarcodeFromCamera()
 *
 * Opens the Windows camera (index 0 by default), captures frames and attempts
 * to decode a 1D barcode (EAN-13, UPC-A, or Code-128) from each frame.
 *
 * Returns the decoded barcode string, or empty string if none found within
 * maxFrames frames (~10 seconds at 30 fps).
 *
 * Throws std::runtime_error on camera / COM initialisation failure.
 */
std::string readBarcodeFromCamera(int deviceIndex  = 0,
                                  int maxFrames    = 300,
                                  int frameDelayMs = 33)
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comInited = SUCCEEDED(hr);

    std::string result;
    {
        DSCamera cam(deviceIndex, 640, 480);

        // Allow camera auto-exposure to settle
        for (int i = 0; i < 5; ++i) {
            try { cam.captureGray(3000); } catch (...) {}
        }

        for (int f = 0; f < maxFrames; ++f) {
            GrayFrame frame = cam.captureGray(3000);
            result = scanFrame(frame);
            if (!result.empty()) break;
            if (frameDelayMs > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(frameDelayMs));
        }
    }

    if (comInited) CoUninitialize();
    return result;
}

// ─────────────────────────────────────────────────────────────────────────────
// Menu Selection Functions
// ─────────────────────────────────────────────────────────────────────────────

const WORD MENU_COLOR_NORMAL     = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
const WORD MENU_COLOR_HIGHLIGHT  = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE;

int itemsToArrayMaxIndex(int items)
{
    return --items;
}

int updateIndexChoice(int indexChoice,
                      int action,
                      int indexHighestLimit,
                      int indexLowestLimit = STARTING_INDEX)
{
    if (action == GO_UP)
    {
        if (indexChoice == indexLowestLimit)
        {
            return indexChoice;
        } else
        {
            return --indexChoice;
        }
    }
    else if (action == GO_DOWN)
    {
        if (indexChoice == indexHighestLimit)
        {
            return indexChoice;
        } else
        {
            return ++indexChoice;
        }

    }
}

void printOptions(std::vector<std::string> options, int indexChoice)
{
    for (int index = STARTING_INDEX; index < options.size(); index++)
    {
        if (index == indexChoice)
        {
            HANDLE handleSTDOutput = GetStdHandle(STD_OUTPUT_HANDLE);
            SetConsoleTextAttribute(handleSTDOutput, MENU_COLOR_HIGHLIGHT);
            std::cout << options[index] << std::endl;
            SetConsoleTextAttribute(handleSTDOutput, MENU_COLOR_NORMAL);
            continue;
        }
        std::cout << options[index] << std::endl;

    }
}

int selectOptions(std::vector<std::string> options,
                  std::string headerText = "",
                  std::string footerText = "")
{
    int indexChoice = STARTING_INDEX;
    system("cls");
    std::cout << headerText;
    printOptions(options, indexChoice);
    std::cout << footerText;
    int keyInt;
    do
    {
        keyInt = _getch();
        if (keyInt == 0xE0 || keyInt == 0)
        {
            switch(_getch())
            {
                case UP_ARROW_KEY_INT:
                    indexChoice = updateIndexChoice(indexChoice, GO_UP, itemsToArrayMaxIndex(options.size()));
                    system("cls");
                    std::cout << headerText;
                    printOptions(options, indexChoice);
                    std::cout << footerText;
                    break;
                case DOWN_ARROW_KEY_INT:
                    indexChoice = updateIndexChoice(indexChoice, GO_DOWN, itemsToArrayMaxIndex(options.size()));
                    system("cls");
                    std::cout << headerText;
                    printOptions(options, indexChoice);
                    std::cout << footerText;
                    break;
             }
        }
    } while (keyInt != ENTER_KEY_PRESSED);

    return indexChoice;
}

void ShowConsoleCursor(bool showFlag) {
    HANDLE handleSTDOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_CURSOR_INFO cursorInfo;

    GetConsoleCursorInfo(handleSTDOutput, &cursorInfo);
    cursorInfo.bVisible = showFlag;
    SetConsoleCursorInfo(handleSTDOutput, &cursorInfo);
}

// ─────────────────────────────────────────────────────────────────────────────
// Structs
// ─────────────────────────────────────────────────────────────────────────────

struct Employee {
    std::string username;
    std::string password;
};

struct UserInputDetails {
    std::string choiceString;
    std::string currentValue;
};

// ─────────────────────────────────────────────────────────────────────────────
// NON-API FUNCTIONS (dito mo lagay custom functions mo pares)
// ─────────────────────────────────────────────────────────────────────────────

int barcodeValueFromCamera()
{
    std::cout << "Barcode reader started.\n"
              << "Point your camera at a 1D barcode (EAN-13, UPC-A, or Code-128)...\n\n";

    std::string barcodeValueString;
    try {
        barcodeValueString = readBarcodeFromCamera(0);
        if (barcodeValueString.empty()) {
            std::cerr << "No barcode detected within timeout.\n";
            return 1;
        }
        std::cout << "Decoded barcode: " << barcodeValueString << "\n";

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 2;
    }
    return 0;
}

const int USERNAME_INDEX = 0;
const int PASSWORD_INDEX = 1;
const int LOGIN_INDEX = 2;

Employee employeeloginInfo (Employee userInput)
{
    std::vector<Employee> employeeList;
    employeeList.push_back({"Wino","pogi2024"});
    employeeList.push_back({"pajares","palmero"});

    // for (int i = 0; i < employeeList.size(); i++) {
    //     Employee employeeInitialized = employeeList[i];
    // }

    for (const Employee employee : employeeList)
    {
        if (employee.username == userInput.username
            &&
            employee.password == userInput.password)
        {
            return employee;
        }
    }

    Employee noMatchingEmployee;
    return noMatchingEmployee;

}

UserInputDetails editChoice(UserInputDetails inputDetails, int choiceIndex) {
    system("cls");
    std::string userInput;
    std::string choiceCategoryString;
    std::cout << inputDetails.choiceString;

    const int BACKSPACE_ASCII = 8;
    const int ENTER_ASCII = 13;

    char userButtonPressed;

    if (choiceIndex == PASSWORD_INDEX) {
        while ((userButtonPressed = _getch()) != ENTER_ASCII) {
            if (userButtonPressed == BACKSPACE_ASCII) {
                if (!userInput.empty()) {
                    userInput.pop_back();
                    std::cout << "\b \b";
                }
            } else {
                userInput += userButtonPressed;
                std::cout << '*';
            }
        }
    } else while ((userButtonPressed = _getch()) != ENTER_ASCII) {
        if (userButtonPressed == BACKSPACE_ASCII) {
            if (!userInput.empty()) {
                userInput.pop_back();
                std::cout << "\b \b";
            }
        } else {
            userInput += userButtonPressed;
            std::cout << userButtonPressed;
        }
    }

    UserInputDetails returnValue;
    if (choiceIndex == PASSWORD_INDEX) {
        std::string userInputHidden;
        for (int length = userInput.length(); length > 0; length--) {
            userInputHidden += '*';
        }
        returnValue.choiceString = inputDetails.choiceString + userInputHidden;
    } else returnValue.choiceString = inputDetails.choiceString + userInput;
    returnValue.currentValue = userInput;
    return returnValue;
}

// ─────────────────────────────────────────────────────────────────────────────
// menus
// ─────────────────────────────────────────────────────────────────────────────

void mainPOS(Employee loggedEmployee) {

}

void loginMenu()
{
    UserInputDetails currentInput;
    Employee storedInput;
    std::string headerText =
            "GROCERY POS\n\n";

    const std::string FOOTER_TEXT_BASE =
        "\nEnter - Select/Edit \nUp/Down - Navigation\n";

    std::string footerText = FOOTER_TEXT_BASE;

    const std::vector<std::string> CHOICES_BASE = {
        "Username: ",
        "Password: ",
        "Login     "
    };

    std::vector<std::string> choices = CHOICES_BASE;

    while(true) {
        ShowConsoleCursor(false);
        int selectedIndex = selectOptions(choices, headerText, footerText);
        footerText = FOOTER_TEXT_BASE;
        if (selectedIndex == USERNAME_INDEX) {
            currentInput.choiceString = CHOICES_BASE[USERNAME_INDEX];
            currentInput = editChoice(currentInput, selectedIndex);
            choices[USERNAME_INDEX] = currentInput.choiceString;
            storedInput.username = currentInput.currentValue;
        } else if (selectedIndex == PASSWORD_INDEX) {
            currentInput.choiceString = CHOICES_BASE[PASSWORD_INDEX];
            currentInput = editChoice(currentInput, selectedIndex);
            choices[PASSWORD_INDEX] = currentInput.choiceString;
            storedInput.password = currentInput.currentValue;
        } else if (selectedIndex == LOGIN_INDEX) {
            Employee returnedInfo = employeeloginInfo(storedInput);
            if (returnedInfo.username != "" && returnedInfo.password != "") {
                system("cls");
                std::cout << "Welcome, " << returnedInfo.username << "!";
                break;
            } else footerText += "INVALID INPUT!\n";
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// main
// ─────────────────────────────────────────────────────────────────────────────
int main() {
    loginMenu();
    return 0;
}
