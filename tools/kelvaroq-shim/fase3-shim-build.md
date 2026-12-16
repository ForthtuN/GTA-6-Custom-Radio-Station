# Fase 3 — kelvaroq-radio-shim.dll: construcción, verificación y smoke test

Fecha: 2026-12-13 · Entorno: Windows x64, MSVC 2022 (VSROOT `D:\Microsoft Visual Studio\2022`, toolset 14.44.35207)
Staging: `D:\ai\AI-Tools\hermes\cache\scratch\kelvaroq-port\shim\` — **no se instaló nada en carpetas vivas** (mods, settings, repo del plugin y juego sin tocar).

## 1. Qué se construyó

`kelvaroq-radio-shim.dll` (174.592 B): shim x64 que registra `gta6-custom-radio.asi`
(plugin VISE 1.7.2) como script hook de Kelvaroq, implementando la tabla
`vise_host_api_v1` encima de los exports de `ViceHook.dll`.

Archivos entregados:

| Archivo | Tamaño | SHA256 (prefijo) |
|---|---|---|
| `kelvaroq-radio-shim.cpp` (712 líneas) | 30.268 B | `8a608fc5…` |
| `test_shim.cpp` (90 líneas) | 3.282 B | `9b0a9a31…` |
| `build.bat` (44 líneas) | — | `62985a11…` |
| `build\kelvaroq-radio-shim.dll` | 174.592 B | `1e81eb43…` |
| `build\test_shim.exe` | 158.208 B | `385a148b…` |
| `exports.txt` / `dependents.txt` / `asi_imports.txt` | — | evidencia dumpbin |
| `build_log.txt` | — | log del build final (0 warnings, 0 errors) |

## 2. Diseño implementado (fiel al RE de R3a/R3b)

**Export único** `kelvaroq_on_title_mapped(const KelvaroqTitleInfo*) → int32` (C ABI, real,
ordinal 1, RVA 0x21F0). Secuencia dentro del export (todo validado, todo con fallback):

1. `log_init()` — log propio junto al DLL (`kelvaroq-radio-shim.log`), timestamp por línea,
   flush por línea. NO se abre en DllMain (loader lock); DllMain solo guarda el HMODULE
   (`InterlockedCompareExchangePointer`) y hace `DisableThreadLibraryCalls`.
2. **Validación de contrato ANTES del guard de una-sola-vez** (decisión de diseño: una
   llamada inválida debe rehusarse siempre, incluso si el shim ya arrancó — lo descubrió
   el smoke test): `info==NULL` → 1; `struct_size<32` → 1; `version!=1` → 1.
3. Guard atómico `g_title_done` (CAS): segunda llamada válida → log WARN + retorno 0.
4. **Check de build**: lee el PE de `image_base` (MZ → e_lfanew → COFF TimeDateStamp)
   bajo `__try/__except`; exige `coff_timestamp==0x6AF783D4` y (si !=0)
   `image_size==184995840`. Si no matchea o no se puede leer → **INERTE con retorno 0**
   (decisión: ver §4).
5. **ViceHook por `GetModuleHandleA("ViceHook.dll")` + GetProcAddress** (sin LoadLibrary
   por ruta): `scriptRegister/scriptUnregister/scriptWait/nativeInit/nativePush64/nativeCall`
   requeridos; `nativeExists` opcional. Faltan → retorno 1 logueado.
6. `fill_host_table()`: `size=88, abi_major=1, abi_minor=1, ctx=&g_shim_ctx`.
   Slots usados por el plugin: `log`, `register_tick`, `unregister_tick`,
   `query_capability`, `invoke_native`. `register_ui/unregister_ui/invoke_interface/
   resolve_native_name` = **NULL** (el plugin no los referencia — 0 matches en `src/*.cpp`
   — y `vise.hpp` los tolera vía `has_slot`).
7. `scriptRegister(g_self /*HMODULE propio*/, shim_script_cb)` — coexiste con los 2
   scripts de Kerosene (probado en producción, sin whitelist).
8. `CreateThread(discover_worker)` — trabajo diferido; el export retorna 0 rápido.

**Fibra de tick** (`shim_script_cb`): modelo obligatorio Kerosene
`for(;;){ work(); scriptWait(0); }` — nunca retorna. dt = delta `GetTickCount64`×0.001
(segundos, `double` como exige `vise_tick_fn`). Log de "PRIMER tick" y stats cada 600
pasadas (~12 s a 50 Hz): passes, dt promedio, Hz estimado, natives invocados.
**Contención de faults**: `fn(user,dt)` va dentro de `__try/__except(EXCEPTION_EXECUTE_HANDLER)`
(`tick_once_safe`); un fault del plugin se loguea (código + contador) y **el script sigue
vivo** — ViceHook solo mataría el script si el fault propagara; así se protegen también
los demás scripts (Kerosene).

**Descubrimiento del asi** (`discover_worker`, worker thread que NUNCA toca natives):
sondeo cada 500 ms hasta 60 s (120 intentos) con `EnumProcessModulesEx(LIST_ALL)`
(resuelto por GetProcAddress desde kernel32 ya cargado), match case-insensitive del
nombre `gta6-custom-radio.asi` con preferencia de ruta bajo `%LOCALAPPDATA%\Kelvaroq\mods\`
(fallback con WARN si aparece con ese nombre en otro lado). Al encontrarlo:
`GetProcAddress("vise_plugin_init")` → llamada bajo `__try/__except` con la tabla
pre-llenada y `vise_plugin_info_v1` (size=56, abi 1.1, buffers propios) que el plugin
rellena con sus estáticas (`fill_info`). Se loguea el status devuelto y name/version/author.
Agotado el plazo → WARN y abandono (el proceso sigue vivo).

**Slots del host**:
- `log`: forward a `shim_logf` con nivel y view acotado a 2048 B.
- `register_tick(fn,user)`: guarda en atómicos; segunda registración → `ALREADY_REGISTERED`.
- `unregister_tick(handle)`: solo limpia si `handle.id==1` (el que emitió el shim).
- `query_capability`: `natives`→1, `script_tick`→1, resto→0; `VISE_OK` siempre
  (nombres desconocidos NO son error, per vise.h); log de las 20 primeras consultas.
- `invoke_native(hash, ctx)`: requiere `ctx->size>=272`; **fuera de la fibra de tick**
  (`g_in_tick` atómico) → `VISE_ERR_UNAVAILABLE` sin ejecutar nada (ViceHook exige la
  fibra del game script thread). Dentro: `nativeInit(hash)` → `nativePush64(args[i])`×min(N,32)
  → `nativeCall(hash)` (hash también en rcx) → **copia inmediata** del buffer global 4×u32
  (efímero) a los `returns` u64 del ctx, **empaquetados dos u32 por slot**:
  `returns[0] = r1<<32 | r0`, `returns[1] = r3<<32 | r2`, `returns[2]=returns[3]=0`,
  `return_count=2`. Ese es el layout que `return_handle`/`return_vec3` del SDK leen
  (handle = `{returns[0], returns[1]}`; vec3 = `x` de la mitad baja del slot 0, `y` de la
  alta del slot 0, `z` de la baja del slot 1), así que el header del SDK queda stock. NULL de RAX →
  `return_count=0` + `UNAVAILABLE` logueado. Primera invocación: log con `nativeExists(hash)`.

**Robustez del path title_mapped**: cero `LoadLibrary` por ruta; toda lectura de memoria
externa bajo `__try/__except`; handoff plugin↔fibra por atómicos (`g_tick_fn`,
`g_tick_user`, `g_in_tick`) sin locks ni races; logs rate-limited (primeras N + cada X)
para no ahogar el archivo.

**ABI verificada por compilador** (static_asserts, fuente l.120–136):
`vise_host_api_v1`=88 B · `vise_plugin_info_v1`=**56 B** · `vise_native_ctx_v1`=304 B ·
`args`@16 · `returns`@272 · `KelvaroqTitleInfo`=32 B. El orden de campos de la tabla
sale de `vise.h` (SDK VISE 0.1.0), no del brief.

## 3. Build y verificación estática

`build.bat` (invocado desde git-bash con `cmd /c "<ruta absoluta>"`, MSVC x64):
```
cl /nologo /c /std:c++17 /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\…obj …cpp
cl /nologo /LD /Fe:build\kelvaroq-radio-shim.dll /Fdbuild\….pdb build\….obj kernel32.lib
cl /nologo /std:c++17 /O2 /W3 /MT /D_CRT_SECURE_NO_WARNINGS … test_shim.cpp kernel32.lib
```
Nota: el flag de link del DLL es **`/Fe:`** (output), no `/Fo` (obj) — un bug previo del
batch generaba el `.lib/.exp` pero nunca el `.dll`. Resultado final: **0 errors, 0 warnings**.

**dumpbin /exports** (evidencia `exports.txt`):
```
ordinal hint RVA      name
      1    0 000021F0 kelvaroq_on_title_mapped
