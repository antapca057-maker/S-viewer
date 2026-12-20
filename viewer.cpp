// viewer.cpp
// MSVC:  cl /EHsc /O2 /utf-8 /DUNICODE /D_UNICODE viewer.cpp /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib ole32.lib windowscodecs.lib shell32.lib shlwapi.lib comdlg32.lib
// MinGW: g++ -O2 -municode -mwindows viewer.cpp -o viewer.exe -lgdi32 -lole32 -lwindowscodecs -lshell32 -lshlwapi -lcomdlg32 -static
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <commdlg.h>
#include <shlobj.h>
#include <vector>
#include <string>
#include <algorithm>

// ---- необязательные запасные декодеры (положите заголовки рядом) ----
#if __has_include("stb_image.h")
  #define STB_IMAGE_IMPLEMENTATION
  #include "stb_image.h"
  #define HAVE_STB 1
#endif
#if __has_include("webp/decode.h")
  #include "webp/decode.h"          // libwebp, линкуется статически
  #define HAVE_WEBP 1
#endif

using std::wstring; using std::vector;

struct Img { int w = 0, h = 0; vector<uint32_t> px; };   // BGRA, непрозрачный

static const COLORREF BG = RGB(237, 242, 250);
static const int BAR_H = 56;

enum { ID_OPEN = 100, ID_EXIT, ID_ROTL, ID_ROTR, ID_COPY, ID_DEL,
       ID_FONT, ID_PREV, ID_NEXT, ID_ZIN, ID_ZOUT, ID_FIT, ID_REAL, ID_ABOUT };

static HWND g_hwnd; static IWICImagingFactory* g_wic;
static Img g_img; static bool g_loading = false, g_hasImg = false;
static wstring g_path; static vector<wstring> g_files; static int g_idx = -1;
static bool g_fit = true; static double g_scale = 1; static double g_ox = 0, g_oy = 0;
static bool g_drag = false; static POINT g_dragPt;
static int g_hot = -1;

// ---------- декодирование ----------
static void Finalize(Img& im) {            // композитим прозрачность на цвет фона
    int br = GetRValue(BG), bgc = GetGValue(BG), bb = GetBValue(BG);
    for (auto& p : im.px) {
        uint32_t a = p >> 24; if (a == 255) continue;
        uint32_t b = (p & 255) + (255 - a) * bb / 255;
        uint32_t g = ((p >> 8) & 255) + (255 - a) * bgc / 255;
        uint32_t r = ((p >> 16) & 255) + (255 - a) * br / 255;
        p = 0xFF000000 | (std::min(r, 255u) << 16) | (std::min(g, 255u) << 8) | std::min(b, 255u);
    }
}
static bool LoadWIC(const vector<BYTE>& d, Img& o) {
    IStream* s = SHCreateMemStream(d.data(), (UINT)d.size()); if (!s) return false;
    IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
    bool ok = false;
    // WIC сам определяет кодек по содержимому потока, расширение не важно
    if (SUCCEEDED(g_wic->CreateDecoderFromStream(s, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(g_wic->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT w, h; cv->GetSize(&w, &h);
        o.w = w; o.h = h; o.px.resize((size_t)w * h);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)o.px.size() * 4, (BYTE*)o.px.data()));
    }
    if (cv) cv->Release(); if (fr) fr->Release(); if (dec) dec->Release(); s->Release();
    return ok;
}
static bool LoadFallback(const vector<BYTE>& d, Img& o) {
#ifdef HAVE_WEBP
    {
        int w = 0, h = 0;
        if (WebPGetInfo(d.data(), d.size(), &w, &h)) {
            uint8_t* p = WebPDecodeBGRA(d.data(), d.size(), &w, &h);
            if (p) {
                o.w = w; o.h = h;
                o.px.assign((uint32_t*)p, (uint32_t*)p + (size_t)w * h);
                WebPFree(p);
                // WebP отдаёт непремультиплицированный альфа-канал
                for (auto& x : o.px) {
                    uint32_t a = x >> 24;
                    x = (a << 24) | ((((x >> 16) & 255) * a / 255) << 16)
                      | ((((x >> 8) & 255) * a / 255) << 8) | ((x & 255) * a / 255);
                }
                return true;
            }
        }
    }
#endif
#ifdef HAVE_STB
    {
        int w = 0, h = 0, n = 0;
        unsigned char* p = stbi_load_from_memory(d.data(), (int)d.size(), &w, &h, &n, 4);
        if (p) {
            o.w = w; o.h = h; o.px.resize((size_t)w * h);
            for (size_t i = 0; i < o.px.size(); i++) {
                uint32_t r = p[i*4], g = p[i*4+1], b = p[i*4+2], a = p[i*4+3];
                o.px[i] = (a << 24) | ((r*a/255) << 16) | ((g*a/255) << 8) | (b*a/255);
            }
            stbi_image_free(p);
            return true;
        }
    }
#endif
    return false;
}
static bool LoadFile(const wstring& path, Img& o) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz);
    if (sz.QuadPart <= 0 || sz.QuadPart > (1LL << 30)) { CloseHandle(f); return false; }
    vector<BYTE> d((size_t)sz.QuadPart); DWORD rd = 0;
    ReadFile(f, d.data(), (DWORD)d.size(), &rd, 0); CloseHandle(f);
    o = Img();
    if (LoadWIC(d, o) || LoadFallback(d, o)) { Finalize(o); return true; }
    return false;
}

