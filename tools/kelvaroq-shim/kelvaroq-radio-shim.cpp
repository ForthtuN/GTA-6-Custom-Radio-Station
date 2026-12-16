// ============================================================================
// kelvaroq-radio-shim.dll — Fase 3
//
// Shim VISE <-> ViceHook (Kelvaroq) para que gta6-custom-radio.asi
// (plugin VISE 1.1) funcione bajo el loader Kelvaroq.
//
// Rol:
//   - Se registra como SCRIPT HOOK de Kelvaroq (export kelvaroq_on_title_mapped).
//   - Valida KelvaroqTitleInfo + build del juego (PE coff_timestamp).
//   - Resuelve ViceHook.dll ya cargado (GetModuleHandle + GetProcAddress,
//     NUNCA LoadLibrary) y llena la tabla vise_host_api_v1 (88 B, ABI 1.1).
//   - Registra un script hook (fibra ~50 Hz del game script thread) con
//     scriptRegister(handle=HMODULE propio, cb) y loop for(;;){ work();
//     scriptWait(0); } — el callback NUNCA retorna.
//   - Un worker thread descubre gta6-custom-radio.asi (EnumProcessModulesEx)
//     y llama vise_plugin_init(tabla, info). El worker NUNCA toca natives.
//   - invoke_native mapea a nativeInit/nativePush64/nativeCall (secuencia
//     probada en produccion por Kerosene) y SOLO ejecuta dentro de la fibra
//     de tick (guarda atomica g_in_tick); fuera de ella retorna
//     VISE_ERR_UNAVAILABLE sin ejecutar nada.
//
// Build: ver build.bat (cl.exe x64, /std:c++17 /O2 /LD /W3 /MT).
// Dependencias en runtime: SOLO kernel32 (todo lo demas via GetProcAddress).
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <atomic>

// ----------------------------------------------------------------------------
// ABI VISE 1.1 — copiado textualmente de
// G:/tidal/GTA-6-Custom-Radio-Station/build/sdk-install/include/vise.h
// (el orden/tamano de los campos sale de alli, no de este archivo)
// ----------------------------------------------------------------------------
#define VISE_CALL __cdecl

typedef enum vise_status_t {
    VISE_OK                  = 0,
    VISE_ERR_INVALID_ARG     = 1,
    VISE_ERR_ABI_MISMATCH    = 2,
    VISE_ERR_NOT_SUPPORTED   = 3,
    VISE_ERR_ALREADY_REGISTERED = 4,
    VISE_ERR_OUT_OF_MEMORY   = 5,
    VISE_ERR_NOT_FOUND       = 6,
    VISE_ERR_UNAVAILABLE     = 7,
    VISE_ERR_INTERNAL        = 8
} vise_status_t;

typedef struct vise_str_view {
    const char *data;
    size_t len;
} vise_str_view_t;

typedef struct vise_handle {
    uint32_t id;
    uint32_t generation;
} vise_handle_t;

typedef enum vise_log_level {
    VISE_LOG_TRACE = 0,
    VISE_LOG_DEBUG = 1,
    VISE_LOG_INFO  = 2,
    VISE_LOG_WARN  = 3,
    VISE_LOG_ERROR = 4
} vise_log_level_t;

typedef void (VISE_CALL *vise_tick_fn)(void *user, double dt_seconds);
typedef void (VISE_CALL *vise_ui_fn)(void *user);

#define VISE_NATIVE_MAX_ARGS    32u
#define VISE_NATIVE_MAX_RETURNS 4u

typedef struct vise_native_ctx_v1 {
    uint32_t size;          // sizeof(vise_native_ctx_v1)
    uint32_t arg_count;     // 0..32
    uint32_t return_count;  // host -> plugin: 0..4
    uint32_t flags;         // reservado, debe ser 0
    uint64_t args[VISE_NATIVE_MAX_ARGS];
    uint64_t returns[VISE_NATIVE_MAX_RETURNS];
} vise_native_ctx_v1;

typedef struct vise_host_api_v1 {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;
    void *ctx;

    void (VISE_CALL *log)(void *ctx, vise_log_level_t level, vise_str_view_t message);
    vise_status_t (VISE_CALL *register_tick)(void *ctx, vise_tick_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_tick)(void *ctx, vise_handle_t handle);
    vise_status_t (VISE_CALL *query_capability)(void *ctx, vise_str_view_t name, int32_t *out_present);
    vise_status_t (VISE_CALL *register_ui)(void *ctx, vise_str_view_t tab_name, vise_ui_fn fn, void *user, vise_handle_t *out_handle);
    vise_status_t (VISE_CALL *unregister_ui)(void *ctx, vise_handle_t handle);
    /* --- Appended in ABI 1.1 --- */
    vise_status_t (VISE_CALL *invoke_native)(void *ctx, uint64_t native_hash, vise_native_ctx_v1 *call_ctx);
    vise_status_t (VISE_CALL *invoke_interface)(void *ctx, uint32_t type_id, uint32_t method_slot, vise_native_ctx_v1 *call_ctx);
    vise_status_t (VISE_CALL *resolve_native_name)(void *ctx, vise_str_view_t name, uint64_t *out_hash);
} vise_host_api_v1;

