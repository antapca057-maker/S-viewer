// S-viewer: лёгкий просмотрщик изображений для Windows (Win32 + WIC + GDI+)
// Сборка: см. .github/workflows/build.yml
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <algorithm>
#include <vector>
#include <string>
#include <cmath>
#include <cstdint>
#include <cstring>
using std::min; using std::max;          // нужно для заголовков GDI+ при NOMINMAX
#include <gdiplus.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>

// ---- необязательные запасные декодеры (кладите заголовки рядом) ----
#if __has_include("stb_image.h")
  #define STB_IMAGE_IMPLEMENTATION
  #include "stb_image.h"
  #define HAVE_STB 1
#endif
#if __has_include("webp/decode.h")
  #include "webp/decode.h"
  #define HAVE_WEBP 1
#endif

using std::wstring; using std::vector;
using namespace Gdiplus;

struct Img { int w = 0, h = 0; vector<uint32_t> px; };   // BGRA, непрозрачный

static const COLORREF BG = RGB(237, 242, 250);
static const int BAR_H = 64, PAD = 22, SEPGAP = 14;

enum { ID_OPEN = 100, ID_EXIT, ID_ROTL, ID_ROTR, ID_COPY, ID_DEL, ID_PREV, ID_NEXT,
       ID_ZIN, ID_ZOUT, ID_FIT, ID_REAL, ID_ABOUT, ID_WALL, ID_LOCATE, ID_PROPS,
       ID_PICKAPP, ID_APP_BASE = 2000 };

static HWND g_hwnd; static IWICImagingFactory* g_wic;
static Img g_img; static bool g_loading = false, g_hasImg = false;
static wstring g_path; static vector<wstring> g_files; static int g_idx = -1;
static bool g_fit = true; static double g_scale = 1, g_ox = 0, g_oy = 0;
static bool g_drag = false; static POINT g_dragPt;
static int g_hot = -1, g_down = -1; static bool g_tracking = false;
static HMENU g_menuOpen = nullptr;

struct App { wstring name, path; };
static vector<App> g_apps;

