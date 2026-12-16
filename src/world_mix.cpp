// world_mix.cpp  --  see world_mix.hpp.
//
// Found in game_scarlett_master.exe (1.0.2.1):
//   +0x195F6C0 station* pick_for_genre(radio* obj, genre* wanted)          a driver's taste
//   +0x7AF4E0  station* pick_from_list(radio* obj, list* weighted, bool)   a place's genre list
//   +0x9C9040  station* station_by_hash(radio* obj, uint32 hash)          hash 0xEBE23568 = any station
//   A driver with no taste ("unspecified") and the 0xEBE23568 hash both draw a random wheel station,
//   whatever its genre: that is how Custom got picked "by chance" before it had a genre.
// All three start with whole instructions in their first 5 bytes and no rip-relative code (pushes; the
// third push rsi / sub rsp,20h), so those bytes move to a trampoline unchanged; the jump to the detour
// goes through a stub near the game image. The 5-byte jump is written in one 8-byte store (the
// functions are 16-byte aligned), so a game thread running the function meanwhile never sees half of it.
// One place asks every frame (game+0x7ABC36, the sound emitter setup); see roll().

#include "world_mix.hpp"
#include "wheel_inject.hpp"
#include "wheel_probe.hpp"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

namespace fm {
namespace {

constexpr uintptr_t kPickGenreRva = 0x195F6C0;
constexpr uint8_t kPickGenreBytes[8] = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53};   // push r15/r14/rsi/rdi/rbp/rbx
constexpr uintptr_t kPickListRva = 0x7AF4E0;
constexpr uint8_t kPickListBytes[8] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41};   // push rbp/r15/r14/r13/r12
constexpr uintptr_t kByHashRva = 0x9C9040;
constexpr uint8_t kByHashBytes[9] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x81, 0xFA, 0x68, 0x35};   // push rsi; sub rsp,20h; cmp edx,..
constexpr uint32_t kAnyStationHash = 0xEBE23568u;
constexpr int kStolen = 5;

