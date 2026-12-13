#pragma once
#include <windows.h>
#include <cstdlib>
#include <cstdint>

namespace Core {
    class Mem {
    public:
        template <typename T>
        static __forceinline T Rd(uintptr_t a) {
            __try {
                if (a < 0x20000 || a > 0x7FFFFFFEFFFF) return T();
                return *reinterpret_cast<T*>(a);
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                return T();
            }
        }

        template <typename T>
        static __forceinline bool Wr(uintptr_t a, T v) {
            __try {
                if (a < 0x20000 || a > 0x7FFFFFFEFFFF) return false;
                *reinterpret_cast<T*>(a) = v;
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        static __forceinline uintptr_t Base(const char* n = nullptr) {
            return reinterpret_cast<uintptr_t>(GetModuleHandleA(n));
        }

        // Pointer chain resolver
        static __forceinline uintptr_t Chain(uintptr_t base, const uintptr_t* ofs, size_t cnt) {
            uintptr_t addr = base;
            for (size_t i = 0; i < cnt; ++i) {
                if (addr < 0x20000) return 0;
                addr = Rd<uintptr_t>(addr);
                if (!addr) return 0;
                addr += ofs[i];
            }
            return addr;
        }

        // Imza taramasi (tum executable bolumler, "?" = wildcard)
        static inline uintptr_t Scan(uintptr_t base, const char* sig, ptrdiff_t add = 0) {
            if (!base || !sig) return 0;
            auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
            auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
            auto sec = IMAGE_FIRST_SECTION(nt);

            uint8_t pat[256] = {};
            bool mask[256] = {};
            size_t n = 0;
            const char* p = sig;
            while (*p && n < sizeof(pat)) {
                while (*p == ' ') ++p;
                if (!*p) break;
                if (*p == '?') {
                    mask[n] = false;
                    ++p;
                    if (*p == '?') ++p;
                } else {
                    char hex[3] = { p[0], p[1], 0 };
                    pat[n] = (uint8_t)strtol(hex, nullptr, 16);
                    mask[n] = true;
                    p += 2;
                }
                ++n;
            }
            if (!n) return 0;

            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
                uintptr_t start = base + sec[i].VirtualAddress;
                size_t size = sec[i].Misc.VirtualSize;
                if (size <= n) continue;

                auto* b = reinterpret_cast<uint8_t*>(start);
                for (size_t j = 0; j + n <= size; ++j) {
                    size_t k = 0;
                    for (; k < n; ++k) {
                        if (mask[k] && b[j + k] != pat[k]) break;
                    }
                    if (k == n) return start + j + add;
                }
            }
            return 0;
        }
    };
}
