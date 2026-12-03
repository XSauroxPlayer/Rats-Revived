/* Shows the game's picture with Direct3D 11: a flip-model swap chain on the main window and one textured quad.
   Filters: nearest, sharp (each game pixel a crisp block, blended only on the block edges) and smooth.
   If Direct3D is not available, display.c falls back to GDI StretchBlt. */
#define COBJMACROS
#include "common.h"
#include "gpu.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>

static const char shader_src[] =
    "cbuffer C : register(b0) { float2 src_size; float2 scale; int mode; int3 pad; };\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState lin : register(s0);\n"
    "SamplerState pnt : register(s1);\n"
    "struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "V vs(uint id : SV_VertexID) {\n"
    "    V o; o.uv = float2(id & 1, id >> 1);\n"
    "    o.pos = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1); return o; }\n"
    "float4 ps(V i) : SV_Target {\n"
    "    if (mode == 0) return tex.Sample(pnt, i.uv);\n"
    "    if (mode == 2) return tex.Sample(lin, i.uv);\n"
    "    float2 t = i.uv * src_size;\n"
    "    float2 range = 0.5 - 0.5 / max(scale, 1.0);\n"
    "    float2 d = frac(t) - 0.5;\n"
    "    float2 f = (d - clamp(d, -range, range)) * max(scale, 1.0) + 0.5;\n"
    "    return tex.Sample(lin, (floor(t) + f) / src_size); }\n";

typedef struct { float src_w, src_h, scale_x, scale_y; int mode, pad[3]; } Consts;

static BOOL g_failed;
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static IDXGIFactory2 *factory;
static IDXGISwapChain1 *swap;
static ID3D11RenderTargetView *rtv;
static int swap_w, swap_h;
static ID3D11Texture2D *tex;
static ID3D11ShaderResourceView *srv;
static int tex_w, tex_h;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11Buffer *cbuf;
static ID3D11SamplerState *smp_lin, *smp_pnt;

static ID3DBlob *compile(pD3DCompile fn, const char *entry, const char *profile)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = fn(shader_src, sizeof shader_src - 1, "rats", NULL, NULL, entry, profile, 0, 0, &code, &err);
    if (FAILED(hr)) log_line("gpu: shader %s: 0x%08lx %s", entry, hr, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "");
    if (err) ID3D10Blob_Release(err);
    return code;
}

static BOOL start(void)
{
    if (dev) return TRUE;
    if (g_failed) return FALSE;
    g_failed = TRUE;
    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    pD3DCompile comp = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    if (!comp) {
        log_line("gpu: no d3dcompiler_47.dll");
        return FALSE;
    }
    D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, want,
                                   ARRAYSIZE(want), D3D11_SDK_VERSION, &dev, NULL, &ctx);
    if (FAILED(hr)) {
        log_line("gpu: D3D11CreateDevice 0x%08lx", hr);
        return FALSE;
    }
    IDXGIDevice *xd = NULL;
    IDXGIAdapter *ad = NULL;
    ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&xd);
    if (xd) IDXGIDevice_GetAdapter(xd, &ad);
    if (ad) IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory2, (void **)&factory);
    if (ad) IDXGIAdapter_Release(ad);
    if (xd) IDXGIDevice_Release(xd);
    ID3DBlob *vsb = compile(comp, "vs", "vs_4_0"), *psb = compile(comp, "ps", "ps_4_0");
    if (vsb) ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), NULL, &vs);
    if (psb) ID3D11Device_CreatePixelShader(dev, ID3D10Blob_GetBufferPointer(psb), ID3D10Blob_GetBufferSize(psb), NULL, &ps);
    if (vsb) ID3D10Blob_Release(vsb);
    if (psb) ID3D10Blob_Release(psb);
    D3D11_BUFFER_DESC bd = { sizeof(Consts), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
    ID3D11Device_CreateBuffer(dev, &bd, NULL, &cbuf);
    D3D11_SAMPLER_DESC sd = { D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP,
                              D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, { 0 }, 0, D3D11_FLOAT32_MAX };
    ID3D11Device_CreateSamplerState(dev, &sd, &smp_lin);
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    ID3D11Device_CreateSamplerState(dev, &sd, &smp_pnt);
    if (!factory || !vs || !ps || !cbuf || !smp_lin || !smp_pnt) {
        log_line("gpu: setup failed");
        return FALSE;
    }
    g_failed = FALSE;
    log_line("gpu: Direct3D 11 ready");
    return TRUE;
}