// ---------- декодирование ----------
static void Finalize(Img& im) {            // композитим прозрачность на цвет фона
    uint32_t br = GetRValue(BG), bgc = GetGValue(BG), bb = GetBValue(BG);
    for (auto& p : im.px) {
        uint32_t a = p >> 24; if (a == 255) continue;
        uint32_t b = (p & 255) + (255 - a) * bb / 255;
        uint32_t g = ((p >> 8) & 255) + (255 - a) * bgc / 255;
        uint32_t r = ((p >> 16) & 255) + (255 - a) * br / 255;
        p = 0xFF000000 | (std::min(r, 255u) << 16) | (std::min(g, 255u) << 8) | std::min(b, 255u);
    }
}
static bool LoadWIC(const vector<BYTE>& d, Img& o) {
    if (!g_wic) return false;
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
                for (auto& x : o.px) {                       // WebP отдаёт непремультиплицированный альфа-канал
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

// ---------- геометрия просмотра ----------
static RECT AreaRect() {                       // область картинки (без нижней панели)
    RECT rc = {}; GetClientRect(g_hwnd, &rc);
    rc.bottom = std::max<LONG>(0, rc.bottom - BAR_H);
    return rc;
}
static double FitScale() {
    RECT a = AreaRect();
    if (!g_hasImg || a.right <= 0 || a.bottom <= 0) return 1;
    return std::min(1.0, std::min((double)a.right / g_img.w, (double)a.bottom / g_img.h));
}
static double CurScale() { return g_fit ? FitScale() : g_scale; }
static void ClampPan() {
    if (!g_hasImg) return;
    RECT a = AreaRect(); double s = CurScale();
    double mx = std::max(0.0, (g_img.w * s - a.right) / 2), my = std::max(0.0, (g_img.h * s - a.bottom) / 2);
    g_ox = std::max(-mx, std::min(mx, g_ox)); g_oy = std::max(-my, std::min(my, g_oy));
}
// Масштаб с сохранением точки под курсором (px, py — клиентские координаты)
static void ZoomAt(double f, double px, double py) {
    if (!g_hasImg) return;
    RECT a = AreaRect();
    px = std::max(0.0, std::min(px, (double)a.right)); py = std::max(0.0, std::min(py, (double)a.bottom));
    double s = CurScale(), fit = FitScale();
    double s2 = std::max(0.02, std::min(32.0, s * f));
    if (s2 == s) return;
    double dx = (a.right - g_img.w * s) / 2 + g_ox, dy = (a.bottom - g_img.h * s) / 2 + g_oy;
    double ix = (px - dx) / s, iy = (py - dy) / s;                 // точка картинки под курсором
    double dx2 = px - ix * s2, dy2 = py - iy * s2;
    if (f < 1 && s > fit && s2 <= fit * 1.0001) { g_fit = true; g_ox = g_oy = 0; }   // дошли до «по размеру окна»
    else {
        g_scale = s2; g_fit = false;
        g_ox = dx2 - (a.right - g_img.w * s2) / 2; g_oy = dy2 - (a.bottom - g_img.h * s2) / 2;
        ClampPan();
    }
    InvalidateRect(g_hwnd, 0, FALSE);
}
static void ZoomCenter(double f) { RECT a = AreaRect(); ZoomAt(f, a.right / 2.0, a.bottom / 2.0); }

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
    g_loading = true; InvalidateRect(g_hwnd, 0, FALSE); UpdateWindow(g_hwnd);
    Img tmp; bool ok = LoadFile(path, tmp); g_loading = false;
    if (ok) { g_img = std::move(tmp); g_hasImg = true; g_path = path; g_fit = true; g_ox = g_oy = 0; SetTitle(); }
    InvalidateRect(g_hwnd, 0, FALSE); return ok;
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
    g_img = std::move(r); ClampPan(); InvalidateRect(g_hwnd, 0, FALSE);
}
static void CopyToClipboard() {
    if (!g_hasImg || !OpenClipboard(g_hwnd)) return;
    size_t rowBytes = (size_t)g_img.w * 4, bytes = rowBytes * g_img.h;
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + bytes);
    if (!m) { CloseClipboard(); return; }
    BYTE* p = (BYTE*)GlobalLock(m);
    BITMAPINFOHEADER bi = { sizeof(bi), g_img.w, g_img.h, 1, 32, BI_RGB };   // снизу вверх, как ждёт буфер обмена
    memcpy(p, &bi, sizeof(bi));
    BYTE* d = p + sizeof(bi);
    for (int y = 0; y < g_img.h; y++) memcpy(d + (size_t)(g_img.h - 1 - y) * rowBytes, &g_img.px[(size_t)y * g_img.w], rowBytes);
    GlobalUnlock(m); EmptyClipboard(); SetClipboardData(CF_DIB, m); CloseClipboard();
}
static void DeleteCurrent() {
    if (!g_hasImg) return;
    wstring old = g_path, p = old; p.push_back(L'\0');           // двойной нуль в конце для SHFileOperation
    SHFILEOPSTRUCTW op = {}; op.hwnd = g_hwnd; op.wFunc = FO_DELETE; op.pFrom = p.c_str(); op.fFlags = FOF_ALLOWUNDO;
    if (SHFileOperationW(&op) != 0 || op.fAnyOperationsAborted) return;
    int pos = std::max(g_idx, 0);
    g_files.erase(std::remove(g_files.begin(), g_files.end(), old), g_files.end());
    g_hasImg = false;
    int n = (int)g_files.size();
    for (int k = 0; k < n; k++) {                                // показываем следующую картинку
        int i = (pos + k) % n;
        if (Show(g_files[i])) { g_idx = i; return; }
    }
    g_idx = -1; SetTitle(); InvalidateRect(g_hwnd, 0, FALSE);
}
static void DoOpenDialog() {
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW o = { sizeof(o) }; o.hwndOwner = g_hwnd; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrFilter = L"Все файлы (*.*)\0*.*\0"; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&o)) OpenPath(buf);
}
static bool SaveBmp(const wstring& f) {
    HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD bytes = (DWORD)(g_img.px.size() * 4), wr = 0;
    BITMAPFILEHEADER fh = {}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER); fh.bfSize = fh.bfOffBits + bytes;
    BITMAPINFOHEADER bi = { sizeof(bi), g_img.w, g_img.h, 1, 32, BI_RGB };
    WriteFile(h, &fh, sizeof(fh), &wr, 0); WriteFile(h, &bi, sizeof(bi), &wr, 0);
    for (int y = g_img.h - 1; y >= 0; y--) WriteFile(h, &g_img.px[(size_t)y * g_img.w], g_img.w * 4, &wr, 0);
    CloseHandle(h); return true;
}
static void SetWallpaper() {
    if (!g_hasImg) return;
    wchar_t dir[MAX_PATH] = L"";
    if (FAILED(SHGetFolderPathW(0, CSIDL_APPDATA | CSIDL_FLAG_CREATE, 0, 0, dir))) return;
    wstring d = wstring(dir) + L"\\S-viewer"; CreateDirectoryW(d.c_str(), 0);
    wstring f = d + L"\\wallpaper.bmp";
    if (SaveBmp(f)) SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (PVOID)f.c_str(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}
static void ShowInFolder() {
    if (!g_hasImg) return;
    wstring a = L"/select,\"" + g_path + L"\"";
    ShellExecuteW(g_hwnd, L"open", L"explorer.exe", a.c_str(), 0, SW_SHOW);
}
static void ShowProps() {
    if (!g_hasImg) return;
    SHELLEXECUTEINFOW sei = { sizeof(sei) }; sei.fMask = SEE_MASK_INVOKEIDLIST; sei.hwnd = g_hwnd;
    sei.lpVerb = L"properties"; sei.lpFile = g_path.c_str(); sei.nShow = SW_SHOW;
    ShellExecuteExW(&sei);
}

// ---------- «Открыть с помощью» ----------
static wstring Env(const wchar_t* n) { wchar_t b[MAX_PATH * 2]; DWORD k = GetEnvironmentVariableW(n, b, MAX_PATH * 2); return (k && k < MAX_PATH * 2) ? wstring(b, k) : L""; }
static void AddIfExists(const wchar_t* name, const wstring& path) { if (PathFileExistsW(path.c_str())) g_apps.push_back({ name, path }); }
static void LoadApps() {
    g_apps.clear();
    g_apps.push_back({ L"Paint", L"mspaint.exe" });
    wstring roots[2] = { Env(L"ProgramFiles"), Env(L"ProgramFiles(x86)") };
    for (auto& root : roots) {
        if (root.empty()) continue;
        AddIfExists(L"Paint.NET", root + L"\\paint.net\\paintdotnet.exe");
        AddIfExists(L"IrfanView", root + L"\\IrfanView\\i_view64.exe");
        AddIfExists(L"IrfanView", root + L"\\IrfanView\\i_view32.exe");
    }
    HKEY k;                                                     // редакторы, добавленные пользователем
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\S-viewer\\Editors", 0, KEY_READ, &k) == ERROR_SUCCESS) {
        for (DWORD i = 0;; i++) {
            wchar_t nm[256]; wchar_t dt[MAX_PATH + 1]; DWORD nl = 256, dl = MAX_PATH * sizeof(wchar_t), type = 0;
            if (RegEnumValueW(k, i, nm, &nl, 0, &type, (BYTE*)dt, &dl) != ERROR_SUCCESS) break;
            if (type == REG_SZ) { dt[std::min<DWORD>(dl / sizeof(wchar_t), MAX_PATH)] = 0; g_apps.push_back({ nm, dt }); }
        }
        RegCloseKey(k);
    }
}
static void SaveApp(const wstring& name, const wstring& path) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\S-viewer\\Editors", 0, 0, 0, KEY_WRITE, 0, &k, 0) == ERROR_SUCCESS) {
        RegSetValueExW(k, name.c_str(), 0, REG_SZ, (const BYTE*)path.c_str(), (DWORD)((path.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(k);
    }
}
static void OpenWith(const wstring& exe) {
    if (!g_hasImg) return;
    wstring a = L"\"" + g_path + L"\"";
    ShellExecuteW(g_hwnd, L"open", exe.c_str(), a.c_str(), 0, SW_SHOW);
}
static void PickApp() {
    if (!g_hasImg) return;
    wchar_t buf[MAX_PATH] = L"";
    OPENFILENAMEW o = { sizeof(o) }; o.hwndOwner = g_hwnd; o.lpstrFile = buf; o.nMaxFile = MAX_PATH;
    o.lpstrFilter = L"Программы (*.exe)\0*.exe\0Все файлы (*.*)\0*.*\0"; o.lpstrTitle = L"Выберите программу";
    o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return;
    wchar_t nm[MAX_PATH]; lstrcpynW(nm, PathFindFileNameW(buf), MAX_PATH); PathRemoveExtensionW(nm);
    SaveApp(nm, buf);                                           // запоминаем, в следующий раз будет в списке
    OpenWith(buf);
}
static HMENU BuildOpenWith() {
    LoadApps();
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < g_apps.size() && i < 200; i++) AppendMenuW(m, MF_STRING, ID_APP_BASE + i, g_apps[i].name.c_str());
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_PICKAPP, L"Выбрать программу...");
    return m;
}
static void FillOpenMenu(HMENU m) {
    while (GetMenuItemCount(m) > 0) DeleteMenu(m, 0, MF_BYPOSITION);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)BuildOpenWith(), L"Открыть с помощью");
    AppendMenuW(m, MF_STRING, ID_LOCATE, L"Открыть расположение файла");
}
static void ShowContextMenu(int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_POPUP, (UINT_PTR)BuildOpenWith(), L"Открыть с помощью");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_WALL, L"Сделать фоном рабочего стола");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_LOCATE, L"Открыть расположение файла");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_ROTR, L"Повернуть вправо");
    AppendMenuW(m, MF_STRING, ID_ROTL, L"Повернуть влево");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_COPY, L"Копировать");
    AppendMenuW(m, MF_STRING, ID_DEL, L"Удалить");
    AppendMenuW(m, MF_SEPARATOR, 0, 0);
    AppendMenuW(m, MF_STRING, ID_PROPS, L"Свойства");
    SetForegroundWindow(g_hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, g_hwnd, 0);
    DestroyMenu(m);                                             // вместе с подменю
}

