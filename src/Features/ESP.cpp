#include "Core/Common.hpp"
#include "Features/ESP.hpp"
#include "UI/Drawing.hpp"
#include "Render/D3DRenderer.hpp"
#include <cmath>
#include <cstdarg>

namespace Feat {
    bool Vis::bOn = false;
    char Vis::Status[128] = "ESP: kapali";
    Vis::PlayerEntry Vis::Players[64] = {};
    int Vis::Count = 0;

    static void EspLog(const char* fmt, ...) {
        char path[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, "svchost_esp.log");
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

    static bool FindViewport(uintptr_t base, float* mtx) {
        static const uintptr_t offs[] = { 0x1F6B320, 0x2081740, 0x2E85E60 };
        for (uintptr_t off : offs) {
            uintptr_t vp = Core::Mem::Rd<uintptr_t>(base + off);
            if (!vp) continue;

            float m[16];
            for (int i = 0; i < 16; i++) {
                m[i] = Core::Mem::Rd<float>(vp + 0x24C + (i * 4));
            }

            bool valid = true;
            for (int i = 0; i < 16; i++) {
                if (!isfinite(m[i]) || fabsf(m[i]) > 10000.0f) {
                    valid = false;
                    break;
                }
            }
            if (valid && m[15] > 0.01f && m[15] < 100.0f) {
                memcpy(mtx, m, sizeof(m));
                return true;
            }
        }
        return false;
    }

    static bool FindReplay(uintptr_t base, uintptr_t& list, int& count) {
        static const uintptr_t replayOffs[] = { 0x1EC2BB8, 0x1FD8568, 0x1EC1880 };
        static const uintptr_t listOffs[]   = { 0x10, 0x100 };
        static const uintptr_t countOffs[]  = { 0x18, 0x108 };

        for (uintptr_t off : replayOffs) {
            uintptr_t rp = Core::Mem::Rd<uintptr_t>(base + off);
            if (!rp) continue;
            uintptr_t pi = Core::Mem::Rd<uintptr_t>(rp + 0x18);
            if (!pi) continue;

            for (int i = 0; i < 2; i++) {
                uintptr_t pl = Core::Mem::Rd<uintptr_t>(pi + listOffs[i]);
                if (!pl) continue;
                int c = Core::Mem::Rd<int>(pi + countOffs[i]);
                if (c > 0 && c <= 512) {
                    list = pl;
                    count = c;
                    return true;
                }
            }
        }
        return false;
    }

    bool Vis::_W2S(V3 p, V2& s, float* m, int sw, int sh) {
        float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        if (w < 0.01f) return false;

        float iw = 1.0f / w;
        float x = (m[0] * p.x + m[4] * p.y + m[8]  * p.z + m[12]) * iw;
        float y = (m[1] * p.x + m[5] * p.y + m[9]  * p.z + m[13]) * iw;

        s.x = (sw / 2.0f) * (1.0f + x);
        s.y = (sh / 2.0f) * (1.0f - y);
        return true;
    }

    static bool _W2SAlt(V3 p, V2& s, float* m, int sw, int sh) {
        float w = m[12] * p.x + m[13] * p.y + m[14] * p.z + m[15];
        if (fabsf(w) < 0.01f) return false;
        float x = (m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3]) / w;
        float y = (m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7]) / w;
        s.x = (sw / 2.0f) * (1.0f + x);
        s.y = (sh / 2.0f) * (1.0f - y);
        return s.x >= -sw && s.x <= sw * 2 && s.y >= -sh && s.y <= sh * 2;
    }

    void Vis::UpdatePlayers() {
        uintptr_t base = Core::Mem::Base();
        float mtx[16] = {};
        if (!FindViewport(base, mtx)) { Count = 0; return; }

        uintptr_t pl = 0;
        int mc = 0;
        if (!FindReplay(base, pl, mc)) { Count = 0; return; }

        uintptr_t myPed = 0;
        uintptr_t world = Core::Mem::Rd<uintptr_t>(base + Cfg::World());
        if (world) myPed = Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed());

        int n = 0;
        int limit = mc > 64 ? 64 : mc;
        for (int i = 0; i < limit; i++) {
            uintptr_t ped = Core::Mem::Rd<uintptr_t>(pl + (i * 0x10));
            if (!ped || ped == myPed) continue;
            if (n >= 64) break;
            Players[n].ped = ped;
            Players[n].pos.x = Core::Mem::Rd<float>(ped + Cfg::Pos());
            Players[n].pos.y = Core::Mem::Rd<float>(ped + Cfg::Pos() + 4);
            Players[n].pos.z = Core::Mem::Rd<float>(ped + Cfg::Pos() + 8);
            Players[n].hp = Core::Mem::Rd<float>(ped + Cfg::Hp());
            n++;
        }
        Count = n;
    }

    void Vis::Draw(HDC hdc, int sw, int sh) {
        static DWORD lastEntry = 0;
        if (GetTickCount() - lastEntry > 3000) {
            EspLog("Draw cagrildi: bOn=%d hdc=%llX sw=%d sh=%d",
                   bOn ? 1 : 0, (unsigned long long)hdc, sw, sh);
            lastEntry = GetTickCount();
        }
        if (!bOn) return;

        uintptr_t base = Core::Mem::Base();

        float mtx[16] = {};
        if (!FindViewport(base, mtx)) {
            EspLog("VIEWPORT bulunamadi");
            snprintf(Status, sizeof(Status), "ESP: VIEWPORT bulunamadi");
            return;
        }

        uintptr_t pl = 0;
        int mc = 0;
        if (!FindReplay(base, pl, mc)) {
            EspLog("REPLAY bulunamadi");
            snprintf(Status, sizeof(Status), "ESP: REPLAY bulunamadi");
            return;
        }

        snprintf(Status, sizeof(Status), "ESP: peds=%d m15=%.2f", mc, mtx[15]);
        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 3000) {
            EspLog("viewport OK m15=%.2f, replay peds=%d", mtx[15], mc);
            lastLog = GetTickCount();
        }

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 255, 0));

        uintptr_t myPed = 0;
        uintptr_t world = Core::Mem::Rd<uintptr_t>(base + Cfg::World());
        if (world) myPed = Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed());

        int limit = mc > 128 ? 128 : mc;
        int drawn = 0;
        for (int i = 0; i < limit; i++) {
            uintptr_t ped = Core::Mem::Rd<uintptr_t>(pl + (i * 0x10));
            if (!ped || ped == myPed) continue;

            V3 pos;
            pos.x = Core::Mem::Rd<float>(ped + Cfg::Pos());
            pos.y = Core::Mem::Rd<float>(ped + Cfg::Pos() + 4);
            pos.z = Core::Mem::Rd<float>(ped + Cfg::Pos() + 8);

            V2 sF, sH;
            V3 hp = { pos.x, pos.y, pos.z + 0.8f };

            bool ok = _W2S(pos, sF, mtx, sw, sh) && _W2S(hp, sH, mtx, sw, sh);
            if (!ok || sF.x < -100 || sF.x > sw + 100 || sF.y < -100 || sF.y > sh + 100) {
                if (_W2SAlt(pos, sF, mtx, sw, sh) && _W2SAlt(hp, sH, mtx, sw, sh)) ok = true;
            }

            if (ok) {
                float h = sF.y - sH.y;
                float w = h * 0.6f;

                UI::Gfx::Rect(hdc, (int)(sH.x - w / 2), (int)sH.y, (int)w, (int)h, RGB(255, 0, 0));

                char buf[16];
                int hpVal = (int)Core::Mem::Rd<float>(ped + Cfg::Hp());
                sprintf_s(buf, "%d", hpVal);
                UI::Gfx::Txt(hdc, (int)(sH.x - 10), (int)(sH.y - 15), buf);
                drawn++;
            }
        }

        static DWORD lastDrawLog = 0;
        if (GetTickCount() - lastDrawLog > 3000) {
            EspLog("cizilen kutu=%d", drawn);
            lastDrawLog = GetTickCount();
        }
    }
}