bool rd(const void* a, void* out, size_t n)
{
    if ((uintptr_t)a < 0x10000) return false;
    __try { memcpy(out, a, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

using PickGenreFn = uint64_t (*)(uint64_t obj, uint64_t genre);
using PickListFn = uint64_t (*)(uint64_t obj, uint64_t list, uint64_t flag);
using ByHashFn = uint64_t (*)(uint64_t obj, uint32_t hash);
PickGenreFn g_orig_genre = nullptr;
PickListFn g_orig_list = nullptr;
ByHashFn g_orig_hash = nullptr;

enum class Mode { genre, none, any };
std::atomic<Mode> g_mode{Mode::genre};
std::atomic<int> g_share{10};
std::atomic<int> g_car_share{-1}, g_place_share{-1};   // -1: g_share

int share_for(bool place)
{
    const int s = (place ? g_place_share : g_car_share).load();
    return s < 0 ? g_share.load() : s;
}

struct Hook {
    uint8_t* target = nullptr;
    uint8_t saved[kStolen] = {};
};
Hook g_hook_genre, g_hook_list, g_hook_hash;
uint8_t* g_page = nullptr;

std::mutex g_mu;   // roll()'s table

uint64_t mix64(uint64_t x)
{
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Share decision: a fresh roll for each pick, but the same answer while the same asker (calling code,
// its argument and the station the game chose) keeps asking within 2 seconds: some places ask every frame.
bool roll(uint64_t key, int share)
{
    struct Seen { uint64_t key; uint64_t tick; bool custom; };
    static Seen s_seen[64] = {};
    static uint64_t s_rng = GetTickCount64() ^ 0x5DEECE66Dull;
    const uint64_t now = GetTickCount64();
    std::lock_guard<std::mutex> lk(g_mu);
    Seen* oldest = &s_seen[0];
    for (Seen& s : s_seen) {
        if (s.key == key && s.tick && now - s.tick < 2000) { s.tick = now; return s.custom; }
        if (s.tick < oldest->tick) oldest = &s;
    }
    s_rng = mix64(s_rng);
    *oldest = {key, now, (int)(s_rng % 100) < share};
    return oldest->custom;
}

// The mode applied to one pick. again() asks the game once more; who/what identify the asker.
template <class Again>
uint64_t apply(uint64_t st, Again again, uint64_t who, uint64_t what, bool place)
{
    const Mode mode = g_mode;
    if (mode == Mode::genre) return st;
    const uint64_t custom = (uint64_t)wheel_clone();
    if (!custom) return st;
    for (int i = 0; i < 8 && st == custom; ++i) st = again();
    if (st == custom) st = 0;   // nothing but Custom came up: no station, like an empty pick
    // Hand the game Custom only while it is really in the station list (it can drop out until re-added).
    if (mode == Mode::any && st && roll(mix64(who * 31 + mix64(what) + mix64(st)), share_for(place)) && wheel_custom_on_wheel())
        st = custom;
    return st;
}

uint64_t detour_genre(uint64_t obj, uint64_t genre)
{
    const uint64_t st = g_orig_genre(obj, genre);
    return apply(st, [&] { return g_orig_genre(obj, genre); }, (uint64_t)_ReturnAddress(), genre, false);
}

uint64_t detour_list(uint64_t obj, uint64_t list, uint64_t flag)
{
    const uint64_t st = g_orig_list(obj, list, flag);
    return apply(st, [&] { return g_orig_list(obj, list, flag); }, (uint64_t)_ReturnAddress(), list, true);
}

uint64_t detour_hash(uint64_t obj, uint32_t hash)
{
    const uint64_t st = g_orig_hash(obj, hash);
    if (hash != kAnyStationHash) return st;   // a named station (Custom included) stays what was asked
    return apply(st, [&] { return g_orig_hash(obj, hash); }, (uint64_t)_ReturnAddress(), hash, false);
}

uint8_t* alloc_near(uint8_t* where)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    for (uintptr_t step = 1; step < 0x7000; ++step) {
        const uintptr_t at = ((uintptr_t)where & ~(gran - 1)) - step * gran;
        if (void* p = VirtualAlloc((void*)at, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))
            return (uint8_t*)p;
    }
    return nullptr;
}

void put_abs_jmp(uint8_t* at, uint64_t to)
{
    at[0] = 0xFF; at[1] = 0x25;
    memset(at + 2, 0, 4);
    memcpy(at + 6, &to, 8);
}

// Replace the first 5 bytes at an 8-byte aligned address in one store (bytes 5-7 stay as they are).
void write5(uint8_t* at, const uint8_t* bytes)
{
    volatile LONG64* p = reinterpret_cast<volatile LONG64*>(at);
    LONG64 cur = *p, next;
    do {
        next = cur;
        memcpy(&next, bytes, kStolen);
    } while (InterlockedCompareExchange64(p, next, cur) != cur && ((cur = *p), true));
    FlushInstructionCache(GetCurrentProcess(), at, 8);
}

// Trampoline at page+off (stolen bytes, jump back), stub at page+off+32 (jump to the detour), then
// the 5-byte jump at the target. Returns the trampoline, or null.
uint8_t* hook(Hook& h, uint8_t* target, size_t off, void* detour)
{
    uint8_t* tramp = g_page + off;
    memcpy(tramp, target, kStolen);
    put_abs_jmp(tramp + kStolen, (uint64_t)(uintptr_t)(target + kStolen));
    uint8_t* stub = tramp + 32;
    put_abs_jmp(stub, (uint64_t)(uintptr_t)detour);
    const int64_t rel = (int64_t)(stub - (target + 5));
    if (rel > INT32_MAX || rel < INT32_MIN) return nullptr;
    if ((uintptr_t)target & 7) return nullptr;   // the one-store write below needs 8-byte alignment
    uint8_t patch[kStolen] = {0xE9};
    const int32_t r32 = (int32_t)rel;
    memcpy(patch + 1, &r32, 4);
    DWORD old = 0;
    if (!VirtualProtect(target, 8, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy(h.saved, target, kStolen);
    write5(target, patch);
    DWORD tmp;
    VirtualProtect(target, 8, old, &tmp);
    h.target = target;
    return tramp;
}

void unhook(Hook& h)
{
    if (!h.target) return;
    DWORD old = 0;
    if (VirtualProtect(h.target, 8, PAGE_EXECUTE_READWRITE, &old)) {
        write5(h.target, h.saved);
        DWORD tmp;
        VirtualProtect(h.target, 8, old, &tmp);
    }
    h.target = nullptr;   // the trampoline page stays: a call may still be running through it
}

bool install(LogFn L)
{
    if (g_hook_genre.target) return true;
    static bool s_failed = false;
    if (s_failed) return false;
    s_failed = true;
    uint8_t* base = find_game_base();
    if (!base) { s_failed = false; return false; }
    uint8_t a[8] = {}, b[8] = {}, h[sizeof kByHashBytes] = {};
    if (!rd(base + kPickGenreRva, a, 8) || memcmp(a, kPickGenreBytes, 8) != 0 ||
        !rd(base + kPickListRva, b, 8) || memcmp(b, kPickListBytes, 8) != 0 ||
        !rd(base + kByHashRva, h, sizeof h) || memcmp(h, kByHashBytes, sizeof h) != 0) {
        L("world mix: the game's station pickers are not where expected; world_genre none/any off");
        return false;
    }
    if (!g_page) g_page = alloc_near(base);
    if (!g_page) { L("world mix: no memory near the game; world_genre none/any off"); return false; }
    uint8_t* t1 = hook(g_hook_genre, base + kPickGenreRva, 0, (void*)&detour_genre);
    if (t1) g_orig_genre = reinterpret_cast<PickGenreFn>(t1);
    uint8_t* t2 = t1 ? hook(g_hook_list, base + kPickListRva, 64, (void*)&detour_list) : nullptr;
    if (t2) g_orig_list = reinterpret_cast<PickListFn>(t2);
    uint8_t* t3 = t2 ? hook(g_hook_hash, base + kByHashRva, 128, (void*)&detour_hash) : nullptr;
    if (t3) g_orig_hash = reinterpret_cast<ByHashFn>(t3);
    if (!t1 || !t2 || !t3) {
        unhook(g_hook_list);
        unhook(g_hook_genre);
        L("world mix: could not hook the game's station pickers; world_genre none/any off");
        return false;
    }
    return true;
}

} // namespace

uint32_t world_genre_hash(const char* name)
{
    const std::string s = std::string("radio_genre_") + (name ? name : "");
    uint32_t h = 0;
    for (char ch : s) {
        h += (uint8_t)((ch >= 'A' && ch <= 'Z') ? ch - 'A' + 'a' : ch);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

void world_mix_set_policy(LogFn L, const char* world_genre, int share, bool hooks)
{
    std::string name;
    for (const char* p = world_genre ? world_genre : ""; *p; ++p)
        name += (*p >= 'A' && *p <= 'Z') ? char(*p - 'A' + 'a') : *p;
    const Mode mode = (name.empty() || name == "none" || name == "off" || name == "0") ? Mode::none
                    : name == "any" ? Mode::any : Mode::genre;
    g_share = share < 0 ? 0 : share > 100 ? 100 : share;
    if (!hooks) { g_mode = Mode::genre; return; }
    if (mode != Mode::genre && !install(L)) { g_mode = Mode::genre; return; }
    if (g_mode == mode) return;
    g_mode = mode;
    if (mode == Mode::none)
        L("world mix: never: a car or place whose pick lands on Custom picks again (world_genre=none)");
    else if (mode == Mode::any)
        L("world mix: any genre: about %d%% of the stations picked for cars and %d%% for places become Custom "
          "(world_genre=any; fixed stations stay)", share_for(false), share_for(true));
}

void world_mix_set_shares(int cars, int places)
{
    g_car_share = cars < 0 ? -1 : cars > 100 ? 100 : cars;
    g_place_share = places < 0 ? -1 : places > 100 ? 100 : places;
}

void world_mix_uninstall()
{
    unhook(g_hook_hash);
    unhook(g_hook_list);
    unhook(g_hook_genre);
}

} // namespace fm