typedef struct vise_plugin_info_v1 {
    uint32_t size;
    uint16_t abi_major;
    uint16_t abi_minor;
    vise_str_view_t name;
    vise_str_view_t version;
    vise_str_view_t author;
} vise_plugin_info_v1;

typedef vise_status_t (VISE_CALL *vise_plugin_entry_fn)(
    const vise_host_api_v1 *host,
    vise_plugin_info_v1 *info);

// Verificaciones de layout (deben dar exactamente lo que espera el plugin):
static_assert(sizeof(vise_host_api_v1)    == 88,  "vise_host_api_v1 debe medir 88 bytes");
static_assert(sizeof(vise_plugin_info_v1) == 56, "vise_plugin_info_v1 debe medir 56 bytes");
static_assert(sizeof(vise_native_ctx_v1)  == 304, "vise_native_ctx_v1 debe medir 304 bytes");
static_assert(offsetof(vise_native_ctx_v1, args)    == 16,  "args en offset 16");
static_assert(offsetof(vise_native_ctx_v1, returns) == 272, "returns en offset 272");

// ----------------------------------------------------------------------------
// Contrato kelvaroq_on_title_mapped (R3b-tick-hooks.md)
// ----------------------------------------------------------------------------
typedef struct KelvaroqTitleInfo {
    uint32_t        struct_size; // 32
    uint32_t        version;     // 1
    void*           image_base;
    uint64_t        image_size;
    const wchar_t*  exe_path;    // UTF-16, valido toda la partida
} KelvaroqTitleInfo;
static_assert(sizeof(KelvaroqTitleInfo) == 32, "KelvaroqTitleInfo debe medir 32 bytes");

// Build objetivo (identica imagen bajo Kelvaroq y LarpNeo):
static const uint32_t kExpectedCoTimestamp = 0x6AF783D4u;
static const uint64_t kExpectedImageSize   = 184995840ull;

// ----------------------------------------------------------------------------
// Estado global
// ----------------------------------------------------------------------------
static HMODULE g_self = nullptr;                 // HMODULE propio (DllMain)
static FILE*   g_log_file = nullptr;             // log junto al DLL (lazy, solo title_mapped)
static std::atomic<bool> g_title_done{false};    // title_mapped se llama 1 sola vez

// Exports de ViceHook.dll (resueltos en title_mapped via GetProcAddress):
struct ViceHookApi {
    void     (__cdecl *scriptRegister)(void *handle, void *cb);
    void     (__cdecl *scriptUnregister)(void *handle);
    void     (__cdecl *scriptWait)(uint64_t ms);
    void     (__cdecl *nativeInit)(uint64_t key);
    void     (__cdecl *nativePush64)(uint64_t arg);
    uint32_t*(__cdecl *nativeCall)(uint64_t hash);   // RAX = buffer global 4xu32 (EFIMERO)
    int      (__cdecl *nativeExists)(uint64_t hash); // 1/0, sin check de thread
};
static ViceHookApi g_vh = {};

// Handoff plugin <-> fibra de tick (atomicos, sin races):
static std::atomic<vise_tick_fn> g_tick_fn{nullptr};
static std::atomic<void*>        g_tick_user{nullptr};
static std::atomic<bool>         g_in_tick{false};   // true solo dentro de fn(user,dt)
static std::atomic<uint64_t>     g_native_calls{0};

// Tabla host estatica (vive para siempre; el plugin la retiene):
static vise_host_api_v1  g_table = {};
static int               g_shim_ctx = 0;  // ctx opaco devuelto al plugin
static vise_plugin_info_v1 g_plugin_info = {};

// ----------------------------------------------------------------------------
// Log propio (archivo junto al DLL, flush por linea)
// ----------------------------------------------------------------------------
static void log_init()
{
    if (g_log_file) return;
    wchar_t path[1200];
    DWORD n = GetModuleFileNameW(g_self, path, 1024);
    if (!n || n >= 1024) return; // no se puede ubicar el DLL: seguimos sin log
    wchar_t *s = wcsrchr(path, L'\\');
    if (!s) s = wcsrchr(path, L'/');
    if (s) s[1] = L'\0';         // deja el directorio con trailing backslash
    wcscat_s(path, L"kelvaroq-radio-shim.log");
    g_log_file = _wfopen(path, L"ab");
    if (g_log_file) {
        char msg[600];
        int m = 0;
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
            "kelvaroq-radio-shim.dll log opened (path=%ls)", path);
        // log_line todavía no puede usarse antes de tiempo: escritura directa
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(g_log_file, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [INFO] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            st.wMilliseconds, msg);
        fflush(g_log_file);
    }
}

