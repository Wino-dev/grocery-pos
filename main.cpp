#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <shellapi.h>
  #include <shlobj.h>
#else
  #include <dirent.h>
  #include <sys/stat.h>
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
#include <limits>

#include <iomanip>
#include <fstream>
#include <sstream>
#include <ctime>

#define STARTING_INDEX 0
#define UP_ARROW_KEY_INT 72
#define DOWN_ARROW_KEY_INT 80
#define GO_UP 0
#define GO_DOWN 1
#define ENTER_KEY_PRESSED 13

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

// ─────────────────────────────────────────────────────────────
//  Data
// ─────────────────────────────────────────────────────────────
struct Item { std::string name; int qty; double price; };

// ─────────────────────────────────────────────────────────────
//  General helpers
// ─────────────────────────────────────────────────────────────
std::string getDateTime() {
    time_t now = time(0);
    tm* t = localtime(&now);
    char buf[64];
    strftime(buf, sizeof(buf), "%m/%d/%Y  %I:%M %p", t);
    return std::string(buf);
}

std::string money(double v) {
    std::ostringstream s; s << std::fixed << std::setprecision(2) << v; return s.str();
}

std::string rep(char c, int n) { return std::string(n > 0 ? n : 0, c); }

// ─────────────────────────────────────────────────────────────
//  Build receipt as a std::vector of plain-text lines
//  Now accepts cashier name and transaction datetime.
// ─────────────────────────────────────────────────────────────
const int COL = 42;

std::string centredStr(const std::string& text) {
    int pad = (COL - (int)text.size()) / 2;
    return std::string(pad > 0 ? pad : 0, ' ') + text;
}

std::string labelValue(const std::string& lbl, const std::string& val) {
    int sp = COL - (int)lbl.size() - (int)val.size();
    return lbl + std::string(sp > 1 ? sp : 1, ' ') + val;
}

struct ReceiptLine {
    std::string text;
    bool   bold;
    bool   large;
    bool   centred;
};

// cashierName  — pulled from the logged-in Employee
// dateTimeStr  — recorded when the first item was added to the cart
std::vector<ReceiptLine> buildLines(const std::vector<Item>& items,
                                    double cash,
                                    const std::string& cashierName,
                                    const std::string& dateTimeStr)
{
    std::vector<ReceiptLine> L;
    const double TAX = 0.08;

    auto add = [&](const std::string& t, bool bold=false, bool large=false, bool ctr=false){
        L.push_back({t, bold, large, ctr});
    };

    add("",                          false, false, true);
    add("GROCERY POS",           true,  true,  true);
    add("67 Samayamin St.",  false, false, true);
    add("Brgy San Isidro, Rodriguez, Rizal",     false, false, true);
    add("Tel: 09123456789",        false, false, true);
    add("");
    add(labelValue("Date:",      dateTimeStr.empty() ? getDateTime() : dateTimeStr));
    add(labelValue("Receipt #:", "MB-" + std::to_string((int)(time(0) % 10000))));
    add(labelValue("Cashier:",   cashierName));
    add(rep('-', COL));

    {
        std::ostringstream h;
        h << std::left  << std::setw(18) << "ITEM"
          << std::right << std::setw(4)  << "QTY"
          << std::right << std::setw(8)  << "PRICE"
          << std::right << std::setw(12) << "TOTAL";
        add(h.str(), true);
    }
    add(rep('-', COL));

    double subtotal = 0;
    for (const auto& i : items) {
        double lt = i.qty * i.price;  subtotal += lt;
        std::ostringstream ln;
        ln << std::left  << std::setw(18) << i.name.substr(0, 18)
           << std::right << std::setw(4)  << i.qty
           << std::right << std::setw(8)  << std::fixed << std::setprecision(2) << i.price
           << std::right << std::setw(12) << std::fixed << std::setprecision(2) << lt;
        add(ln.str());
    }

    double tax   = subtotal * TAX;
    double total = subtotal + tax;

    add(rep('-', COL));
    add(std::string(COL - 25, ' ') + "Subtotal:  PHP " + money(subtotal));
    add(std::string(COL - 24, ' ') + "Tax (8%):  PHP " + money(tax));
    add(rep('-', COL));
    add(std::string(COL - 21, ' ') + "TOTAL:     PHP " + money(total), true);
    add(rep('-', COL));
    add(std::string(COL - 25, ' ') + "Cash:      PHP " + money(cash));
    add(std::string(COL - 26, ' ') + "Change:    PHP " + money(cash - total));
    add(rep('=', COL));
    add("Thank you for your visit!",  false, false, true);
    add(rep('=', COL));
    add("");

    return L;
}

