#include "Core/Common.hpp"
#include "Features/ESP.hpp"
#include "UI/Drawing.hpp"
#include <cmath>
#include <cstdarg>
#include <cstring>

namespace Feat {
    bool Vis::bOn = false;
    char Vis::Status[128] = "ESP: kapali";
    char Vis::KillStatus[64] = "KILL: hazir (F10)";
    int Vis::Selected = 0;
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

    static HFONT EspFont() {
        static HFONT f = nullptr;
        if (!f) f = CreateFontA(13, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                CLEARTYPE_QUALITY, DEFAULT_PITCH, "Segoe UI");
        return f;
    }

    // ============================================================
    //  Matrix state
    //  0x24C standart GTA V view matrix offsetidir.
    //  Bulunamazsa viewport struct'i taranip dogru matris aranir.
    // ============================================================
    static float     g_mtx[16] = {};
    static uintptr_t g_mtxOff = 0x24C;
    static int       g_mtxMode = 0;      // 0 = satir (klasik), 1 = transpoze
    static bool      g_mtxOk = false;
    static int       g_mtxMiss = 0;

    static bool      g_scanning = false;
    static uintptr_t g_scanOff = 0;
    static int       g_scanMode = 0;
    static float     g_scanBest = 0.0f;
    static uintptr_t g_scanBestOff = 0;
    static int       g_scanBestMode = 0;

    static V3        g_myPos = {};
    static bool      g_myPosOk = false;

    static constexpr float PED_HEAD = 1.85f;

    // ------------------------------------------------------------
    //  W2S
    //  mode 0: w = m[3]x+m[7]y+m[11]z+m[15]  (GTA V standart)
    //  mode 1: transpoze matris
    // ------------------------------------------------------------
    static bool W2S_M(const float* m, int mode, V3 p, int sw, int sh, V2& s, float& wOut) {
        float w, x, y;
        if (mode == 0) {
            w = m[3]*p.x + m[7]*p.y + m[11]*p.z + m[15];
            x = m[0]*p.x + m[4]*p.y + m[8] *p.z + m[12];
            y = m[1]*p.x + m[5]*p.y + m[9] *p.z + m[13];
        } else {
            w = m[12]*p.x + m[13]*p.y + m[14]*p.z + m[15];
            x = m[0] *p.x + m[1] *p.y + m[2] *p.z + m[3];
            y = m[4] *p.x + m[5] *p.y + m[6] *p.z + m[7];
        }
        wOut = w;
        if (!isfinite(w) || w <= 0.05f) return false;
        float rx = x / w;
        float ry = y / w;
        if (!isfinite(rx) || !isfinite(ry)) return false;
        s.x = (sw * 0.5f) * (1.0f + rx);
        s.y = (sh * 0.5f) * (1.0f - ry);
        return isfinite(s.x) && isfinite(s.y);
    }

    static bool W2S(V3 p, int sw, int sh, V2& s) {
        if (!g_mtxOk) return false;
        float w;
        return W2S_M(g_mtx, g_mtxMode, p, sw, sh, s, w);
    }

    static bool ReadMtx(uintptr_t vp, uintptr_t off, float* out) {
        uintptr_t a = vp + off;
        bool nz = false;
        for (int i = 0; i < 16; i++) {
            float v = Core::Mem::Rd<float>(a + (uintptr_t)i * 4);
            if (!isfinite(v) || fabsf(v) > 1e7f) return false;
            if (fabsf(v) > 1e-5f) nz = true;
            out[i] = v;
        }
        return nz;
    }