static void log_line(const char *tag, const char *msg)
{
    FILE *f = g_log_file;
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[1300];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] %s\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        st.wMilliseconds, tag, msg);
    fwrite(line, 1, strlen(line), f);
    fflush(f); // el juego puede morir de golpe
}

static void logf(const char *tag, const char *fmt, ...)
{
    char msg[1100];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    log_line(tag, msg);
}

#define LOGI(...) logf("INFO",  __VA_ARGS__)
#define LOGW(...) logf("WARN",  __VA_ARGS__)
#define LOGE(...) logf("ERROR", __VA_ARGS__)

static const char *vise_status_name(vise_status_t s)
{
    switch (s) {
    case VISE_OK:                  return "ok";
    case VISE_ERR_INVALID_ARG:     return "invalid_arg";
    case VISE_ERR_ABI_MISMATCH:    return "abi_mismatch";
    case VISE_ERR_NOT_SUPPORTED:   return "not_supported";
    case VISE_ERR_ALREADY_REGISTERED: return "already_registered";
    case VISE_ERR_OUT_OF_MEMORY:   return "out_of_memory";
    case VISE_ERR_NOT_FOUND:       return "not_found";
    case VISE_ERR_UNAVAILABLE:     return "unavailable";
    case VISE_ERR_INTERNAL:        return "internal";
    default:                       return "unknown";
    }
}

// ----------------------------------------------------------------------------
// Slot: log del plugin -> nuestro archivo
// ----------------------------------------------------------------------------
static void __cdecl shim_log(void *, vise_log_level_t level, vise_str_view_t msg)
{
    static const char *kNames[] = { "TRACE", "DEBUG", "INFO", "WARN", "ERROR" };
    int lv = (int)level;
    const char *tag = (lv >= 0 && lv <= 4) ? kNames[lv] : "???";
    char buf[1100];
    size_t len = msg.len;
    if (len > 1024) len = 1024; // view prestada: acotar
    if (msg.data && len) memcpy(buf, msg.data, len);
    buf[len] = '\0';
    log_line(tag, buf);
}

// ----------------------------------------------------------------------------
// Slots: register_tick / unregister_tick (el plugin es dt-based)
// ----------------------------------------------------------------------------
static vise_status_t __cdecl shim_register_tick(void *, vise_tick_fn fn, void *user, vise_handle_t *out)
{
    if (!fn || !out) return VISE_ERR_INVALID_ARG;
    vise_tick_fn expected = nullptr;
    if (!g_tick_fn.compare_exchange_strong(expected, fn, std::memory_order_acq_rel)) {
        LOGW("plugin register_tick llamado dos veces; la segunda se ignora");
        return VISE_ERR_ALREADY_REGISTERED;
    }
    g_tick_user.store(user, std::memory_order_release);
    out->id = 1u;
    out->generation = 1u;
    LOGI("plugin tick registrado (user=%p); la fibra lo tickea con dt en segundos", user);
    return VISE_OK;
}

static vise_status_t __cdecl shim_unregister_tick(void *, vise_handle_t handle)
{
    if (handle.id == 1u && g_tick_fn.exchange(nullptr, std::memory_order_acq_rel) != nullptr) {
        g_tick_user.store(nullptr, std::memory_order_release);
        LOGI("plugin tick desregistrado");
        return VISE_OK;
    }
    return VISE_ERR_NOT_FOUND;
}

// ----------------------------------------------------------------------------
// Slot: query_capability — el plugin exige 'natives' y 'script_tick'
// ----------------------------------------------------------------------------
static vise_status_t __cdecl shim_query_capability(void *, vise_str_view_t name, int32_t *out_present)
{
    if (!out_present) return VISE_ERR_INVALID_ARG;
    char buf[64];
    size_t len = name.len;
    if (len > 63) len = 63; // view prestada: acotar
    if (name.data && len) memcpy(buf, name.data, len);
    buf[len] = '\0';

    int present = 0;
    if (len && _stricmp(buf, "natives") == 0)     present = 1;
    if (len && _stricmp(buf, "script_tick") == 0) present = 1;
    *out_present = present;

    static std::atomic<uint32_t> qcount{0};
    uint32_t n = ++qcount;
    if (n <= 20 || (n % 1000) == 0)
        logf("INFO", "cap query '%s' -> %d", buf, present);
    return VISE_OK;
}