// ─────────────────────────────────────────────────────────────
//  Terminal preview
// ─────────────────────────────────────────────────────────────
void previewReceipt(const std::vector<ReceiptLine>& lines) {
    std::cout << "\n" << rep('=', COL) << "\n";
    std::cout << "           RECEIPT PREVIEW\n";
    std::cout << rep('=', COL) << "\n";
    for (const auto& l : lines)
        std::cout << (l.centred ? centredStr(l.text) : l.text) << "\n";
    std::cout << rep('=', COL) << "\n\n";
}

// ─────────────────────────────────────────────────────────────
//  PDF generation (pure C++, no external libs)
// ─────────────────────────────────────────────────────────────
std::string escapePDF(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if      (c == '(')  out += "\\(";
        else if (c == ')')  out += "\\)";
        else if (c == '\\') out += "\\\\";
        else if (c >= 32 && c < 128) out += c;
        else out += ' ';
    }
    return out;
}

bool generatePDF(const std::vector<ReceiptLine>& lines, const std::string& path) {
    const double PAGE_W  = 204.0;
    const double MARGIN  = 6.0;
    const double FONT_N  = 7.5;
    const double FONT_L  = 11.0;
    const double LINE_H  = 9.5;
    const double LINE_HL = 13.0;

    double totalH = MARGIN * 2;
    for (const auto& l : lines)
        totalH += l.large ? LINE_HL : LINE_H;
    const double PAGE_H = totalH + 20;

    std::ostringstream pdf;
    std::vector<std::size_t> offsets;

    auto startObj = [&](int n) {
        while ((int)offsets.size() < n) offsets.push_back(0);
        offsets[n - 1] = pdf.str().size();
        pdf << n << " 0 obj\n";
    };

    pdf << "%PDF-1.4\n";

    startObj(1);
    pdf << "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

    startObj(2);
    pdf << "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n";

    startObj(3);
    pdf << "<< /Type /Page /Parent 2 0 R\n"
        << "   /MediaBox [0 0 " << PAGE_W << " " << PAGE_H << "]\n"
        << "   /Contents 4 0 R\n"
        << "   /Resources << /Font << /F1 5 0 R /F2 6 0 R >> >>\n"
        << ">>\nendobj\n";

    {
        std::ostringstream cs;
        double y = PAGE_H - MARGIN - FONT_L;

        for (const auto& l : lines) {
            double fs = l.large ? FONT_L : FONT_N;
            double lh = l.large ? LINE_HL : LINE_H;
            std::string fn = (l.bold || l.large) ? "/F2" : "/F1";

            double x = MARGIN;
            if (l.centred && !l.text.empty()) {
                double textW = (double)l.text.size() * fs * 0.6;
                x = (PAGE_W - textW) / 2.0;
                if (x < MARGIN) x = MARGIN;
            }

            cs << "BT\n";
            cs << fn << " " << std::fixed << std::setprecision(2) << fs << " Tf\n";
            cs << "1 0 0 1 " << std::fixed << std::setprecision(2) << x
               << " "        << std::fixed << std::setprecision(2) << y << " Tm\n";
            cs << "(" << escapePDF(l.text) << ") Tj\n";
            cs << "ET\n";

            y -= lh;
        }

        std::string stream = cs.str();
        startObj(4);
        pdf << "<< /Length " << stream.size() << " >>\nstream\n"
            << stream << "endstream\nendobj\n";
    }

    startObj(5);
    pdf << "<< /Type /Font /Subtype /Type1 /BaseFont /Courier >>\nendobj\n";

    startObj(6);
    pdf << "<< /Type /Font /Subtype /Type1 /BaseFont /Courier-Bold >>\nendobj\n";

    std::size_t xrefOffset = pdf.str().size();
    int numObjs = 6;
    pdf << "xref\n0 " << (numObjs + 1) << "\n";
    pdf << "0000000000 65535 f \n";
    for (int i = 0; i < numObjs; ++i) {
        char entry[21];
        snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offsets[i]);
        pdf << entry;
    }
    pdf << "trailer\n<< /Size " << (numObjs + 1) << " /Root 1 0 R >>\n";
    pdf << "startxref\n" << xrefOffset << "\n%%EOF\n";

    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::string data = pdf.str();
    f.write(data.data(), data.size());
    return f.good();
}

