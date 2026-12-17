// overlay.cpp  --  the song progress bar under the radio wheel's song lines.
//
// Drawn in a small click-through, always-on-top layered window placed over the game window (the
// same kind of overlay the VISE menu uses), so it needs no render hook and no other plugin.
// Its own thread draws; the game tick only hands over the numbers with overlay_update().

#include "overlay.hpp"
#include "radio_hud.hpp"
#include "menu_stock_assets.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <cstddef>
#include <vector>

#include <psapi.h>
#include <d3d11.h>
#include <dxgi.h>
#undef small // RPC headers define this as char; the menu uses Face::small.

void gta6cr_uninstall_size_watch();   // below: the swap chain size watch

namespace fm {
std::atomic<void (*)()> g_frame_hook{nullptr};
void overlay_set_frame_hook(void (*hook)()) { g_frame_hook = hook; }
} // namespace fm

namespace fm {
namespace {

std::mutex g_mu;
OverlayState g_state;
uint64_t g_update_ms=0; // protected by g_mu
std::thread g_thread;
std::atomic<bool> g_quit{false};
LogFn g_log = nullptr;

// ---- VISE overlay draw bridge (vise_luau.h, vise_luau_ui_bridge_v1) -----------------------
// With enable_overlay=true, VISE draws an ImGui overlay INTO the game's frame and hands its
// draw functions to the first loaded plugin that exports vise_luau_set_ui_bridge, then calls
// that plugin's vise_luau_dispatch_ui every rendered frame. Plugins load in name order, so this
// one (gta6-...) is first: it draws the bars that way (they then show up in recordings) and
// passes both calls on, so other plugins (speedometer.asi, vise-luau.asi) keep working.
struct UiBridge {
    uint32_t size;
    void* ctx;
    void* begin_window; void* end_window; void* text; void* button; void* checkbox;
    void* slider_float; void* slider_int; void* separator; void* same_line;
    void* push_color; void* pop_color;
    void(__cdecl* draw_rect)(void*, float, float, float, float, float, float, float, float, float);
    void(__cdecl* draw_text)(void*, float, float, const char*, float, float, float, float);
    void(__cdecl* draw_line)(void*, float, float, float, float, float, float, float, float, float);
    int(__cdecl* draw_image)(void*, const char*, float, float, float, float, float, float, float, float);
    uint32_t(__cdecl* load_font)(void*, const char*, float);
    void* push_font; void* pop_font;
    void(__cdecl* measure_text)(void*, const char*, uint32_t, float*, float*);
    void(__cdecl* draw_text_ex)(void*, float, float, const char*, float, float, float, float, uint32_t);
    // Appended by newer VISE hosts (0.6+): RGBA8 canvases for pictures. Check `size` before calling.
    uint32_t(__cdecl* create_canvas)(void*, uint32_t, uint32_t);
    int(__cdecl* update_canvas)(void*, uint32_t, const uint8_t*, size_t, uint32_t);
    int(__cdecl* draw_canvas)(void*, uint32_t, float, float, float, float, float, float, float, float);
    void(__cdecl* destroy_canvas)(void*, uint32_t);
    void(__cdecl* get_viewport_size)(void*, float*, float*);
    void(__cdecl* push_clip_rect)(void*, float, float, float, float);
    void(__cdecl* pop_clip_rect)(void*);
    void(__cdecl* draw_rect_outline)(void*, float, float, float, float, float, float, float, float, float, float);
};
using SetBridgeFn = int(__cdecl*)(const UiBridge*);
using DispatchFn = int(__cdecl*)(int);

std::atomic<const UiBridge*> g_bridge{nullptr};
std::atomic<unsigned long long> g_bridge_frame_ms{0};   // last frame drawn through the bridge
std::atomic<bool> g_reload_fonts{false};
std::atomic<bool> g_luau_bound{false};   // vise-luau handed us its bridge (it then calls the draw itself)
thread_local int g_depth = 0;                           // re-entry through another forwarding plugin

// Other loaded plugins exporting both bridge functions, in load order (never this one).
int next_plugins(SetBridgeFn* sets, DispatchFn* dispatches, int max)
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&next_plugins), &self);
    HMODULE mods[512] = {};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) return 0;
    int n = 0;
    for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 512 && n < max; ++i) {
        if (mods[i] == self) continue;
        auto set = reinterpret_cast<SetBridgeFn>(GetProcAddress(mods[i], "vise_luau_set_ui_bridge"));
        auto disp = reinterpret_cast<DispatchFn>(GetProcAddress(mods[i], "vise_luau_dispatch_ui"));
        if (set && disp) { sets[n] = set; dispatches[n] = disp; ++n; }
    }
    return n;
}

bool game_candidate(HWND w)
{
    if(!w || !IsWindow(w) || !IsWindowVisible(w) || GetWindow(w,GW_OWNER))return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if(pid!=GetCurrentProcessId() || (GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_NOACTIVATE))return false;
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    if(!wcscmp(cls,L"GTA6CR_Overlay"))return false;
    RECT r{};
    return GetClientRect(w,&r) && r.right>=320 && r.bottom>=180;
}

BOOL CALLBACK find_game_window(HWND w, LPARAM out)
{
    if(!game_candidate(w))return TRUE;
    auto& best=*reinterpret_cast<HWND*>(out);
    RECT a{},b{};
    GetClientRect(w,&a);
    if(!best || !GetClientRect(best,&b) || a.right*a.bottom>b.right*b.bottom)best=w;
    return TRUE;
}

std::string mmss(double t)
{
    const int s = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}

struct Canvas {
    int w = 0, h = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    uint32_t* px = nullptr;      // BGRA, premultiplied
    HDC mdc = nullptr;           // text mask
    HBITMAP mbmp = nullptr, mold = nullptr;
    uint32_t* mask = nullptr;

    bool resize(int nw, int nh)
    {
        if(nw<=0 || nh<=0)return false;
        if (nw == w && nh == h) return true;
        free();
        w = nw;
        h = nh;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
        old = (HBITMAP)SelectObject(dc, bmp);
        mdc = CreateCompatibleDC(screen);
        mbmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&mask), nullptr, 0);
        mold = (HBITMAP)SelectObject(mdc, mbmp);
        ReleaseDC(nullptr, screen);
        if(!px || !mask || !old || !mold){free();return false;}
        return true;
    }
    void free()
    {
        if (dc) { if(old)SelectObject(dc, old); DeleteDC(dc); }
        if (mdc) { if(mold)SelectObject(mdc, mold); DeleteDC(mdc); }
        if(bmp)DeleteObject(bmp);
        if(mbmp)DeleteObject(mbmp);
        bmp=mbmp=old=mold=nullptr;
        dc = mdc = nullptr;
        px = mask = nullptr;
        w = h = 0;
    }
};

// Premultiplied "over" of color (r,g,b) with alpha a (0..1).
inline void blend(uint32_t& d, float r, float g, float b, float a)
{
    if (a <= 0.f) return;
    const float ia = 1.f - a;
    const float db = (float)(d & 0xFF), dg = (float)((d >> 8) & 0xFF), dr = (float)((d >> 16) & 0xFF),
                da = (float)(d >> 24);
    const uint32_t ob = (uint32_t)std::lround(b * a * 255.f + db * ia);
    const uint32_t og = (uint32_t)std::lround(g * a * 255.f + dg * ia);
    const uint32_t orr = (uint32_t)std::lround(r * a * 255.f + dr * ia);
    const uint32_t oa = (uint32_t)std::lround(a * 255.f + da * ia);
    d = ob | og << 8 | orr << 16 | oa << 24;
}

