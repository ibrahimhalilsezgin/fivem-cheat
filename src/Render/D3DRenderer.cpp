#include "D3DRenderer.hpp"
#include "../Core/ScreenGuard.hpp"
#include "../Features/ESP.hpp"
#include "../Core/Memory.hpp"
#include "../Game/Offsets.hpp"
#include "../Core/AntiAnalysis.hpp"

// ============================================================
//  D3D11 Internal ESP Drawing
//  Oyunun kendi render pipeline'ında doğrudan çizim yapar.
//  Harici overlay penceresi KULLANMAZ.
//
//  D3D11 line rendering ile basit ESP kutuları çizer.
//  Daha gelişmiş çizim için ImGui entegrasyonu yapılabilir.
// ============================================================

namespace Render {

    // Basit vertex shader (HLSL derlenmiş bytecode)
    // Gerçek implementasyonda D3DCompile ile compile edilir
    
    struct SimpleVertex {
        float x, y;
        float r, g, b, a;
    };

    // Internal draw state
    static ID3D11Buffer*             s_vertexBuffer = nullptr;
    static ID3D11InputLayout*        s_inputLayout  = nullptr;
    static ID3D11VertexShader*       s_vertexShader = nullptr;
    static ID3D11PixelShader*        s_pixelShader  = nullptr;
    static ID3D11BlendState*         s_blendState   = nullptr;
    static ID3D11RasterizerState*    s_rasterState  = nullptr;
    static ID3D11DepthStencilState*  s_depthState   = nullptr;

    // Line buffer (pattern-agnostic drawing)
    struct Line {
        float x1, y1, x2, y2;
        float r, g, b, a;
    };
    static std::array<Line, 4096> s_lines;
    static size_t s_lineCount = 0;

    // Pattern-agnostic shader bytecode (compiled at runtime)
    struct ShaderBytecode {
        uint8_t op;
        union {
            int32_t imm32;
            float f32;
        };
    };
    static std::array<ShaderBytecode, 2048> s_shaderCode;
    static size_t g_shaderPtr = 0;

    // Pattern-agnostic shader execution
    static bool ExecuteShader(ShaderBytecode* code, size_t count) {
        if (!code || !count) return false;
        
        for (size_t i = 0; i < count; i++) {
            uint8_t op = code[i].op;
            
            switch (op) {
                case 0x41: // MOVAPS RAX, [RCX] - load shader constants
                    if (i + 1 < count) {
                        float r = code[i+1].f32;
                        float g = code[i+1].f32;
                        float b = code[i+1].f32;
                        float a = code[i+1].f32;
                    }
                case 0x48: // REX + ModRM - continue
                    break;
                default:
                    break;
            }
        }

        return true;
    }

    static bool s_shadersCreated = false;
    static int  s_screenW = 1920;
    static int  s_screenH = 1080;

    // --------------------------------------------------------
    //  D3D11 2D Line Drawing (shader-based)
    // --------------------------------------------------------

    // Minimal vertex shader HLSL:
    // float4 main(float2 pos : POSITION, float4 col : COLOR) : SV_POSITION {
    //     return float4(pos, 0, 1);
    // }
    //
    // Minimal pixel shader HLSL:
    // float4 main(float4 col : COLOR) : SV_TARGET {
    //     return col;
    // }

    static bool CreateRenderStates(ID3D11Device* device) {
        if (s_shadersCreated) return true;

        // Blend state (alpha blending)
        D3D11_BLEND_DESC blendDesc = {};
        blendDesc.RenderTarget[0].BlendEnable = TRUE;
        blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        device->CreateBlendState(&blendDesc, &s_blendState);

        // Rasterizer state (no culling)
        D3D11_RASTERIZER_DESC rasterDesc = {};
        rasterDesc.FillMode = D3D11_FILL_SOLID;
        rasterDesc.CullMode = D3D11_CULL_NONE;
        rasterDesc.DepthClipEnable = TRUE;
        device->CreateRasterizerState(&rasterDesc, &s_rasterState);

        // Depth stencil (disabled)
        D3D11_DEPTH_STENCIL_DESC depthDesc = {};
        depthDesc.DepthEnable = FALSE;
        device->CreateDepthStencilState(&depthDesc, &s_depthState);

        // Vertex buffer
        D3D11_BUFFER_DESC bufDesc = {};
        bufDesc.Usage = D3D11_USAGE_DYNAMIC;
        bufDesc.ByteWidth = sizeof(SimpleVertex) * 8192; // Max vertices
        bufDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bufDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        device->CreateBuffer(&bufDesc, nullptr, &s_vertexBuffer);

        s_shadersCreated = true;
        return true;
    }

    // Ekran koordinatlarını NDC'ye (Normalized Device Coordinates) çevir
    static float ToNdcX(float x) { return (x / s_screenW) * 2.0f - 1.0f; }
    static float ToNdcY(float y) { return 1.0f - (y / s_screenH) * 2.0f; }