// ---------- работа с папкой ----------
static void ScanFolder(const wstring& path) {
    g_files.clear();
    wstring dir = path.substr(0, path.find_last_of(L"\\/") + 1);
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) g_files.push_back(dir + fd.cFileName);
        while (FindNextFileW(h, &fd)); FindClose(h);
    }
    std::sort(g_files.begin(), g_files.end(), [](const wstring& a, const wstring& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    g_idx = -1;
    for (size_t i = 0; i < g_files.size(); i++) if (!_wcsicmp(g_files[i].c_str(), path.c_str())) g_idx = (int)i;
}
static void SetTitle() {
    wstring t = g_hasImg ? wstring(PathFindFileNameW(g_path.c_str())) + L" - Средство просмотра фотографий" : L"Средство просмотра фотографий";
    SetWindowTextW(g_hwnd, t.c_str());
}
static bool Show(const wstring& path) {
    g_loading = true; InvalidateRect(g_hwnd, 0, TRUE); UpdateWindow(g_hwnd);
    Img tmp; bool ok = LoadFile(path, tmp); g_loading = false;
    if (ok) { g_img = std::move(tmp); g_hasImg = true; g_path = path; g_fit = true; g_ox = g_oy = 0; SetTitle(); }
    InvalidateRect(g_hwnd, 0, TRUE); return ok;
}
static void OpenPath(const wstring& path) {
    ScanFolder(path);
    if (!Show(path)) MessageBoxW(g_hwnd, L"Не удалось открыть файл: формат не поддерживается.", L"Просмотр фотографий", MB_ICONWARNING);
}
static void Navigate(int dir) {
    if (g_files.empty() || g_idx < 0) return;
    int n = (int)g_files.size();
    for (int k = 1; k < n; k++) {                 // пропускаем не-картинки
        int i = ((g_idx + dir * k) % n + n) % n;
        if (Show(g_files[i])) { g_idx = i; return; }
    }
}

// ---------- действия ----------
static void Rotate(bool cw) {
    if (!g_hasImg) return;
    Img r; r.w = g_img.h; r.h = g_img.w; r.px.resize(g_img.px.size());
    for (int y = 0; y < g_img.h; y++) for (int x = 0; x < g_img.w; x++) {
        int nx = cw ? g_img.h - 1 - y : y, ny = cw ? x : g_img.w - 1 - x;
        r.px[(size_t)ny * r.w + nx] = g_img.px[(size_t)y * g_img.w + x];
    }
    g_img = std::move(r); InvalidateRect(g_hwnd, 0, TRUE);
}
static void CopyToClipboard() {
    if (!g_hasImg || !OpenClipboard(g_hwnd)) return;
    size_t bytes = g_img.px.size() * 4;
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + bytes);
    BYTE* p = (BYTE*)GlobalLock(m);
    BITMAPINFOHEADER bi = { sizeof(bi), g_img.w, -g_img.h, 1, 32, BI_RGB };
    memcpy(p, &bi, sizeof(bi)); memcpy(p + sizeof(bi), g_img.px.data(), bytes);
    GlobalUnlock(m); EmptyClipboard(); SetClipboardData(CF_DIB, m); CloseClipboard();
}
static void DeleteCurrent() {
    if (!g_hasImg) return;
    wstring p = g_path + L'\0';
    SHFILEOPSTRUCTW op = {}; op.hwnd = g_hwnd; op.wFunc = FO_DELETE; op.pFrom = p.c_str(); op.fFlags = FOF_ALLOWUNDO;
    if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
        wstring old = g_path; ScanFolder(old);
        g_hasImg = false; g_files.erase(std::remove(g_files.begin(), g_files.end(), old), g_files.end());
        if (!g_files.empty()) { g_idx = std::min(std::max(g_idx, 0), (int)g_files.size() - 1); Navigate(+1); }
        SetTitle(); InvalidateRect(g_hwnd, 0, TRUE);
    }
}
static void DoOpenDialog() {
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW o = { sizeof(o) }; o.hwndOwner = g_hwnd; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrFilter = L"Все файлы (*.*)\0*.*\0"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&o)) OpenPath(buf);
}
static void ZoomBy(double f) {
    if (!g_hasImg) return;
    if (g_fit) { RECT rc; GetClientRect(g_hwnd, &rc); double a = std::min((double)rc.right / g_img.w, (double)(rc.bottom - BAR_H) / g_img.h);
                 g_scale = std::min(1.0, a); g_fit = false; }
    g_scale = std::max(0.02, std::min(32.0, g_scale * f)); InvalidateRect(g_hwnd, 0, TRUE);
}

