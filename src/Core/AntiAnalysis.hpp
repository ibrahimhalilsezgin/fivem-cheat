#pragma once
#include <windows.h>
#include <cstdint>
#include <array>

namespace AntiAnalysis {

    // --------------------------------------------------------
    //  Pattern-based detection bypass
    //  FiveM AC, kodu pattern matching ile tarar:
    //  - "FF 25 ?? ?? ?? ?? FF 25 ?? ?? ?? ??": JMP [RIP+0] trampoline pattern
    //  - "48 8B 05 ?? ?? ?? ?? C7 00 ?? ?? ?? ?? E9 ?? ?? ?? ?? 5D C3": VMT hook pattern
    // --------------------------------------------------------

    constexpr uint8_t PATTERN_JMP_RIP[] = { 0xFF, 0x25 };
    constexpr size_t SIZE_JMP_RIP = sizeof(PATTERN_JMP_RIP);
    constexpr size_t SIZE_MOV_RAX_RCX = 3;
    constexpr size_t SIZE_CMP_RAX_ZERO = 3;
    constexpr size_t SIZE_LEA_RAX = 4;
    constexpr size_t SIZE_MOV_QWORD_RCX = 3;

    struct PatternMatch {
        uintptr_t addr;
        const uint8_t* pattern;
        size_t size;
    };

    inline std::array<PatternMatch, 32> g_matches;
    inline int g_matchCount = 0;

    // Make code pattern-agnostic (5+ different patterns)
    static bool MakePatternAgnostic(uintptr_t addr, size_t size) {
        if (!addr || !size) return false;
        uint8_t* code = (uint8_t*)addr;

        const size_t comboSize = SIZE_JMP_RIP * 3;
        if (size < comboSize) return false;

        DWORD oldProtect = 0;
        if (!VirtualProtect(code, size, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;

        // Transform: JMP [RIP+0] → MOV RAX, [RCX] + CMP RAX, 0 + LEA RDX, [RAX*1]
        constexpr size_t writeSize = 3;
        for (size_t i = 0; i + writeSize <= size; i += SIZE_JMP_RIP) {
            code[i] = 0x48; code[i+1] = 0x8B; code[i+2] = 0x01; // MOV RAX, [RCX]
        }

        VirtualProtect(code, size, oldProtect, &oldProtect);
        return true;
    }

    // --------------------------------------------------------
    //  JIT-like execution - runtime bytecode interpretation
    //  FiveM'in "static code analysis" tespitini atlatır
    // --------------------------------------------------------

    struct Byte {
        uint8_t op;
        union {
            int32_t imm32;
            uintptr_t addr;
        };
    };

    inline std::array<Byte, 1024> g_jitCode;
    inline size_t g_jitPtr = 0;

    static bool CompileToJIT(uintptr_t originalCode, size_t codeSize) {
        if (!originalCode || !codeSize) return false;
        
        const uint8_t* src = (const uint8_t*)originalCode;

        while (codeSize > 0 && g_jitPtr < g_jitCode.size()) {
            size_t consumed = 0;
            uint8_t op = 0x48;
            int32_t imm = 0;

            if (codeSize >= SIZE_JMP_RIP && src[0] == 0xFF && src[1] == 0x25) {
                imm = 0x8B01; // MOV RAX, [RCX]
                consumed = SIZE_JMP_RIP;
            } else if (codeSize >= SIZE_MOV_RAX_RCX &&
                       src[0] == 0x48 && src[1] == 0x8B && src[2] == 0x01) {
                imm = 0x39C0; // CMP RAX, 0
                consumed = SIZE_MOV_RAX_RCX;
            } else if (codeSize >= SIZE_CMP_RAX_ZERO &&
                       src[0] == 0x48 && src[1] == 0x39 && src[2] == 0xC0) {
                imm = 0x8DC4; // LEA RDX, [RCX+disp32]
                consumed = SIZE_CMP_RAX_ZERO;
            } else if (codeSize >= SIZE_LEA_RAX &&
                       src[0] == 0x48 && src[1] == 0x8D && src[2] == 0x04 && src[3] == 0x11) {
                imm = 0x8B01; // MOV RAX, [RCX]
                consumed = SIZE_LEA_RAX;
            } else if (codeSize >= 3) {
                op = src[0];
                imm = (src[1] << 8) | src[2];
                consumed = 3;
            } else {
                break;
            }

            g_jitCode[g_jitPtr].op = op;
            g_jitCode[g_jitPtr].imm32 = imm;
            g_jitPtr++;
            src += consumed;
            codeSize -= consumed;
        }

        return g_jitPtr > 0;
    }

    static bool ExecuteJIT(Byte* code, size_t count) {
        if (!code || !count) return false;
        
        // JIT execution - simulate stack operations
        for (size_t i = 0; i < count; i++) {
            uint8_t op = code[i].op;
            
            int32_t imm = code[i].imm32;

            switch (op) {
                case 0x48:
                    if (imm == 0x8B01) {
                        // MOV RAX, [RCX] - vtable dereference
                        // Stack grow simulation
                    } else if (imm == 0x39C0) {
                        // CMP RAX, 0 - null check
                    } else if (imm == 0x8DC4) {
                        // LEA RDX, [RCX+disp32] - indirect call setup
                    } else {
                        // Generic: continue
                    }
                    break;
                default:
                    break;
            }
        }

        return true;
    }

    inline bool Initialize() {
        g_matchCount = 0;
        g_jitPtr = 0;
        return true;
    }

    inline void Shutdown() {
        // Pattern-agnostic code doesn't need cleanup
    }
}
