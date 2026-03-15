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

#include <iomanip>
#include <fstream>
#include <sstream>
#include <ctime>
#include <algorithm>

#define STARTING_INDEX 0
#define UP_ARROW_KEY_INT 72
#define DOWN_ARROW_KEY_INT 80
#define GO_UP 0
#define GO_DOWN 1
#define ENTER_KEY_PRESSED 13

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

// ============================================================
//  receipt.cpp — Receipt printer with PDF + Microsoft Print to PDF
//
//  Strategy:
//    1. Build receipt content as plain text lines
//    2. Render a proper PDF file (no external libs — pure C++)
//    3. On Windows: open the Windows Print dialog via ShellExecuteEx
//       so the user can pick any printer including "Microsoft Print
//       to PDF", "Save as PDF", or a real thermal printer.
//    4. On Linux/macOS: send ESC/POS bytes to a device, OR generate
//       the PDF and open it with the system viewer for printing.
//
//  Build (Windows, MinGW/MSVC):
//    g++ -o receipt receipt.cpp -lshell32 -lcomdlg32
//    cl receipt.cpp shell32.lib comdlg32.lib
//
//  Build (Linux / macOS):
//    g++ -o receipt receipt.cpp
//
//  Run:   ./receipt       (interactive on all platforms)
// ============================================================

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
//  (used by both the PDF renderer and the terminal preview)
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
    bool   bold;       // bold weight
    bool   large;      // double-height (used for store name)
    bool   centred;
};

std::vector<ReceiptLine> buildLines(const std::vector<Item>& items, double cash) {
    std::vector<ReceiptLine> L;
    const double TAX = 0.08;

    auto add = [&](const std::string& t, bool bold=false, bool large=false, bool ctr=false){
        L.push_back({t, bold, large, ctr});
    };

    add("",                       false, false, true);
    add("THE MORNING BREW",        true,  true,  true);
    add("123 Maple Street, Suite 4",false,false, true);
    add("Springfield, IL  62701",  false, false, true);
    add("Tel: (555) 867-5309",     false, false, true);
    add("");
    add(labelValue("Date:",       getDateTime()));
    add(labelValue("Receipt #:",  "MB-1042"));
    add(labelValue("Cashier:",    "Jordan T."));
    add(rep('-', COL));

    // Column headers
    {
        std::ostringstream h;
        h << std::left <<std::setw(18)<<"ITEM" <<std::right<<std::setw(4)<<"QTY"
          <<std::right<<std::setw(8)<<"PRICE" <<std::right<<std::setw(12)<<"TOTAL";
        add(h.str(), true);
    }
    add(rep('-', COL));

    double subtotal = 0;
    for (const auto& i : items) {
        double lt = i.qty * i.price;  subtotal += lt;
        std::ostringstream ln;
        ln << std::left <<std::setw(18)<<i.name.substr(0,18)
           <<std::right<<std::setw(4)<<i.qty
           <<std::right<<std::setw(8)<<std::fixed<<std::setprecision(2)<<i.price
           <<std::right<<std::setw(12)<<std::fixed<<std::setprecision(2)<<lt;
        add(ln.str());
    }

    double tax   = subtotal * TAX;
    double total = subtotal + tax;

    add(rep('-', COL));
    add(std::string(COL - 22, ' ') + "Subtotal:  $" + money(subtotal));
    add(std::string(COL - 21, ' ') + "Tax (8%):  $" + money(tax));
    add(rep('-', COL));
    add(std::string(COL - 18, ' ') + "TOTAL:     $" + money(total), true);
    add(rep('-', COL));
    add(std::string(COL - 22, ' ') + "Cash:      $" + money(cash));
    add(std::string(COL - 23, ' ') + "Change:    $" + money(cash - total));
    add(rep('=', COL));
    add("Thank you for your visit!",  false, false, true);
    add("Wi-Fi: BrewCafe2026",        false, false, true);
    add("www.morningbrewcafe.com",    false, false, true);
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
//
//  Produces a narrow receipt-style PDF (72mm ≈ 204pt wide).
//  Uses Courier (monospace) so column alignment is preserved.
// ─────────────────────────────────────────────────────────────
std::string escapePDF(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if      (c == '(')  out += "\\(";
        else if (c == ')')  out += "\\)";
        else if (c == '\\') out += "\\\\";
        else if (c >= 32 && c < 128) out += c;
        else out += ' ';   // skip non-ASCII safely
    }
    return out;
}