// ---------- нижняя панель ----------
struct Btn { int id; int w; };
static const int NB = 8;
static const Btn g_btns[NB] = { {ID_ZOUT, 40}, {ID_ZIN, 40}, {ID_PREV, 40}, {ID_FIT, 64},
                                {ID_NEXT, 40}, {ID_ROTL, 40}, {ID_ROTR, 40}, {ID_DEL, 40} };

static void Layout(const RECT& rc, RECT* out, RECT& pill) {
    int total = PAD * 2 + SEPGAP;
    for (int i = 0; i < NB; i++) total += g_btns[i].w;
    int x0 = (rc.right - total) / 2, y0 = rc.bottom - BAR_H;
    pill = { x0, y0 + 12, x0 + total, y0 + 52 };
    int x = x0 + PAD;
    for (int i = 0; i < NB; i++) {
        if (g_btns[i].id == ID_DEL) x += SEPGAP;
        bool c = g_btns[i].id == ID_FIT;
        out[i] = { x, c ? y0 + 8 : y0 + 12, x + g_btns[i].w, c ? y0 + 56 : y0 + 52 };
        x += g_btns[i].w;
    }
}
static int HitBtn(int mx, int my) {
    RECT rc; GetClientRect(g_hwnd, &rc);
    RECT r[NB], pill; Layout(rc, r, pill);
    POINT p = { mx, my };
    for (int i = 0; i < NB; i++) if (PtInRect(&r[i], p)) return i;
    return -1;
}

