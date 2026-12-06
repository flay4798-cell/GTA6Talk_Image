// RobberyBlipLoader.asi — подмена иконки блипа на карте GTA V Legacy (DirectX 11) прямо в памяти, без правки игровых файлов.
//
// Принцип: когда игра создаёт текстуру-лист блипов blips_texturesheet_NG (1024x1024, BC3), плагин перехватывает
// ID3D11Device::CreateTexture2D, копирует исходные данные листа, вписывает в нужную ячейку вашу иконку и отдаёт игре
// уже изменённую копию. Оригинальные minimap.ytd / minimap.gfx / update.rpf не трогаются.
// Один и тот же лист рисуется и на полной карте (Pause Menu), и на миникарте.
//
// НЕ ПРОВЕРЕНО В ИГРЕ: сборка под Windows и сам перехват (см. README.md). Проверено на Linux: ядро bc3_patch.h на листе из вашего minimap.ytd.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <mutex>
#include <algorithm>
#include "bc3_patch.h"

#ifdef _MSC_VER
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#endif

// ---------- настройки (config.ini) ----------
static std::wstring g_dir;                 // <папка игры>\scripts\RobberyHouses\
static std::wstring g_iconPath;
static int  g_col = 3, g_row = 5;          // ячейка листа: 3,5 = radar_property_takeover (blip 176), определено по вашему minimap.gfx
static unsigned long long g_expectHash = 0x9e76cd68d092cca3ULL;   // FNV-1a 64 исходного листа из вашего minimap.ytd
static bool g_strictHash = true;           // true — патчить только лист с точно таким содержимым
static bool g_autoDetect = true;          // true — опознавать лист по содержимому (три одинаковых значка справа от ячейки), если хэш не совпал
static bool g_log = true;
static std::vector<uint8_t> g_srcRgba; static UINT g_srcW = 0, g_srcH = 0;   // исходная иконка (для мипов)
static std::vector<uint8_t> g_cell;        // готовая иконка 64x64 RGBA
static volatile bool g_ready = false;

static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    FILE* f = nullptr; _wfopen_s(&f, (g_dir + L"RobberyBlipLoader.log").c_str(), L"a"); if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t); fprintf(f, "[%02d:%02d:%02d] ", t.wHour, t.wMinute, t.wSecond);
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap); fputc('\n', f); fclose(f);
}

static std::wstring GameDir()
{
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); std::wstring s(p);
    size_t k = s.find_last_of(L"\\/"); return k == std::wstring::npos ? L".\\" : s.substr(0, k + 1);
}

static void LoadConfig()
{
    std::wstring ini = g_dir + L"config.ini"; wchar_t buf[MAX_PATH];
    g_col = (int)GetPrivateProfileIntW(L"Icon", L"CellColumn", g_col, ini.c_str());
    g_row = (int)GetPrivateProfileIntW(L"Icon", L"CellRow", g_row, ini.c_str());
    GetPrivateProfileStringW(L"Icon", L"File", L"icons\\robbery_house.png", buf, MAX_PATH, ini.c_str()); g_iconPath = g_dir + buf;
    GetPrivateProfileStringW(L"Icon", L"ExpectedSheetHash", L"", buf, MAX_PATH, ini.c_str());
    if (buf[0]) g_expectHash = _wcstoui64(buf, nullptr, 16);
    g_strictHash = GetPrivateProfileIntW(L"Icon", L"StrictHash", 1, ini.c_str()) != 0;
    g_autoDetect = GetPrivateProfileIntW(L"Icon", L"AutoDetect", 1, ini.c_str()) != 0;
    g_log = GetPrivateProfileIntW(L"General", L"Log", 1, ini.c_str()) != 0;
}

// ---------- чтение PNG через встроенный в Windows WIC ----------
static bool LoadPng(const std::wstring& path, std::vector<uint8_t>& rgba, UINT& w, UINT& h)
{
    IWICImagingFactory* fac = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr; bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac))) &&
        SUCCEEDED(fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(fac->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(cv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 8192 && h <= 8192)
    {
        rgba.resize((size_t)w * h * 4); ok = SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)rgba.size(), rgba.data()));
    }
    if (cv) cv->Release(); if (fr) fr->Release(); if (dec) dec->Release(); if (fac) fac->Release();
    return ok;
}

// ---------- перехват ID3D11Device::CreateTexture2D (индекс 5 в таблице методов) ----------
typedef HRESULT(STDMETHODCALLTYPE* CreateTexture2D_t)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
static CreateTexture2D_t g_origCreate = nullptr;
static std::mutex g_seenMx;
static std::vector<unsigned long long> g_seenHashes;   // каждый уникальный лист пишем в журнал один раз

