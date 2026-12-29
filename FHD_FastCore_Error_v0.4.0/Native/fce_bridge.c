#include <stdint.h>

__declspec(dllimport) int __stdcall VirtualProtect(void *a, uint32_t s, uint32_t p, uint32_t *o);
__declspec(dllimport) int __stdcall FlushInstructionCache(void *h, const void *a, uint32_t s);
__declspec(dllimport) int __stdcall GetModuleHandleExW(uint32_t f, const uint16_t *n, void **m);
__declspec(dllimport) void * __stdcall CreateFileW(const uint16_t *fn, uint32_t acc, uint32_t share, void *sa, uint32_t disp, uint32_t flags, void *tmpl);
__declspec(dllimport) int __stdcall ReadFile(void *h, void *buf, uint32_t n, uint32_t *read, void *ov);
__declspec(dllimport) int __stdcall WriteFile(void *h, const void *buf, uint32_t n, uint32_t *written, void *ov);
__declspec(dllimport) int __stdcall CloseHandle(void *h);
__declspec(dllimport) void * __stdcall FindFirstFileW(const uint16_t *pat, void *fd);
__declspec(dllimport) int __stdcall FindNextFileW(void *h, void *fd);
__declspec(dllimport) int __stdcall FindClose(void *h);
__declspec(dllimport) uint32_t __stdcall GetFileAttributesW(const uint16_t *fn);
__declspec(dllimport) uint32_t __stdcall SetFilePointer(void *h, int32_t dist, int32_t *hi, uint32_t method);
__declspec(dllimport) uint32_t __stdcall GetTickCount(void);
__declspec(dllimport) int __stdcall GlobalMemoryStatusEx(void *buf);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(int64_t *cnt);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(int64_t *freq);
__declspec(dllimport) void * __stdcall GetModuleHandleW(const uint16_t *name);
__declspec(dllimport) void * __stdcall GetProcAddress(void *mod, const char *name);
__declspec(dllimport) void * __stdcall LoadLibraryA(const char *name);
__declspec(dllimport) void * __stdcall GlobalAlloc(uint32_t flags, uint32_t bytes);
__declspec(dllimport) void * __stdcall GlobalLock(void *hmem);
__declspec(dllimport) int __stdcall GlobalUnlock(void *hmem);
__declspec(dllimport) void * __stdcall GlobalFree(void *hmem);



/* Thunks for -fno-leading-underscore object files */
int __stdcall b_VirtualProtect(void *a, uint32_t s, uint32_t p, uint32_t *o) __asm__("VirtualProtect@16");
int __stdcall b_VirtualProtect(void *a, uint32_t s, uint32_t p, uint32_t *o) { return VirtualProtect(a, s, p, o); }

int __stdcall b_FlushInstructionCache(void *h, const void *a, uint32_t s) __asm__("FlushInstructionCache@12");
int __stdcall b_FlushInstructionCache(void *h, const void *a, uint32_t s) { return FlushInstructionCache(h, a, s); }

int __stdcall b_GetModuleHandleExW(uint32_t f, const uint16_t *n, void **m) __asm__("GetModuleHandleExW@12");
int __stdcall b_GetModuleHandleExW(uint32_t f, const uint16_t *n, void **m) { return GetModuleHandleExW(f, n, m); }

void * __stdcall b_CreateFileW(const uint16_t *fn, uint32_t acc, uint32_t share, void *sa, uint32_t disp, uint32_t flags, void *tmpl) __asm__("fce_CreateFileW@28");
void * __stdcall b_CreateFileW(const uint16_t *fn, uint32_t acc, uint32_t share, void *sa, uint32_t disp, uint32_t flags, void *tmpl) { return CreateFileW(fn, acc, share, sa, disp, flags, tmpl); }

int __stdcall b_ReadFile(void *h, void *buf, uint32_t n, uint32_t *read, void *ov) __asm__("fce_ReadFile@20");
int __stdcall b_ReadFile(void *h, void *buf, uint32_t n, uint32_t *read, void *ov) { return ReadFile(h, buf, n, read, ov); }

int __stdcall b_WriteFile(void *h, const void *buf, uint32_t n, uint32_t *written, void *ov) __asm__("fce_WriteFile@20");
int __stdcall b_WriteFile(void *h, const void *buf, uint32_t n, uint32_t *written, void *ov) { return WriteFile(h, buf, n, written, ov); }

