#include "Core/Common.hpp"
#include "UI/Menu.hpp"
#include "UI/Drawing.hpp"
#include "Features/LocalPlayer.hpp"
#include "Features/ESP.hpp"
#include "Core/ScreenGuard.hpp"
#include "Gui.h"
#include <cstdio>
#include <cstdarg>

namespace UI {
    bool Wnd::bShow = false;
    HWND Wnd::hW = NULL;

    static char _wcn[12] = {0};

    static void MenuLog(const char* fmt, ...) {
        char path[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, "svchost_menu.log");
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
    static HFONT g_fontTitle = nullptr;
    static HFONT g_fontBtn = nullptr;
    static HFONT g_fontSmall = nullptr;
    static HBRUSH g_background = nullptr;

    static void InitTheme() {
        if (g_fontBtn) return;
        g_fontTitle = CreateFontA(22, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
        g_fontBtn = CreateFontA(15, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
        g_fontSmall = CreateFontA(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
        g_background = CreateSolidBrush(RGB(16, 17, 22));
    }

    static void DrawButton(LPDRAWITEMSTRUCT di, const char* label, bool active) {
        HDC hdc = di->hDC;
        RECT r = di->rcItem;

        COLORREF fill = active ? RGB(0, 110, 190) : RGB(32, 34, 42);
        COLORREF edge = active ? RGB(0, 170, 255) : RGB(58, 62, 74);
        COLORREF text = active ? RGB(255, 255, 255) : RGB(205, 210, 220);

        HBRUSH brush = CreateSolidBrush(fill);
        FillRect(hdc, &r, brush);
        DeleteObject(brush);

        HPEN pen = CreatePen(PS_SOLID, 1, edge);
        HPEN oldPen = (HPEN)SelectObject(hdc, pen);
        Rectangle(hdc, r.left, r.top, r.right, r.bottom);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, text);
        HFONT oldFont = (HFONT)SelectObject(hdc, g_fontBtn);
        DrawTextA(hdc, label, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldFont);
    }

    LRESULT CALLBACK _WP(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_COMMAND) {
            int cmd = LOWORD(wp);
            if (cmd == 1) Feat::LP::bGod = !Feat::LP::bGod;
            if (cmd == 2) Feat::LP::bArm = !Feat::LP::bArm;
            if (cmd == 3) Feat::Vis::bOn = !Feat::Vis::bOn;
            if (cmd == 4) Feat::LP::Teleport();
            if (cmd == 5) Feat::LP::bNoclip = !Feat::LP::bNoclip;
            if (cmd == 6) Feat::LP::bNoRecoil = !Feat::LP::bNoRecoil;
            if (cmd == 7) Feat::LP::bVehicleGod = !Feat::LP::bVehicleGod;
            if (cmd == 8) Feat::LP::bNoWanted = !Feat::LP::bNoWanted;
            if (cmd == 9) Feat::Vis::KillSelected();
            if (cmd == 10) Scr::Open();
            MenuLog("buton cmd=%d ESP=%d NOCLIP=%d", cmd,
                    Feat::Vis::bOn ? 1 : 0, Feat::LP::bNoclip ? 1 : 0);
            InvalidateRect(hwnd, NULL, TRUE);
            return 0;
        }

        if (msg == WM_DRAWITEM) {
            LPDRAWITEMSTRUCT di = (LPDRAWITEMSTRUCT)lp;
            switch ((int)di->CtlID) {
                case 1: DrawButton(di, "GOD MODE", Feat::LP::bGod); break;
                case 2: DrawButton(di, "ARMOR", Feat::LP::bArm); break;
                case 3: DrawButton(di, "ESP", Feat::Vis::bOn); break;
                case 4: DrawButton(di, "TELEPORT", false); break;
                case 5: DrawButton(di, "NOCLIP", Feat::LP::bNoclip); break;
                case 6: DrawButton(di, "NO RECOIL", Feat::LP::bNoRecoil); break;
                case 7: DrawButton(di, "VEHICLE GOD", Feat::LP::bVehicleGod); break;
                case 8: DrawButton(di, "NO WANTED", Feat::LP::bNoWanted); break;
                case 9: DrawButton(di, "KILL PLR", false); break;
                case 10: DrawButton(di, "LUA EXEC", false); break;
                default: break;
            }
            return TRUE;
        }

        if (msg == WM_PAINT) {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            SetBkMode(hdc, TRANSPARENT);

            HFONT old = (HFONT)SelectObject(hdc, g_fontTitle);
            SetTextColor(hdc, RGB(0, 170, 255));
            TextOutA(hdc, 20, 16, "CONTROL PANEL", 13);
            SelectObject(hdc, old);

            HPEN line = CreatePen(PS_SOLID, 2, RGB(0, 170, 255));
            HPEN oldPen = (HPEN)SelectObject(hdc, line);
            MoveToEx(hdc, 20, 50, nullptr);
            LineTo(hdc, 900, 50);
            SelectObject(hdc, oldPen);
            DeleteObject(line);

            SetTextColor(hdc, RGB(200, 210, 225));
            old = (HFONT)SelectObject(hdc, g_fontSmall);
            const char* hint = "INSERT Menu | END Unload | F8 ESP | F9 TP | UP/DWN Select | F10 Kill | WASD+Space/Ctrl Noclip";
            TextOutA(hdc, 20, 58, hint, (int)strlen(hint));

            char buf[64];
            sprintf_s(buf, "GOD    [%s]", Feat::LP::bGod ? "ON" : "OFF");
            TextOutA(hdc, 20, 420, buf, (int)strlen(buf));
            sprintf_s(buf, "ARMOR  [%s]", Feat::LP::bArm ? "ON" : "OFF");
            TextOutA(hdc, 220, 420, buf, (int)strlen(buf));
            sprintf_s(buf, "ESP    [%s]", Feat::Vis::bOn ? "ON" : "OFF");
            TextOutA(hdc, 20, 440, buf, (int)strlen(buf));
            sprintf_s(buf, "NOCLIP [%s]", Feat::LP::bNoclip ? "ON" : "OFF");
            TextOutA(hdc, 220, 440, buf, (int)strlen(buf));

            SetTextColor(hdc, RGB(255, 255, 255));
            TextOutA(hdc, 20, 468, Feat::Vis::Status, (int)strlen(Feat::Vis::Status));
            TextOutA(hdc, 20, 488, Feat::LP::Status, (int)strlen(Feat::LP::Status));
            SetTextColor(hdc, RGB(255, 170, 90));
            TextOutA(hdc, 20, 508, Feat::Vis::KillStatus, (int)strlen(Feat::Vis::KillStatus));

            Feat::Vis::UpdatePlayers();
            SetTextColor(hdc, RGB(0, 170, 255));
            char listHeader[64];
            sprintf_s(listHeader, "PLAYER LIST (%d)", Feat::Vis::Count);
            TextOutA(hdc, 380, 16, listHeader, (int)strlen(listHeader));
            SetTextColor(hdc, RGB(210, 220, 235));
            char row[128];
            int rows = Feat::Vis::Count > 20 ? 20 : Feat::Vis::Count;
            for (int i = 0; i < rows; i++) {
                auto& p = Feat::Vis::Players[i];
                char mark = (i == Feat::Vis::Selected) ? '>' : ' ';
                sprintf_s(row, "%c%02d  %-20.20s  HP:%3.0f  %5.0f %5.0f %5.0f",
                          mark, i + 1, p.name, p.hp, p.pos.x, p.pos.y, p.pos.z);
                TextOutA(hdc, 380, 44 + i * 20, row, (int)strlen(row));
            }
            SelectObject(hdc, old);

            EndPaint(hwnd, &ps);
            return 0;
        }

        if (msg == WM_CLOSE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }

        return DefWindowProcA(hwnd, msg, wp, lp);
    }

    void Wnd::Init() {
        InitTheme();

        WNDCLASSA wc = { 0 };
        wc.lpfnWndProc = (WNDPROC)_WP;
        wc.hbrBackground = g_background;

        bool registered = false;
        for (int attempt = 0; attempt < 8; attempt++) {
            Stealth::GenClassName(_wcn, sizeof(_wcn));
            wc.lpszClassName = _wcn;
            if (RegisterClassA(&wc)) {
                registered = true;
                break;
            }
        }
        if (!registered) {
            MenuLog("Init: class register FAILED");
            return;
        }

        char title[12];
        Stealth::GenClassName(title, sizeof(title));

        // WS_EX_NOACTIVATE: menu acilirken oyunun odagini calmasin
        // (exclusive fullscreen'de oyunun kuculmesini/duraklamasini onler)
        hW = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             _wcn, title,
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                              100, 100, 920, 560, NULL, NULL, NULL, NULL);
        if (!hW) {
            MenuLog("Init: CreateWindowEx FAILED class=%s", _wcn);
            return;
        }
        MenuLog("Init: build=%s class=%s hW=%llX",
                __DATE__ " " __TIME__, _wcn, (unsigned long long)hW);

        const char* labels[10] = {
            "GOD MODE", "ARMOR", "ESP", "TELEPORT", "NOCLIP",
            "NO RECOIL", "VEHICLE GOD", "NO WANTED", "KILL PLR", "LUA EXEC"
        };
        for (int i = 0; i < 10; i++) {
            int bx = 20, by = 74 + i * 44, bw = 340;
            if (i == 8) { bx = 380; by = 470; bw = 180; }
            if (i == 9) { bx = 580; by = 470; bw = 110; }
            HWND btn = CreateWindowA("BUTTON", labels[i],
                                     WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                     bx, by, bw, 36,
                                     hW, (HMENU)(intptr_t)(i + 1), NULL, NULL);
            if (btn) SendMessageA(btn, WM_SETFONT, (WPARAM)g_fontBtn, TRUE);
        }

        ShowWindow(hW, SW_HIDE);
    }

    void Wnd::Toggle() {
        bShow = !bShow;
        if (!hW) return;
        if (bShow) {
            // SWP_NOACTIVATE: gosterirken foreground/odak degismesin
            SetWindowPos(hW, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(hW, NULL, TRUE);
        } else {
            ShowWindow(hW, SW_HIDE);
        }
    }
}