    // Oyuncu konumlarina gore matris dogrulama (0..1 skor)
    static float ScoreMtx(const float* m, int mode, int sw, int sh) {
        if (Vis::Count <= 0 || !g_myPosOk) return 0.0f;

        int tested = 0, good = 0;
        int step = Vis::Count > 16 ? (Vis::Count / 16) : 1;
        if (step < 1) step = 1;

        for (int i = 0; i < Vis::Count && tested < 16; i += step) {
            const Vis::PlayerEntry& p = Vis::Players[i];
            if (!isfinite(p.pos.x) || !isfinite(p.pos.y) || !isfinite(p.pos.z)) {
                tested++;
                continue;
            }
            float dx = p.pos.x - g_myPos.x;
            float dy = p.pos.y - g_myPos.y;
            float dz = p.pos.z - g_myPos.z;
            float dist = sqrtf(dx*dx + dy*dy + dz*dz);
            if (dist < 0.5f || dist > 300.0f) {
                tested++;
                continue;
            }

            V2 f, hd;
            float wf = 0, wh = 0;
            if (!W2S_M(m, mode, p.pos, sw, sh, f, wf) ||
                !W2S_M(m, mode, V3{ p.pos.x, p.pos.y, p.pos.z + PED_HEAD }, sw, sh, hd, wh)) {
                tested++;
                continue;
            }
            tested++;

            float bh = f.y - hd.y;
            if (bh < 3.0f || bh > sh * 1.5f) continue;
            if (f.x  < -sw * 0.5f || f.x  > sw * 1.5f) continue;
            if (f.y  < -sh * 0.5f || f.y  > sh * 1.5f) continue;
            if (hd.x < -sw * 0.5f || hd.x > sw * 1.5f) continue;
            if (hd.y < -sh * 0.5f || hd.y > sh * 1.5f) continue;
            if (fabsf(f.x - hd.x) > bh + 24.0f) continue;
            good++;
        }

        if (tested < 2) return 0.0f;
        return (float)good / (float)tested;
    }

    static void LogLockOnce(uintptr_t off, int mode, float score) {
        static uintptr_t lastOff = (uintptr_t)-1;
        static int lastMode = -1;
        if (off == lastOff && mode == lastMode) return;
        lastOff = off;
        lastMode = mode;
        EspLog("MATRIX LOCK off=%llX mod=%d skor=%.2f",
               (unsigned long long)off, mode, score);
    }