// ----------------------------------------------------------------------------
// Slot: invoke_native — mapeo a ViceHook (secuencia probada por Kerosene)
//   nativeInit(hash) -> nativePush64(args[i]) x N -> nativeCall(hash)
//   RAX = buffer global 4xu32 EFIMERO: copiar INMEDIATAMENTE, cero-extender
//   a los returns u64 del ctx.
// Solo se ejecuta dentro de la fibra de tick (g_in_tick); ViceHook exige la
// fibra del game script thread y nodo activo.
// ----------------------------------------------------------------------------
static vise_status_t __cdecl shim_invoke_native(void *, uint64_t hash, vise_native_ctx_v1 *c)
{
    if (!c || c->size < 272u) return VISE_ERR_INVALID_ARG; // header+args legibles

    if (!g_in_tick.load(std::memory_order_acquire)) {
        static std::atomic<uint32_t> refused{0};
        uint32_t n = ++refused;
        if (n <= 3 || (n % 1000) == 0)
            logf("WARN", "invoke_native(0x%llX) FUERA de la fibra de tick: rehusado (x%u)", hash, n);
        return VISE_ERR_UNAVAILABLE;
    }
    if (!g_vh.nativeInit || !g_vh.nativePush64 || !g_vh.nativeCall)
        return VISE_ERR_INTERNAL;

    static std::atomic<bool> first_done{false};
    if (!first_done.exchange(true)) {
        int exists = g_vh.nativeExists ? g_vh.nativeExists(hash) : -1;
        logf("INFO", "primer invoke_native: hash=0x%llX args=%u nativeExists=%d",
             hash, c->arg_count, exists);
    }

    uint32_t nargs = c->arg_count;
    if (nargs > VISE_NATIVE_MAX_ARGS) nargs = VISE_NATIVE_MAX_ARGS; // excedente se descarta

    if (g_vh.nativeExists) {
        static uint64_t seen[64] = {};
        static std::atomic<uint32_t> seen_n{0};
        bool known = false;
        const uint32_t n = seen_n.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < n && i < 64u; ++i)
            if (seen[i] == hash) { known = true; break; }
        if (!known && n < 64u) {
            uint32_t expected = n;
            if (seen_n.compare_exchange_strong(expected, n + 1u)) {
                seen[n] = hash;
                logf("INFO", "nativeExists(0x%llX)=%d args=%u", hash, g_vh.nativeExists(hash), nargs);
            }
        }
    }

    g_vh.nativeInit(hash);
    for (uint32_t i = 0; i < nargs; ++i)
        g_vh.nativePush64(c->args[i]);

    uint32_t *rets = g_vh.nativeCall(hash); // hash tambien en rcx
    g_native_calls.fetch_add(1, std::memory_order_relaxed);

    if (!rets) {
        static std::atomic<uint32_t> nulls{0};
        uint32_t n = ++nulls;
        if (n <= 5 || (n % 1000) == 0)
            logf("WARN", "nativeCall(0x%llX) devolvio NULL (x%u)", hash, n);
        c->return_count = 0u;
        return VISE_ERR_UNAVAILABLE;
    }

    // COPIA INMEDIATA: el buffer de ViceHook es efimero y no reentrante.
    // El SDK lee los returns empaquetados dos u32 por slot (lo = r1<<32|r0,
    // hi = r3<<32|r2), asi que se empaqueta aqui en vez de cero-extender.
    if (c->size >= 272u + 4u * 8u) { // sizeof(vise_native_ctx_v1) = 304
        c->returns[0] = (uint64_t)rets[0] | ((uint64_t)rets[1] << 32);
        c->returns[1] = (uint64_t)rets[2] | ((uint64_t)rets[3] << 32);
        c->returns[2] = 0u;
        c->returns[3] = 0u;
        c->return_count = 2u;
    } else {
        c->return_count = 0u;
    }
    return VISE_OK;
}