// ─────────────────────────────────────────────────────────────
//  ESC/POS helpers (Linux / macOS thermal printer path)
// ─────────────────────────────────────────────────────────────
#ifndef _WIN32
namespace ESC {
    const std::string INIT        = "\x1B\x40";
    const std::string ALIGN_LEFT  = "\x1B\x61\x00";
    const std::string ALIGN_CTR   = "\x1B\x61\x01";
    const std::string BOLD_ON     = "\x1B\x45\x01";
    const std::string BOLD_OFF    = "\x1B\x45\x00";
    const std::string DOUBLE_H_ON = "\x1B\x21\x10";
    const std::string NORMAL_SIZE = "\x1B\x21\x00";
    const std::string LF          = "\x0A";
    const std::string CUT_PARTIAL = "\x1D\x56\x01";
    std::string feedLines(int n)  { return std::string("\x1B\x64") + char(n); }
}

std::string buildESCPOS(const std::vector<ReceiptLine>& lines) {
    std::ostringstream r;
    r << ESC::INIT;
    for (const auto& l : lines) {
        r << (l.centred ? ESC::ALIGN_CTR : ESC::ALIGN_LEFT);
        if (l.large)       r << ESC::BOLD_ON << ESC::DOUBLE_H_ON;
        else if (l.bold)   r << ESC::BOLD_ON;
        r << l.text << ESC::LF;
        if (l.large || l.bold) r << ESC::NORMAL_SIZE << ESC::BOLD_OFF;
    }
    r << ESC::feedLines(4) << ESC::CUT_PARTIAL;
    return r.str();
}

std::vector<std::string> detectPrinters() {
    std::vector<std::string> found;
    std::vector<std::pair<std::string,std::string>> searches = {
        {"/dev/usb","lp"},{"/dev","ttyUSB"},{"/dev","ttyS"}
    };
    for (auto& [dir,prefix] : searches) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        dirent* e;
        while ((e = readdir(d)) != nullptr) {
            std::string name = e->d_name;
            if (name.substr(0, prefix.size()) != prefix) continue;
            std::string path = dir + "/" + name;
            struct stat st;
            if (stat(path.c_str(), &st) == 0 && S_ISCHR(st.st_mode))
                found.push_back(path);
        }
        closedir(d);
    }
    std::sort(found.begin(), found.end());
    return found;
}
#endif

// ─────────────────────────────────────────────────────────────
//  Platform print functions
// ─────────────────────────────────────────────────────────────
#ifdef _WIN32
bool windowsPrint(const std::string& pdfPath, int copies) {
    char absPath[MAX_PATH];
    GetFullPathNameA(pdfPath.c_str(), MAX_PATH, absPath, nullptr);

    for (int c = 0; c < copies; ++c) {
        SHELLEXECUTEINFOA sei = {};
        sei.cbSize       = sizeof(sei);
        sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.hwnd         = nullptr;
        sei.lpVerb       = "print";
        sei.lpFile       = absPath;
        sei.lpParameters = nullptr;
        sei.nShow        = SW_SHOWNORMAL;

        if (!ShellExecuteExA(&sei)) {
            DWORD err = GetLastError();
            std::cerr << "ShellExecuteEx failed (error " << err << ")\n";
            std::cerr << "Falling back: opening PDF for manual printing...\n";
            ShellExecuteA(nullptr, "open", absPath, nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        }
        if (sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 30000);
            CloseHandle(sei.hProcess);
        }
        if (c < copies - 1) Sleep(1500);
    }
    return true;
}
#else
bool unixPrint(const std::string& pdfPath, const std::vector<ReceiptLine>& lines,
               const std::string& device, int copies) {
    if (!device.empty()) {
        std::string escdata = buildESCPOS(lines);
        std::ofstream pr(device, std::ios::binary);
        if (!pr.is_open()) {
            std::cerr << "Cannot open '" << device << "'. Try sudo chmod a+rw " << device << "\n";
            return false;
        }
        for (int c = 0; c < copies; ++c)
            pr.write(escdata.data(), escdata.size());
        return pr.good();
    } else {
        std::string cmd = "xdg-open \"" + pdfPath + "\" 2>/dev/null || "
                          "open \""     + pdfPath + "\" 2>/dev/null || "
                          "evince \""   + pdfPath + "\" 2>/dev/null &";
        system(cmd.c_str());
        std::cout << "  PDF opened in viewer — use File > Print to select your printer.\n";
        return true;
    }
}
#endif