    // Mevcut matrisi dogrula; bozuksa bilinen + taranan offsetlerden bul
    static void EnsureMatrix(uintptr_t vp, int sw, int sh) {
        if (vp < 0x10000) { g_mtxOk = false; return; }

        float mCur[16] = {};
        bool rdCur = ReadMtx(vp, g_mtxOff, mCur);
        float sCur = rdCur ? ScoreMtx(mCur, g_mtxMode, sw, sh) : 0.0f;

        // Standart offset (0x24C) - iki modu da dene, iyisini sec
        float mStd[16] = {};
        bool rdStd = ReadMtx(vp, 0x24C, mStd);
        float sStd0 = 0.0f, sStd1 = 0.0f;
        if (rdStd) {
            sStd0 = ScoreMtx(mStd, 0, sw, sh);
            sStd1 = ScoreMtx(mStd, 1, sw, sh);
        }

        // 1) Standart offset dogrulanirsa dogrudan kullan
        if (rdStd && (sStd0 >= 0.15f || sStd1 >= 0.15f)) {
            g_mtxOff = 0x24C;
            g_mtxMode = (sStd1 > sStd0) ? 1 : 0;
            memcpy(g_mtx, mStd, sizeof(g_mtx));
            g_mtxOk = true;
            g_mtxMiss = 0;
            g_scanning = false;
            LogLockOnce(g_mtxOff, g_mtxMode, (sStd1 > sStd0) ? sStd1 : sStd0);
            return;
        }

        // 2) Mevcut matrix hala makul
        if (rdCur && sCur >= 0.12f) {
            memcpy(g_mtx, mCur, sizeof(g_mtx));
            g_mtxOk = true;
            g_mtxMiss = 0;
            return;
        }

        // Fallback: en iyi okunabilen adayi kullan
        int   stdMode = (sStd1 > sStd0) ? 1 : 0;
        float stdBest = (sStd1 > sStd0) ? sStd1 : sStd0;

        if (rdStd && (!rdCur || stdBest >= sCur)) {
            g_mtxOff = 0x24C;
            g_mtxMode = stdMode;
            memcpy(g_mtx, mStd, sizeof(g_mtx));
            g_mtxOk = true;
        } else if (rdCur) {
            memcpy(g_mtx, mCur, sizeof(g_mtx));
            g_mtxOk = true;
        } else {
            g_mtxOk = false;
        }

        g_mtxMiss++;

        static DWORD lastBadLog = 0;
        if (GetTickCount() - lastBadLog > 5000) {
            EspLog("MATRIX zayif: off=%llX mod=%d skor=%.2f rd=%d",
                   (unsigned long long)g_mtxOff, g_mtxMode, sCur, rdCur ? 1 : 0);
            lastBadLog = GetTickCount();
        }

        // 3) Arka plan taramasi: viewport + 0..0x800, her 4 byte, iki mod
        if (!g_scanning) {
            g_scanning = true;
            g_scanOff = 0;
            g_scanMode = 0;
            g_scanBest = 0.0f;
            g_scanBestOff = 0;
            g_scanBestMode = 0;
        }

        int budget = 12;
        while (budget-- > 0 && g_scanning) {
            if (g_scanOff > 0x800) {
                g_scanning = false;
                if (g_scanBest >= 0.25f) {
                    g_mtxOff = g_scanBestOff;
                    g_mtxMode = g_scanBestMode;
                    if (ReadMtx(vp, g_mtxOff, g_mtx)) {
                        g_mtxOk = true;
                        g_mtxMiss = 0;
                        LogLockOnce(g_mtxOff, g_mtxMode, g_scanBest);
                    }
                }
                break;
            }

            float m[16];
            float s = -1.0f;
            if (ReadMtx(vp, g_scanOff, m)) s = ScoreMtx(m, g_scanMode, sw, sh);

            if (s > g_scanBest) {
                g_scanBest = s;
                g_scanBestOff = g_scanOff;
                g_scanBestMode = g_scanMode;
                if (s >= 0.5f) {
                    g_mtxOff = g_scanOff;
                    g_mtxMode = g_scanMode;
                    memcpy(g_mtx, m, sizeof(g_mtx));
                    g_mtxOk = true;
                    g_scanning = false;
                    g_mtxMiss = 0;
                    LogLockOnce(g_mtxOff, g_mtxMode, s);
                    return;
                }
            }

            g_scanMode++;
            if (g_scanMode >= 2) {
                g_scanMode = 0;
                g_scanOff += 4;
            }
        }

        // Uzun sure hic skor yoksa bilinen offsete don
        if (g_mtxMiss > 300) {
            g_mtxOff = 0x24C;
            g_mtxMode = 0;
            g_mtxMiss = 0;
        }
    }

    // ============================================================
    //  Replay Interface - ped listesi
    // ============================================================
    static bool FindReplay(uintptr_t base, uintptr_t& list, int& count) {
        uintptr_t offs[10] = {};
        int n = 0;

        // Once runtime'da cozulen offset
        uintptr_t cfgOff = Cfg::ReplayIf();
        if (cfgOff) offs[n++] = cfgOff;

        static const uintptr_t known[] = {
            0x1EC2BB8, 0x1FD8568, 0x1EC1880, 0x1FB0418, 0x1F9A9D8,
            0x1F85458, 0x1FBD4F0, 0x1F58B58, 0x1F42068, 0x1F5B820
        };
        for (uintptr_t k : known) {
            bool dup = false;
            for (int i = 0; i < n; i++) if (offs[i] == k) { dup = true; break; }
            if (!dup && n < 10) offs[n++] = k;
        }

        // List layout: yeni (0x10/0x18) ve eski (0x100/0x108)
        static const uintptr_t listOffs[]  = { 0x10, 0x100 };
        static const uintptr_t countOffs[] = { 0x18, 0x108 };

        for (int i = 0; i < n; i++) {
            uintptr_t rp = Core::Mem::Rd<uintptr_t>(base + offs[i]);
            if (rp < 0x10000 || rp > 0x7FFFFFFEFFFF) continue;
            uintptr_t pi = Core::Mem::Rd<uintptr_t>(rp + 0x18);
            if (pi < 0x10000 || pi > 0x7FFFFFFEFFFF) continue;

            for (int l = 0; l < 2; l++) {
                uintptr_t pl = Core::Mem::Rd<uintptr_t>(pi + listOffs[l]);
                if (pl < 0x10000 || pl > 0x7FFFFFFEFFFF) continue;
                int c = Core::Mem::Rd<int>(pi + countOffs[l]);
                if (c > 0 && c <= 512) { list = pl; count = c; return true; }
            }
        }
        return false;
    }

