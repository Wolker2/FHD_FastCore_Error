#ifndef FAST_EXT_H
#define FAST_EXT_H

#include "fc_resolver.h"
#include "fast_paths.h"
#include "fce_report.h"

typedef int (*FastExtWriteFn)(Word32 addr, const Byte *bytes, int len);
typedef void (*FastExtLogFn)(const Wide *msg);

/* Installed when Game Speedup (EnableSpeedups) is ON */
void fast_ext_install_speedups(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn);

/* Installed when Error Interception (EnableErrorGuard) is ON */
void fast_ext_install_guards(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn);

/* Always installed: mouse wheel page-switching & blocking underlying CfgSettings scroll */
void fast_ext_install_ui_hooks(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn);

#endif
