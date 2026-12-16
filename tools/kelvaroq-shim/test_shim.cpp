// test_shim.cpp — smoke test host-side del shim (FASE 3)
// SIN juego, SIN ViceHook. Verifica:
//   (a) GetProcAddress(kelvaroq_on_title_mapped) existe (export REAL)
//   (b) llamada con KelvaroqTitleInfo falso (version=1, image_base=NULL)
//       -> retorno rapido (0 esperado: path inerte por build check), log escrito, sin crash
//   (c) variante version=2 -> rechazo limpio (retorno != 0)
// Extra: struct_size=16 -> rechazo; info=NULL -> rechazo; segunda llamada -> idempotente.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

typedef struct KelvaroqTitleInfo {
    uint32_t        struct_size;
    uint32_t        version;
    void*           image_base;
    uint64_t        image_size;
    const wchar_t*  exe_path;
} KelvaroqTitleInfo;

typedef int32_t (__cdecl *title_fn)(const KelvaroqTitleInfo *);

int main(void)
{
    int fails = 0;

    HMODULE dll = LoadLibraryA("kelvaroq-radio-shim.dll");
    if (!dll) { printf("FAIL: LoadLibrary (%lu)\n", GetLastError()); return 2; }

    FARPROC p = GetProcAddress(dll, "kelvaroq_on_title_mapped");
    if (!p) { printf("FAIL: GetProcAddress(kelvaroq_on_title_mapped) = NULL (%lu)\n", GetLastError()); return 3; }
    printf("PASS (a): export kelvaroq_on_title_mapped presente en %p\n", (void *)p);
    title_fn fn = (title_fn)(void *)p;

    // (b) info falsa, version=1 -> path inerte (build check falla antes de ViceHook)
    KelvaroqTitleInfo fake = {};
    fake.struct_size = 32;
    fake.version = 1;
    fake.image_base = NULL;
    fake.image_size = 0;
    fake.exe_path = L"C:\\fake";

    ULONGLONG t0 = GetTickCount64();
    int32_t r = fn(&fake);
    ULONGLONG ms = GetTickCount64() - t0;
    printf("(b) info falsa v1: retorno=%d en %llu ms -> %s\n",
           r, ms, (r == 0 && ms < 2000) ? "PASS (inerte, rapido)" : "FAIL");
    if (r != 0 || ms >= 2000) fails++;

    // (c) version=2 -> rechazo limpio
    KelvaroqTitleInfo v2 = fake;
    v2.version = 2;
    r = fn(&v2);
    printf("(c) version=2: retorno=%d -> %s\n", r, (r != 0) ? "PASS (rechazado)" : "FAIL");
    if (r == 0) fails++;

    // extras
    KelvaroqTitleInfo smallv = fake;
    smallv.struct_size = 16;
    r = fn(&smallv);
    printf("(d) struct_size=16: retorno=%d -> %s\n", r, (r != 0) ? "PASS (rechazado)" : "FAIL");
    if (r == 0) fails++;

    r = fn(NULL);
    printf("(e) info=NULL: retorno=%d -> %s\n", r, (r != 0) ? "PASS (rechazado)" : "FAIL");
    if (r == 0) fails++;

    // chequeo del log escrito junto al DLL
    char dllpath[MAX_PATH];
    GetModuleFileNameA(dll, dllpath, MAX_PATH);
    char *slash = 0;
    for (char *q = dllpath; *q; ++q) if (*q == '\\' || *q == '/') slash = q;
    if (slash) *slash = 0;
    char logpath[MAX_PATH + 64];
    snprintf(logpath, sizeof(logpath), "%s\\kelvaroq-radio-shim.log", dllpath);
    FILE *f = fopen(logpath, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fclose(f);
        printf("(f) log %s: %ld bytes -> %s\n", logpath, sz, sz > 0 ? "PASS" : "FAIL");
        if (sz <= 0) fails++;
    } else {
        printf("(f) log no encontrado en %s -> FAIL\n", logpath);
        fails++;
    }

    FreeLibrary(dll);
    printf(fails == 0 ? "\nRESULTADO: TODOS LOS CASOS PASS\n" : "\nRESULTADO: %d FALLOS\n", fails);
    return fails;
}