static Color C(int r, int g, int b, int a = 255) { return Color((BYTE)a, (BYTE)r, (BYTE)g, (BYTE)b); }
static void RoundRectPath(GraphicsPath& p, const RectF& r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}
static void DrawArrowRot(Graphics& g, float cx, float cy, const Color& col, float lw) {   // ↷ по часовой
    Pen pen(col, lw); pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    SolidBrush br(col);
    const float PI = 3.14159265f, r = 7.0f, ccy = cy + 1.0f;
    g.DrawArc(&pen, cx - r, ccy - r, r * 2, r * 2, 150.0f, 240.0f);
    float a = 30.0f * PI / 180.0f;
    float ex = cx + r * std::cos(a), ey = ccy + r * std::sin(a);
    float tx = -std::sin(a), ty = std::cos(a), nx = std::cos(a), ny = std::sin(a);
    PointF t[3] = { PointF(ex + tx * 5.0f, ey + ty * 5.0f),
                    PointF(ex - tx * 1.0f + nx * 4.6f, ey - ty * 1.0f + ny * 4.6f),
                    PointF(ex - tx * 1.0f - nx * 4.6f, ey - ty * 1.0f - ny * 4.6f) };
    g.FillPolygon(&br, t, 3);
}
static void DrawIcon(Graphics& g, int id, float cx, float cy, const Color& col, float lw = 2.0f) {
    Pen pen(col, lw); pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound); pen.SetLineJoin(LineJoinRound);
    SolidBrush br(col);
    switch (id) {
    case ID_ZIN: case ID_ZOUT: {                                // лупа с + или −
        float lx = cx - 2.5f, ly = cy - 2.5f;
        g.DrawEllipse(&pen, lx - 6.5f, ly - 6.5f, 13.0f, 13.0f);
        Pen hp(col, 3.2f); hp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&hp, lx + 4.9f, ly + 4.9f, lx + 9.5f, ly + 9.5f);
        Pen sp(col, 1.8f); sp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&sp, lx - 3.2f, ly, lx + 3.2f, ly);
        if (id == ID_ZIN) g.DrawLine(&sp, lx, ly - 3.2f, lx, ly + 3.2f);
        break; }
    case ID_PREV: {
        Pen bp(col, 2.6f); bp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&bp, cx - 7.0f, cy - 6.5f, cx - 7.0f, cy + 6.5f);
        PointF t[3] = { PointF(cx + 7.0f, cy - 7.0f), PointF(cx + 7.0f, cy + 7.0f), PointF(cx - 3.5f, cy) };
        g.FillPolygon(&br, t, 3); g.DrawPolygon(&pen, t, 3);
        break; }
    case ID_NEXT: {
        Pen bp(col, 2.6f); bp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&bp, cx + 7.0f, cy - 6.5f, cx + 7.0f, cy + 6.5f);
        PointF t[3] = { PointF(cx - 7.0f, cy - 7.0f), PointF(cx - 7.0f, cy + 7.0f), PointF(cx + 3.5f, cy) };
        g.FillPolygon(&br, t, 3); g.DrawPolygon(&pen, t, 3);
        break; }
    case ID_FIT: {                                              // четыре уголка рамки
        float h = 8.5f, l = 5.0f;
        PointF a[3] = { PointF(cx - h, cy - h + l), PointF(cx - h, cy - h), PointF(cx - h + l, cy - h) };
        PointF b[3] = { PointF(cx + h - l, cy - h), PointF(cx + h, cy - h), PointF(cx + h, cy - h + l) };
        PointF c[3] = { PointF(cx + h, cy + h - l), PointF(cx + h, cy + h), PointF(cx + h - l, cy + h) };
        PointF d[3] = { PointF(cx - h + l, cy + h), PointF(cx - h, cy + h), PointF(cx - h, cy + h - l) };
        g.DrawLines(&pen, a, 3); g.DrawLines(&pen, b, 3); g.DrawLines(&pen, c, 3); g.DrawLines(&pen, d, 3);
        break; }
    case ID_ROTR: DrawArrowRot(g, cx, cy, col, lw); break;
    case ID_ROTL: {                                             // зеркальное отражение ↷
        Matrix m(-1.0f, 0.0f, 0.0f, 1.0f, 2 * cx, 0.0f);
        g.SetTransform(&m); DrawArrowRot(g, cx, cy, col, lw); g.ResetTransform();
        break; }
    case ID_DEL: {
        Pen xp(col, 3.0f); xp.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&xp, cx - 6.0f, cy - 6.0f, cx + 6.0f, cy + 6.0f);
        g.DrawLine(&xp, cx + 6.0f, cy - 6.0f, cx - 6.0f, cy + 6.0f);
        break; }
    }
}
static void DrawBar(HDC dc, const RECT& rc) {
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    RECT r[NB], pill; Layout(rc, r, pill);
    float pw = (float)(pill.right - pill.left), ph = (float)(pill.bottom - pill.top);
    RectF pr(pill.left + 0.5f, pill.top + 0.5f, pw - 1, ph - 1);
    {   // «стеклянная» капсула
        LinearGradientBrush lg(pr, C(253, 254, 255), C(212, 227, 246), LinearGradientModeVertical);
        Pen pp(C(146, 168, 201), 1.0f);
        GraphicsPath gp; RoundRectPath(gp, pr, pr.Height / 2);
        g.FillPath(&lg, &gp); g.DrawPath(&pp, &gp);
        RectF hi(pr.X + 3, pr.Y + 1.5f, pr.Width - 6, pr.Height / 2 - 1);
        LinearGradientBrush hg(hi, C(255, 255, 255, 170), C(255, 255, 255, 15), LinearGradientModeVertical);
        GraphicsPath hp; RoundRectPath(hp, hi, hi.Height / 2); g.FillPath(&hg, &hp);
        Pen sep(C(168, 187, 212), 1.0f);
        float sx = r[NB - 1].left - SEPGAP / 2.0f;
        g.DrawLine(&sep, sx, (float)pill.top + 9, sx, (float)pill.bottom - 9);
    }
    float cy = (pill.top + pill.bottom) / 2.0f;
    for (int i = 0; i < NB; i++) {
        int id = g_btns[i].id; bool center = id == ID_FIT, en = g_hasImg;
        bool hot = en && i == g_hot, down = hot && i == g_down;
        float cx = (r[i].left + r[i].right) / 2.0f, dy = down ? 1.0f : 0.0f;
        if (!center) {
            if (hot) {
                RectF b((float)r[i].left + 3, (float)r[i].top + 2, (float)(r[i].right - r[i].left) - 6, (float)(r[i].bottom - r[i].top) - 4);
                LinearGradientBrush bg(b, down ? C(196, 216, 242) : C(247, 251, 255), down ? C(160, 190, 232) : C(204, 223, 247), LinearGradientModeVertical);
                Pen bp(C(125, 156, 204), 1.0f);
                GraphicsPath p; RoundRectPath(p, b, 7); g.FillPath(&bg, &p); g.DrawPath(&bp, &p);
            }
            Color col = !en ? C(165, 176, 194)
                      : id == ID_DEL ? (hot ? C(224, 48, 48) : C(196, 72, 72))
                                     : (hot ? C(26, 64, 136) : C(58, 92, 148));
            DrawIcon(g, id, cx, cy + dy, col);
        } else {                                                // круглая глянцевая кнопка по центру
            Color c1, c2, bd;
            if (!en)        { c1 = C(176, 196, 224); c2 = C(140, 164, 200); bd = C(120, 142, 176); }
            else if (down)  { c1 = C(40, 100, 190);  c2 = C(10, 50, 130);   bd = C(10, 40, 100); }
            else if (hot)   { c1 = C(130, 200, 255); c2 = C(30, 110, 220);  bd = C(20, 70, 160); }
            else            { c1 = C(95, 165, 240);  c2 = C(15, 75, 185);   bd = C(15, 55, 135); }
            RectF cr(cx - 24, cy - 24, 48, 48);
            SolidBrush sh(C(0, 0, 0, 36)); g.FillEllipse(&sh, cx - 24, cy - 21, 48.0f, 48.0f);
            LinearGradientBrush cg(cr, c1, c2, LinearGradientModeVertical); g.FillEllipse(&cg, cr);
            Pen bp(bd, 1.2f); g.DrawEllipse(&bp, cr);
            RectF gl(cx - 19, cy - 22.5f, 38, 24);
            LinearGradientBrush gg(gl, C(255, 255, 255, 140), C(255, 255, 255, 8), LinearGradientModeVertical); g.FillEllipse(&gg, gl);
            DrawIcon(g, ID_FIT, cx, cy + dy, C(255, 255, 255), 2.2f);
        }
    }
}

