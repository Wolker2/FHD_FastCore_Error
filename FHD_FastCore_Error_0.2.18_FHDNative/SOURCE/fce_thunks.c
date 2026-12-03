#include <stdint.h>
__declspec(dllimport) int __stdcall VirtualProtect(void *addr, uint32_t size, uint32_t prot, uint32_t *old_prot);
__declspec(dllimport) int __stdcall FlushInstructionCache(void *proc, const void *addr, uint32_t size);
__declspec(dllimport) int __stdcall GetModuleHandleExW(uint32_t flags, const uint16_t *name, void **mod);

int __stdcall t_VirtualProtect(void *a, uint32_t s, uint32_t p, uint32_t *o) { return VirtualProtect(a, s, p, o); }
int __stdcall t_FlushInstructionCache(void *h, const void *a, uint32_t s) { return FlushInstructionCache(h, a, s); }
int __stdcall t_GetModuleHandleExW(uint32_t f, const uint16_t *n, void **m) { return GetModuleHandleExW(f, n, m); }