```

**dumpbin /dependents** (evidencia `dependents.txt`): **solo `KERNEL32.dll`**
(CRT estático por `/MT`; sin advapi32/msvcrt/vcruntime en la import table).
**Cero referencias a ViceHook/vise** — todo se resuelve en runtime por GetProcAddress.

## 4. Decisiones documentadas

- **Build distinto → retorno 0 (inerte), no 1.** Razón: 1 hace que Kelvaroq loguee
  `refused: mapped-title callback returned 1`, que suena a error cuando el comportamiento
  es *intencional y correcto* (quedar inerte en otra imagen del juego). El log propio del
  shim deja constancia de por qué se quedó inerte (`build check FALLIDA`). El retorno 1
  queda reservado para problemas reales (ABI inválida, ViceHook/exports faltantes).
- **Validación antes del one-shot guard** (fix post-smoke-test): sin esto, una segunda
  llamada con `version=2` retornaba 0 por el guard antes de validar.
- **Faults del plugin contenidos con `__try/__except`** y el script sigue vivo (log del
  código + contador). Trade-off documentado: si el fault es de estado corrupto, el plugin
  puede quedar en mal estado, pero el proceso y Kerosene sobreviven — estrictamente mejor
  que dejar que ViceHook mate el script.
- **`vise_plugin_shutdown` no se llama**: el proceso del juego vive para siempre; en
  DllMain no hay teardown (loader lock + sin valor).
- **`nativeExists` solo informativo** (logueado en el primer invoke_native); no se usa
  como gate porque el RE lo marca "sin check de thread" pero la secuencia probada de
  Kerosene no lo usa como pre-condición.

## 5. Smoke test host-side (SIN juego, SIN ViceHook)

`test_shim.exe` (6 casos). Salida real del run final (2026-12-13 07:12):
```
PASS (a): export kelvaroq_on_title_mapped presente en 00007FFCDE4521F0
(b) info falsa v1: retorno=0 en 0 ms -> PASS (inerte, rapido)
(c) version=2: retorno=1 -> PASS (rechazado)
(d) struct_size=16: retorno=1 -> PASS (rechazado)
(e) info=NULL: retorno=1 -> PASS (rechazado)
(f) log ...\build\kelvaroq-radio-shim.log: 771 bytes -> PASS
RESULTADO: TODOS LOS CASOS PASS   (exit code 0)
```
El log del shim quedó con timestamps: arranque, `info ok`, `image_base NULL` → build check
FALLIDA → inerte (retorno 0), y los 3 rechazos. Verificado: retorno rápido (0 ms), sin
crash, sin tocar ViceHook (no está cargado en el host de test).

## 6. Chequeo xinput1_4.dll del asi

`dumpbin /imports` sobre `gta6-custom-radio.asi` (2.062.848 B) → **737 líneas, 55 DLLs**:
**0 coincidencias de `xinput`, 0 de `delay`**. El asi NO importa `xinput1_4.dll` (hard ni
delay-import). No hay problema de search-path de dependencias para el shim. Evidencia:
`asi_imports.txt`.

## 7. Qué falta para fase 4 (con el usuario)

1. **Instalación**: copiar `build\kelvaroq-radio-shim.dll` a `%LOCALAPPDATA%\Kelvaroq\mods\`
   **por la UI de kelvaroq-desktop.exe** (con ViceHook.dll en posición 01; el shim debe
   cargarse después que ViceHook — no importa estáticamente, pero `GetModuleHandleA` exige
   que ya esté cargado cuando Kelvaroq llame title_mapped). Prohibido editar el JSON de
   settings con el launcher corriendo.
2. **Verificación en juego**: lanzar el juego, revisar
   - `session.log`: `mod "…\kelvaroq-radio-shim.dll" loaded`;
   - `kelvaroq-radio-shim.log` (junto al DLL en mods): build check OK (timestamp
     `0x6AF783D4`), ViceHook resuelto con 7 exports, `asi DESCUBIERTO`,
     `vise_plugin_init devolvio 0`, capacidades consultadas, PRIMER tick;
   - que Kerosene siga tickeando (coexistencia) y que `ViceHook.log` no muestre
     `script of module … faulted`.
3. **Riesgos abiertos**:
   - El check de build usa el timestamp de la imagen **bajo Kelvaroq**; si Kelvaroq remapea
     o la imagen difiere de LarpNeo, el shim se queda inerte por diseño (logueado) —
     habría que recalcular `kExpectedCoTimestamp`/`kExpectedImageSize`.
   - `radio_host_layout()` del plugin: si el layout bajo Kelvaroq no matchea
     (`script-host\profiles`+`gta6-custom-radio`, o `BUILD.txt` con prefijo
     `LARP-FRONTIER`), el plugin loguea WARN y retorna `VISE_OK` temprano → idle. A
     validar en fase 4 mirando el log del plugin (`radio_log`) y el WARN del shim.
   - Conflictos de offsets del RE (`[0xCC720]` vs `[0xCC920]`) no afectan al shim (usa
     exports), sí a futuros hooks directos.
   - ~~Ancho de retornos de `nativeCall`~~: **resuelto**. El shim empaqueta los 4×u32 en dos
     slots (`returns[0] = r1<<32 | r0`, `returns[1] = r3<<32 | r2`) y reporta
     `return_count=2`, que es el layout que `return_handle`/`return_vec3` del SDK leen; el
     header del SDK queda stock. Verificado en juego: `PLAYER_PED_ID` (0 args),
     `GET_VEHICLE_PED_IS_USING` (3 slots: handle lo+hi + bool) y `_GET_ENTITY_RADIO_IS_ON`
     (2 slots: handle lo+hi) devuelven handles válidos y el plugin detecta el vehículo
     (`car radio on` / `car radio off`). 0 WARN y 0 returns NULL en 132354 invocaciones.
   - Sin probar aún: fibra real de ViceHook, `scriptWait(0)` a 50 Hz, descubrimiento del
     asi cuando ViceHook lo carga él mismo tras title_mapped.