// Plain filled rectangle (r,g,b,a 0..1), clipped to the canvas.
void fill_rect(Canvas& c, float x, float y, float w, float h, float r, float g, float b, float a)
{
    const int x0 = std::max(0, (int)std::lround(x)), y0 = std::max(0, (int)std::lround(y));
    const int x1 = std::min(c.w, (int)std::lround(x + w)), y1 = std::min(c.h, (int)std::lround(y + h));
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) blend(c.px[yy * c.w + xx], r, g, b, a);
}

// The "Now playing" card's cover: the picture fitted into its square (aspect kept, centred), bilinear.
void blit_cover(Canvas& c, const hud::Card& card, float fade)
{
    const CoverImage* img = card.art;
    if (!img || img->w <= 0 || img->h <= 0 || img->rgba.size() < (size_t)img->w * img->h * 4) return;
    if (card.art_w < 1.f || card.art_h < 1.f) return;
    const float k = std::min(card.art_w / img->w, card.art_h / img->h);
    const float dw = img->w * k, dh = img->h * k;
    const float ox = card.art_x + (card.art_w - dw) * .5f, oy = card.art_y + (card.art_h - dh) * .5f;
    const int x0 = std::max(0, (int)std::floor(ox)), x1 = std::min(c.w, (int)std::ceil(ox + dw));
    const int y0 = std::max(0, (int)std::floor(oy)), y1 = std::min(c.h, (int)std::ceil(oy + dh));
    auto at = [&](int xx, int yy, int ch) { return (float)img->rgba[((size_t)yy * img->w + xx) * 4 + ch]; };
    for (int y = y0; y < y1; ++y) {
        const float fy = (y + .5f - oy) / dh * img->h - .5f;
        const int ya = std::clamp((int)std::floor(fy), 0, img->h - 1), yb = std::min(ya + 1, img->h - 1);
        const float ty = std::clamp(fy - ya, 0.f, 1.f);
        for (int x = x0; x < x1; ++x) {
            const float fx = (x + .5f - ox) / dw * img->w - .5f;
            const int xa = std::clamp((int)std::floor(fx), 0, img->w - 1), xb = std::min(xa + 1, img->w - 1);
            const float tx = std::clamp(fx - xa, 0.f, 1.f);
            float v[4];
            for (int ch = 0; ch < 4; ++ch)
                v[ch] = ((at(xa, ya, ch) * (1 - tx) + at(xb, ya, ch) * tx) * (1 - ty) +
                         (at(xa, yb, ch) * (1 - tx) + at(xb, yb, ch) * tx) * ty) / 255.f;
            blend(c.px[y * c.w + x], v[0], v[1], v[2], v[3] * fade);
        }
    }
}

std::wstring hud_text(const std::string& s){
    std::wstring w(s.size(),0);
    if(!s.empty())w.resize(MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),int(w.size())));
    return w;
}
// Text size with a font, measured on a scratch DC.
SIZE text_extent(HFONT font, const std::string& t)
{
    SIZE sz{};
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ of = SelectObject(dc, font);
    const auto str=hud_text(t);
    GetTextExtentPoint32W(dc,str.data(),int(str.size()),&sz);
    SelectObject(dc, of);
    DeleteDC(dc);
    return sz;
}