// ---------- нижняя панель ----------
struct Btn { int id; const wchar_t* ch; int x; };
static Btn g_btns[] = { {ID_ZOUT, L"−", 0}, {ID_ZIN, L"+", 0}, {ID_FIT, L"⛶", 0}, {ID_PREV, L"⏮", 0}, {ID_NEXT, L"⏭", 0},
                        {ID_ROTL, L"↶", 0}, {ID_ROTR, L"↷", 0}, {ID_DEL, L"✕", 0} };
static const int NB = 8, BW = 44;
static RECT BarRect(const RECT& rc) { int w = NB * BW + 20; int x = (rc.right - w) / 2;
    return { x, rc.bottom - BAR_H + 8, x + w, rc.bottom - 8 }; }
static int HitBtn(int mx, int my) {
    RECT rc; GetClientRect(g_hwnd, &rc); RECT b = BarRect(rc);
    if (my < b.top || my > b.bottom || mx < b.left + 10 || mx >= b.left + 10 + NB * BW) return -1;
    return (mx - b.left - 10) / BW;
}

static void Paint(HDC hdc) {
    RECT rc; GetClientRect(g_hwnd, &rc);
    HDC dc = CreateCompatibleDC(hdc); HBITMAP bm = CreateCompatibleBitmap(hdc, rc.right, rc.bottom); SelectObject(dc, bm);
    HBRUSH bg = CreateSolidBrush(BG); RECT ar = { 0, 0, rc.right, rc.bottom - BAR_H }; FillRect(dc, &ar, bg); DeleteObject(bg);
    HFONT f = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SelectObject(dc, f); SetBkMode(dc, TRANSPARENT);
    if (g_loading) DrawTextW(dc, L"Загрузка...", -1, &ar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    else if (g_hasImg) {
        double s = g_scale;
        if (g_fit) s = std::min(1.0, std::min((double)ar.right / g_img.w, (double)ar.bottom / g_img.h)), g_scale = s;
        int dw = std::max(1, (int)(g_img.w * s)), dh = std::max(1, (int)(g_img.h * s));
        int dx = (ar.right - dw) / 2 + (int)g_ox, dy = (ar.bottom - dh) / 2 + (int)g_oy;
        IntersectClipRect(dc, 0, 0, ar.right, ar.bottom);
        BITMAPINFO bi = {}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), g_img.w, -g_img.h, 1, 32, BI_RGB };
        SetStretchBltMode(dc, s < 1 ? HALFTONE : COLORONCOLOR); SetBrushOrgEx(dc, 0, 0, 0);
        StretchDIBits(dc, dx, dy, dw, dh, 0, 0, g_img.w, g_img.h, g_img.px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        SelectClipRgn(dc, 0);
    }
    // панель
    RECT bar = { 0, rc.bottom - BAR_H, rc.right, rc.bottom }; FillRect(dc, &bar, (HBRUSH)GetStockObject(WHITE_BRUSH));
    RECT pill = BarRect(rc);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(170, 185, 205)); HBRUSH pb = CreateSolidBrush(RGB(232, 240, 250));
    SelectObject(dc, pen); SelectObject(dc, pb);
    RoundRect(dc, pill.left, pill.top, pill.right, pill.bottom, pill.bottom - pill.top, pill.bottom - pill.top);
    DeleteObject(pen); DeleteObject(pb);
    HFONT sf = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Symbol");
    SelectObject(dc, sf);
    for (int i = 0; i < NB; i++) {
        RECT b = { pill.left + 10 + i * BW, pill.top + 2, pill.left + 10 + (i + 1) * BW, pill.bottom - 2 };
        if (i == g_hot) { HBRUSH hb = CreateSolidBrush(RGB(205, 225, 250)); FillRect(dc, &b, hb); DeleteObject(hb); }
        SetTextColor(dc, g_btns[i].id == ID_DEL ? RGB(190, 70, 70) : RGB(70, 90, 130));
        DrawTextW(dc, g_btns[i].ch, -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    DeleteObject(sf); DeleteObject(f);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    DeleteObject(bm); DeleteDC(dc);
}

// ---------- окно ----------
static HMENU BuildMenu() {
    HMENU m = CreateMenu();
    HMENU f = CreatePopupMenu(); AppendMenuW(f, MF_STRING, ID_OPEN, L"Открыть...\tCtrl+O"); AppendMenuW(f, MF_SEPARATOR, 0, 0); AppendMenuW(f, MF_STRING, ID_EXIT, L"Выход");
    HMENU e = CreatePopupMenu(); AppendMenuW(e, MF_STRING, ID_COPY, L"Копировать\tCtrl+C"); AppendMenuW(e, MF_STRING, ID_ROTL, L"Повернуть влево\tCtrl+,");
    AppendMenuW(e, MF_STRING, ID_ROTR, L"Повернуть вправо\tCtrl+."); AppendMenuW(e, MF_SEPARATOR, 0, 0); AppendMenuW(e, MF_STRING, ID_DEL, L"Удалить\tDel");
    HMENU fm = CreatePopupMenu(); AppendMenuW(fm, MF_STRING, ID_FONT, L"Реальный размер\tCtrl+0");
    HMENU v = CreatePopupMenu(); AppendMenuW(v, MF_STRING, ID_PREV, L"Предыдущее\t←"); AppendMenuW(v, MF_STRING, ID_NEXT, L"Следующее\t→"); AppendMenuW(v, MF_SEPARATOR, 0, 0);
    AppendMenuW(v, MF_STRING, ID_ZIN, L"Увеличить\t+"); AppendMenuW(v, MF_STRING, ID_ZOUT, L"Уменьшить\t-"); AppendMenuW(v, MF_STRING, ID_FIT, L"По размеру окна");
    HMENU h = CreatePopupMenu(); AppendMenuW(h, MF_STRING, ID_ABOUT, L"О программе");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)f, L"Файл"); AppendMenuW(m, MF_POPUP, (UINT_PTR)e, L"Правка");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)fm, L"Формат"); AppendMenuW(m, MF_POPUP, (UINT_PTR)v, L"Вид"); AppendMenuW(m, MF_POPUP, (UINT_PTR)h, L"Справка");
    return m;
}
static void Command(int id) {
    switch (id) {
    case ID_OPEN: DoOpenDialog(); break;           case ID_EXIT: DestroyWindow(g_hwnd); break;
    case ID_ROTL: Rotate(false); break;            case ID_ROTR: Rotate(true); break;
    case ID_COPY: CopyToClipboard(); break;        case ID_DEL: DeleteCurrent(); break;
    case ID_PREV: Navigate(-1); break;             case ID_NEXT: Navigate(+1); break;
    case ID_ZIN: ZoomBy(1.25); break;              case ID_ZOUT: ZoomBy(0.8); break;
    case ID_FIT: g_fit = true; g_ox = g_oy = 0; InvalidateRect(g_hwnd, 0, TRUE); break;
    case ID_FONT: if (g_hasImg) { g_fit = false; g_scale = 1; g_ox = g_oy = 0; InvalidateRect(g_hwnd, 0, TRUE); } break;
    case ID_ABOUT: MessageBoxW(g_hwnd, L"Средство просмотра фотографий\nФормат определяется по содержимому файла.", L"О программе", MB_OK); break;
    }
}
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: DragAcceptFiles(h, TRUE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); Paint(dc); EndPaint(h, &ps); return 0; }
    case WM_SIZE: InvalidateRect(h, 0, TRUE); return 0;
    case WM_COMMAND: Command(LOWORD(w)); return 0;
    case WM_DROPFILES: { wchar_t p[MAX_PATH]; DragQueryFileW((HDROP)w, 0, p, MAX_PATH); DragFinish((HDROP)w); OpenPath(p); return 0; }
    case WM_MOUSEWHEEL: ZoomBy(GET_WHEEL_DELTA_WPARAM(w) > 0 ? 1.15 : 1 / 1.15); return 0;
    case WM_LBUTTONDOWN: { int b = HitBtn(LOWORD(l), HIWORD(l));
        if (b >= 0) Command(g_btns[b].id); else { g_drag = true; g_dragPt = { (short)LOWORD(l), (short)HIWORD(l) }; SetCapture(h); } return 0; }
    case WM_LBUTTONUP: g_drag = false; ReleaseCapture(); return 0;
    case WM_MOUSEMOVE: {
        int mx = (short)LOWORD(l), my = (short)HIWORD(l);
        if (g_drag && g_hasImg) { if (g_fit) ZoomBy(1.0); g_ox += mx - g_dragPt.x; g_oy += my - g_dragPt.y; g_dragPt = { mx, my }; InvalidateRect(h, 0, FALSE); }
        int hb = HitBtn(mx, my); if (hb != g_hot) { g_hot = hb; InvalidateRect(h, 0, FALSE); } return 0; }
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (w == VK_LEFT) Navigate(-1); else if (w == VK_RIGHT) Navigate(+1); else if (w == VK_DELETE) DeleteCurrent();
        else if (w == VK_ADD || w == VK_OEM_PLUS) ZoomBy(1.25); else if (w == VK_SUBTRACT || w == VK_OEM_MINUS) ZoomBy(0.8);
        else if (ctrl && w == 'O') DoOpenDialog(); else if (ctrl && w == 'C') CopyToClipboard();
        else if (ctrl && w == '0') Command(ID_FONT); else if (ctrl && w == VK_OEM_COMMA) Rotate(false); else if (ctrl && w == VK_OEM_PERIOD) Rotate(true);
        return 0; }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    WNDCLASSW wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"PhotoViewerClone";
    wc.hCursor = LoadCursor(0, IDC_ARROW); wc.hIcon = LoadIcon(0, IDI_APPLICATION); RegisterClassW(&wc);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"Средство просмотра фотографий", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1100, 700, 0, BuildMenu(), hi, 0);
    ShowWindow(g_hwnd, show); UpdateWindow(g_hwnd);
    int argc; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc > 1) OpenPath(argv[1]);
    MSG msg; while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (g_wic) g_wic->Release(); CoUninitialize(); return 0;
}