// ----------------------------------------------------------------------------
// Fibra de tick del shim (scriptRegister) — modelo obligatorio Kerosene:
//   for(;;){ work(); scriptWait(0); }  — NUNCA retorna.
// Un fault del plugin dentro de fn(user,dt) se contiene con __try/__except
// (ViceHook mata el script solo si el fault propaga; asi el proceso y los
// demas scripts —Kerosene— sobreviven).
// ----------------------------------------------------------------------------
static void tick_once_safe(double dt)
{
    __try {
        vise_tick_fn fn = g_tick_fn.load(std::memory_order_acquire);
        if (fn) {
            void *user = g_tick_user.load(std::memory_order_acquire);
            g_in_tick.store(true, std::memory_order_release);
            fn(user, dt);
            g_in_tick.store(false, std::memory_order_release);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_in_tick.store(false, std::memory_order_release);
        DWORD code = GetExceptionCode();
        static std::atomic<uint64_t> faults{0};
        uint64_t n = ++faults;
        if (n <= 3 || (n % 500) == 0)
            logf("ERROR", "fault CONTENIDO dentro del tick del plugin (0x%08X) (x%llu); el script sigue vivo", code, n);
        // contener y continuar: scriptWait(0) igual en el loop principal
    }
}

static void __cdecl shim_script_cb(void *node)
{
    logf("INFO", "shim: fibra de tick iniciada (nodo=%p)", node);
    ULONGLONG last = GetTickCount64();
    uint64_t passes = 0;
    double   dt_sum = 0.0;
    uint64_t dt_n   = 0;
    bool     first_logged = false;

    for (;;) { // nunca salir del loop
        ULONGLONG now = GetTickCount64();
        double dt = (double)(now - last) * 0.001; // segundos
        last = now;

        tick_once_safe(dt);

        if (!first_logged) {
            first_logged = true;
            logf("INFO", "shim: PRIMER tick entregado (dt=%.4f s)", dt);
        }
        dt_sum += dt; dt_n++; passes++;
        if ((passes % 600) == 0 && dt_n > 0) { // ~cada 12 s a 50 Hz
            double avg = dt_sum / (double)dt_n;
            logf("INFO", "shim: stats: %llu passes, dt prom %.4f s (~%.1f Hz), natives=%llu",
                 passes, avg, avg > 0.0 ? 1.0 / avg : 0.0,
                 g_native_calls.load(std::memory_order_relaxed));
            dt_sum = 0.0; dt_n = 0;
        }

        g_vh.scriptWait(0); // re-tick en la próxima pasada (yield a la fibra despachadora)
    }
}

// ----------------------------------------------------------------------------
// Descubrimiento del asi (worker thread — NUNCA toca APIs de natives)
// ----------------------------------------------------------------------------
typedef BOOL (WINAPI *pEnumProcessModulesEx)(HANDLE, HMODULE *, DWORD, LPDWORD, DWORD);
static const DWORD LIST_ALL_MODULES = 0x00000003;

// Enumera los modulos del proceso con tamano dinamico. El buffer fijo anterior
// (2048 entradas) podia fallar en silencio con ERROR_INSUFFICIENT_BUFFER y hacer
// que el escaneo nunca viera NINGUN modulo. Devuelve vector HeapAlloc'ado
// (el llamador hace HeapFree) o nullptr.
static HMODULE *enum_modules(DWORD *count, bool log_failures)
{
    static pEnumProcessModulesEx enum_fn = nullptr;
    if (!enum_fn) {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        if (k32) enum_fn = (pEnumProcessModulesEx)(void *)GetProcAddress(k32, "EnumProcessModulesEx");
        if (!enum_fn) {
            // Windows 11 build 26300: kernel32.dll YA NO exporta EnumProcessModulesEx;
            // vive en kernelbase.dll (API set libraryloader). Verificado en esta maquina
            // con GetProcAddress el 2026-12-13 (kernel32=no, kernelbase=si, psapi=si).
            HMODULE kb = GetModuleHandleA("kernelbase.dll");
            if (kb) enum_fn = (pEnumProcessModulesEx)(void *)GetProcAddress(kb, "EnumProcessModulesEx");
        }
        if (!enum_fn) {
            if (log_failures) logf("WARN", "shim: scan: EnumProcessModulesEx no disponible (kernel32/kernelbase)");
            return nullptr;
        }
    }
    DWORD cap = 2048;
    for (;;) {
        DWORD needed = 0;
        HMODULE *mods = (HMODULE *)HeapAlloc(GetProcessHeap(), 0, (size_t)cap * sizeof(HMODULE));
        if (!mods) return nullptr;
        if (enum_fn(GetCurrentProcess(), mods, cap * sizeof(HMODULE), &needed, LIST_ALL_MODULES)) {
            *count = needed / sizeof(HMODULE);
            return mods;
        }
        DWORD err = GetLastError();
        HeapFree(GetProcessHeap(), 0, mods);
        if (err == ERROR_INSUFFICIENT_BUFFER && needed > cap * (DWORD)sizeof(HMODULE)
            && needed <= 64u * 1024u * 1024u) {
            cap = needed / (DWORD)sizeof(HMODULE) + 64; // reintento con el tamano real
            continue;
        }
        if (log_failures) logf("WARN", "shim: scan: EnumProcessModulesEx fallo err=%lu (cap=%u)", err, cap);
        return nullptr;
    }
}

static HMODULE find_asi_module(const wchar_t *mods_prefix, bool first_scan)
{
    DWORD count = 0;
    HMODULE *mods = enum_modules(&count, first_scan);
    if (!mods) return nullptr;

    if (first_scan)
        logf("INFO", "shim: scan inicial: %u modulos en el proceso", count);

    HMODULE fallback = nullptr;
    size_t prefix_len = mods_prefix ? wcslen(mods_prefix) : 0;
    int asi_seen = 0;

    for (DWORD i = 0; i < count; ++i) {
        wchar_t path[1024];
        DWORD n = GetModuleFileNameW(mods[i], path, 1024);
        if (!n || n >= 1024) continue;
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;

        // Diagnostico (solo primera pasada): todo modulo .asi visible en la lista
        // del loader. Sirve para saber si ViceHook carga los plugins por el loader
        // de Windows (aparecen aqui) o por fuera (no aparecen).
        if (first_scan && asi_seen < 12) {
            size_t bl = wcslen(base);
            if (bl > 4 && _wcsicmp(base + bl - 4, L".asi") == 0) {
                asi_seen++;
                logf("INFO", "shim: scan: modulo .asi visible: %ls", path);
            }
        }

        if (_wcsicmp(base, L"gta6-custom-radio.asi") != 0) continue;
        if (prefix_len && _wcsnicmp(path, mods_prefix, prefix_len) == 0) {
            HeapFree(GetProcessHeap(), 0, mods);
            return mods[i]; // match canonico bajo %LOCALAPPDATA%\Kelvaroq\mods
        }
        if (!fallback) fallback = mods[i];
    }

    HeapFree(GetProcessHeap(), 0, mods);
    return fallback; // mismo nombre fuera de mods: aceptarlo con warn (lo loguea el worker)
}

static void log_plugin_view(const char *what, vise_str_view_t v)
{
    char buf[256];
    size_t len = v.len;
    if (len > 250) len = 250;
    if (v.data && len) memcpy(buf, v.data, len);
    buf[len] = '\0';
    logf("INFO", "plugin %s: '%s'", what, buf);
}

static DWORD WINAPI discover_worker(LPVOID)
{
    logf("INFO", "shim: worker de descubrimiento del asi iniciado (cota 60 s,sondeo 500 ms)");

    wchar_t prefix[300];
    prefix[0] = L'\0';
    wchar_t localappdata[1100];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localappdata, 1024);
    if (n && n < 1024) {
        _snwprintf_s(prefix, sizeof(prefix) / sizeof(prefix[0]) - 1, _TRUNCATE,
                     L"%ls\\Kelvaroq\\mods\\", localappdata);
    }

    bool export_missing_logged = false;
    bool self_load_tried = false;
    for (int attempt = 0; attempt < 120; ++attempt) { // ~60 s
        HMODULE asi = find_asi_module(prefix[0] ? prefix : nullptr, attempt == 0);
        if (!asi && !self_load_tried && attempt >= 20 && prefix[0]) {
            // ~10 s sin verlo en la lista de modulos: cargarlo nosotros mismos.
            // Si ViceHook ya lo cargo con LoadLibrary, esto solo suma una
            // referencia (mismo HMODULE); si ViceHook lo mapeo fuera del loader
            // de Windows, esta carga crea la copia activa del plugin.
            self_load_tried = true;
            wchar_t path[1200];
            _snwprintf_s(path, _countof(path) - 1, _TRUNCATE, L"%lsgta6-custom-radio.asi", prefix);
            HMODULE mine = LoadLibraryW(path);
            if (mine) {
                logf("INFO", "shim: asi cargado por el shim mismo: base=%p ruta=%ls", mine, path);
                asi = mine;
            } else {
                logf("WARN", "shim: LoadLibrary del asi fallo err=%lu; sigo sondeando la lista", GetLastError());
            }
        }
        if (asi) {
            wchar_t path[1024];
            DWORD pn = GetModuleFileNameW(asi, path, 1024);
            logf("INFO", "shim: asi DESCUBIERTO: base=%p ruta=%ls", asi,
                 (pn && pn < 1024) ? path : L"(?)");
            if (prefix[0] && _wcsnicmp(path, prefix, wcslen(prefix)) != 0)
                logf("WARN", "shim: el asi NO esta bajo %%LOCALAPPDATA%%\\Kelvaroq\\mods; se usa de todos modos");

            auto init = (vise_plugin_entry_fn)(void *)GetProcAddress(asi, "vise_plugin_init");
            if (!init) {
                if (!export_missing_logged) {
                    export_missing_logged = true;
                    logf("WARN", "shim: el asi no exporta vise_plugin_init; sigo sondeando");
                }
                Sleep(500);
                continue;
            }

            // Tabla host ya llena en title_mapped. Info: el plugin la rellena
            // (fill_info) con estaticas propias — viven mientras viva el plugin.
            memset(&g_plugin_info, 0, sizeof(g_plugin_info));
            g_plugin_info.size = (uint32_t)sizeof(g_plugin_info);
            g_plugin_info.abi_major = 1;
            g_plugin_info.abi_minor = 1;

            logf("INFO", "shim: llamando vise_plugin_init (tabla size=%u abi=1.%u, ctx=%p)",
                 g_table.size, g_table.abi_minor, g_table.ctx);
            vise_status_t st = VISE_ERR_INTERNAL;
            __try {
                st = init(&g_table, &g_plugin_info);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                logf("ERROR", "shim: vise_plugin_init FAULEO (0x%08X); se contiene", GetExceptionCode());
                return 1;
            }
            logf("INFO", "shim: vise_plugin_init devolvio %d (%s)", (int)st, vise_status_name(st));
            if (st == VISE_OK) {
                log_plugin_view("name",    g_plugin_info.name);
                log_plugin_view("version", g_plugin_info.version);
                log_plugin_view("author",  g_plugin_info.author);
                logf("INFO", "shim: plugin inicializado OK; recibira ticks desde la fibra registrada");
                return 0;
            }
            return 1;
        }
        Sleep(500);
    }
    logf("WARN", "shim: asi no descubierto en 60 s; se abandona (el proceso sigue vivo)");
    return 1;
}