    // ============================================================
    //  Isim okuma
    // ============================================================
    static bool ReadAscii(uintptr_t a, char* out, size_t cap) {
        char buf[64] = {};
        for (int i = 0; i < 63; i++) {
            uint8_t c = Core::Mem::Rd<uint8_t>(a + (uintptr_t)i);
            if (!c) break;
            if (c < 0x20 || c > 0x7E) return false;
            buf[i] = (char)c;
        }
        size_t n = strlen(buf);
        if (n < 2) return false;
        bool alnum = false;
        for (size_t i = 0; i < n; i++) {
            char c = buf[i];
            if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) alnum = true;
        }
        if (!alnum) return false;
        strcpy_s(out, cap, buf);
        return true;
    }

    static bool ReadWide(uintptr_t a, char* out, size_t cap) {
        char buf[64] = {};
        for (int i = 0; i < 63; i++) {
            uint16_t c = Core::Mem::Rd<uint16_t>(a + (uintptr_t)i * 2);
            if (!c) break;
            if (c < 0x20 || c > 0x7E) return false;
            buf[i] = (char)c;
        }
        size_t n = strlen(buf);
        if (n < 2) return false;
        strcpy_s(out, cap, buf);
        return true;
    }

    static bool ReadStdString(uintptr_t a, char* out, size_t cap) {
        uintptr_t p = Core::Mem::Rd<uintptr_t>(a);
        uint64_t len = Core::Mem::Rd<uint64_t>(a + 8);
        if (p < 0x10000 || p > 0x7FFFFFFEFFFF || len < 2 || len > 63) return false;
        char buf[64] = {};
        for (uint64_t i = 0; i < len && i < 63; i++) {
            uint8_t c = Core::Mem::Rd<uint8_t>(p + i);
            if (!c || c < 0x20 || c > 0x7E) return false;
            buf[i] = (char)c;
        }
        if (strlen(buf) < 2) return false;
        strcpy_s(out, cap, buf);
        return true;
    }

    static int GetNetId(uintptr_t ped, uintptr_t pi) {
        int id = Core::Mem::Rd<int>(ped + 0xE8);
        if (id > 0 && id < 65535) return id;
        id = Core::Mem::Rd<int>(pi + 0x88);
        if (id > 0 && id < 65535) return id;
        return 0;
    }

    struct NameEntry { int id; char name[32]; };
    static NameEntry g_names[64] = {};
    static int g_nameCount = 0;
    static DWORD g_nameScanAt = 0;

    static void ScanNameList() {
        DWORD now = GetTickCount();
        DWORD interval = g_nameCount > 0 ? 30000 : 2000;
        if (now - g_nameScanAt < interval) return;
        g_nameScanAt = now;
        g_nameCount = 0;

        HMODULE h = GetModuleHandleA("citizen-playernames-five.dll");
        if (!h) return;
        uintptr_t cb = (uintptr_t)h;

        __try {
            auto* dos = (IMAGE_DOS_HEADER*)cb;
            auto* nt = (IMAGE_NT_HEADERS*)(cb + dos->e_lfanew);
            uintptr_t end = cb + nt->OptionalHeader.SizeOfImage;
            uintptr_t match = 0;
            for (uintptr_t p = cb; p + 10 < end; p++) {
                const uint8_t* b = (const uint8_t*)p;
                if (b[0]==0x48 && b[1]==0x23 && b[2]==0xCA && b[3]==0x48 && b[4]==0x8B && b[5]==0x15) {
                    match = p; break;
                }
            }
            if (!match) return;

            int32_t disp = *(const int32_t*)(match + 6);
            uintptr_t storage = match + 10 + disp;
            uintptr_t sentinel = Core::Mem::Rd<uintptr_t>(storage);
            uint32_t count = Core::Mem::Rd<uint32_t>(storage + 8);
            if (sentinel < 0x10000 || count == 0 || count > 512) return;

            uintptr_t node = Core::Mem::Rd<uintptr_t>(sentinel + 8);
            int n = 0;
            for (uint32_t i = 0; i < count && n < 64 && node >= 0x10000; i++) {
                int id = Core::Mem::Rd<int>(node + 0x10);
                if (id > 0 && id < 65535 && ReadStdString(node + 0x18, g_names[n].name, sizeof(g_names[n].name))) {
                    g_names[n].id = id;
                    n++;
                }
                uintptr_t next = Core::Mem::Rd<uintptr_t>(node + 8);
                if (next == node || next < 0x10000) break;
                node = next;
            }
            g_nameCount = n;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_nameCount = 0;
        }
    }

    static bool NameFromList(int id, char* out, size_t cap) {
        if (!id) return false;
        ScanNameList();
        for (int i = 0; i < g_nameCount; i++) {
            if (g_names[i].id == id) { strcpy_s(out, cap, g_names[i].name); return true; }
        }
        return false;
    }

    static bool GetName(uintptr_t ped, char* out, size_t cap) {
        uintptr_t pi = Core::Mem::Rd<uintptr_t>(ped + Cfg::PlayerInfo());
        if (pi < 0x10000 || pi > 0x7FFFFFFEFFFF) return false;

        struct Cand { uintptr_t off; int kind; };
        static const Cand cands[] = {
            { 0x100, 2 }, { 0x100, 0 }, { 0xD0, 1 }, { 0x84, 0 }
        };
        for (const Cand& c : cands) {
            bool ok = false;
            switch (c.kind) {
                case 0: ok = ReadAscii(pi + c.off, out, cap); break;
                case 1: ok = ReadWide(pi + c.off, out, cap); break;
                case 2: ok = ReadStdString(pi + c.off, out, cap); break;
            }
            if (ok) return true;
        }

        return NameFromList(GetNetId(ped, pi), out, cap);
    }

    // ============================================================
    //  Oyuncu listesi
    //  pass 0: gercek oyuncular, pass 1: NPC'ler
    // ============================================================
    void Vis::UpdatePlayers() {
        uintptr_t base = Core::Mem::Base();
        uintptr_t pl = 0;
        int mc = 0;
        if (!FindReplay(base, pl, mc)) { Count = 0; return; }

        uintptr_t world = Core::Mem::Rd<uintptr_t>(base + Cfg::World());
        uintptr_t myPed = 0;
        if (world) myPed = Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed());

        int n = 0;
        for (int pass = 0; pass < 2 && n < 64; pass++) {
            for (int i = 0; i < mc && n < 64; i++) {
                uintptr_t ped = Core::Mem::Rd<uintptr_t>(pl + (uintptr_t)i * 0x10);
                if (!ped || ped == myPed) continue;

                uintptr_t info = Core::Mem::Rd<uintptr_t>(ped + Cfg::PlayerInfo());
                bool isPlayer = info >= 0x10000 && info <= 0x7FFFFFFEFFFF;
                if ((pass == 0) != isPlayer) continue;

                float hp = Core::Mem::Rd<float>(ped + Cfg::Hp());
                if (!isfinite(hp) || hp <= 0.0f || hp > 1000.0f) continue;

                float px = Core::Mem::Rd<float>(ped + Cfg::Pos());
                float py = Core::Mem::Rd<float>(ped + Cfg::Pos() + 4);
                float pz = Core::Mem::Rd<float>(ped + Cfg::Pos() + 8);
                if (!isfinite(px) || !isfinite(py) || !isfinite(pz)) continue;
                if (fabsf(px) > 20000.0f || fabsf(py) > 20000.0f || fabsf(pz) > 20000.0f) continue;

                Players[n].ped = ped;
                Players[n].info = isPlayer ? info : 0;
                Players[n].netId = isPlayer ? GetNetId(ped, info) : 0;
                Players[n].pos.x = px;
                Players[n].pos.y = py;
                Players[n].pos.z = pz;
                Players[n].hp = hp;

                if (isPlayer && GetName(ped, Players[n].name, sizeof(Players[n].name))) {
                    // isim bulundu
                } else {
                    strcpy_s(Players[n].name, sizeof(Players[n].name),
                             isPlayer ? "PLAYER" : "NPC");
                }
                n++;
            }
        }
        Count = n;

        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 3000) {
            EspLog("PLIST mc=%d n=%d name0=%s", mc, n, Count > 0 ? Players[0].name : "-");
            lastLog = GetTickCount();
        }
    }

    // ============================================================
    //  Secili oyuncuyu öldür
    // ============================================================
    bool Vis::KillSelected() {
        if (Count <= 0) { snprintf(KillStatus, sizeof(KillStatus), "KILL: oyuncu yok"); return false; }
        if (Selected < 0) Selected = 0;
        if (Selected >= Count) Selected = Count - 1;

        uintptr_t ped = Players[Selected].ped;
        if (ped < 0x10000 || ped > 0x7FFFFFFEFFFF) { snprintf(KillStatus, sizeof(KillStatus), "KILL: gecersiz"); return false; }

        float before = Core::Mem::Rd<float>(ped + Cfg::Hp());
        bool ok = Core::Mem::Wr<float>(ped + Cfg::Hp(), 0.0f);
        Core::Mem::Wr<float>(ped + Cfg::BodyHealth(), 0.0f);
        snprintf(KillStatus, sizeof(KillStatus), "KILL: %s %s", Players[Selected].name, ok ? "ok" : "hata");
        EspLog("KILL idx=%d name=%s hp=%.0f ok=%d", Selected, Players[Selected].name, before, ok?1:0);
        return ok;
    }

    // ============================================================
    //  Kutu çizimi
    // ============================================================
    static void DrawBox(HDC hdc, int x, int y, int w, int h, float hp, float dist,
                        const char* name, bool isPlayer) {
        if (w < 4) w = 4;
        if (h < 4) h = 4;

        COLORREF color;
        if (isPlayer) color = hp > 60.0f ? RGB(0, 255, 140) : RGB(255, 160, 60);
        else          color = hp > 60.0f ? RGB(120, 190, 255) : RGB(255, 100, 100);

        HPEN pen = CreatePen(PS_SOLID, isPlayer ? 2 : 1, color);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
        Rectangle(hdc, x, y, x + w, y + h);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);

        // HP bar
        int barY = y + h + 3;
        RECT bgR = { x, barY, x + w, barY + 4 };
        HBRUSH bg = CreateSolidBrush(RGB(25, 30, 30));
        FillRect(hdc, &bgR, bg);
        DeleteObject(bg);

        float ratio = hp / 200.0f;
        if (ratio < 0) ratio = 0;
        if (ratio > 1) ratio = 1;
        if (ratio > 0) {
            RECT fgR = { x, barY, x + (int)(w * ratio), barY + 4 };
            HBRUSH fg = CreateSolidBrush(ratio > 0.4f ? RGB(0, 255, 130) : RGB(255, 80, 80));
            FillRect(hdc, &fgR, fg);
            DeleteObject(fg);
        }

        // Isim / HP / mesafe
        char label[112];
        sprintf_s(label, "%.20s  %dHP  %dm", name, (int)hp, (int)dist);
        HFONT oldFont = (HFONT)SelectObject(hdc, EspFont());
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(0, 0, 0));
        TextOutA(hdc, x + 1, y - 16, label, (int)strlen(label));
        SetTextColor(hdc, isPlayer ? RGB(230, 255, 245) : RGB(215, 235, 255));
        TextOutA(hdc, x, y - 17, label, (int)strlen(label));
        SelectObject(hdc, oldFont);
    }

    // ============================================================
    //  Ana çizim
    // ============================================================
    void Vis::Draw(HDC hdc, int sw, int sh) {
        if (!bOn) return;
        if (!hdc || sw < 64 || sh < 64) return;

        UpdatePlayers();
        if (Count <= 0) {
            snprintf(Status, sizeof(Status), "ESP: oyuncu yok");
            return;
        }

        uintptr_t base = Core::Mem::Base();

        // Yerel oyuncu konumu (mesafe + matris dogrulama icin)
        uintptr_t world = Core::Mem::Rd<uintptr_t>(base + Cfg::World());
        uintptr_t myPed = world ? Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed()) : 0;
        g_myPosOk = false;
        if (myPed) {
            g_myPos.x = Core::Mem::Rd<float>(myPed + Cfg::Pos());
            g_myPos.y = Core::Mem::Rd<float>(myPed + Cfg::Pos() + 4);
            g_myPos.z = Core::Mem::Rd<float>(myPed + Cfg::Pos() + 8);
            g_myPosOk = isfinite(g_myPos.x) && isfinite(g_myPos.y) && isfinite(g_myPos.z) &&
                        fabsf(g_myPos.x) < 20000.0f && fabsf(g_myPos.y) < 20000.0f && fabsf(g_myPos.z) < 20000.0f;
        }

        // View matrix
        uintptr_t vp = Core::Mem::Rd<uintptr_t>(base + Cfg::ViewPort());
        if (vp < 0x10000) {
            snprintf(Status, sizeof(Status), "ESP: viewport yok");
            return;
        }
        EnsureMatrix(vp, sw, sh);
        if (!g_mtxOk) {
            snprintf(Status, sizeof(Status), "ESP: matrix okunamadi");
            return;
        }

        int drawn = 0;
        for (int i = 0; i < Count; i++) {
            const PlayerEntry& p = Players[i];

            float dx = p.pos.x - g_myPos.x;
            float dy = p.pos.y - g_myPos.y;
            float dz = p.pos.z - g_myPos.z;
            float dist = sqrtf(dx*dx + dy*dy + dz*dz);
            if (!(dist > 0.2f && dist < 500.0f)) continue;

            V2 feet, head;
            if (!W2S(p.pos, sw, sh, feet)) continue;
            if (!W2S(V3{ p.pos.x, p.pos.y, p.pos.z + PED_HEAD }, sw, sh, head)) continue;

            float bh = feet.y - head.y;
            if (bh <= 2.0f || bh > sh * 1.4f) continue;

            float bw = bh * 0.45f;
            if (bw < 5.0f) bw = 5.0f;

            int x = (int)(head.x - bw * 0.5f);
            int y = (int)head.y;
            int w = (int)bw;
            int h = (int)bh;

            if (x + w < 0 || x > sw || y + h < 0 || y > sh) continue;

            DrawBox(hdc, x, y, w, h, p.hp, dist, p.name, p.info != 0);
            drawn++;
        }

        snprintf(Status, sizeof(Status), "ESP: %d/%d kutu (off=%llX mod=%d)",
                 drawn, Count, (unsigned long long)g_mtxOff, g_mtxMode);

        static DWORD lastLog = 0;
        if (GetTickCount() - lastLog > 3000) {
            EspLog("DRAW kutu=%d/%d off=%llX mod=%d",
                   drawn, Count, (unsigned long long)g_mtxOff, g_mtxMode);
            lastLog = GetTickCount();
        }
    }
}