int __stdcall b_CloseHandle(void *h) __asm__("fce_CloseHandle@4");
int __stdcall b_CloseHandle(void *h) { return CloseHandle(h); }

void * __stdcall b_FindFirstFileW(const uint16_t *pat, void *fd) __asm__("fce_FindFirstFileW@8");
void * __stdcall b_FindFirstFileW(const uint16_t *pat, void *fd) { return FindFirstFileW(pat, fd); }

int __stdcall b_FindNextFileW(void *h, void *fd) __asm__("fce_FindNextFileW@8");
int __stdcall b_FindNextFileW(void *h, void *fd) { return FindNextFileW(h, fd); }

int __stdcall b_FindClose(void *h) __asm__("fce_FindClose@4");
int __stdcall b_FindClose(void *h) { return FindClose(h); }

uint32_t __stdcall b_GetFileAttributesW(const uint16_t *fn) __asm__("fce_GetFileAttributesW@4");
uint32_t __stdcall b_GetFileAttributesW(const uint16_t *fn) { return GetFileAttributesW(fn); }

/* FHDNative Plugin ABI exports */
extern int __stdcall real_Query(void *out) __asm__("FHDPlugin_Query@4");
extern uint32_t __stdcall real_Init(const void *host) __asm__("FHDPlugin_Initialize@4");
__declspec(dllexport) int __stdcall FHDPlugin_Query(void *out) { return real_Query(out); }
__declspec(dllexport) uint32_t __stdcall FHDPlugin_Initialize(const void *host) { return real_Init(host); }