// ----------------------------------------------------------------------------
// Check de build del juego (PE de image_base) — todo con __try/__except
// ----------------------------------------------------------------------------
static bool build_matches(const void *image_base, uint64_t image_size)
{
    if (!image_base) {
        LOGW("shim: image_base NULL; no se puede validar el build");
        return false;
    }
    __try {
        const unsigned char *p = (const unsigned char *)image_base;
        if (p[0] != 'M' || p[1] != 'Z') {
            LOGW("shim: image_base sin firma MZ");
            return false;
        }
        uint32_t e_lfanew = *(const uint32_t *)(p + 0x3C);
        if (e_lfanew == 0 || e_lfanew > 0x01000000u) {
            LOGW("shim: e_lfanew bogus (%u)", e_lfanew);
            return false;
        }
        const unsigned char *pe = p + e_lfanew;
        if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
            LOGW("shim: sin firma PE en e_lfanew");
            return false;
        }
        // IMAGE_FILE_HEADER: Machine (u16) + NumberOfSections (u16) viven en pe+4..pe+7;
        // el TimeDateStamp real está en pe+8. (Bug anterior: se leía pe+4, que empaqueta
        // Machine|Sections como u32 — p. ej. 0x000A8664 = AMD64 + 10 secciones.)
        uint16_t machine = *(const uint16_t *)(pe + 4);
        uint16_t nsec    = *(const uint16_t *)(pe + 6);
        uint32_t ts      = *(const uint32_t *)(pe + 8); // COFF TimeDateStamp
        logf("INFO", "shim: PE machine=0x%04X sections=%u coff_timestamp=0x%08X (esperado 0x%08X), image_size=%llu (esperado %llu)",
             machine, nsec, ts, kExpectedCoTimestamp, image_size, kExpectedImageSize);
        if (ts != kExpectedCoTimestamp) return false;
        if (image_size != 0 && image_size != kExpectedImageSize) {
            LOGW("shim: image_size no matchea");
            return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        logf("ERROR", "shim: fault leyendo el PE del juego (0x%08X); se trata como build distinto",
             GetExceptionCode());
        return false;
    }
}

