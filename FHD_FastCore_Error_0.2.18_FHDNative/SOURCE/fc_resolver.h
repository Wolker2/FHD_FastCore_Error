#ifndef FC_RESOLVER_H
#define FC_RESOLVER_H

typedef unsigned char FcByte;
typedef unsigned int FcWord32;

typedef void *(__attribute__((stdcall)) *FcFindPatternFn)(const char *, int, FcWord32 *);
typedef void *(__attribute__((stdcall)) *FcResolveVmtFn)(const char *, FcWord32 *, void **);

extern int fc_dynamic_mode;
int fc_resolve_all(FcFindPatternFn find_pat, FcResolveVmtFn find_vmt);
FcWord32 fc_va(FcWord32 orig_va);
int fc_has_all(const FcWord32 *orig_vas, int count);

/* Per-module late-binding functions called once after fc_resolve_all */
void fc_bind_orphan_cleanup(void);
void fc_bind_resource_guard(void);
void fc_bind_save_recovery(void);
void fc_bind_scene_recovery(void);
void fc_bind_script_recovery(void);

FcWord32 fc_missing_va(int ordinal);

#endif