// A see-through, click-through window on top of the game (the bars' fallback when VISE does not draw).
HWND make_layer_window(const wchar_t* cls)
{
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls, L"",
                           WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

bool present(HWND wnd, Canvas& c, int x, int y, BYTE opacity=255)
{
    POINT dst{x, y}, src{0, 0};
    SIZE size{c.w, c.h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, opacity, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    const bool ok=UpdateLayeredWindow(wnd,screen,&dst,&size,c.dc,&src,0,&bf,ULW_ALPHA)!=FALSE;
    const auto error=ok?0:GetLastError();
    ReleaseDC(nullptr, screen);
    if(!ok && g_log){
        static uint64_t retry_log=0;
        if(GetTickCount64()>=retry_log){
            retry_log=GetTickCount64()+10000;
            g_log("radio HUD: window update failed (%lu); retrying",error);
        }
    }
    return ok;
}

// Draws text through a grayscale mask (GDI can't write alpha): soft shadow, then the color r,g,b
// (or the grey `shade`, without the shadow when `shadow` is false).
void text(Canvas& c, HFONT font, const std::string& s, int x, int y, int align, float fade = 1.f, float shade = 1.f,
          bool shadow = true, float r = 1.f, float g = 1.f, float b = 1.f)
{
    memset(c.mask, 0, (size_t)c.w * c.h * 4);
    HGDIOBJ of = SelectObject(c.mdc, font);
    SetBkMode(c.mdc, TRANSPARENT);
    SetTextColor(c.mdc, RGB(255, 255, 255));
    SIZE sz{};
    const auto str=hud_text(s);
    GetTextExtentPoint32W(c.mdc,str.data(),int(str.size()),&sz);
    const int tw = (int)sz.cx, th = (int)sz.cy;
    const int tx = align == 1 ? x - tw : align == 2 ? x - tw / 2 : x;
    const int ty = y - th / 2;
    TextOutW(c.mdc,tx,ty,str.data(),int(str.size()));
    SelectObject(c.mdc, of);
    const int sh = std::max(1, th / 14);   // shadow offset
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        const int ox = pass == 0 ? sh : 0, oy = pass == 0 ? sh : 0;
        const float v = pass == 0 ? 0.f : shade, k = (pass == 0 ? 0.6f : 1.f) * fade;
        const float cr = pass == 0 ? 0.f : v * r, cg = pass == 0 ? 0.f : v * g, cb = pass == 0 ? 0.f : v * b;
        for (int yy = std::max(0, ty); yy < std::min(c.h, ty + th); ++yy) {
            const int dy = yy + oy;
            if (dy < 0 || dy >= c.h) continue;
            for (int xx = std::max(0, tx); xx < std::min(c.w, tx + tw); ++xx) {
                const int dx = xx + ox;
                if (dx < 0 || dx >= c.w) continue;
                const uint32_t m = c.mask[yy * c.w + xx];
                const uint32_t cov = std::max({m & 0xFF, (m >> 8) & 0xFF, (m >> 16) & 0xFF});
                if (cov) blend(c.px[dy * c.w + dx], cr, cg, cb, k * cov / 255.f);
            }
        }
    }
}

const menu::StockFaces& hud_assets()
{
    static const menu::StockFaces assets(menu::stock_local_theme(true));
    return assets;
}

void draw_glyph(Canvas& canvas,HFONT font,const hud::Glyph& g)
{
    const auto& icons=hud_assets();
    if(g.image && icons.draw_prompt(canvas.dc,int(g.x+(g.w-g.h)*.5f+.5f),int(g.y+.5f),int(g.h+.5f),g.image,3,255)){
        GdiFlush();
        return;
    }
    hud::keycap(g,[&](float x,float y,float w,float h,float shade,float radius){
        if(radius<=0){fill_rect(canvas,x,y,w,h,shade,shade,shade,1);return;}
        const float r=std::min({radius,w*.5f,h*.5f});
        for(int j=std::max(0,int(y));j<std::min(canvas.h,int(std::ceil(y+h)));++j){
            const float dy=std::max(0.f,std::abs(j+.5f-y-h*.5f)-h*.5f+r);
            for(int i=std::max(0,int(x));i<std::min(canvas.w,int(std::ceil(x+w)));++i){
                const float dx=std::max(0.f,std::abs(i+.5f-x-w*.5f)-w*.5f+r);
                const float alpha=std::clamp(r+.5f-std::sqrt(dx*dx+dy*dy),0.f,1.f);
                blend(canvas.px[j*canvas.w+i],shade,shade,shade,alpha);
            }
        }
    },[&](float x,float y,const std::string& label){
        text(canvas,font,label,int(x+.5f),int(y+g.th*.5f+.5f),0,1,.08f,false);
    });
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void run()
{
    // Pixel-exact positions regardless of the process DPI mode.
    using SetCtxFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto f = reinterpret_cast<SetCtxFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext")))
        f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GTA6CR_Overlay";
    RegisterClassW(&wc);
    HWND wnd=nullptr, pnl=nullptr, srcw=nullptr, npw=nullptr, lyw=nullptr;
    uint64_t repair_at=0;
    hud::Route last_route=hud::Route::waiting;
    uint64_t report_at=0;
    Canvas pcanvas, scanvas, ncanvas, lcanvas;
    HFONT pfont = nullptr, tfont = nullptr, hfont = nullptr, label_font = nullptr, lyfont = nullptr, lynfont = nullptr;
    int pfont_px = 0, lyfont_px = 0, lyfont_weight = -1, lynfont_px = 0;
    bool lyfont_italic = false, lynfont_italic = false;
    std::wstring lyfont_face;
    bool pvis = false, svis = false, nvis = false, lvis = false;
    std::string pkey, skey, nkey, lkey;

    Canvas canvas;
    HFONT font = nullptr;
    int font_px = 0;
    HWND game = nullptr;
    bool visible = false;
    std::string last_key;

    while (!g_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        // VISE can have its overlay disabled entirely. Reuse this existing
        // window thread when the render callback is absent; the pause service
        // itself checks confirmed pause visibility, tick freshness and ownership.
        const auto frame_now = GetTickCount64();
        const auto bridge_ms = g_bridge_frame_ms.load();
        if (!bridge_ms || frame_now - bridge_ms >= 150)
            if (const auto hook = g_frame_hook.load()) hook();

        OverlayState s;
        uint64_t tick;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            s = g_state;
            tick=g_update_ms;
        }
        const auto now=GetTickCount64();
        if(now>=repair_at || (!game && now+1800>=repair_at)){
            // A runner can recreate its top-level window during a mode switch.
            // Keep the window already found while it still qualifies: a trainer or another mod's own
            // window of the same size made the HUD jump between the two (issue #60).
            const auto next=game && game_candidate(game) ? game : static_cast<HWND>(overlay_game_window());
            if(game!=next){
                game=next;
                pkey.clear();nkey.clear();skey.clear();lkey.clear();last_key.clear();
            }
            auto repair=[&](HWND& window,bool& shown,std::string& key){
                if(window && GetWindowThreadProcessId(window,nullptr)==GetCurrentThreadId())return;
                window=make_layer_window(wc.lpszClassName);
                shown=false;
                key.clear();
            };
            repair(wnd,visible,last_key);repair(pnl,pvis,pkey);
            repair(srcw,svis,skey);repair(npw,nvis,nkey);repair(lyw,lvis,lkey);
            if(g_log && (!repair_at || !wnd || !pnl || !srcw || !npw || !lyw))
                g_log("radio HUD: overlay windows bar=%d controls=%d note=%d track=%d lyric=%d",
                      !!wnd,!!pnl,!!srcw,!!npw,!!lyw);
            repair_at=now+2000;
        }
        if(game && !game_candidate(game))game=nullptr;
        DWORD fg_pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &fg_pid);
        RECT rc{};
        POINT org{0, 0};
        const bool have = game && GetClientRect(game, &rc) && ClientToScreen(game, &org) && rc.right > 0 && rc.bottom > 0;
        // Volume bar: fully visible for vol_hold_s after a change, then fades out over 0.5 s.
        float vol_k = 0.f;
        if (s.vol_ms) {
            const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
            vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
        }
        const float reveal=s.wheel_fade.sample(GetTickCount64());
        const BYTE opacity=BYTE(std::lround(reveal*255.f));
        const bool song = s.show && s.len_s > 0;
        const auto drawn=g_bridge_frame_ms.load();
        const auto route=hud::route(now,drawn,tick);
        if(route!=last_route && g_log && now>=report_at){
            g_log("radio HUD: renderer=%s%s",route==hud::Route::bridge?"VISE":
                  route==hud::Route::waiting?"waiting for game":"window",
                  drawn && route==hud::Route::layers?" (VISE frames stopped)":"");
            last_route=route;
            report_at=now+1000;
        }
        const bool ingame=route==hud::Route::layers && have && !IsIconic(game) && fg_pid==GetCurrentProcessId();
        const bool show = ingame && wnd && opacity && (song || vol_k > 0);

        // Font for the controls box and the source note, sized to the window.
        if (have) {
            const int cpx = hud::card_px(float(rc.right),float(rc.bottom));
            if (cpx != pfont_px || !pfont || !tfont) {
                if (pfont) DeleteObject(pfont);
                pfont = CreateFontW(-cpx, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    ANTIALIASED_QUALITY, DEFAULT_PITCH, hud_assets().face(1)?hud_assets().face(1):L"Segoe UI Semibold");
                // The theme heading face is already bold. Keep keycap text
                // separate so changing the captions never changes its metrics.
                const auto face=hud_assets().face(2);
                auto condensed=[&](HFONT& handle,float scale){
                    if(handle)DeleteObject(handle);
                    handle=CreateFontW(-int(std::lround(cpx*scale)),0,0,0,face && !hud_assets().bundled[1]?FW_NORMAL:FW_BOLD,0,0,0,
                        DEFAULT_CHARSET,OUT_TT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,
                        face?face:L"Bahnschrift Condensed");
                };
                condensed(label_font,1.15f);
                condensed(hfont,1.28f);
                condensed(tfont,1.38f);
                pfont_px = cpx;
                pkey.clear();
                skey.clear();
                nkey.clear();
            }
        }
        // "Now playing" card: np_hold_s, then a 0.5 s fade.
        float np_k = 0.f;
        if (s.np_ms && !s.np_title.empty()) {
            const float age = (GetTickCount64() - s.np_ms) / 1000.f;
            np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
        }
        const bool playlist=ingame && pnl && pfont && opacity && s.playlist_open && s.playlist && !s.playlist->entries.empty();
        const bool ctl=ingame && pnl && pfont && opacity && s.wheel_open && !s.controls.empty() && !playlist;
        const bool playing=ingame && npw && np_k>0 && pfont && tfont && !playlist;
        HFONT faces[]={label_font?label_font:pfont,tfont,hfont?hfont:tfont,pfont};
        auto measure=[&](hud::Face face,const std::string& t){
                const SIZE sz=text_extent(faces[face],t);
                return hud::Size{float(sz.cx),float(sz.cy)};
            };
        auto cards=hud::layout(s,float(rc.right),float(rc.bottom),ctl,playing,measure);
        if(playlist)cards.controls=hud::playlist_layout(s,float(rc.right),float(rc.bottom),measure);
        auto panel=[&](HWND wnd,Canvas& canvas,const hud::Card& card,std::string& last,float fade){
            const int x=org.x+int(card.x), y=org.y+int(card.y);
            std::string key=std::to_string(x)+","+std::to_string(y)+","+std::to_string(card.w)+","+
                            std::to_string(card.h)+","+std::to_string(int(std::lround(fade*255)));
            for(const auto& t:card.labels)key+="|"+t.text;
            for(const auto& g:card.glyphs)key+="|"+g.key+(g.image?g.image:"");
            if(playlist && wnd==pnl)key+="|playlist:"+std::to_string(s.playlist->revision)+","+
                std::to_string(s.playlist_selected)+","+std::to_string(s.playlist->current)+","+
                std::to_string(s.playlist_focused)+","+std::to_string(s.playlist_loading)+","+
                std::to_string(s.playlist_keyboard)+","+std::to_string(s.xbox_names)+","+
                std::to_string(int(s.playlist_hold_progress*24));
            if(card.art)key+="|art:"+std::to_string(reinterpret_cast<size_t>(card.art));
            if(key==last)return;
            last.clear();
            if(!canvas.resize(int(card.w),int(card.h)))return;
            memset(canvas.px,0,size_t(canvas.w)*canvas.h*4);
            for(const auto& b:card.boxes)fill_rect(canvas,b.x,b.y,b.w,b.h,b.r,b.g,b.b,b.a);
            blit_cover(canvas,card,fade);
            for(const auto& t:card.labels)
                text(canvas,faces[t.face],t.text,int(t.x+.5f),int(t.y+t.height*.5f+.5f),0,1.f,t.shade,false);
            for(const auto& glyph:card.glyphs)draw_glyph(canvas,pfont,glyph);
            if(present(wnd,canvas,x,y,BYTE(std::lround(fade*255))))last=key;
        };
        if (!playing) {
            if (nvis) { ShowWindow(npw, SW_HIDE); nvis = false; nkey.clear(); }
        } else {
            panel(npw,ncanvas,cards.track,nkey,np_k);
            if (!nvis) {
                SetWindowPos(npw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                nvis = true;
            }
        }
        if ((!ctl && !playlist) || cards.controls.w<=0 || cards.controls.h<=0) {
            if (pvis) { ShowWindow(pnl, SW_HIDE); pvis = false; pkey.clear(); }
        } else {
            panel(pnl,pcanvas,cards.controls,pkey,reveal);
            if (!pvis) {
                SetWindowPos(pnl, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                pvis = true;
            }
        }

        // "Source: ..." note above the song bar, 2.5 s then a 0.5 s fade.
        float src_k = 0.f;
        if (s.source_ms && !s.source.empty()) {
            const float age = (GetTickCount64() - s.source_ms) / 1000.f;
            src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
        }
        if(s.wheel_source)src_k*=reveal;
        if (!(ingame && srcw && src_k > 0 && pfont) || (playlist && cards.controls.w>0 && cards.controls.h>0)) {
            if (svis) { ShowWindow(srcw, SW_HIDE); svis = false; skey.clear(); }
        } else {
            const std::string& t = s.source;
            const SIZE ts = text_extent(pfont, t);
            const int w = ts.cx + (int)(ts.cy * 1.2f), h = (int)(ts.cy * 1.5f);
            const float bxs = s.x * rc.right, bws = s.w * rc.right, bys = s.y * rc.bottom;
            const int x = org.x + (int)(bxs + bws / 2 - w / 2.f), y = org.y + (int)(bys - ts.cy * 2.6f);
            const int k = (int)(src_k * 32);
            const std::string key = t + "|" + std::to_string(x) + "," + std::to_string(y) + "|" + std::to_string(k);
            if (key != skey && scanvas.resize(w,h)) {
                memset(scanvas.px, 0, (size_t)w * h * 4);
                fill_rect(scanvas, 0, 0, (float)w, (float)h, 0, 0, 0, 0.55f * src_k);
                text(scanvas, pfont, t, (int)(ts.cy * 0.6f), h / 2, 0, src_k);
                if(present(srcw,scanvas,x,y))skey=key;
                else skey.clear();
            }
            if (!svis) {
                SetWindowPos(srcw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                svis = true;
            }
        }
        // Lyrics: one line in its own click-through window (bottom-centre by default). Drawn even when
        // the radio wheel (and its bar) is closed. The VISE overlay's fonts only carry Latin glyphs, so
        // the line uses GDI, which also renders CJK text.
        const bool lyr = have && !IsIconic(game) && fg_pid == GetCurrentProcessId() && lyw && s.lyric_show &&
                         !s.lyric_text.empty();
        if (!lyr) {
            if (lvis) { ShowWindow(lyw, SW_HIDE); lvis = false; lkey.clear(); }
        } else {
            const std::string& t = s.lyric_text;
            const int lpx = std::max(12, (int)std::lround(rc.bottom * s.lyric_size));
            const bool cjk = std::any_of(t.begin(), t.end(), [](unsigned char c) { return c >= 0x80; });
            std::wstring face = cjk ? std::wstring(L"Microsoft YaHei UI") : std::wstring(L"Segoe UI");
            if (!s.lyric_font.empty()) face = hud_text(s.lyric_font);
            if (lpx != lyfont_px || !lyfont || face != lyfont_face || s.lyric_weight != lyfont_weight ||
                s.lyric_italic != lyfont_italic) {
                if (lyfont) DeleteObject(lyfont);
                lyfont = CreateFontW(-lpx, 0, 0, 0, s.lyric_weight, s.lyric_italic ? TRUE : FALSE, 0, 0, DEFAULT_CHARSET,
                                     OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face.c_str());
                lyfont_px = lpx;
                lyfont_face = face;
                lyfont_weight = s.lyric_weight;
                lyfont_italic = s.lyric_italic;
                lkey.clear();
            }
            const bool note = s.lyric_note;
            if (note && (lpx != lynfont_px || !lynfont || s.lyric_italic != lynfont_italic)) {
                if (lynfont) DeleteObject(lynfont);
                lynfont = CreateFontW(-lpx, 0, 0, 0, FW_NORMAL, s.lyric_italic ? TRUE : FALSE, 0, 0, DEFAULT_CHARSET,
                                      OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                                      L"Segoe UI Symbol");
                lynfont_px = lpx;
                lynfont_italic = s.lyric_italic;
                lkey.clear();
            }
            const SIZE ts = text_extent(lyfont, t);
            const SIZE nts = note ? text_extent(lynfont, "\xE2\x99\xAA") : SIZE{0, 0};
            const int gap = note ? std::max(2, (int)std::lround(lpx * 0.25f)) : 0;
            const int padx = std::max(2, (int)std::lround(lpx * 0.45f)), pady = std::max(1, (int)std::lround(lpx * 0.22f));
            const int w = ts.cx + nts.cx + gap + padx * 2, h = std::max(ts.cy, nts.cy) + pady * 2;
            const int cx = org.x + (int)std::lround(s.lyric_x * rc.right);
            const int ty = org.y + (int)std::lround(s.lyric_y * rc.bottom);
            const int x = cx - w / 2, y = ty;
            const std::string key = t + "|" + std::to_string((int)note) + "|" + std::to_string(x) + "," + std::to_string(y) + "," +
                                    std::to_string(w) + "x" + std::to_string(h) + "|" +
                                    std::to_string((int)s.lyric_color[0]) + "," + std::to_string((int)s.lyric_color[1]) +
                                    "," + std::to_string((int)s.lyric_color[2]) + "," +
                                    std::to_string((int)s.lyric_color[3]) + "|" +
                                    std::to_string((int)s.lyric_bg[0]) + "," + std::to_string((int)s.lyric_bg[1]) + "," +
                                    std::to_string((int)s.lyric_bg[2]) + "," + std::to_string((int)s.lyric_bg[3]) +
                                    "|" + std::to_string((int)s.lyric_shadow);
            if (key != lkey && lcanvas.resize(w, h)) {
                memset(lcanvas.px, 0, (size_t)w * h * 4);
                if (s.lyric_bg[3])
                    fill_rect(lcanvas, 0, 0, (float)w, (float)h, s.lyric_bg[0] / 255.f, s.lyric_bg[1] / 255.f,
                              s.lyric_bg[2] / 255.f, s.lyric_bg[3] / 255.f);
                const float ca = s.lyric_color[3] / 255.f;
                const float cr = s.lyric_color[0] / 255.f, cg = s.lyric_color[1] / 255.f, cb = s.lyric_color[2] / 255.f;
                int tx = padx;
                if (note && nts.cx) {
                    text(lcanvas, lynfont, "\xE2\x99\xAA", tx + nts.cx / 2, h / 2, 2, ca, 1.f, s.lyric_shadow, cr, cg, cb);
                    tx += nts.cx + gap;
                }
                text(lcanvas, lyfont, t, tx + ts.cx / 2, h / 2, 2, ca, 1.f, s.lyric_shadow, cr, cg, cb);
                if (present(lyw, lcanvas, x, y)) lkey = key;
                else lkey.clear();
            }
            if (!lvis) {
                SetWindowPos(lyw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                lvis = true;
            }
        }
        if (!show || (playlist && cards.controls.w>0 && cards.controls.h>0)) {
            if (visible) { ShowWindow(wnd, SW_HIDE); visible = false; last_key.clear(); }
            continue;
        }

        const int sw = rc.right, sh = rc.bottom;
        const float bx = s.x * sw, by = s.y * sh, bw = s.w * sw, bh = std::max(3.f, s.h * sh);
        const int fpx = std::max(12, (int)std::lround(sh * s.text_size));
        if (fpx != font_px || !font) {
            if (font) DeleteObject(font);
            font = CreateFontW(-fpx, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH, hud_assets().face(1)?hud_assets().face(1):L"Segoe UI Semibold");
            font_px = fpx;
        }
        const float vh = std::max(40.f, s.vol_h * sh), vw = std::max(4.f, bh * 1.6f);
        const float vgap = fpx * 0.9f;                       // song bar -> volume bar
        const int pad = fpx * 7;                             // room for the times and the LT / RT prompts
        const int top = fpx;                                 // room above the song bar
        const int ww = (int)std::ceil(bw) + pad * 2;
        const int wh = top + (int)std::ceil(bh + vgap + vh) + fpx * 2;
        const int wx = org.x + (int)std::floor(bx) - pad, wy = org.y + (int)std::floor(by) - top;

        // Redraw only when something visible changed.
        const double pos = song ? std::clamp(s.pos_s, 0.0, s.len_s) : 0.0;
        const int fill_px = song ? (int)std::lround(bw * pos / s.len_s) : 0;
        const int vol_a = (int)(vol_k * 32);
        char key[200];
        snprintf(key, sizeof key, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%08x%08x,%d,%d", wx, wy, ww, wh, song, fill_px, (int)pos,
                 (int)s.len_s, s.vol, vol_a, *reinterpret_cast<const uint32_t*>(s.fill),
                 *reinterpret_cast<const uint32_t*>(s.back), (int)s.xbox_names, (int)s.seek_prompts);
        // Alpha changes even while the song position rounds to the same pixel.
        const std::string frame_key=std::string(key)+","+std::to_string(opacity);
        if (frame_key != last_key) {
            last_key.clear();
            if(!canvas.resize(ww,wh))continue;
            memset(canvas.px, 0, (size_t)ww * wh * 4);
            const float x0 = (float)pad, cy = top + bh / 2.f;
            auto paint=[&](const hud::Box& b){fill_rect(canvas,b.x,b.y,b.w,b.h,b.r,b.g,b.b,b.a);};
            if (song) {
                hud::meter(s,false,x0,float(top),bw,bh,float(pos/s.len_s),1,paint);
                const int gap = std::max(6, fpx / 2);
                const std::string lt = mmss(pos), rt = mmss(s.len_s);
                text(canvas, font, lt, (int)x0 - gap, (int)cy, 1);
                text(canvas, font, rt, (int)(x0 + bw) + gap, (int)cy, 0);
                if(s.seek_prompts && pfont)hud::triggers(s.xbox_names,
                    x0-2*gap-text_extent(font,lt).cx,x0+bw+2*gap+text_extent(font,rt).cx,cy,
                    [&](const std::string& t){
                        const auto sz=text_extent(pfont,t);
                        return hud::Size{float(sz.cx),float(sz.cy)};
                    },[&](const hud::Glyph& g){draw_glyph(canvas,pfont,g);});
            }
            if (vol_a > 0) {
                const float k = vol_a / 32.f;
                const float vx = x0 + bw / 2.f, vtop = top + bh + vgap, vbot = vtop + vh;
                hud::meter(s,true,vx-vw*.5f,vtop,vw,vh,s.vol/100.f,k,paint);
                text(canvas, font, std::to_string(s.vol), (int)vx, (int)(vbot + fpx * 0.9f), 2, k);
            }

            if(present(wnd,canvas,wx,wy,opacity))last_key=frame_key;
        }
        if (!visible) {
            SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            visible = true;
        }
    }
    canvas.free();
    pcanvas.free();
    scanvas.free();
    ncanvas.free();
    lcanvas.free();
    if (font) DeleteObject(font);
    if (pfont) DeleteObject(pfont);
    if (hfont) DeleteObject(hfont);
    if (label_font) DeleteObject(label_font);
    if (tfont) DeleteObject(tfont);
    if (pnl) DestroyWindow(pnl);
    if (srcw) DestroyWindow(srcw);
    if (npw) DestroyWindow(npw);
    if (lyw) DestroyWindow(lyw);
    DestroyWindow(wnd);
    if (lyfont) DeleteObject(lyfont);
    if (lynfont) DeleteObject(lynfont);
}

} // namespace

void* overlay_game_window()
{
    HWND g = nullptr;
    EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&g));
    return g;
}

void overlay_start(LogFn log)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_quit = false;
    g_thread = std::thread(run);
}

