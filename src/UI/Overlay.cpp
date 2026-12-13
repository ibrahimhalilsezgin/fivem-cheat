#include "Overlay.hpp"
#include "../Features/ESP.hpp"
#include "../Core/Stealth.hpp"
#include "../Core/Crypto.hpp"
#include "../Core/ScreenGuard.hpp"
#include "../Render/D3DRenderer.hpp"
#include <cstdio>
#include <cstdarg>

namespace UI {
    static void OvlLog(const char* fmt, ...) {
        char path[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, "svchost_overlay.log");
        FILE* f = nullptr;
        if (fopen_s(&f, path, "a") != 0 || !f) return;
        SYSTEMTIME st = {};
        GetSystemTime(&st);
        fprintf(f, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fprintf(f, "\n");
        fclose(f);
    }
    HWND Ovl::hO = NULL;
    int Ovl::sW = 1920;
    int Ovl::sH = 1080;
    bool Ovl::bUseInternal = false; // GDI overlay (D3D internal pipeline eksik)

    // Overlay'e ozel WndProc: her zaman siyaha boyar.
    // Colorkey (RGB 0,0,0) sayesinde pencere tamamen seffaf kalir;
    // ESP kapaliyken repaint yapilmasa bile ekran kararmaz.
    static LRESULT CALLBACK _OP(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_ERASEBKGND) {
            HDC hdc = (HDC)wp;
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
            return 1;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcA(hwnd, msg, wp, lp);
    }

    // --------------------------------------------------------
    //  INTERNAL RENDERING PATH (D3D11 VMT Hook)
    //  Harici pencere oluşturmaz, doğrudan oyunun
    //  render pipeline'ında çizer.
    //  FiveM overlay window tespitini tamamen aşar.
    // --------------------------------------------------------

    void Ovl::Init() {
        // Screenshot korumasını başlat
        ScreenGuard::Initialize();

        if (bUseInternal && Render::g_vtable) {
            Render::g_drawCb = &Render::OnFrame;
            return;
        }
        bUseInternal = false;

        // --------------------------------------------------------
        //  FALLBACK: External overlay (sadece D3D bulunamazsa)
        //  Ama screenshot koruması + display affinity ile
        // --------------------------------------------------------

        static char _ocn[12] = {0};

        WNDCLASSA wc = { 0 };
        wc.lpfnWndProc = _OP;
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);

        bool registered = false;
        for (int attempt = 0; attempt < 8; attempt++) {
            Stealth::GenClassName(_ocn, sizeof(_ocn));
            wc.lpszClassName = _ocn;
            if (RegisterClassA(&wc)) {
                registered = true;
                break;
            }
        }
        if (!registered) {
            OvlLog("Init: class register FAILED");
            return;
        }

        hO = CreateWindowExA(
            WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            _ocn, "", WS_POPUP,
            0, 0, sW, sH, NULL, NULL, NULL, NULL
        );
        if (!hO) {
            OvlLog("Init: CreateWindowEx FAILED class=%s", _ocn);
            return;
        }

        OvlLog("Init: build=%s class=%s internal=%d hO=%llX %dx%d",
               __DATE__ " " __TIME__, _ocn, bUseInternal ? 1 : 0,
               (unsigned long long)hO, sW, sH);
        Stealth::g_api.Init();
        if (Stealth::g_api.pSetLayered) {
            Stealth::g_api.pSetLayered(hO, RGB(0, 0, 0), 0, LWA_COLORKEY);
        } else {
            SetLayeredWindowAttributes(hO, RGB(0, 0, 0), 0, LWA_COLORKEY);
        }

        ShowWindow(hO, SW_SHOW);
    }

    void Ovl::Sync() {
        if (bUseInternal) return; // Internal modda sync gerekmez

        XC("grcWindow", gwc);

        Stealth::g_api.Init();
        HWND gw = nullptr;
        if (Stealth::g_api.pFindWindowA) {
            gw = Stealth::g_api.pFindWindowA(gwc, NULL);
        } else {
            gw = FindWindowA(gwc, NULL);
        }

        if (gw) {
            RECT r;
            GetWindowRect(gw, &r);
            SetWindowPos(hO, HWND_TOPMOST, r.left, r.top, 
                        r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
            sW = r.right - r.left;
            sH = r.bottom - r.top;
        }
    }

    void Ovl::Paint() {
        static DWORD lastLog = 0;
        static HDC s_memDC = NULL;
        static HBITMAP s_bitmap = NULL;
        static HGDIOBJ s_oldBitmap = NULL;
        static int s_bw = 0, s_bh = 0;
        static bool s_dirty = false;

        if (GetTickCount() - lastLog > 3000) {
            OvlLog("Paint: internal=%d hO=%llX canDraw=%d vis=%d %dx%d",
                   bUseInternal ? 1 : 0, (unsigned long long)hO,
                   ScreenGuard::CanDraw() ? 1 : 0,
                   Feat::Vis::bOn ? 1 : 0, sW, sH);
            lastLog = GetTickCount();
        }
        if (bUseInternal) return; // D3D Present hook handle eder

        // Screenshot sırasında çizme
        if (!ScreenGuard::CanDraw()) return;

        if (!hO) return;

        // ESP kapali ve onceki kare temizlendiyse bos yere ekrani yenileme
        if (!Feat::Vis::bOn && !s_dirty) return;

        HDC hdc = GetDC(hO);
        if (!hdc) return;

        // MemDC / bitmap boyut degisene kadar yeniden kullan
        if (!s_memDC || s_bw != sW || s_bh != sH) {
            if (s_memDC) {
                SelectObject(s_memDC, s_oldBitmap);
                if (s_bitmap) DeleteObject(s_bitmap);
                DeleteDC(s_memDC);
            }
            s_memDC = CreateCompatibleDC(hdc);
            s_bitmap = CreateCompatibleBitmap(hdc, sW, sH);
            s_oldBitmap = SelectObject(s_memDC, s_bitmap);
            s_bw = sW;
            s_bh = sH;
        }

        RECT rc = { 0, 0, sW, sH };
        FillRect(s_memDC, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));

        if (Feat::Vis::bOn) {
            Feat::Vis::Draw(s_memDC, sW, sH);
        }

        BitBlt(hdc, 0, 0, sW, sH, s_memDC, 0, 0, SRCCOPY);

        ReleaseDC(hO, hdc);

        // ESP acikken ekranda kutu var; kapaliyken temizleme yapildi
        s_dirty = Feat::Vis::bOn;
    }

    // Screenshot koruması: overlay'i gizle
    void Ovl::Hide() {
        if (bUseInternal) {
            // D3D modunda: ScreenGuard::CanDraw() false döner
            // Present hook çizim yapmaz
            return;
        }
        if (hO) ShowWindow(hO, SW_HIDE);
    }

    // Screenshot sonrası: overlay'i göster
    void Ovl::Show() {
        if (bUseInternal) return;
        if (hO) ShowWindow(hO, SW_SHOW);
    }
}