// ----------------------------------------------------------------------------
// Tabla host
// ----------------------------------------------------------------------------
static void fill_host_table()
{
    g_table.size      = (uint32_t)sizeof(g_table); // 88
    g_table.abi_major = 1;
    g_table.abi_minor = 1; // plugin compilado contra 1.1: host 1.1 es >= y compatible
    g_table.ctx       = &g_shim_ctx;

    g_table.log             = shim_log;
    g_table.register_tick   = shim_register_tick;
    g_table.unregister_tick = shim_unregister_tick;
    g_table.query_capability = shim_query_capability;
    g_table.register_ui     = nullptr; // el plugin no los usa (vise.hpp los tolera)
    g_table.unregister_ui   = nullptr;
    g_table.invoke_native   = shim_invoke_native;
    g_table.invoke_interface = nullptr;
    g_table.resolve_native_name = nullptr;
}

// ----------------------------------------------------------------------------
// Export principal: kelvaroq_on_title_mapped (C ABI x64, retorna int32)
//   0 = OK (incluido "inerte a proposito en otro build")
//   != 0 = rehusado (Kelvaroq lo loguea; la DLL queda cargada igual)
// ----------------------------------------------------------------------------
extern "C" __declspec(dllexport) int32_t __cdecl kelvaroq_on_title_mapped(const KelvaroqTitleInfo *info)
{
    log_init(); // primer punto seguro (NO en DllMain: loader lock)

    // --- validacion del contrato (rehuso duro: es un problema de ABI) -------
    // Va ANTES del guard de una-sola-vez: una llamada invalida debe rehusarse
    // siempre, incluso si el shim ya arranco (caso del smoke test).
    if (!info) {
        LOGE("shim: info=NULL; rehusado");
        return 1;
    }
    if (info->struct_size < 32) {
        LOGE("shim: struct_size=%u < 32; rehusado", info->struct_size);
        return 1;
    }
    if (info->version != 1) {
        LOGE("shim: version=%u (esperado 1); rehusado", info->version);
        return 1;
    }

    bool expected = false;
    if (!g_title_done.compare_exchange_strong(expected, true)) {
        LOGW("shim: kelvaroq_on_title_mapped llamado mas de una vez; la segunda llamada se ignora");
        return 0;
    }

    LOGI("shim: kelvaroq_on_title_mapped (v1) — arranque");

    logf("INFO", "shim: info ok: struct_size=%u version=%u image_base=%p image_size=%llu exe_path=%ls",
         info->struct_size, info->version, info->image_base, info->image_size,
         info->exe_path ? info->exe_path : L"(null)");

    // --- check de build (inerte en otro build: retorno 0) -------------------
    if (!build_matches(info->image_base, info->image_size)) {
        LOGW("shim: build check FALLIDA -> el shim queda INERTE en esta imagen (retorno 0)");
        return 0;
    }
    LOGI("shim: build check OK");

    // --- resolver ViceHook.dll (YA cargado; sin LoadLibrary por ruta) -------
    HMODULE vh = GetModuleHandleA("ViceHook.dll");
    if (!vh) {
        LOGE("shim: ViceHook.dll no esta cargado en el proceso; rehusado");
        return 1;
    }
    g_vh.scriptRegister   = (void (__cdecl *)(void *, void *))GetProcAddress(vh, "scriptRegister");
    g_vh.scriptUnregister = (void (__cdecl *)(void *))GetProcAddress(vh, "scriptUnregister");
    g_vh.scriptWait       = (void (__cdecl *)(uint64_t))GetProcAddress(vh, "scriptWait");
    g_vh.nativeInit       = (void (__cdecl *)(uint64_t))GetProcAddress(vh, "nativeInit");
    g_vh.nativePush64     = (void (__cdecl *)(uint64_t))GetProcAddress(vh, "nativePush64");
    g_vh.nativeCall       = (uint32_t *(__cdecl *)(uint64_t))GetProcAddress(vh, "nativeCall");
    g_vh.nativeExists     = (int (__cdecl *)(uint64_t))GetProcAddress(vh, "nativeExists"); // opcional
    logf("INFO", "shim: ViceHook en %p — scriptRegister=%p scriptUnregister=%p scriptWait=%p "
                 "nativeInit=%p nativePush64=%p nativeCall=%p nativeExists=%p",
         vh, g_vh.scriptRegister, g_vh.scriptUnregister, g_vh.scriptWait,
         g_vh.nativeInit, g_vh.nativePush64, g_vh.nativeCall, g_vh.nativeExists);

    if (!g_vh.scriptRegister || !g_vh.scriptUnregister || !g_vh.scriptWait ||
        !g_vh.nativeInit || !g_vh.nativePush64 || !g_vh.nativeCall) {
        LOGE("shim: faltan exports requeridos de ViceHook; rehusado");
        return 1;
    }

    // --- tabla host + fibra de tick (handle = HMODULE propio) ---------------
    fill_host_table();

    g_vh.scriptRegister(g_self, (void *)shim_script_cb);
    logf("INFO", "shim: script hook registrado (handle=%p); la fibra tickea a ~50 Hz "
                 "cuando el game script thread arranque", g_self);

    // --- worker de descubrimiento del asi (no toca natives) -----------------
    HANDLE th = CreateThread(nullptr, 0, discover_worker, nullptr, 0, nullptr);
    if (th) {
        CloseHandle(th);
        LOGI("shim: worker de descubrimiento spawnedeado");
    } else {
        LOGE("shim: CreateThread fallo (%lu); el plugin NO se inicializara", GetLastError());
    }

    LOGI("shim: title_mapped completo; retornando 0");
    return 0;
}

// ----------------------------------------------------------------------------
// DllMain: corto a proposito (loader lock). Nada de abrir archivos, ni
// LoadLibrary, ni sincronizacion pesada. Solo guardar el HMODULE.
// ----------------------------------------------------------------------------
BOOL APIENTRY DllMain(HMODULE h_module, DWORD reason_for_call, LPVOID)
{
    if (reason_for_call == DLL_PROCESS_ATTACH) {
        InterlockedCompareExchangePointer((void **)&g_self, h_module, nullptr);
        DisableThreadLibraryCalls(h_module);
    }
    // DLL_PROCESS_DETACH / DLL_THREAD_*: no-op. El proceso vive para siempre
    // y vise_plugin_shutdown no se llama en la practica (ver informe).
    return TRUE;
}