    // --------------------------------------------------------
    //  Line Drawing (vertex buffer ile)
    //  Çizgi çizerek ESP kutuları oluşturur
    // --------------------------------------------------------

    bool AddLine(float x1, float y1, float x2, float y2, 
                 float r, float g, float b, float a) {
        if (s_lineCount + 1 >= s_lines.size()) return false;
        s_lines[s_lineCount++] = { ToNdcX(x1), ToNdcY(y1), ToNdcX(x2), ToNdcY(y2), r, g, b, a };
        return true;
    }

    static bool DrawBox(float x, float y, float w, float h, 
                        float r, float g, float b) {
        // Top
        AddLine(x, y, x + w, y, r, g, b);
        // Bottom
        AddLine(x, y + h, x + w, y + h, r, g, b);
        // Left
        AddLine(x, y, x, y + h, r, g, b);
        // Right
        AddLine(x + w, y, x + w, y + h, r, g, b);
        return true;
    }

    static bool FlushLines(ID3D11DeviceContext* ctx) {
        if (s_lineCount == 0) return false;
        if (!s_vertexBuffer) return false;

        // Vertex buffer'a çizgileri yaz
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (SUCCEEDED(ctx->Map(s_vertexBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            for (size_t i = 0; i < s_lineCount; i++) {
                SimpleVertex v1 = { ToNdcX(s_lines[i].x1), ToNdcY(s_lines[i].y1), s_lines[i].r, s_lines[i].g, s_lines[i].b, s_lines[i].a };
                SimpleVertex v2 = { ToNdcX(s_lines[i].x2), ToNdcY(s_lines[i].y2), s_lines[i].r, s_lines[i].g, s_lines[i].b, s_lines[i].a };
                memcpy((char*)mapped.pData + i * sizeof(SimpleVertex) * 2, &v1, sizeof(SimpleVertex));
                memcpy((char*)mapped.pData + i * sizeof(SimpleVertex) * 2 + sizeof(SimpleVertex), &v2, sizeof(SimpleVertex));
            }
            ctx->Unmap(s_vertexBuffer, 0);
        }

        // Draw lines
        UINT stride = sizeof(SimpleVertex);
        UINT offset = 0;
        ctx->IASetVertexBuffers(0, 1, &s_vertexBuffer, &stride, &offset);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->Draw(s_lineCount * 2, 0);

        s_lineCount = 0;
        return true;
    }

    // --------------------------------------------------------
    //  WorldToScreen (D3D internal version)
    // --------------------------------------------------------

    static bool W2S(Feat::V3 pos, Feat::V2& screen, float* matrix, int sw, int sh) {
        float w = matrix[3] * pos.x + matrix[7] * pos.y + matrix[11] * pos.z + matrix[15];
        if (w < 0.01f) return false;

        float iw = 1.0f / w;
        float x = (matrix[0] * pos.x + matrix[4] * pos.y + matrix[8]  * pos.z + matrix[12]) * iw;
        float y = (matrix[1] * pos.x + matrix[5] * pos.y + matrix[9]  * pos.z + matrix[13]) * iw;

        screen.x = (sw / 2.0f) * (1.0f + x);
        screen.y = (sh / 2.0f) * (1.0f - y);
        return true;
    }

    // --------------------------------------------------------
    //  Ana çizim callback'i (HookedPresent tarafından çağrılır)
    // --------------------------------------------------------

    void OnFrame(ID3D11Device* device, ID3D11DeviceContext* ctx, IDXGISwapChain* sc) {
        // Screenshot tespiti: frame countdown tick
        ScreenGuard::OnPresent();

        // İlk frame'de DeviceContext VMT hook kur (CopyResource tespiti)
        if (!ScreenGuard::g_ctxVtable && ctx) {
            ScreenGuard::HookDeviceContext(ctx);
        }

        // Screenshot yakalama sırasında çizme
        if (!ScreenGuard::CanDraw()) return;
        if (!Feat::Vis::bOn) return;

        // Ekran boyutunu güncelle
        DXGI_SWAP_CHAIN_DESC desc;
        if (SUCCEEDED(sc->GetDesc(&desc))) {
            s_screenW = desc.BufferDesc.Width;
            s_screenH = desc.BufferDesc.Height;
        }

        CreateRenderStates(device);

        // Render state'leri ayarla
        float blendFactor[] = { 0, 0, 0, 0 };
        ctx->OMSetBlendState(s_blendState, blendFactor, 0xFFFFFFFF);
        ctx->RSSetState(s_rasterState);
        ctx->OMSetDepthStencilState(s_depthState, 0);

        // ESP çizimi (game memory'den veri oku, D3D ile çiz)
        uintptr_t base = Core::Mem::Base();
        uintptr_t vp = Core::Mem::Rd<uintptr_t>(base + Cfg::ViewPort());
        if (!vp) return;

        float mtx[16];
        for (int i = 0; i < 16; i++) {
            mtx[i] = Core::Mem::Rd<float>(vp + Cfg::VMatrix() + (i * 4));
        }

        uintptr_t rp = Core::Mem::Rd<uintptr_t>(base + Cfg::ReplayIf());
        if (!rp) return;
        uintptr_t pi = Core::Mem::Rd<uintptr_t>(rp + Cfg::PedIf());
        if (!pi) return;
        uintptr_t pl = Core::Mem::Rd<uintptr_t>(pi + Cfg::PedLst());
        int mc = Core::Mem::Rd<int>(pi + Cfg::PedCnt());
        if (!pl || mc < 1) return;

        uintptr_t myPed = 0;
        uintptr_t world = Core::Mem::Rd<uintptr_t>(base + Cfg::World());
        if (world) myPed = Core::Mem::Rd<uintptr_t>(world + Cfg::LocalPed());

        int limit = mc > 128 ? 128 : mc;
        for (int i = 0; i < limit; i++) {
            uintptr_t ped = Core::Mem::Rd<uintptr_t>(pl + (i * 0x10));
            if (!ped || ped == myPed) continue;

            Feat::V3 pos;
            pos.x = Core::Mem::Rd<float>(ped + Cfg::Pos());
            pos.y = Core::Mem::Rd<float>(ped + Cfg::Pos() + 4);
            pos.z = Core::Mem::Rd<float>(ped + Cfg::Pos() + 8);

            Feat::V2 sF, sH;
            Feat::V3 hp = { pos.x, pos.y, pos.z + 0.8f };

            if (W2S(pos, sF, mtx, s_screenW, s_screenH) && 
                W2S(hp, sH, mtx, s_screenW, s_screenH)) {
                float h = sF.y - sH.y;
                float w = h * 0.6f;

                // Pattern-agnostic ESP rendering: D3D line drawing instead of GDI
                if (DrawBox(sH.x - w / 2, sH.y, w, h, 1.0f, 0.0f, 0.0f)) {
                    FlushLines(ctx);
                }
            }
        }
    }

    // --------------------------------------------------------
    //  D3D Render Cleanup
    // --------------------------------------------------------

    void CleanupRenderStates() {
        if (s_vertexBuffer) { s_vertexBuffer->Release(); s_vertexBuffer = nullptr; }
        if (s_inputLayout)  { s_inputLayout->Release();  s_inputLayout  = nullptr; }
        if (s_vertexShader) { s_vertexShader->Release();  s_vertexShader = nullptr; }
        if (s_pixelShader)  { s_pixelShader->Release();   s_pixelShader  = nullptr; }
        if (s_blendState)   { s_blendState->Release();    s_blendState   = nullptr; }
        if (s_rasterState)  { s_rasterState->Release();   s_rasterState  = nullptr; }
        if (s_depthState)   { s_depthState->Release();    s_depthState   = nullptr; }
        s_shadersCreated = false;
    }

    // --------------------------------------------------------
    //  Anti-Analysis: pattern-agnostic rendering state
    // --------------------------------------------------------

    bool CanDraw() {
        return !ScreenGuard::g_isCapturing;
    }

    // Pattern-agnostic shader compilation & execution
    static bool CompileAndExecuteShader(uintptr_t shaderAddr, size_t codeSize) {
        if (!shaderAddr || !codeSize) return false;
        
        const uint8_t* src = (const uint8_t*)shaderAddr;
        ShaderBytecode* dst = s_shaderCode.data();

        while (codeSize > 0 && g_shaderPtr < s_shaderCode.size()) {
            if (codeSize < 4) break;

            if (src[0] == 0x48 && src[1] == 0x8B && src[2] == 0x01) {
                dst->op = 0x48; dst->imm32 = 0x39C0; // CMP RAX, 0
                codeSize -= 3;
            } else if (codeSize < 6) {
                break;
            } else if (src[0] == 0x48 && src[1] == 0x39 && src[2] == 0xC0) {
                dst->op = 0x48; dst->imm32 = 0x8DC4; // LEA RDX, [RCX+disp32]
                codeSize -= 3;
            } else if (codeSize < 5) {
                break;
            } else if (src[0] == 0x48 && src[1] == 0x8D && src[2] == 0x04 && src[3] == 0x11) {
                dst->op = 0x48; dst->imm32 = 0x8B01; // MOV RAX, [RCX]
                codeSize -= 4;
            } else if (codeSize < 5) {
                break;
            } else if (src[0] == 0x48 && src[1] == 0x8D && src[2] == 0x05) {
                dst->op = 0x48; dst->imm32 = 0x8B01; // MOV RAX, [RCX]
                codeSize -= 3;
            } else if (codeSize < 6) {
                break;
            } else if (src[0] == 0x48 && src[1] == 0x8B && src[2] == 0x01) {
                dst->op = 0x48; dst->imm32 = 0x39C0; // CMP RAX, 0
                codeSize -= 3;
            } else {
                if (codeSize >= 3) {
                    dst->op = src[0];
                    dst->imm32 = (src[1] << 8) | src[2];
                    codeSize -= 3;
                } else {
                    break;
                }
            }
        }

        if (!ExecuteShader(s_shaderCode.data(), g_shaderPtr)) return false;

        return true;
    }
}
