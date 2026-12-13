#include "Gui.h"
#include <Windows.h>
#include <string>
#include <vector>
#include <cstring>
#include <cstdio>
#include "Lua.h"
#include "Core/Stealth.hpp"

namespace Scr {
    static HWND _hW = nullptr;
    static HWND _hE = nullptr;
    static HWND _hO = nullptr;
    static HANDLE _hT = nullptr;
    static HFONT _font = nullptr;
    static char _gcn[12] = {0};
    static ULONGLONG _t0 = 0;

    static bool Finished(const char* s) {
        return !strncmp(s, "Executed", 8) ||
               !strncmp(s, "Run failed", 10) ||
               !strncmp(s, "Run crashed", 11);
    }

    static void RunInput() {
        int len = GetWindowTextLengthA(_hE);
        std::string s;
        if (len > 0) {
            std::vector<char> buf(len + 1);
            GetWindowTextA(_hE, buf.data(), len + 1);
            s.assign(buf.data(), len);
            SecureZeroMemory(buf.data(), buf.size());
        }
        if (s.empty()) {
            SetWindowTextA(_hO, "[!] Bos script");
            return;
        }
        if (!Lua::QueueExecute(s.c_str())) {
            SetWindowTextA(_hO, Lua::StatusText());
            return;
        }
        _t0 = GetTickCount64();
        SetWindowTextA(_hO, "[*] Calistiriliyor...");
        SetTimer(_hW, 1, 150, nullptr);
    }

    LRESULT CALLBACK _GP(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_COMMAND:
                if (LOWORD(wParam) == 1 && HIWORD(wParam) == BN_CLICKED) {
                    RunInput();
                }
                return 0;
            case WM_TIMER:
                if (wParam == 1) {
                    const char* st = Lua::StatusText();
                    if (Finished(st)) {
                        KillTimer(hwnd, 1);
                        SetWindowTextA(_hO, st);
                    } else if (GetTickCount64() - _t0 > 10000) {
                        KillTimer(hwnd, 1);
                        Lua::Cancel();
                        char out[256];
                        snprintf(out, sizeof(out),
                            "[!] Zaman asimi (%s)\n"
                            "Oyun bir Lua API cagrisi yapmadan once calistirilamaz.\n"
                            "Kuyruk iptal edildi; oyuna girip tekrar CALISTIR.", st);
                        SetWindowTextA(_hO, out);
                    }
                }
                return 0;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                KillTimer(hwnd, 1);
                _hW = nullptr;
                PostQuitMessage(0);
                return 0;
            default:
                return DefWindowProcA(hwnd, msg, wParam, lParam);
        }
    }

    static DWORD WINAPI _GT(LPVOID) {
        Stealth::SpoofThread();

        HINSTANCE hI = GetModuleHandleA(nullptr);
        Stealth::GenClassName(_gcn, sizeof(_gcn));

        WNDCLASSA wc = { 0 };
        wc.lpfnWndProc = _GP;
        wc.hInstance = hI;
        wc.lpszClassName = _gcn;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        if (!RegisterClassA(&wc)) return 0;

        char wt[12];
        Stealth::GenClassName(wt, sizeof(wt));

        _hW = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, _gcn, wt,
                              WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
                              CW_USEDEFAULT, CW_USEDEFAULT, 700, 700,
                              nullptr, nullptr, hI, nullptr);
        if (!_hW) return 0;

        _font = CreateFontA(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH, "Consolas");

        _hE = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_HSCROLL |
                              ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN,
                              12, 12, 660, 360, _hW, nullptr, hI, nullptr);

        HWND run = CreateWindowExA(0, "BUTTON", "CALISTIR",
                                   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   12, 384, 150, 34, _hW, (HMENU)1, hI, nullptr);

        _hO = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "",
                              WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY,
                              12, 430, 660, 220, _hW, nullptr, hI, nullptr);

        if (_font) {
            if (run) SendMessageA(run, WM_SETFONT, (WPARAM)_font, TRUE);
            if (_hE) SendMessageA(_hE, WM_SETFONT, (WPARAM)_font, TRUE);
            if (_hO) SendMessageA(_hO, WM_SETFONT, (WPARAM)_font, TRUE);
        }

        ShowWindow(_hW, SW_SHOW);
        SetForegroundWindow(_hW);
        UpdateWindow(_hW);

        MSG msg;
        while (GetMessage(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        if (_font) { DeleteObject(_font); _font = nullptr; }
        UnregisterClassA(_gcn, hI);
        _hW = nullptr;
        _hE = nullptr;
        _hO = nullptr;
        if (_hT) { CloseHandle(_hT); _hT = nullptr; }
        return 0;
    }

    void Open() {
        if (_hW) {
            ShowWindow(_hW, SW_SHOW);
            SetForegroundWindow(_hW);
            return;
        }
        if (_hT) { CloseHandle(_hT); _hT = nullptr; }
        _hT = CreateThread(nullptr, 0, _GT, nullptr, 0, nullptr);
    }

    void Close() {
        if (_hW) SendMessageA(_hW, WM_CLOSE, 0, 0);
    }
}