// Только простые типы: __try нельзя совмещать с объектами, требующими разрушения.
static bool Inspect(const void* p, int col, int row, unsigned long long& h, bool& sig, unsigned long long* cells /*8*/, int& opaque)
{
    const uint8_t* s = (const uint8_t*)p;
#ifdef _MSC_VER
    __try {
#endif
        h = rbl::Fnv1a64(s, (size_t)rbl::kSheetSize * rbl::kSheetSize);
        sig = rbl::LooksLikeBlipSheet(s, col, row);
        for (int i = 0; i < 8; i++) cells[i] = rbl::CellHash(s, i, row);
        opaque = rbl::CellOpaqueBlocks(s, col + 1, row);
        return true;
#ifdef _MSC_VER
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
#endif
}

static HRESULT STDMETHODCALLTYPE HookCreateTexture2D(ID3D11Device* self, const D3D11_TEXTURE2D_DESC* d, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out)
{
    if (g_ready && d && init && init->pSysMem && d->Width == rbl::kSheetSize && d->Height == rbl::kSheetSize && d->ArraySize == 1 &&
        d->MipLevels >= 1 && d->MipLevels <= 16 &&
        (d->Format == DXGI_FORMAT_BC3_UNORM || d->Format == DXGI_FORMAT_BC3_UNORM_SRGB) && init->SysMemPitch == (UINT)rbl::kSheetPitch)
    {
        unsigned long long h = 0, cells[8] = {0}; bool sig = false; int opaque = 0;
        if (Inspect(init->pSysMem, g_col, g_row, h, sig, cells, opaque))
        {
            bool match = (h == g_expectHash), isNew = false;
            { std::lock_guard<std::mutex> lk(g_seenMx);
              if (g_seenHashes.size() < 60 && std::find(g_seenHashes.begin(), g_seenHashes.end(), h) == g_seenHashes.end()) { g_seenHashes.push_back(h); isNew = true; } }
            if (isNew)
            {
                Log("кандидат 1024x1024 BC3: hash=0x%016llx (ожидается 0x%016llx) mip=%u подпись=%d непустых блоков в ячейке %d,%d: %d", h, g_expectHash, (unsigned)d->MipLevels, sig ? 1 : 0, g_col + 1, g_row, opaque);
                Log("   ячейки строки %d, колонки 0..7: %016llx %016llx %016llx %016llx %016llx %016llx %016llx %016llx", g_row, cells[0], cells[1], cells[2], cells[3], cells[4], cells[5], cells[6], cells[7]);
            }
            if (match || !g_strictHash || (g_autoDetect && sig))
            {
                // Лист имеет мипы (у вашей игры 3): значок на карте мелкий и берётся с мипа 1 или 2, поэтому правим все мипы.
                std::vector<D3D11_SUBRESOURCE_DATA> nd(init, init + d->MipLevels);
                std::vector<std::vector<uint8_t>> copies(d->MipLevels);
                int patchedMips = 0;
                for (UINT m = 0; m < d->MipLevels; m++)
                {
                    int sz = rbl::kSheetSize >> m, cell = rbl::kCellSize >> m;
                    if (cell < 4 || !init[m].pSysMem) break;
                    size_t pitch = (size_t)(sz / 4) * 16;
                    if (init[m].SysMemPitch != pitch) break;
                    copies[m].assign((const uint8_t*)init[m].pSysMem, (const uint8_t*)init[m].pSysMem + pitch * (sz / 4));
                    std::vector<uint8_t> icon((size_t)cell * cell * 4, 0);
                    if (m == 0) icon = g_cell; else rbl::ResizeToCell(g_srcRgba.data(), (int)g_srcW, (int)g_srcH, icon.data(), cell);
                    rbl::PatchCellEx(copies[m].data(), sz, cell, g_col, g_row, icon.data());
                    nd[m].pSysMem = copies[m].data(); patchedMips++;
                }
                HRESULT hr = g_origCreate(self, d, nd.data(), out);   // данные копируются драйвером при создании, буферы можно освободить после вызова
                Log("лист блипов подменён (ячейка %d,%d), причина: %s, мипов в листе %u, исправлено %d, hr=0x%08lx", g_col, g_row, match ? "хэш" : (sig ? "подпись" : "StrictHash=0"), (unsigned)d->MipLevels, patchedMips, (unsigned long)hr);
                return hr;
            }
        }
    }
    return g_origCreate(self, d, init, out);
}

static bool InstallHook()
{
    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr; D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev) { Log("D3D11CreateDevice не удалось: 0x%08lx", (unsigned long)hr); return false; }
    void** vt = *(void***)dev; DWORD old = 0;
    if (!VirtualProtect(&vt[5], sizeof(void*), PAGE_READWRITE, &old)) { Log("VirtualProtect не удался"); dev->Release(); ctx->Release(); return false; }
    g_origCreate = (CreateTexture2D_t)vt[5]; vt[5] = (void*)&HookCreateTexture2D;
    VirtualProtect(&vt[5], sizeof(void*), old, &old);
    dev->Release(); ctx->Release();
    Log("перехват CreateTexture2D установлен");
    return true;
}

static DWORD WINAPI InitThread(LPVOID)
{
    g_dir = GameDir() + L"scripts\\RobberyHouses\\";
    LoadConfig();
    Log("запуск, иконка: %ls, ячейка %d,%d", g_iconPath.c_str(), g_col, g_row);
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    std::vector<uint8_t> rgba; UINT w = 0, h = 0;
    if (!LoadPng(g_iconPath, rgba, w, h)) { Log("не удалось прочитать PNG: %ls", g_iconPath.c_str()); if (com) CoUninitialize(); return 0; }
    g_srcRgba = rgba; g_srcW = w; g_srcH = h;
    g_cell.assign((size_t)rbl::kCellSize * rbl::kCellSize * 4, 0);
    rbl::ResizeToCell(rgba.data(), (int)w, (int)h, g_cell.data());
    Log("иконка загружена %ux%u → %dx%d", w, h, rbl::kCellSize, rbl::kCellSize);
    if (com) CoUninitialize();
    g_ready = true;
    InstallHook();
    return 0;
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) { DisableThreadLibraryCalls(mod); HANDLE t = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr); if (t) CloseHandle(t); }
    return TRUE;
}