// ─────────────────────────────────────────────────────────────
//  Selection menus
// ─────────────────────────────────────────────────────────────
#ifdef _WIN32
std::string selectDestinationWindows() {
    std::cout << "\n" << rep('=', COL) << "\n";
    std::cout << "         PRINT DESTINATION\n";
    std::cout << rep('=', COL) << "\n";
    std::cout << "  [1] Microsoft Print to PDF  (via Print dialog)\n";
    std::cout << "  [2] Any installed printer   (via Print dialog)\n";
    std::cout << "  [3] Save PDF only (no print dialog)\n";
    std::cout << "  [0] Cancel\n";
    std::cout << rep('-', COL) << "\n";
    std::cout << "  Select: ";
    std::string s; std::getline(std::cin, s);
    return s;
}
#else
std::string selectDestinationUnix() {
    std::cout << "\n" << rep('=', COL) << "\n";
    std::cout << "         PRINT DESTINATION\n";
    std::cout << rep('=', COL) << "\n";

    std::vector<std::string> devices = detectPrinters();
    if (!devices.empty()) {
        std::cout << "  Detected ESC/POS device(s):\n";
        for (std::size_t i = 0; i < devices.size(); ++i)
            std::cout << "    [" << (i+1) << "] " << devices[i] << "\n";
        std::cout << "\n";
    }
    std::cout << "  [P] Open PDF in system viewer (then print from there)\n";
    std::cout << "  [M] Enter device path manually\n";
    std::cout << "  [0] Cancel\n";
    std::cout << rep('-', COL) << "\n";
    std::cout << "  Select: ";

    std::string s; std::getline(std::cin, s);
    if (s == "P" || s == "p") return "PDF";
    if (s == "0" || s.empty()) return "";
    if (s == "M" || s == "m") {
        std::cout << "  Device path: ";
        std::getline(std::cin, s);
        return s;
    }
    try {
        int idx = std::stoi(s) - 1;
        if (idx >= 0 && idx < (int)devices.size()) return devices[idx];
    } catch (...) {}
    return "PDF";
}
#endif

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
// ISampleGrabberCB / ISampleGrabber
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
// Shared frame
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
// FrameGrabber callback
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
        hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IGraphBuilder, (void**)&graph_.p);
        if (FAILED(hr)) throw std::runtime_error("FilterGraph CoCreateInstance failed");
        hr = graph_->QueryInterface(IID_IMediaControl, (void**)&ctrl_.p);
        if (FAILED(hr)) throw std::runtime_error("IMediaControl QI failed");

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

        ComPtr<IBaseFilter> capFilter;
        hr = moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&capFilter.p);
        if (FAILED(hr)) throw std::runtime_error("BindToObject failed");
        graph_->AddFilter(capFilter.get(), L"Capture");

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

        ComPtr<IBaseFilter> grabFilter;
        hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IBaseFilter, (void**)&grabFilter.p);
        if (FAILED(hr)) throw std::runtime_error("SampleGrabber CoCreateInstance failed");
        hr = grabFilter->QueryInterface(IID_ISampleGrabber, (void**)&grabber_.p);
        if (FAILED(hr)) throw std::runtime_error("ISampleGrabber QI failed");

        AM_MEDIA_TYPE mt{};
        mt.majortype  = MEDIATYPE_Video;
        mt.subtype    = MEDIASUBTYPE_RGB24;
        mt.formattype = FORMAT_VideoInfo;
        grabber_->SetMediaType(&mt);
        grabber_->SetOneShot(FALSE);
        grabber_->SetBufferSamples(FALSE);
        graph_->AddFilter(grabFilter.get(), L"SampleGrabber");

        ComPtr<IBaseFilter> nullFilter;
        hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IBaseFilter, (void**)&nullFilter.p);
        if (FAILED(hr)) throw std::runtime_error("NullRenderer CoCreateInstance failed");
        graph_->AddFilter(nullFilter.get(), L"NullRenderer");

        if (!cgb) throw std::runtime_error("CaptureGraphBuilder2 unavailable");
        hr = cgb->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
                               capFilter.get(), grabFilter.get(), nullFilter.get());
        if (FAILED(hr)) throw std::runtime_error("RenderStream failed");

        cb_ = new FrameGrabber(shared_);
        grabber_->SetCallback(cb_, 1);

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

        GrayFrame gf;
        gf.width  = W;
        gf.height = H;
        gf.pixels.resize((size_t)(W * H));

        int stride = ((W * 3 + 3) / 4) * 4;
        for (int y = 0; y < H; ++y) {
            int srcRow = H - 1 - y;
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
// EAN-13 Decoder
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
// Scan a single GrayFrame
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
// Public barcode API
// ─────────────────────────────────────────────────────────────────────────────
std::string readBarcodeFromCamera(int deviceIndex  = 0,
                                  int maxFrames    = 300,
                                  int frameDelayMs = 33)
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comInited = SUCCEEDED(hr);

    std::string result;
    {
        DSCamera cam(deviceIndex, 640, 480);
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
// Utils
// ─────────────────────────────────────────────────────────────────────────────
std::string padEnd(const std::string& str, int targetLength, char padChar = ' ') {
    if ((int)str.length() >= targetLength) return str;
    std::string s = str;
    s.append(targetLength - str.length(), padChar);
    return s;
}

std::string doubleToStringWithTwoDecimals(double value) {
    std::stringstream ss;
    ss << std::fixed << std::setprecision(2) << value;
    return ss.str();
}

// ─────────────────────────────────────────────────────────────────────────────
// Menu Selection Functions
// ─────────────────────────────────────────────────────────────────────────────
const WORD MENU_COLOR_NORMAL    = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
const WORD MENU_COLOR_HIGHLIGHT = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE;

int itemsToArrayMaxIndex(int items) { return --items; }

int updateIndexChoice(int indexChoice, int action,
                      int indexHighestLimit, int indexLowestLimit = STARTING_INDEX)
{
    if (action == GO_UP) {
        if (indexChoice == indexLowestLimit) return indexChoice;
        return --indexChoice;
    } else if (action == GO_DOWN) {
        if (indexChoice == indexHighestLimit) return indexChoice;
        return ++indexChoice;
    }
    return indexChoice;
}

void printOptions(std::vector<std::string> options, int indexChoice)
{
    for (int index = STARTING_INDEX; index < (int)options.size(); index++) {
        if (index == indexChoice) {
            HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
            SetConsoleTextAttribute(h, MENU_COLOR_HIGHLIGHT);
            std::cout << options[index] << std::endl;
            SetConsoleTextAttribute(h, MENU_COLOR_NORMAL);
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
    do {
        keyInt = _getch();
        if (keyInt == 0xE0 || keyInt == 0) {
            switch (_getch()) {
                case UP_ARROW_KEY_INT:
                    indexChoice = updateIndexChoice(indexChoice, GO_UP,
                                    itemsToArrayMaxIndex(options.size()));
                    system("cls");
                    std::cout << headerText;
                    printOptions(options, indexChoice);
                    std::cout << footerText;
                    break;
                case DOWN_ARROW_KEY_INT:
                    indexChoice = updateIndexChoice(indexChoice, GO_DOWN,
                                    itemsToArrayMaxIndex(options.size()));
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
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_CURSOR_INFO ci;
    GetConsoleCursorInfo(h, &ci);
    ci.bVisible = showFlag;
    SetConsoleCursorInfo(h, &ci);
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

struct CartItems {
    std::string itemName;
    double itemPrice;
    int itemQuantity;
    std::string barcode;
};

// ─────────────────────────────────────────────────────────────────────────────
// NON-API FUNCTIONS
// ─────────────────────────────────────────────────────────────────────────────
std::string barcodeValueFromCamera()
{
    std::cout << "Barcode reader started.\n"
              << "Point your camera at a 1D barcode (EAN-13, UPC-A, or Code-128)...\n\n";
    try {
        std::string val = readBarcodeFromCamera(1);
        if (val.empty()) std::cerr << "No barcode detected within timeout.\n";
        return val;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return "";
    }
}

const int USERNAME_INDEX = 0;
const int PASSWORD_INDEX = 1;
const int LOGIN_INDEX    = 2;

Employee employeeloginInfo(Employee userInput)
{
    std::vector<Employee> employeeList = {{"Wino","pogi2024"},{"pajares","palmero"}};
    for (const Employee& e : employeeList)
        if (e.username == userInput.username && e.password == userInput.password)
            return e;
    return {};
}

UserInputDetails editChoice(UserInputDetails inputDetails, int choiceIndex)
{
    system("cls");
    std::string userInput;
    std::cout << inputDetails.choiceString;

    const int BACKSPACE_ASCII = 8;
    const int ENTER_ASCII     = 13;
    char btn;

    if (choiceIndex == PASSWORD_INDEX) {
        while ((btn = _getch()) != ENTER_ASCII) {
            if (btn == BACKSPACE_ASCII) {
                if (!userInput.empty()) { userInput.pop_back(); std::cout << "\b \b"; }
            } else { userInput += btn; std::cout << '*'; }
        }
    } else {
        while ((btn = _getch()) != ENTER_ASCII) {
            if (btn == BACKSPACE_ASCII) {
                if (!userInput.empty()) { userInput.pop_back(); std::cout << "\b \b"; }
            } else { userInput += btn; std::cout << btn; }
        }
    }

    UserInputDetails ret;
    if (choiceIndex == PASSWORD_INDEX) {
        std::string hidden(userInput.size(), '*');
        ret.choiceString = inputDetails.choiceString + hidden;
    } else {
        ret.choiceString = inputDetails.choiceString + userInput;
    }
    ret.currentValue = userInput;
    return ret;
}

// ─────────────────────────────────────────────────────────────────────────────
// getItem — looks up a barcode in stock
// ─────────────────────────────────────────────────────────────────────────────
CartItems getItem(int mode)
{
    std::vector<CartItems> itemsStock = {
        {"Chocolate Pretzels", 12.00, 1, "4800016628283"},
        {"Berry Knots",        12.00, 1, "4800016627279"},
        {"Fishda",             10.00, 1, "4800194136648"},
    };

    if (mode == 1) {
        std::string input;
        std::cout << "Barcode: ";
        std::cin >> input;
        std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
        for (CartItems& item : itemsStock)
            if (item.barcode == input) return item;
    } else if (mode == 2) {
        std::string barcode = barcodeValueFromCamera();
        for (CartItems& item : itemsStock)
            if (item.barcode == barcode) return item;
    }
    return {};    // empty itemName signals "not found"
}

// ─────────────────────────────────────────────────────────────────────────────
// printReceipt — takes live cart data, cashier name, and transaction datetime.
// Prompts for cash, builds + previews the receipt, generates PDF, then prints.
// Returns true if printing completed (so caller can clear the cart).
// ─────────────────────────────────────────────────────────────────────────────
bool printReceipt(const std::vector<CartItems>& cart,
                  const std::string& cashierName,
                  const std::string& transactionDateTime)
{
    if (cart.empty()) {
        system("cls");
        std::cout << "Cart is empty — nothing to print.\n";
        std::cout << "Press any key to continue...";
        _getch();
        return false;
    }

    // Compute grand total so the cashier knows how much to ask for
    double subtotal = 0.0;
    for (const auto& ci : cart)
        subtotal += ci.itemPrice * ci.itemQuantity;
    double grandTotal = subtotal * 1.08;   // 8% tax

    // Ask for cash amount
    system("cls");
    std::cout << rep('=', COL) << "\n";
    std::cout << "              CHECKOUT\n";
    std::cout << rep('=', COL) << "\n";
    std::cout << "  Grand Total (incl. 8% tax): PHP "
              << doubleToStringWithTwoDecimals(grandTotal) << "\n";
    std::cout << rep('-', COL) << "\n";
    std::cout << "  Cash tendered: PHP ";
    ShowConsoleCursor(true);

    double cash = 0.0;
    std::cin >> cash;
    std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    ShowConsoleCursor(false);

    if (cash < grandTotal) {
        std::cout << "\n  Insufficient cash! (need PHP "
                  << doubleToStringWithTwoDecimals(grandTotal) << ")\n";
        std::cout << "  Press any key to go back...";
        _getch();
        return false;
    }

    // Convert CartItems -> Item for buildLines
    std::vector<Item> receiptItems;
    for (const auto& ci : cart)
        receiptItems.push_back({ci.itemName, ci.itemQuantity, ci.itemPrice});

    std::vector<ReceiptLine> lines = buildLines(receiptItems, cash,
                                                cashierName, transactionDateTime);

    // Terminal preview
    previewReceipt(lines);

    // Generate PDF
    std::string pdfPath = "receipt.pdf";
    if (!generatePDF(lines, pdfPath)) {
        std::cerr << "  Error: could not write " << pdfPath << "\n";
        std::cout << "  Press any key to continue...";
        _getch();
        return false;
    }
    std::cout << "  PDF saved: " << pdfPath << "\n";

#ifdef _WIN32
    std::string choice = selectDestinationWindows();
    if (choice == "0" || choice.empty()) {
        std::cout << "\n  Cancelled. PDF saved as: " << pdfPath << "\n";
        std::cout << "  Press any key to continue...";
        _getch();
        return true;   // still clears the cart — print was prepared
    }
    if (choice == "3") {
        std::cout << "\n  PDF saved as: " << pdfPath << "\n";
        std::cout << "  Press any key to continue...";
        _getch();
        return true;
    }
    std::cout << "\n  Opening Windows Print dialog...\n";
    std::cout << "  Select your printer and click Print.\n\n";
    windowsPrint(pdfPath, 1);
#else
    std::string dest = selectDestinationUnix();
    if (dest.empty()) {
        std::cout << "\n  Cancelled. PDF saved as: " << pdfPath << "\n";
        std::cout << "  Press any key to continue...";
        _getch();
        return true;
    }
    unixPrint(pdfPath, lines, (dest == "PDF") ? "" : dest, 1);
#endif

    std::cout << "\n  Done! Press any key to start a new transaction...\n";
    _getch();
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// mainPOS
// ─────────────────────────────────────────────────────────────────────────────
void mainPOS(Employee loggedEmployee)
{
    system("cls");
    std::vector<std::string> categories = {"Product", "Price", "Quantity"};
    std::vector<CartItems>   cart;
    std::string transactionDateTime;   // set when the FIRST item is added

    const int SPACES_BETWEEN_COLUMNS = 3;

    while (true) {
        system("cls");

        // ── Recalculate column widths from scratch each frame ──────────────
        // (ensures widths shrink correctly after a remove/edit)
        int itemNameMaxLength     = (int)categories[0].length();
        int itemPriceMaxLength    = (int)categories[1].length();
        int itemQuantityMaxLength = (int)categories[2].length();

        for (const CartItems& item : cart) {
            std::string priceStr = doubleToStringWithTwoDecimals(item.itemPrice);
            std::string qtyStr   = std::to_string(item.itemQuantity);

            if ((int)item.itemName.length() > itemNameMaxLength)
                itemNameMaxLength = (int)item.itemName.length();
            if ((int)priceStr.length() > itemPriceMaxLength)
                itemPriceMaxLength = (int)priceStr.length();
            if ((int)qtyStr.length() > itemQuantityMaxLength)
                itemQuantityMaxLength = (int)qtyStr.length();
        }

        // ── Header ────────────────────────────────────────────────────────
        std::cout << "Cashier: " << loggedEmployee.username << "\n\n";
        std::cout << "M - Manual Barcode Input\n";
        std::cout << "S - Scan Barcode\n";
        std::cout << "R - Remove Item\n";
        std::cout << "E - Edit Quantity\n";
        std::cout << "P - Print Receipt & New Transaction\n";
        std::cout << "L - Log out\n\n";

        // ── Cart table ────────────────────────────────────────────────────
        std::cout << padEnd(categories[0], itemNameMaxLength     + SPACES_BETWEEN_COLUMNS);
        std::cout << padEnd(categories[1], itemPriceMaxLength    + SPACES_BETWEEN_COLUMNS);
        std::cout << padEnd(categories[2], itemQuantityMaxLength + SPACES_BETWEEN_COLUMNS);
        std::cout << "\n";

        for (const CartItems& item : cart) {
            std::cout << padEnd(item.itemName,
                                itemNameMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(doubleToStringWithTwoDecimals(item.itemPrice),
                                itemPriceMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(std::to_string(item.itemQuantity),
                                itemQuantityMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << "\n";
        }

        if (cart.empty())
            std::cout << "(cart is empty)\n";

        // ── Key input ─────────────────────────────────────────────────────
        char select = _getch();
        switch (select) {

        // ── Manual barcode ────────────────────────────────────────────────
        case 'm':
        case 'M': {
            system("cls");
            CartItems item = getItem(1);
            if (item.itemName.empty()) break;

            // Record datetime on first item added to this transaction
            if (cart.empty())
                transactionDateTime = getDateTime();

            bool inCart = false;
            for (CartItems& ci : cart) {
                if (ci.barcode == item.barcode) {
                    ci.itemQuantity++;
                    inCart = true;
                    break;
                }
            }
            if (!inCart) cart.push_back(item);
            break;
        }

        // ── Camera scan ───────────────────────────────────────────────────
        case 's':
        case 'S': {
            system("cls");
            CartItems item = getItem(2);
            if (item.itemName.empty()) break;

            if (cart.empty())
                transactionDateTime = getDateTime();

            bool inCart = false;
            for (CartItems& ci : cart) {
                if (ci.barcode == item.barcode) {
                    ci.itemQuantity++;
                    inCart = true;
                    break;
                }
            }
            if (!inCart) cart.push_back(item);
            break;
        }

        // ── Remove item ───────────────────────────────────────────────────
        case 'r':
        case 'R': {
            if (cart.empty()) break;

            std::vector<std::string> options;
            for (const CartItems& ci : cart)
                options.push_back(ci.itemName +
                    " (x" + std::to_string(ci.itemQuantity) + ")" +
                    "  PHP " + doubleToStringWithTwoDecimals(ci.itemPrice));
            options.push_back("-- Cancel --");

            int sel = selectOptions(options, "REMOVE ITEM\n\n",
                                    "\nUp/Down - Navigate   Enter - Select\n");

            if (sel < (int)cart.size()) {
                cart.erase(cart.begin() + sel);
                // Reset transaction datetime if cart is now empty
                if (cart.empty()) transactionDateTime = "";
            }
            break;
        }

        // ── Edit quantity ─────────────────────────────────────────────────
        case 'e':
        case 'E': {
            if (cart.empty()) break;

            std::vector<std::string> options;
            for (const CartItems& ci : cart)
                options.push_back(ci.itemName +
                    " (x" + std::to_string(ci.itemQuantity) + ")" +
                    "  PHP " + doubleToStringWithTwoDecimals(ci.itemPrice));
            options.push_back("-- Cancel --");

            int sel = selectOptions(options, "EDIT QUANTITY\n\n",
                                    "\nUp/Down - Navigate   Enter - Select\n");

            if (sel < (int)cart.size()) {
                system("cls");
                ShowConsoleCursor(true);
                std::cout << "Item: " << cart[sel].itemName
                          << "  (current qty: " << cart[sel].itemQuantity << ")\n";
                std::cout << "New quantity (0 to remove): ";

                int newQty = 0;
                std::cin >> newQty;
                std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                ShowConsoleCursor(false);

                if (newQty <= 0) {
                    cart.erase(cart.begin() + sel);
                    if (cart.empty()) transactionDateTime = "";
                } else {
                    cart[sel].itemQuantity = newQty;
                }
            }
            break;
        }

        // ── Print receipt & clear cart ────────────────────────────────────
        case 'p':
        case 'P': {
            bool printed = printReceipt(cart, loggedEmployee.username,
                                        transactionDateTime);
            if (printed) {
                cart.clear();
                transactionDateTime = "";
            }
            break;
        }

        // ── Log out ───────────────────────────────────────────────────────
        case 'l':
        case 'L':
            return;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// loginMenu
// ─────────────────────────────────────────────────────────────────────────────
void loginMenu()
{
    UserInputDetails currentInput;
    Employee storedInput;
    const std::string headerText = "GROCERY POS\n\n";
    const std::string FOOTER_BASE = "\nEnter - Select/Edit\nUp/Down - Navigation\n";
    std::string footerText = FOOTER_BASE;

    const std::vector<std::string> CHOICES_BASE = {
        "Username: ",
        "Password: ",
        "Login     "
    };
    std::vector<std::string> choices = CHOICES_BASE;

    while (true) {
        ShowConsoleCursor(false);
        int sel = selectOptions(choices, headerText, footerText);
        footerText = FOOTER_BASE;

        if (sel == USERNAME_INDEX) {
            currentInput.choiceString = CHOICES_BASE[USERNAME_INDEX];
            currentInput = editChoice(currentInput, sel);
            choices[USERNAME_INDEX] = currentInput.choiceString;
            storedInput.username = currentInput.currentValue;
        } else if (sel == PASSWORD_INDEX) {
            currentInput.choiceString = CHOICES_BASE[PASSWORD_INDEX];
            currentInput = editChoice(currentInput, sel);
            choices[PASSWORD_INDEX] = currentInput.choiceString;
            storedInput.password = currentInput.currentValue;
        } else if (sel == LOGIN_INDEX) {
            Employee info = employeeloginInfo(storedInput);
            if (!info.username.empty() && !info.password.empty()) {
                system("cls");
                mainPOS(info);
                // Reset login fields after returning from POS
                choices = CHOICES_BASE;
                storedInput = {};
            } else {
                footerText += "INVALID CREDENTIALS!\n";
            }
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