/* 0-argument ScriptLibs exports (ABI-safe across stdcall & cdecl) */
#define EXP_INT0(NAME) \
    extern int real_##NAME(void) __asm__(#NAME); \
    __declspec(dllexport) int __stdcall NAME(void) { return real_##NAME(); }

#define EXP_STR0(NAME) \
    extern const uint16_t *real_##NAME(void) __asm__(#NAME); \
    __declspec(dllexport) const uint16_t * __stdcall NAME(void) { return real_##NAME(); }

EXP_INT0(FHDFCE_OnStartSession)
EXP_INT0(FHDFCE_OnLoadCheck)
EXP_INT0(FHDFCE_OnLoadCheckTest)
EXP_INT0(FHDFCE_GetPopupPending)
EXP_INT0(FHDFCE_MarkPopupShown)
EXP_STR0(FHDFCE_GetPopupText)
EXP_STR0(FHDFCE_GetStatsHeader)
EXP_INT0(FHDFCE_RefreshReport)
EXP_INT0(FHDFCE_GetPageIndex)
EXP_INT0(FHDFCE_GetPageCount)
EXP_INT0(FHDFCE_PrevPage)
EXP_INT0(FHDFCE_NextPage)
EXP_INT0(FHDFCE_OnCloseOverlay)
EXP_STR0(FHDFCE_GetPageText)

EXP_INT0(FHDFCE_GetPresimDays)
EXP_INT0(FHDFCE_DecPresimDays)
EXP_INT0(FHDFCE_IncPresimDays)
EXP_INT0(FHDFCE_GetFastSector)
EXP_INT0(FHDFCE_ToggleFastSector)
EXP_INT0(FHDFCE_GetFastFaction)
EXP_INT0(FHDFCE_ToggleFastFaction)
EXP_INT0(FHDFCE_GetFastRating)
EXP_INT0(FHDFCE_ToggleFastRating)
EXP_INT0(FHDFCE_GetGuardAvg)
EXP_INT0(FHDFCE_ToggleGuardAvg)
EXP_INT0(FHDFCE_GetFastRatio)
EXP_INT0(FHDFCE_ToggleFastRatio)
EXP_INT0(FHDFCE_GetGuardIcons)
EXP_INT0(FHDFCE_ToggleGuardIcons)
EXP_INT0(FHDFCE_GetGuardPilots)
EXP_INT0(FHDFCE_ToggleGuardPilots)
EXP_INT0(FHDFCE_GetGuardRecovery)
EXP_INT0(FHDFCE_ToggleGuardRecovery)
EXP_INT0(FHDFCE_GetOrphanMode)
EXP_INT0(FHDFCE_CycleOrphanMode)
EXP_INT0(FHDFCE_GetPopupEnabled)
EXP_INT0(FHDFCE_TogglePopupEnabled)
EXP_INT0(FHDFCE_GetRestartNeeded)
EXP_INT0(FHDFCE_GetMainMenuMoved)
EXP_INT0(FHDFCE_MarkMainMenuMoved)
EXP_INT0(FHDFCE_GetSpeedup)
EXP_INT0(FHDFCE_ToggleSpeedup)
EXP_INT0(FHDFCE_GetErrorGuard)
EXP_INT0(FHDFCE_ToggleErrorGuard)
EXP_INT0(FHDFCE_ShowSafeView)
EXP_INT0(FHDFCE_ShowRiskView)
EXP_INT0(FHDFCE_ShowFixesView)
EXP_INT0(FHDFCE_ShowLogView)
EXP_INT0(FHDFCE_GetViewMode)
EXP_INT0(FHDFCE_RunCleanNow)
EXP_STR0(FHDFCE_GetCleanStatus)
EXP_INT0(FHDFCE_ShowProfView)
EXP_INT0(FHDFCE_GetAutoClean)
EXP_INT0(FHDFCE_ToggleAutoClean)
EXP_STR0(FHDFCE_GetRamText)



int __stdcall DllMain(void *h, uint32_t r, void *res) { (void)h; (void)r; (void)res; return 1; }

uint32_t __stdcall b_SetFilePointer(void *h, int32_t d, int32_t *hi, uint32_t m) __asm__("fce_SetFilePointer@16");
uint32_t __stdcall b_SetFilePointer(void *h, int32_t d, int32_t *hi, uint32_t m) { return SetFilePointer(h, d, hi, m); }
uint32_t __stdcall b_GetTickCount(void) __asm__("fce_GetTickCount@0");
uint32_t __stdcall b_GetTickCount(void) { return GetTickCount(); }

int __stdcall b_GlobalMemoryStatusEx(void *buf) __asm__("fce_GlobalMemoryStatusEx@4");
int __stdcall b_GlobalMemoryStatusEx(void *buf) { return GlobalMemoryStatusEx(buf); }
int __stdcall b_QueryPerformanceCounter(int64_t *cnt) __asm__("fce_QueryPerformanceCounter@4");
int __stdcall b_QueryPerformanceCounter(int64_t *cnt) { return QueryPerformanceCounter(cnt); }
int __stdcall b_QueryPerformanceFrequency(int64_t *freq) __asm__("fce_QueryPerformanceFrequency@4");
int __stdcall b_QueryPerformanceFrequency(int64_t *freq) { return QueryPerformanceFrequency(freq); }
void * __stdcall b_GetModuleHandleW(const uint16_t *name) __asm__("fce_GetModuleHandleW@4");
void * __stdcall b_GetModuleHandleW(const uint16_t *name) { return GetModuleHandleW(name); }
void * __stdcall b_GetProcAddress(void *mod, const char *name) __asm__("fce_GetProcAddress@8");
void * __stdcall b_GetProcAddress(void *mod, const char *name) { return GetProcAddress(mod, name); }

void * __stdcall b_LoadLibraryA(const char *name) __asm__("fce_LoadLibraryA@4");
void * __stdcall b_LoadLibraryA(const char *name) { return LoadLibraryA(name); }
void * __stdcall b_GlobalAlloc(uint32_t f, uint32_t sz) __asm__("fce_GlobalAlloc@8");
void * __stdcall b_GlobalAlloc(uint32_t f, uint32_t sz) { return GlobalAlloc(f, sz); }
void * __stdcall b_GlobalLock(void *h) __asm__("fce_GlobalLock@4");
void * __stdcall b_GlobalLock(void *h) { return GlobalLock(h); }
int __stdcall b_GlobalUnlock(void *h) __asm__("fce_GlobalUnlock@4");
int __stdcall b_GlobalUnlock(void *h) { return GlobalUnlock(h); }
void * __stdcall b_GlobalFree(void *h) __asm__("fce_GlobalFree@4");
void * __stdcall b_GlobalFree(void *h) { return GlobalFree(h); }