// ---------- отрисовка ----------
static void DrawImage(HDC dc, const RECT& ar) {
    double s = CurScale(), dw = g_img.w * s, dh = g_img.h * s;
    double dx = (ar.right - dw) / 2 + g_ox, dy = (ar.bottom - dh) / 2 + g_oy;
    int cl = (int)std::max(0.0, std::floor(dx)), ct = (int)std::max(0.0, std::floor(dy));
    int cr = (int)std::min((double)ar.right, std::ceil(dx + dw)), cb = (int)std::min((double)ar.bottom, std::ceil(dy + dh));
    if (cr <= cl || cb <= ct) return;
    // рисуем только видимый кусок исходника
    int sx = std::max(0, (int)std::floor((cl - dx) / s)), sy = std::max(0, (int)std::floor((ct - dy) / s));
    int sx2 = std::min(g_img.w, (int)std::ceil((cr - dx) / s)), sy2 = std::min(g_img.h, (int)std::ceil((cb - dy) / s));
    if (sx2 <= sx || sy2 <= sy) return;
    int ddx = (int)std::lround(dx + sx * s), ddy = (int)std::lround(dy + sy * s);
    int ddw = std::max(1, (int)std::lround((sx2 - sx) * s)), ddh = std::max(1, (int)std::lround((sy2 - sy) * s));
    int sh = sy2 - sy;
    // указатель сразу на первую нужную строку; высота = число этих строк, ySrc = 0 (без путаницы с началом отсчёта)
    const uint32_t* bits = g_img.px.data() + (size_t)sy * g_img.w;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = g_img.w; bi.bmiHeader.biHeight = -sh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    int sv = SaveDC(dc);
    IntersectClipRect(dc, 0, 0, ar.right, ar.bottom);
    SetStretchBltMode(dc, s < 1 ? HALFTONE : COLORONCOLOR); SetBrushOrgEx(dc, 0, 0, 0);
    StretchDIBits(dc, ddx, ddy, ddw, ddh, sx, 0, sx2 - sx, sh, bits, &bi, DIB_RGB_COLORS, SRCCOPY);
    RestoreDC(dc, sv);
}
static void Paint(HDC hdc) {
    RECT rc; GetClientRect(g_hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bm = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ oldBm = SelectObject(dc, bm);
    RECT ar = AreaRect();
    HBRUSH bg = CreateSolidBrush(BG); FillRect(dc, &ar, bg); DeleteObject(bg);
    RECT bar = { 0, ar.bottom, rc.right, rc.bottom }; FillRect(dc, &bar, (HBRUSH)GetStockObject(WHITE_BRUSH));
    if (g_loading) {
        HFONT f = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f); SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"Загрузка...", -1, &ar, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(f);
    } else if (g_hasImg) DrawImage(dc, ar);
    DrawBar(dc, rc);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBm); DeleteObject(bm); DeleteDC(dc);
}

