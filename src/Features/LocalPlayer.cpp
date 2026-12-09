#include "LocalPlayer.hpp"
#include "ESP.hpp"
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>

namespace Feat {
    char LP::Status[128] = "TP: hazir";
    bool LP::bGod = false;
    bool LP::bArm = false;
    bool LP::bNoclip = false;
    bool LP::bNoRecoil = false;
    bool LP::bVehicleGod = false;
    bool LP::bNoWanted = false;

    static uintptr_t g_worldAddr = 0;
    static uintptr_t g_modBase = 0;
    static uintptr_t g_modSize = 0;

    static void _InitModule() {
        if (g_modBase) return;
        HMODULE h = GetModuleHandleW(nullptr);
        if (!h) return;
        g_modBase = (uintptr_t)h;
        auto* dos = (IMAGE_DOS_HEADER*)h;
        auto* nt = (IMAGE_NT_HEADERS*)(g_modBase + dos->e_lfanew);
        g_modSize = nt->OptionalHeader.SizeOfImage;
    }

    static uintptr_t _FindPattern(uintptr_t start, uintptr_t end,
                                  const uint8_t* pat, const char* mask) {
        size_t len = strlen(mask);
        if (end <= start || (end - start) < len) return 0;
        uintptr_t cur = start;
        while (cur < end - len) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (!VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi))) break;
            uintptr_t rs = (uintptr_t)mbi.BaseAddress;
            uintptr_t re = rs + mbi.RegionSize;
            if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
                uintptr_t s = cur > rs ? cur : rs;
                uintptr_t e = (end - len) < re ? (end - len) : re;
                for (uintptr_t p = s; p + len <= e; p++) {
                    bool ok = true;
                    for (size_t j = 0; j < len; j++) {
                        if (mask[j] == 'x' && *(const uint8_t*)(p + j) != pat[j]) {
                            ok = false;
                            break;
                        }
                    }
                    if (ok) return p;
                }
            }
            cur = re;
        }
        return 0;
    }

    static uintptr_t _ResolveRip(uintptr_t instr, int pos = 3) {
        int32_t rel = Core::Mem::Rd<int32_t>(instr + pos);
        return instr + pos + 4 + (int64_t)rel;
    }

    static void _WriteLog(const char* file, const char* fmt, ...) {
        char path[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, path);
        strcat_s(path, file);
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

    static void TpLog(const char* fmt, ...) {
        char buf[512] = {};
        va_list ap;
        va_start(ap, fmt);
        vsnprintf_s(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        _WriteLog("svchost_tp.log", "%s", buf);
    }

    static void NcLog(const char* fmt, ...) {
        char buf[512] = {};
        va_list ap;
        va_start(ap, fmt);
        vsnprintf_s(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        _WriteLog("svchost_noclip.log", "%s", buf);
    }

    static bool _ValidWorld(uintptr_t addr) {
        uintptr_t world = Core::Mem::Rd<uintptr_t>(addr);
        if (world < 0x10000 || world > 0x7FFFFFFFFFFF) return false;
        uintptr_t ped = Core::Mem::Rd<uintptr_t>(world + 0x8);
        if (ped < 0x10000 || ped > 0x7FFFFFFFFFFF) return false;
        V3 p;
        p.x = Core::Mem::Rd<float>(ped + 0x90);
        p.y = Core::Mem::Rd<float>(ped + 0x94);
        p.z = Core::Mem::Rd<float>(ped + 0x98);
        return isfinite(p.x) && isfinite(p.y) && isfinite(p.z);
    }

    static uintptr_t _WorldAddr() {
        if (g_worldAddr && _ValidWorld(g_worldAddr)) return g_worldAddr;
        uintptr_t base = Core::Mem::Base();
        static const uintptr_t candidates[] = { 0x2503A58, 0x261EB28 };
        for (uintptr_t off : candidates) {
            uintptr_t addr = base + off;
            if (_ValidWorld(addr)) {
                g_worldAddr = addr;
                TpLog("world secildi: RVA %X", (unsigned)off);
                return addr;
            }
        }
        uintptr_t fallback = base + Cfg::World();
        if (_ValidWorld(fallback)) {
            g_worldAddr = fallback;
            TpLog("world fallback: RVA %X", (unsigned)Cfg::World());
            return fallback;
        }
        TpLog("world BULUNAMADI");
        return 0;
    }

    static bool _ValidBlip(uintptr_t blip, int& icon, int& color, V2& pos) {
        if (blip < 0x10000 || blip > 0x7FFFFFFFFFFF) return false;
        icon = Core::Mem::Rd<int>(blip + 0x40);
        color = Core::Mem::Rd<int>(blip + 0x48);
        if (icon <= 0 || icon > 1000 || color < 0 || color > 200) return false;
        pos.x = Core::Mem::Rd<float>(blip + 0x10);
        pos.y = Core::Mem::Rd<float>(blip + 0x14);
        if (!isfinite(pos.x) || !isfinite(pos.y)) return false;
        return fabsf(pos.x) <= 10000.0f && fabsf(pos.y) <= 10000.0f;
    }

    static bool _TryBlipList(uintptr_t list, V2& out) {
        if (!list || list < 0x10000 || list > 0x7FFFFFFFFFFF) return false;

        int valid = 0, wp = 0;
        V2 cand = {};
        for (int i = 0; i < 2000; i++) {
            uintptr_t blip = Core::Mem::Rd<uintptr_t>(list + (i * 8));
            if (!blip) continue;
            int icon = 0, color = 0;
            V2 pos = {};
            if (!_ValidBlip(blip, icon, color, pos)) continue;
            valid++;
            if (icon == 8 && color == 84 && (pos.x != 0.0f || pos.y != 0.0f)) {
                cand = pos;
                wp++;
            }
        }
        TpLog("list %llX: valid=%d wp=%d cand=%.0f %.0f",
              (unsigned long long)list, valid, wp, cand.x, cand.y);
        if (valid >= 2 && wp > 0) {
            out = cand;
            return true;
        }
        return false;
    }

    static bool _FindWaypoint(V2& out) {
        _InitModule();
        uintptr_t base = g_modBase ? g_modBase : Core::Mem::Base();

        static const uintptr_t lists[] = {
            0x2082D20, 0x2061870, 0x2023400, 0x1FF3130, 0x2002FA0,
            0x1FBD6E0, 0x20E1420, 0x1FDDD20, 0x1F4F940, 0x1F9FFA0, 0x1F6EF80
        };
        for (uintptr_t off : lists) {
            uintptr_t list = Core::Mem::Rd<uintptr_t>(base + off);
            if (_TryBlipList(list, out)) return true;
        }

        struct Sig { uint8_t pat[10]; const char* mask; };
        static const Sig sigs[] = {
            { { 0x4C, 0x8D, 0x05, 0, 0, 0, 0, 0x0F, 0xB7, 0xC1 }, "xxx????xxx" },
            { { 0x4C, 0x8D, 0x0D, 0, 0, 0, 0, 0x0F, 0xB7, 0xC1 }, "xxx????xxx" },
            { { 0x48, 0x8D, 0x05, 0, 0, 0, 0, 0x0F, 0xB7, 0xC1 }, "xxx????xxx" },
            { { 0x48, 0x8D, 0x0D, 0, 0, 0, 0, 0x0F, 0xB7, 0xC1 }, "xxx????xxx" },
            { { 0x48, 0x8D, 0x15, 0, 0, 0, 0, 0x0F, 0xB7, 0xC1 }, "xxx????xxx" },
        };

        uintptr_t end = base + g_modSize;
        for (const auto& s : sigs) {
            uintptr_t cur = base;
            while (cur < end) {
                uintptr_t m = _FindPattern(cur, end, s.pat, s.mask);
                if (!m) break;
                uintptr_t cand = _ResolveRip(m, 3);
                if (cand >= base && cand < end && _TryBlipList(cand, out)) return true;
                cur = m + 1;
            }
        }

        uintptr_t scan = base + 0x1800000;
        while (scan < end) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (!VirtualQuery((LPCVOID)scan, &mbi, sizeof(mbi))) break;
            uintptr_t rs = (uintptr_t)mbi.BaseAddress;
            uintptr_t re = rs + mbi.RegionSize;
            DWORD rw = PAGE_READWRITE | PAGE_WRITECOPY;
            if (mbi.State == MEM_COMMIT && (mbi.Protect & rw) &&
                !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
                uintptr_t s = scan > rs ? scan : rs;
                uintptr_t e = end < re ? end : re;
                s = (s + 7) & ~uintptr_t(7);
                for (uintptr_t p = s; p + 8 <= e; p += 8) {
                    uintptr_t ptr = Core::Mem::Rd<uintptr_t>(p);
                    if (!ptr) continue;
                    int icon = 0, color = 0;
                    V2 wp = {};
                    if (!_ValidBlip(ptr, icon, color, wp)) continue;
                    if (icon != 8 || color != 84 || (wp.x == 0.0f && wp.y == 0.0f)) continue;

                    int neighbors = 0;
                    uintptr_t ws = p > s + 800 ? p - 800 : s;
                    uintptr_t we = p + 800 < e ? p + 800 : e;
                    for (uintptr_t q = ws; q + 8 <= we; q += 8) {
                        if (q == p) continue;
                        uintptr_t qp = Core::Mem::Rd<uintptr_t>(q);
                        int qi = 0, qc = 0;
                        V2 qpos = {};
                        if (_ValidBlip(qp, qi, qc, qpos) && ++neighbors >= 2) break;
                    }
                    if (neighbors >= 2) {
                        TpLog("region scan waypoint: %.0f %.0f @%llX", wp.x, wp.y, (unsigned long long)p);
                        out = wp;
                        return true;
                    }
                }
            }
            scan = re;
        }

        TpLog("tum blip aramalari basarisiz");
        return false;
    }

    static void _ResolveTarget(uintptr_t ped, uintptr_t& obj, uintptr_t& nav, uintptr_t& model) {
        obj = ped;
        uint8_t flags = Core::Mem::Rd<uint8_t>(ped + Cfg::ConfigFlags() + (62 >> 3));
        bool inVehicle = (flags & (1u << (62 & 7))) != 0;

        if (inVehicle) {
            uintptr_t veh = Core::Mem::Rd<uintptr_t>(ped + Cfg::CurrentVehicle());
            if (veh > 0x10000 && veh < 0x7FFFFFFFFFFF) obj = veh;
        }

        nav = Core::Mem::Rd<uintptr_t>(obj + Cfg::Navigation());
        model = Core::Mem::Rd<uintptr_t>(obj + Cfg::ModelInfo());
    }

    static void _TeleportEntity(uintptr_t obj, uintptr_t nav, uintptr_t model, const V3& pos) {
        if (!obj || !nav) return;

        float magic = 0.0f;
        bool hasMagic = false;
        if (model) {
            magic = Core::Mem::Rd<float>(model + Cfg::ModelMagic());
            hasMagic = isfinite(magic);
            if (hasMagic) Core::Mem::Wr<float>(model + Cfg::ModelMagic(), 0.0f);
        }

        Core::Mem::Wr<float>(obj + Cfg::Pos(), pos.x);
        Core::Mem::Wr<float>(obj + Cfg::Pos() + 4, pos.y);
        Core::Mem::Wr<float>(obj + Cfg::Pos() + 8, pos.z);
        Core::Mem::Wr<float>(nav + Cfg::NavPosition(), pos.x);
        Core::Mem::Wr<float>(nav + Cfg::NavPosition() + 4, pos.y);
        Core::Mem::Wr<float>(nav + Cfg::NavPosition() + 8, pos.z);

        if (hasMagic) {
            Sleep(40);
            Core::Mem::Wr<float>(model + Cfg::ModelMagic(), magic);
        }
    }

    static void _NoRecoil(uintptr_t ped) {
        uintptr_t wm = Core::Mem::Rd<uintptr_t>(ped + Cfg::WeaponManager());
        if (!wm) return;
        uintptr_t w = Core::Mem::Rd<uintptr_t>(wm + Cfg::CurrentWeapon());
        if (!w) return;
        uintptr_t wi = Core::Mem::Rd<uintptr_t>(w + Cfg::WeaponInfo());
        if (!wi) return;
        Core::Mem::Wr<float>(wi + Cfg::Spread(), 0.0f);
        Core::Mem::Wr<float>(wi + Cfg::Recoil(), 0.0f);
    }

    static void _VehicleGod(uintptr_t ped) {
        uintptr_t veh = Core::Mem::Rd<uintptr_t>(ped + Cfg::CurrentVehicle());
        if (!veh) return;
        Core::Mem::Wr<float>(veh + Cfg::BodyHealth(), 1000.0f);
        Core::Mem::Wr<float>(veh + Cfg::EngineHealth(), 1000.0f);
    }

    static void _NoWanted(uintptr_t ped) {
        uintptr_t info = Core::Mem::Rd<uintptr_t>(ped + Cfg::PlayerInfo());
        if (!info) return;
        Core::Mem::Wr<int>(info + Cfg::WantedLevel(), 0);
    }

    void LP::Teleport() {
        TpLog("Teleport baslatildi");
        uintptr_t ped = _GetPed();
        TpLog("ped = %llX", (unsigned long long)ped);
        if (!ped) {
            snprintf(Status, sizeof(Status), "TP: ped yok");
            return;
        }

        V2 wp = {};
        if (!_FindWaypoint(wp)) {
            TpLog("waypoint bulunamadi");
            snprintf(Status, sizeof(Status), "TP: waypoint yok");
            return;
        }

        uintptr_t obj = 0, nav = 0, model = 0;
        _ResolveTarget(ped, obj, nav, model);

        V3 target = { wp.x, wp.y, -210.0f };
        TpLog("hedef: obj=%llX nav=%llX model=%llX pos=%.0f %.0f %.0f",
              (unsigned long long)obj, (unsigned long long)nav,
              (unsigned long long)model, target.x, target.y, target.z);
        _TeleportEntity(obj, nav, model, target);
        snprintf(Status, sizeof(Status), "TP: %.0f %.0f (yapildi)", wp.x, wp.y);
    }

    void LP::Tick() {
        uintptr_t ped = _GetPed();
        if (!ped) return;

        if (bGod || bNoclip) Core::Mem::Wr<float>(ped + Cfg::Hp(), 200.0f);
        if (bArm) Core::Mem::Wr<float>(ped + Cfg::Arm(), 200.0f);

        if (bNoRecoil) _NoRecoil(ped);
        if (bVehicleGod) _VehicleGod(ped);
        if (bNoWanted) _NoWanted(ped);

        if (!bNoclip) return;

        uintptr_t obj = 0, nav = 0, model = 0;
        _ResolveTarget(ped, obj, nav, model);
        if (!obj) return;

        V3 p;
        p.x = Core::Mem::Rd<float>(obj + Cfg::Pos());
        p.y = Core::Mem::Rd<float>(obj + Cfg::Pos() + 4);
        p.z = Core::Mem::Rd<float>(obj + Cfg::Pos() + 8);

        V3 fwd = {};
        fwd.x = Core::Mem::Rd<float>(obj + Cfg::Forward());
        fwd.y = Core::Mem::Rd<float>(obj + Cfg::Forward() + 4);
        fwd.z = Core::Mem::Rd<float>(obj + Cfg::Forward() + 8);
        float len = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
        if (len < 0.1f) { fwd = { 0.0f, 1.0f, 0.0f }; len = 1.0f; }

        float step = 3.0f;
        bool kW = (GetAsyncKeyState('W') & 0x8000) != 0;
        bool kS = (GetAsyncKeyState('S') & 0x8000) != 0;
        bool kA = (GetAsyncKeyState('A') & 0x8000) != 0;
        bool kD = (GetAsyncKeyState('D') & 0x8000) != 0;
        bool kSp = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;
        bool kCt = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;

        static DWORD lastNcLog = 0;
        if (GetTickCount() - lastNcLog > 2000) {
            NcLog("tick ped=%llX obj=%llX nav=%llX W%d S%d A%d D%d SP%d CT%d pos=%.0f %.0f %.0f",
                  (unsigned long long)ped, (unsigned long long)obj,
                  (unsigned long long)nav, kW, kS, kA, kD, kSp, kCt,
                  p.x, p.y, p.z);
            lastNcLog = GetTickCount();
        }

        if (kW) { p.x += fwd.x / len * step; p.y += fwd.y / len * step; }
        if (kS) { p.x -= fwd.x / len * step; p.y -= fwd.y / len * step; }
        if (kA) { p.x -= fwd.y / len * step; p.y += fwd.x / len * step; }
        if (kD) { p.x += fwd.y / len * step; p.y -= fwd.x / len * step; }
        if (kSp) p.z += step;
        if (kCt) p.z -= step;

        V3 out = p;
        Core::Mem::Wr<float>(obj + Cfg::Pos(), out.x);
        Core::Mem::Wr<float>(obj + Cfg::Pos() + 4, out.y);
        Core::Mem::Wr<float>(obj + Cfg::Pos() + 8, out.z);
        if (nav) {
            Core::Mem::Wr<float>(nav + Cfg::NavPosition(), out.x);
            Core::Mem::Wr<float>(nav + Cfg::NavPosition() + 4, out.y);
            Core::Mem::Wr<float>(nav + Cfg::NavPosition() + 8, out.z);
        }
        Core::Mem::Wr<float>(obj + Cfg::Velocity(), 0.0f);
        Core::Mem::Wr<float>(obj + Cfg::Velocity() + 4, 0.0f);
        Core::Mem::Wr<float>(obj + Cfg::Velocity() + 8, 0.0f);
    }

    uintptr_t LP::_GetPed() {
        uintptr_t worldAddr = _WorldAddr();
        if (!worldAddr) return 0;
        uintptr_t world = Core::Mem::Rd<uintptr_t>(worldAddr);
        if (!world) return 0;
        return Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed());
    }
}