bool generatePDF(const std::vector<ReceiptLine>& lines, const std::string& path) {
    // Page dimensions: 204pt wide (≈72mm), tall enough for content
    const double PAGE_W  = 204.0;
    const double MARGIN  = 6.0;
    const double FONT_N  = 7.5;   // normal font size (pt)
    const double FONT_L  = 11.0;  // large (store name)
    const double LINE_H  = 9.5;   // line height normal
    const double LINE_HL = 13.0;  // line height large

    // Calculate total height needed
    double totalH = MARGIN * 2;
    for (const auto& l : lines)
        totalH += l.large ? LINE_HL : LINE_H;

    const double PAGE_H = totalH + 20;

    // ── Build PDF objects ──────────────────────────────────────
    std::ostringstream pdf;
    std::vector<std::size_t> offsets;   // byte offsets of each object

    auto startObj = [&](int n) {
        while ((int)offsets.size() < n) offsets.push_back(0);
        offsets[n - 1] = pdf.str().size();
        pdf << n << " 0 obj\n";
    };

    pdf << "%PDF-1.4\n";

    // Obj 1: Catalog
    startObj(1);
    pdf << "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

    // Obj 2: Pages
    startObj(2);
    pdf << "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n";

    // Obj 3: Page
    startObj(3);
    pdf << "<< /Type /Page /Parent 2 0 R\n"
        << "   /MediaBox [0 0 " << PAGE_W << " " << PAGE_H << "]\n"
        << "   /Contents 4 0 R\n"
        << "   /Resources << /Font << /F1 5 0 R /F2 6 0 R >> >>\n"
        << ">>\nendobj\n";

    // Obj 4: Content stream — use absolute Tm per line to avoid Td drift
    {
        std::ostringstream cs;

        double y = PAGE_H - MARGIN - FONT_L;

        for (const auto& l : lines) {
            double fs = l.large ? FONT_L : FONT_N;
            double lh = l.large ? LINE_HL : LINE_H;
            std::string fn = (l.bold || l.large) ? "/F2" : "/F1";

            // Courier char width ≈ 0.6 * fontSize
            double x = MARGIN;
            if (l.centred && !l.text.empty()) {
                double textW = (double)l.text.size() * fs * 0.6;
                x = (PAGE_W - textW) / 2.0;
                if (x < MARGIN) x = MARGIN;
            }

            // BT/ET around every line + Tm for absolute positioning
            cs << "BT\n";
            cs << fn << " " << std::fixed << std::setprecision(2) << fs << " Tf\n";
            cs << "1 0 0 1 " << std::fixed << std::setprecision(2) << x
               << " " << std::fixed << std::setprecision(2) << y << " Tm\n";
            cs << "(" << escapePDF(l.text) << ") Tj\n";
            cs << "ET\n";

            y -= lh;
        }

        std::string stream = cs.str();

        startObj(4);
        pdf << "<< /Length " << stream.size() << " >>\nstream\n"
            << stream << "endstream\nendobj\n";
    }

    // Obj 5: Font Courier (normal)
    startObj(5);
    pdf << "<< /Type /Font /Subtype /Type1 /BaseFont /Courier >>\nendobj\n";

    // Obj 6: Font Courier-Bold
    startObj(6);
    pdf << "<< /Type /Font /Subtype /Type1 /BaseFont /Courier-Bold >>\nendobj\n";

    // ── Cross-reference table ──────────────────────────────────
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

    // ── Write file ─────────────────────────────────────────────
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
        if (l.large)  r << ESC::BOLD_ON << ESC::DOUBLE_H_ON;
        else if (l.bold) r << ESC::BOLD_ON;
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
//  Prompts
// ─────────────────────────────────────────────────────────────
int promptCopies() {
    return 1;
}

bool confirmPrint() {
    return true;
}

// ─────────────────────────────────────────────────────────────
//  Platform print functions
// ─────────────────────────────────────────────────────────────
#ifdef _WIN32
// On Windows: generate PDF, then invoke ShellExecuteEx with verb
// "print" → Windows shows the standard Print dialog where the user
// can select "Microsoft Print to PDF" or any installed printer.
bool windowsPrint(const std::string& pdfPath, int copies) {
    // Build absolute path
    char absPath[MAX_PATH];
    GetFullPathNameA(pdfPath.c_str(), MAX_PATH, absPath, nullptr);

    for (int c = 0; c < copies; ++c) {
        SHELLEXECUTEINFOA sei = {};
        sei.cbSize       = sizeof(sei);
        sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.hwnd         = nullptr;
        sei.lpVerb       = "print";          // opens Print dialog
        sei.lpFile       = absPath;
        sei.lpParameters = nullptr;
        sei.nShow        = SW_SHOWNORMAL;

        if (!ShellExecuteExA(&sei)) {
            DWORD err = GetLastError();
            std::cerr << "ShellExecuteEx failed (error " << err << ")\n";
            std::cerr << "Falling back: opening PDF for manual printing...\n";
            // Fallback: just open the PDF so user can Ctrl+P manually
            ShellExecuteA(nullptr, "open", absPath, nullptr, nullptr, SW_SHOWNORMAL);
            return true;
        }
        if (sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 30000);
            CloseHandle(sei.hProcess);
        }
        if (c < copies - 1) Sleep(1500);   // brief gap between copies
    }
    return true;
}
#else
// On Linux/macOS: offer PDF viewer or direct ESC/POS device
bool unixPrint(const std::string& pdfPath, const std::vector<ReceiptLine>& lines,
               const std::string& device, int copies) {
    if (!device.empty()) {
        // ESC/POS raw device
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
        // Open PDF with system viewer; user prints from there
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

// ─────────────────────────────────────────────────────────────
//  Main Print Receipt Function
// ─────────────────────────────────────────────────────────────

void printReceipt() {
    std::vector<Item> items = {
        {"Americano Coffee", 1, 3.50},
        {"Blueberry Muffin", 2, 2.75},
        {"Greek Yogurt",     1, 4.25},
        {"Orange Juice (L)", 1, 5.00},
        {"Avocado Toast",    1, 8.50},
    };

    std::vector<ReceiptLine> lines = buildLines(items, 35.00);

    // ── Step 1: Preview ────────────────────────────────────────
    previewReceipt(lines);

    // ── Step 2: Generate PDF (always — used by all paths) ──────
    std::string pdfPath = "receipt.pdf";
    if (!generatePDF(lines, pdfPath)) {
        std::cerr << "Error: could not write " << pdfPath << "\n";
        return;
    }
    std::cout << "  PDF saved: " << pdfPath << "\n";

#ifdef _WIN32
    // ── Windows flow ──────────────────────────────────────────
    std::string choice = selectDestinationWindows();

    if (choice == "0" || choice.empty()) {
        std::cout << "\n  Cancelled. PDF is saved as: " << pdfPath << "\n\n";
        return;
    }
    if (choice == "3") {
        std::cout << "\n  PDF saved as: " << pdfPath << "\n\n";
        return;
    }

    // choices 1 and 2 both open the Windows Print dialog
    int copies = promptCopies();

    std::cout << "\n  Opening Windows Print dialog...\n";
    std::cout << "  Select \"Microsoft Print to PDF\" (or any printer) and click Print.\n\n";
    if (windowsPrint(pdfPath, copies))
        std::cout << "  Done!\n\n";
    else
        return;

#else
    // ── Linux / macOS flow ────────────────────────────────────
    std::string dest = selectDestinationUnix();

    if (dest.empty()) {
        std::cout << "\n  Cancelled. PDF saved as: " << pdfPath << "\n\n";
        return;
    }

    int copies = promptCopies();

    std::string confirmDest = (dest == "PDF") ? "System PDF viewer" : dest;

    if (!unixPrint(pdfPath, lines, (dest == "PDF") ? "" : dest, copies))
        return;
    std::cout << "  Done!\n\n";
#endif
    return;
}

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
// Utils
// ─────────────────────────────────────────────────────────────────────────────

std::string padEnd(const std::string& str, int targetLength, char padChar = ' ') {
    if (str.length() >= targetLength) {
        return str;
    }
    std::string paddedString = str;
    paddedString.append(targetLength - str.length(), padChar);
    return paddedString;
}

std::string doubleToStringWithTwoDecimals(double value) {
    std::stringstream ss;
    ss << std::fixed << std::setprecision(2) << value; // Use std::fixed and setprecision(2)
    return ss.str();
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

struct CartItems {
    std::string itemName;
    double itemPrice;
    int itemQuantity;
};

void mainPOS(Employee loggedEmployee) {
    system("cls");
    std::vector<std::string> categories = {"Product", "Price", "Quantity"};
    std::vector<CartItems> cart;

    cart.push_back({"Milo maliit", 12.42, 3});
    cart.push_back({"Milo malaki", 30.42, 2});
    cart.push_back({"Itlog jumbo", 10.00, 1});
    cart.push_back({"kape", 10.00, 1});
    cart.push_back({"Tomboy na naka mio", 10.00, 1});

    const int SPACES_BETWEEN_COLUMNS = 3;
    const int PRODUCT_INDEX = 0;
    const int PRICE_INDEX = 1;
    const int QUANTITY_INDEX = 2;

    int itemNameMaxLength = 0;
    int itemPriceMaxLength = 0;
    int itemQuantityMaxLength = 0;


    while (true) {
        system("cls");
        std::cout << "Cashier: " << loggedEmployee.username << "\n\n";

        std::cout << "M - Manual Barcode Input" << '\n';
        std::cout << "S - Scan Barcode" << '\n';
        std::cout << "E - Edit Quantity" << '\n';
        std::cout << "R - Remove Item" << '\n';
        std::cout << "L - Log out" << '\n';

        for (CartItems item : cart) {
            std::string itemPriceString = doubleToStringWithTwoDecimals(item.itemPrice);
            std::string itemQuantityString = std::to_string(item.itemQuantity);

            if (item.itemName.length() > itemNameMaxLength) {
                itemNameMaxLength = item.itemName.length();
            }

            if (itemPriceString.length() > itemPriceMaxLength) {
                itemPriceMaxLength = itemPriceString.length();
            }

            if (itemQuantityString.length() > itemQuantityMaxLength) {
                itemQuantityMaxLength = itemQuantityString.length();
            }
        }

            std::cout << padEnd(categories[PRODUCT_INDEX],  itemNameMaxLength     + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(categories[PRICE_INDEX],    itemPriceMaxLength    + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(categories[QUANTITY_INDEX], itemQuantityMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << std::endl;

        for (CartItems item : cart) {
            std::cout << padEnd(item.itemName, itemNameMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(doubleToStringWithTwoDecimals(item.itemPrice), itemPriceMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << padEnd(std::to_string(item.itemQuantity), itemQuantityMaxLength + SPACES_BETWEEN_COLUMNS);
            std::cout << std::endl;
        }
    }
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
                mainPOS(returnedInfo);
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