// ---------- окно ----------
static HMENU BuildMenu() {
    HMENU m = CreateMenu();
    HMENU f = CreatePopupMenu();
    AppendMenuW(f, MF_STRING, ID_OPEN, L"Открыть...\tCtrl+O");
    AppendMenuW(f, MF_STRING, ID_WALL, L"Сделать фоном рабочего стола");
    AppendMenuW(f, MF_STRING, ID_PROPS, L"Свойства");
    AppendMenuW(f, MF_SEPARATOR, 0, 0);
    AppendMenuW(f, MF_STRING, ID_EXIT, L"Выход");
    HMENU e = CreatePopupMenu();
    AppendMenuW(e, MF_STRING, ID_COPY, L"Копировать\tCtrl+C");
    AppendMenuW(e, MF_STRING, ID_ROTL, L"Повернуть влево\tCtrl+,");
    AppendMenuW(e, MF_STRING, ID_ROTR, L"Повернуть вправо\tCtrl+.");
    AppendMenuW(e, MF_SEPARATOR, 0, 0);
    AppendMenuW(e, MF_STRING, ID_DEL, L"Удалить\tDel");
    g_menuOpen = CreatePopupMenu(); FillOpenMenu(g_menuOpen);   // перестраивается при каждом открытии
    HMENU h = CreatePopupMenu(); AppendMenuW(h, MF_STRING, ID_ABOUT, L"О программе");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)f, L"Файл");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)e, L"Правка");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)g_menuOpen, L"Открыть");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)h, L"Справка");
    return m;
}
static void Command(int id) {
    if (id >= ID_APP_BASE && id < ID_APP_BASE + 200) {
        size_t i = (size_t)(id - ID_APP_BASE);
        if (i < g_apps.size()) OpenWith(g_apps[i].path);
        return;
    }
    switch (id) {
    case ID_OPEN: DoOpenDialog(); break;           case ID_EXIT: DestroyWindow(g_hwnd); break;
    case ID_ROTL: Rotate(false); break;            case ID_ROTR: Rotate(true); break;
    case ID_COPY: CopyToClipboard(); break;        case ID_DEL: DeleteCurrent(); break;
    case ID_PREV: Navigate(-1); break;             case ID_NEXT: Navigate(+1); break;
    case ID_ZIN: ZoomCenter(1.25); break;          case ID_ZOUT: ZoomCenter(0.8); break;
    case ID_WALL: SetWallpaper(); break;           case ID_LOCATE: ShowInFolder(); break;
    case ID_PROPS: ShowProps(); break;             case ID_PICKAPP: PickApp(); break;
    case ID_FIT:                                   // как в оригинале: «по размеру окна» ⇄ «реальный размер»
        if (!g_hasImg) break;
        if (g_fit) { if (FitScale() < 1.0) ZoomCenter(1.0 / FitScale()); }
        else { g_fit = true; g_ox = g_oy = 0; InvalidateRect(g_hwnd, 0, FALSE); }
        break;
    case ID_REAL: if (g_hasImg) ZoomCenter(1.0 / CurScale()); break;
    case ID_ABOUT: MessageBoxW(g_hwnd,
        L"Средство просмотра фотографий\nФормат определяется по содержимому файла.\n\n"
        L"Колесо мыши: масштаб к курсору\nПеретаскивание: перемещение\n← →: предыдущее / следующее\n"
        L"+ / −: масштаб, Ctrl+0: по размеру окна, Ctrl+1: 100%\nПравая кнопка мыши: контекстное меню",
        L"О программе", MB_OK); break;
    }
}
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: DragAcceptFiles(h, TRUE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); Paint(dc); EndPaint(h, &ps); return 0; }
    case WM_SIZE: if (g_hasImg) ClampPan(); InvalidateRect(h, 0, FALSE); return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO* mi = (MINMAXINFO*)l; mi->ptMinTrackSize.x = 480; mi->ptMinTrackSize.y = 320; return 0; }
    case WM_INITMENUPOPUP: if ((HMENU)w == g_menuOpen) FillOpenMenu(g_menuOpen); break;
    case WM_COMMAND: Command(LOWORD(w)); return 0;
    case WM_DROPFILES: { wchar_t p[MAX_PATH]; DragQueryFileW((HDROP)w, 0, p, MAX_PATH); DragFinish((HDROP)w); OpenPath(p); return 0; }
    case WM_MOUSEWHEEL: {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; ScreenToClient(h, &p);
        ZoomAt(std::pow(1.15, GET_WHEEL_DELTA_WPARAM(w) / 120.0), p.x, p.y);
        return 0; }
    case WM_CONTEXTMENU: {
        if (!g_hasImg) return 0;
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) };
        if ((short)LOWORD(l) == -1 && (short)HIWORD(l) == -1) { RECT a = AreaRect(); p = { a.right / 2, a.bottom / 2 }; ClientToScreen(h, &p); }
        POINT c = p; ScreenToClient(h, &c);
        if (c.y < AreaRect().bottom) ShowContextMenu(p.x, p.y);
        return 0; }
    case WM_LBUTTONDOWN: {
        int mx = (short)LOWORD(l), my = (short)HIWORD(l), b = HitBtn(mx, my);
        if (b >= 0) { g_down = b; SetCapture(h); InvalidateRect(h, 0, FALSE); }
        else if (my < AreaRect().bottom) { g_drag = true; g_dragPt = { mx, my }; SetCapture(h); }
        return 0; }
    case WM_LBUTTONUP: {
        if (g_down >= 0) {
            int d = g_down, b = HitBtn((short)LOWORD(l), (short)HIWORD(l));
            g_down = -1; ReleaseCapture(); InvalidateRect(h, 0, FALSE);
            if (b == d) Command(g_btns[d].id);
        } else if (g_drag) { g_drag = false; ReleaseCapture(); }
        return 0; }
    case WM_MOUSEMOVE: {
        int mx = (short)LOWORD(l), my = (short)HIWORD(l);
        if (!g_tracking) { TRACKMOUSEEVENT t = { sizeof(t), TME_LEAVE, h, 0 }; TrackMouseEvent(&t); g_tracking = true; }
        if (g_drag && g_hasImg) { g_ox += mx - g_dragPt.x; g_oy += my - g_dragPt.y; g_dragPt = { mx, my }; ClampPan(); InvalidateRect(h, 0, FALSE); }
        int hb = HitBtn(mx, my); if (hb != g_hot) { g_hot = hb; InvalidateRect(h, 0, FALSE); }
        return 0; }
    case WM_MOUSELEAVE: g_tracking = false; if (g_hot != -1) { g_hot = -1; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) < 0;
        if (w == VK_LEFT) Navigate(-1); else if (w == VK_RIGHT) Navigate(+1); else if (w == VK_DELETE) DeleteCurrent();
        else if (w == VK_ADD || w == VK_OEM_PLUS) ZoomCenter(1.25); else if (w == VK_SUBTRACT || w == VK_OEM_MINUS) ZoomCenter(0.8);
        else if (ctrl && w == 'O') DoOpenDialog(); else if (ctrl && w == 'C') CopyToClipboard();
        else if (ctrl && w == '0') { g_fit = true; g_ox = g_oy = 0; InvalidateRect(h, 0, FALSE); }
        else if (ctrl && w == '1') Command(ID_REAL);
        else if (ctrl && w == VK_OEM_COMMA) Rotate(false); else if (ctrl && w == VK_OEM_PERIOD) Rotate(true);
        return 0; }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    CoCreateInstance(CLSID_WICImagingFactory, 0, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    GdiplusStartupInput gsi; ULONG_PTR gtok = 0; GdiplusStartup(&gtok, &gsi, nullptr);

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"SViewerWnd";
    wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageW(hi, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!wc.hIcon) wc.hIcon = LoadIcon(0, IDI_APPLICATION);
    if (!wc.hIconSm) wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowW(wc.lpszClassName, L"Средство просмотра фотографий", WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT, 1100, 700, 0, BuildMenu(), hi, 0);
    ShowWindow(g_hwnd, show); UpdateWindow(g_hwnd);
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 1) OpenPath(argv[1]);
    MSG msg; while (GetMessageW(&msg, 0, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    GdiplusShutdown(gtok);
    if (g_wic) g_wic->Release(); CoUninitialize(); return 0;
}