static BOOL swap_ready(HWND hwnd, int w, int h)
{
    if (!swap) {
        DXGI_SWAP_CHAIN_DESC1 d = { (UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, { 1, 0 },
                                    DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_NONE, DXGI_SWAP_EFFECT_FLIP_DISCARD,
                                    DXGI_ALPHA_MODE_IGNORE, 0 };
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)dev, hwnd, &d, NULL, NULL, &swap);
        if (FAILED(hr)) {
            log_line("gpu: CreateSwapChainForHwnd 0x%08lx", hr);
            return FALSE;
        }
        IDXGIFactory2_MakeWindowAssociation(factory, hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        swap_w = w;
        swap_h = h;
    } else if (w != swap_w || h != swap_h) {
        if (rtv) ID3D11RenderTargetView_Release(rtv);
        rtv = NULL;
        ID3D11DeviceContext_ClearState(ctx);
        HRESULT hr = IDXGISwapChain1_ResizeBuffers(swap, 0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            log_line("gpu: ResizeBuffers 0x%08lx", hr);
            return FALSE;
        }
        swap_w = w;
        swap_h = h;
    }
    if (!rtv) {
        ID3D11Texture2D *back = NULL;
        IDXGISwapChain1_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&back);
        if (!back) return FALSE;
        ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)back, NULL, &rtv);
        ID3D11Texture2D_Release(back);
    }
    return rtv != NULL;
}

static BOOL texture_ready(int w, int h)
{
    if (tex && tex_w == w && tex_h == h) return TRUE;
    if (srv) ID3D11ShaderResourceView_Release(srv);
    if (tex) ID3D11Texture2D_Release(tex);
    srv = NULL;
    tex = NULL;
    D3D11_TEXTURE2D_DESC td = { (UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8X8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT,
                                D3D11_BIND_SHADER_RESOURCE };
    ID3D11Device_CreateTexture2D(dev, &td, NULL, &tex);
    if (tex) ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)tex, NULL, &srv);
    tex_w = w;
    tex_h = h;
    return srv != NULL;
}

BOOL gpu_present(HWND hwnd, const DWORD *bits, int w, int h, const RECT *dst, int filter)
{
    if (!start()) return FALSE;
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return TRUE;
    if (!swap_ready(hwnd, rc.right, rc.bottom) || !texture_ready(w, h)) {
        g_failed = TRUE;
        return FALSE;
    }
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)tex, 0, NULL, bits, w * 4, 0);
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, black);
    D3D11_VIEWPORT vp = { (float)dst->left, (float)dst->top, (float)(dst->right - dst->left), (float)(dst->bottom - dst->top), 0, 1 };
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
    Consts c = { (float)w, (float)h, vp.Width / w, vp.Height / h, filter };
    ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)cbuf, 0, NULL, &c, 0, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &cbuf);
    ID3D11SamplerState *smp[2] = { smp_lin, smp_pnt };
    ID3D11DeviceContext_PSSetSamplers(ctx, 0, 2, smp);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 0, 1, &srv);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext_VSSetShader(ctx, vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, ps, NULL, 0);
    ID3D11DeviceContext_Draw(ctx, 4, 0);
    HRESULT hr = IDXGISwapChain1_Present(swap, 0, 0);
    if (FAILED(hr)) {
        log_line("gpu: Present 0x%08lx, back to GDI", hr);
        g_failed = TRUE;
        return FALSE;
    }
    return TRUE;
}