void overlay_stop()
{
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
    gta6cr_uninstall_size_watch();
}

void overlay_update(const OverlayState& s)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_state = s;
    g_update_ms=GetTickCount64();
}

} // namespace fm

// ---- drawing through the VISE overlay (render thread) -------------------------------------
namespace {

std::string mmss2(double t)
{
    const int v = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", v / 60, v % 60);
    return b;
}

HWND g_bridge_game = nullptr;
uint32_t g_font_times = 0, g_font_ctl = 0, g_font_np = 0, g_font_head = 0, g_font_labels = 0;   // 0 = the overlay's default font
int g_font_times_px = 0, g_font_ctl_px = 0, g_font_np_px = 0;

// ---- the size VISE's overlay draws at ----------------------------------------------------------
// VISE's overlay draws on the game's swap chain, in its pixels. That isn't always the window's size:
// a runner can present a bigger (or smaller) picture scaled into the window (Nerr follows its own
// output setting), and VISE doesn't tell plugins the size. So, like VISE, we put a hook in the shared
// IDXGISwapChain function table (slot 8, Present) in front of VISE's own: it reads the size of the
// swap chain that is presenting to the game window and hands straight on. Nothing is drawn there.
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
std::atomic<PresentFn> g_prev_present{nullptr};
void** g_sc_vtable = nullptr;
std::atomic<uint32_t> g_sc_w{0}, g_sc_h{0};
std::atomic<unsigned long long> g_sc_ms{0};
std::atomic<HWND> g_sc_game{nullptr};

HRESULT STDMETHODCALLTYPE size_present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    if (const auto hook = fm::g_frame_hook.load()) hook();
    __try {
        DXGI_SWAP_CHAIN_DESC d{};
        const HWND game = g_sc_game.load();
        if (sc && game && SUCCEEDED(sc->GetDesc(&d)) &&
            (d.OutputWindow == game || GetAncestor(d.OutputWindow, GA_ROOT) == game) &&
            d.BufferDesc.Width >= 320 && d.BufferDesc.Height >= 200) {
            g_sc_w = d.BufferDesc.Width;
            g_sc_h = d.BufferDesc.Height;
            g_sc_ms = GetTickCount64();
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    const PresentFn prev = g_prev_present.load();
    return prev ? prev(sc, sync, flags) : S_OK;
}

// Wine's own files carry a mark right after the DOS header.
bool wine_made(const wchar_t* name)
{
    const auto* m = reinterpret_cast<const char*>(GetModuleHandleW(name));
    return m && !std::memcmp(m + 0x40, "Wine builtin DLL", 16);
}

// Wine can run with DXVK's dxgi.dll next to its own d3d11.dll (a setup for Direct3D 12 games). The two don't work
// together: creating the device below crashes the game.
bool mixed_direct3d()
{
    return wine_made(L"d3d11.dll") != wine_made(L"dxgi.dll");
}

void install_size_watch()
{
    if (mixed_direct3d()) {
        if (fm::g_log) fm::g_log("bar: Direct3D 11 and DXGI come from different places here; the bars follow the window");
        return;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"GTA6CustomRadioSizeProbe";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!w) return;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 2;
    d.BufferDesc.Width = 64;
    d.BufferDesc.Height = 64;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = w;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) break;
    }
    if (SUCCEEDED(hr) && sc) {
        void** vt = *reinterpret_cast<void***>(sc);
        DWORD old = 0;
        if (vt[8] == reinterpret_cast<void*>(&size_present)) {
            // Already watching. Taking our own hook as the "previous" Present would make it call itself
            // every frame: a stack overflow at the first frame (issue #86).
        } else if (VirtualProtect(&vt[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            g_prev_present = reinterpret_cast<PresentFn>(vt[8]);
            InterlockedExchangePointer(&vt[8], reinterpret_cast<void*>(&size_present));
            VirtualProtect(&vt[8], sizeof(void*), old, &old);
            g_sc_vtable = vt;
            if (fm::g_log) fm::g_log("bar: watching the swap chain's size (VISE's overlay draws in it)");
        }
    } else if (fm::g_log) {
        fm::g_log("bar: couldn't watch the swap chain's size (0x%08X); the bars follow the window", (unsigned)hr);
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(w);
}

// A clean condensed font from Windows (falls back to the overlay's default font).
uint32_t load_ui_font(const fm::UiBridge* b, int px,const char* theme=nullptr)
{
    if (b->size < offsetof(fm::UiBridge, draw_text_ex) + sizeof(void*) || !b->load_font || !b->draw_text_ex) return 0;
    if(theme)if(const auto id=b->load_font(b->ctx,theme,float(px)))return id;
    const auto fallback=theme && std::string_view(theme).ends_with("heading.ttf")
        ? "fonts/BarlowCondensed-Bold.ttf" : "fonts/Barlow-SemiBold.ttf";
    if(const auto id=b->load_font(b->ctx,fallback,float(px)))return id;
    for (const char* f : {"C:\\Windows\\Fonts\\bahnschrift.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf"}) {
        if (GetFileAttributesA(f) == INVALID_FILE_ATTRIBUTES) continue;
        if (const uint32_t id = b->load_font(b->ctx, f, (float)px)) return id;
    }
    return 0;
}

bool bridge_draw(const fm::UiBridge* b)
{
    if (const auto hook = fm::g_frame_hook.load()) hook();
    fm::OverlayState s;
    {
        std::lock_guard<std::mutex> lk(fm::g_mu);
        s = fm::g_state;
    }
    // Hosts from before the RGBA canvases draw the card without its cover, as before.
    if (b->size < offsetof(fm::UiBridge, draw_canvas) + sizeof(void*) || !b->create_canvas || !b->update_canvas || b->draw_canvas == nullptr)
        s.np_cover.reset();
    if(!b->draw_rect || (!b->draw_text &&
       (b->size<offsetof(fm::UiBridge,draw_text_ex)+sizeof(void*) || !b->draw_text_ex)))return false;
    // VISE reads fonts from its scripts folder only, and only with vise-luau installed. Without them the text comes in a
    // tiny bitmap font. Under Wine the HUD's own windows work well, so they take over.
    static const bool readable = !wine_made(L"ntdll.dll") || load_ui_font(b, 16);
    if (!readable) {
        static std::atomic<bool> said{false};
        if (fm::g_log && !said.exchange(true)) fm::g_log("radio HUD: VISE can't read the HUD's fonts here; the HUD uses its own windows");
        return false;
    }
    if(fm::g_reload_fonts.exchange(false)){
        g_font_times_px=g_font_ctl_px=g_font_np_px=0;
        g_bridge_game=nullptr;
        g_sc_ms=0;
    }
    if (!fm::game_candidate(g_bridge_game)) {
        g_bridge_game = nullptr;
        EnumWindows(fm::find_game_window, reinterpret_cast<LPARAM>(&g_bridge_game));
    }
    RECT rc{};
    if (!g_bridge_game || !GetClientRect(g_bridge_game, &rc) || rc.right <= 0 || rc.bottom <= 0) return false;

    float vol_k = 0.f;
    if (s.vol_ms) {
        const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
        vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
    }
    const float reveal=s.wheel_fade.sample(GetTickCount64());
    vol_k*=reveal;
    bool song = reveal>0 && s.show && s.len_s > 0;
    float src_k = 0.f;
    if (s.source_ms && !s.source.empty()) {
        const float age = (GetTickCount64() - s.source_ms) / 1000.f;
        src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
    }
    if(s.wheel_source)src_k*=reveal;
    const bool playlist=reveal>0.f && s.playlist_open && s.playlist && !s.playlist->entries.empty();
    if(playlist){song=false;vol_k=0;src_k=0;}
    const bool ctl=reveal>0.f && s.wheel_open && !s.controls.empty() && !playlist;
    float np_k = 0.f;
    if (s.np_ms && !s.np_title.empty()) {
        const float age = (GetTickCount64() - s.np_ms) / 1000.f;
        np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
    }
    if(playlist)np_k=0;
    if (!song && vol_k <= 0 && src_k <= 0 && !ctl && !playlist && np_k <= 0) return true;

    // The size VISE's overlay draws at: VISE says so itself (0.6+). Before, the swap chain's size was used, but on
    // runners that render the game larger than its window (a 4K picture in a 1440p window) VISE draws at the
    // window's size, so everything on the right half was off screen (issues #66 and #90). Older VISE: the swap
    // chain's pixels (see install_size_watch), or the window when unknown.
    g_sc_game = g_bridge_game;
    float sw = (float)rc.right, sh = (float)rc.bottom;
    float vw = 0.f, vh = 0.f;
    if (b->size >= offsetof(fm::UiBridge, get_viewport_size) + sizeof(void*) && b->get_viewport_size)
        b->get_viewport_size(b->ctx, &vw, &vh);
    if (vw >= 320.f && vh >= 200.f && vw < 16384.f && vh < 16384.f) {
        sw = vw;
        sh = vh;
    } else if (GetTickCount64() - g_sc_ms.load() < 3000 && g_sc_w.load() && g_sc_h.load()) {
        sw = (float)g_sc_w.load();
        sh = (float)g_sc_h.load();
    }
    {
        static float said_w = 0, said_h = 0;
        if (sw != said_w || sh != said_h) {
            said_w = sw;
            said_h = sh;
            if (fm::g_log)
                fm::g_log("bar: VISE overlay draws at %.0fx%.0f (game window %ldx%ld)", sw, sh, rc.right, rc.bottom);
        }
    }
    const float bx = s.x * sw, by = s.y * sh, bw = s.w * sw, bh = std::max(3.f, s.h * sh);
    auto paint=[&](const fm::hud::Box& v){
        b->draw_rect(b->ctx,v.x,v.y,v.w,v.h,v.r,v.g,v.b,v.a,v.radius);
    };
    const bool can_measure = b->size >= offsetof(fm::UiBridge, measure_text) + sizeof(void*) && b->measure_text;
    const bool has_ex = b->size >= offsetof(fm::UiBridge, draw_text_ex) + sizeof(void*) && b->draw_text_ex;
    // Fonts sized to the window (loaded once per size; usable from the next frame).
    const int times_px = std::max(12, (int)std::lround(sh * s.text_size));
    const int ctl_px = fm::hud::card_px(sw,sh);
    if (times_px != g_font_times_px) { g_font_times_px = times_px; g_font_times = load_ui_font(b, times_px); }
    if (ctl_px != g_font_ctl_px) {
        g_font_ctl_px = ctl_px;
        g_font_ctl = load_ui_font(b,ctl_px,"radio-menu-theme/body.ttf");
        g_font_labels = load_ui_font(b,int(std::lround(ctl_px*1.15f)),"radio-menu-theme/heading.ttf");
        g_font_head = load_ui_font(b,int(std::lround(ctl_px*1.28f)),"radio-menu-theme/heading.ttf");
    }
    const int np_px = std::max(14, (int)std::lround(ctl_px * 1.38f));
    if (np_px != g_font_np_px) { g_font_np_px = np_px; g_font_np = load_ui_font(b,np_px,"radio-menu-theme/heading.ttf"); }
    uint32_t font = g_font_times;
    auto text_size = [&](const std::string& t, float& w, float& h) {
        w = 8.f * (float)t.size();
        h = 16.f;
        if (can_measure) b->measure_text(b->ctx, t.c_str(), font, &w, &h);
    };
    auto put_text = [&](float x, float y, const std::string& t, float r, float g, float bl, float a) {
        if (has_ex && (font || !b->draw_text)) b->draw_text_ex(b->ctx, x, y, t.c_str(), r, g, bl, a, font);
        else if (b->draw_text) b->draw_text(b->ctx, x, y, t.c_str(), r, g, bl, a);
    };
    auto shadow_text = [&](float x, float y, const std::string& t, float a) {
        put_text(x + 2, y + 2, t, 0, 0, 0, 0.6f * a);
        put_text(x, y, t, 1, 1, 1, a);
    };

    auto glyph=[&](const fm::hud::Glyph& g,float left,float top,float fade){
        if(g.image && b->size>=offsetof(fm::UiBridge,draw_image)+sizeof(void*) && b->draw_image){
            const auto path=std::string("radio-menu-theme/prompts/")+g.image+".png";
            if(b->draw_image(b->ctx,path.c_str(),left+g.x+(g.w-g.h)*.5f,top+g.y,g.h,g.h,1,1,1,fade))return;
        }
        fm::hud::keycap(g,[&](float x,float y,float w,float h,float shade,float radius){
            b->draw_rect(b->ctx,left+x,top+y,w,h,shade,shade,shade,fade,radius);
        },[&](float x,float y,const std::string& label){
            put_text(left+x,top+y,label,.08f,.08f,.12f,fade);
        });
    };
    if (song) {
        const double pos = std::clamp(s.pos_s, 0.0, s.len_s);
        fm::hud::meter(s,false,bx,by,bw,bh,float(pos/s.len_s),reveal,paint);
        const std::string l = mmss2(pos), r = mmss2(s.len_s);
        float lw, lh, rw, rh;
        text_size(l, lw, lh);
        text_size(r, rw, rh);
        const float gap = std::max(8.f, lh * 0.5f), cy = by + bh / 2;
        shadow_text(bx - gap - lw, cy - lh / 2, l, reveal);
        shadow_text(bx + bw + gap, cy - rh / 2, r, reveal);
        if(s.seek_prompts){
            font=g_font_ctl;
            fm::hud::triggers(s.xbox_names,bx-2*gap-lw,bx+bw+2*gap+rw,cy,
                [&](const std::string& t){
                    float w,h;
                    text_size(t,w,h);
                    return fm::hud::Size{w,h};
                },[&](const fm::hud::Glyph& g){glyph(g,0,0,reveal);});
            font=g_font_times;
        }
    }
    if(ctl || playlist || np_k>0){
        const uint32_t faces[]={g_font_labels?g_font_labels:g_font_ctl,g_font_np?g_font_np:g_font_ctl,
                                g_font_head?g_font_head:g_font_ctl,g_font_ctl};
        auto measure=[&](fm::hud::Face face,const std::string& t){
                font=faces[face];
                float w,h;
                text_size(t,w,h);
                return fm::hud::Size{w,h};
            };
        auto cards=fm::hud::layout(s,sw,sh,ctl,np_k>0,measure);
        if(playlist)cards.controls=fm::hud::playlist_layout(s,sw,sh,measure);
        auto cover=[&](const fm::hud::Card& card,float fade){
            const fm::CoverImage* img=card.art;
            if(!img || img->w<=0 || img->h<=0 || card.art_w<1.f || card.art_h<1.f)return;
            if(b->size<offsetof(fm::UiBridge,draw_canvas)+sizeof(void*) || !b->create_canvas || !b->update_canvas || !b->draw_canvas)return;
            static uint32_t canvas_id=0;
            static const void* uploaded=nullptr;
            static int cw=0,ch=0;
            if(img->w!=cw || img->h!=ch){
                if(canvas_id && b->destroy_canvas)b->destroy_canvas(b->ctx,canvas_id);
                canvas_id=b->create_canvas(b->ctx,(uint32_t)img->w,(uint32_t)img->h);
                cw=img->w;ch=img->h;uploaded=nullptr;
            }
            if(canvas_id && uploaded!=img){
                if(b->update_canvas(b->ctx,canvas_id,img->rgba.data(),img->rgba.size(),(uint32_t)img->w*4))uploaded=img;
            }
            if(!canvas_id || uploaded!=img)return;
            const float k=std::min(card.art_w/img->w,card.art_h/img->h);
            const float dw=img->w*k,dh=img->h*k;
            b->draw_canvas(b->ctx,canvas_id,card.x+card.art_x+(card.art_w-dw)*.5f,
                           card.y+card.art_y+(card.art_h-dh)*.5f,dw,dh,1,1,1,fade);
        };
        auto panel=[&](const fm::hud::Card& card,float fade){
            for(const auto& box:card.boxes)
                b->draw_rect(b->ctx,card.x+box.x,card.y+box.y,box.w,box.h,box.r,box.g,box.b,box.a*fade,box.radius);
            cover(card,fade);
            for(const auto& t:card.labels){
                font=faces[t.face];
                put_text(card.x+t.x,card.y+t.y,t.text,t.shade,t.shade,t.shade,fade);
            }
            font=g_font_ctl;
            for(const auto& g:card.glyphs)glyph(g,card.x,card.y,fade);
        };
        if((ctl || playlist) && cards.controls.w>0 && cards.controls.h>0)panel(cards.controls,reveal);
        if(np_k>0)panel(cards.track,np_k);
        font=g_font_times;
    }
    if (src_k > 0) {
        const std::string& t = s.source;
        float w, h;
        text_size(t, w, h);
        const float px = bx + bw / 2 - w / 2 - h * 0.6f, py = by - h * 2.6f;
        b->draw_rect(b->ctx, px, py, w + h * 1.2f, h * 1.5f, 0, 0, 0, 0.55f * src_k, h * 0.4f);
        shadow_text(px + h * 0.6f, py + h * 0.25f, t, src_k);
    }
    if (vol_k > 0) {
        float tw, th;
        text_size("100", tw, th);
        const float vh = std::max(40.f, s.vol_h * sh), vw = std::max(4.f, bh * 1.6f);
        const float vx = bx + bw / 2 - vw / 2, vtop = by + bh + th * 0.9f;
        fm::hud::meter(s,true,vx,vtop,vw,vh,s.vol/100.f,vol_k,paint);
        const std::string v = std::to_string(s.vol);
        float w, h;
        text_size(v, w, h);
        shadow_text(vx + vw / 2 - w / 2, vtop + vh + th * 0.3f, v, vol_k);
    }
    return true;
}

} // namespace

// One watch for the whole plugin: VISE's HUD and vise-luau's bridge can both ask for it (issue #86).
void install_size_watch_once()
{
    static std::atomic<bool> started{false};
    if (!started.exchange(true)) std::thread(install_size_watch).detach();
}

void gta6cr_uninstall_size_watch()
{
    // Only take the hook out if nothing has replaced it since (VISE puts its own entry back itself).
    if (!g_sc_vtable) return;
    DWORD old = 0;
    if (VirtualProtect(&g_sc_vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        InterlockedCompareExchangePointer(&g_sc_vtable[8], reinterpret_cast<void*>(g_prev_present.load()),
                                          reinterpret_cast<void*>(&size_present));
        VirtualProtect(&g_sc_vtable[8], sizeof(void*), old, &old);
    }
    g_sc_vtable = nullptr;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_set_ui_bridge(const fm::UiBridge* bridge)
{
    // First call comes from VISE; a second one (depth 1) comes back from a plugin we passed it to.
    const int d = fm::g_depth;
    if (d == 0) {
        if (bridge && bridge->size < offsetof(fm::UiBridge, draw_line)) return 1;   // too old to use
        fm::g_luau_bound = bridge != nullptr;
        fm::g_bridge = bridge;
        fm::g_reload_fonts=true;
        fm::g_bridge_frame_ms=0;
        if (fm::g_log) fm::g_log("radio HUD: VISE overlay %s", bridge ? "bound" : "cleared");
        if (bridge) install_size_watch_once();
    }
    fm::SetBridgeFn sets[8];
    fm::DispatchFn disps[8];
    const int n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = sets[d](bridge);
        --fm::g_depth;
    }
    return d == 0 ? 0 : r;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_dispatch_ui(int overlay_open)
{
    const int d = fm::g_depth;
    if (d == 0) {
        if (const fm::UiBridge* b = fm::g_bridge.load()) {
            __try {
                const bool ok=bridge_draw(b);
                if(fm::g_bridge.load()==b)fm::g_bridge_frame_ms=ok?GetTickCount64():0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                fm::g_bridge_frame_ms=0;
            }
        }
    }
    static fm::SetBridgeFn sets[8];
    static fm::DispatchFn disps[8];
    static int n = -1;
    if (n < 0) n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = disps[d](overlay_open);
        --fm::g_depth;
    }
    return r;
}

// ---- VISE 0.5+: a HUD draw callback of our own ------------------------------------------------
// VISE 0.4 / 0.5 hand the Luau UI bridge only to vise-luau.asi, so the mod never got it and drew in
// separate always-on-top windows (which a fullscreen game, or KWin under Linux, hides). With the
// "overlay_draw" capability (ABI 1.4) the mod registers its own per-frame HUD callback and takes the
// same draw bridge from vise_core.dll. The build SDK is ABI 1.1, so the 1.4 slots are read by offset.
namespace fm {
namespace {
using HudFn = void(VISE_CALL*)(void*, const void*);
struct HudOps {
    vise_status_t(VISE_CALL* add)(void*, HudFn, void*, vise_handle_t*);
    vise_status_t(VISE_CALL* remove)(void*, vise_handle_t);
};
constexpr size_t kHudOffset = 152;   // ABI 1.4, Windows x64: register_hud, then unregister_hud
UiBridge g_core_bridge{};
std::atomic<bool> g_core_tried{false};
void* g_hud_ctx = nullptr;
HudOps g_hud_ops{};
vise_handle_t g_hud{};

const UiBridge* core_bridge()
{
    if (g_core_bridge.size) return &g_core_bridge;
    if (g_core_tried.exchange(true)) return nullptr;
    using GetFn = int(VISE_CALL*)(void*, uint32_t);
    GetFn get = nullptr;
    if (HMODULE core = GetModuleHandleW(L"vise_core.dll")) get = reinterpret_cast<GetFn>(GetProcAddress(core, "vise_core_get_ui_bridge"));
    if (!get) {   // another file name: find the module that exports it
        HMODULE mods[512] = {};
        DWORD needed = 0;
        if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed))
            for (DWORD i = 0; i < needed / sizeof(HMODULE) && !get; ++i)
                get = reinterpret_cast<GetFn>(GetProcAddress(mods[i], "vise_core_get_ui_bridge"));
    }
    UiBridge b{};
    if (!get || !get(&b, sizeof b) || b.size < offsetof(UiBridge, draw_line) || !b.draw_rect) {
        if (g_log) g_log("radio HUD: VISE's draw bridge isn't available; the HUD uses its own windows");
        return nullptr;
    }
    g_core_bridge = b;
    g_bridge = &g_core_bridge;
    g_reload_fonts = true;
    if (g_log) g_log("radio HUD: VISE overlay bound (HUD callback)");
    install_size_watch_once();
    return &g_core_bridge;
}

void VISE_CALL hud_frame(void*, const void*)
{
    if (g_luau_bound.load()) return;   // vise-luau forwards its bridge and calls the draw itself
    const UiBridge* b = core_bridge();
    if (!b) return;
    __try {
        const bool ok = bridge_draw(b);
        g_bridge_frame_ms = ok ? GetTickCount64() : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_bridge_frame_ms = 0;
    }
}
} // namespace

void overlay_bind_vise_hud(const vise_host_api_v1* host)
{
    if (!host || host->abi_major != 1 || host->abi_minor < 4 || host->size < kHudOffset + sizeof(HudOps) ||
        !host->query_capability)
        return;
    int32_t present = 0;
    if (host->query_capability(host->ctx, {"overlay_draw", 12}, &present) != VISE_OK || !present) return;
    HudOps ops{};
    std::memcpy(&ops, reinterpret_cast<const unsigned char*>(host) + kHudOffset, sizeof ops);
    if (!ops.add || !ops.remove) return;
    if (ops.add(host->ctx, &hud_frame, nullptr, &g_hud) != VISE_OK) {
        if (g_log) g_log("radio HUD: VISE refused the HUD callback; the HUD uses its own windows");
        return;
    }
    g_hud_ctx = host->ctx;
    g_hud_ops = ops;
}

void overlay_unbind_vise_hud()
{
    if (g_hud_ops.remove && g_hud.id) g_hud_ops.remove(g_hud_ctx, g_hud);
    g_hud = {};
    g_hud_ops = {};
    if (g_bridge.load() == &g_core_bridge) g_bridge = nullptr;
}
} // namespace fm
