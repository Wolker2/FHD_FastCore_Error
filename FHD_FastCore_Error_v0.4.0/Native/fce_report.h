#ifndef FCE_REPORT_H
#define FCE_REPORT_H

#include "resource_guard.h"

typedef struct {
    int presim_days;
    int fast_sector;
    int fast_faction;
    int fast_rating;
    int guard_avg;
    int fast_ratio;
    int guard_icons;
    int guard_pilots;
    int guard_recovery;
    int orphan_cleanup;
    int show_load_popup;
    int auto_clean;
} FceOptions;

extern FceOptions g_fce_opts;
extern volatile int g_fce_restart_needed;

void fce_report_init(const Wide *game_root, const Wide *config_path, VisualLog orig_log);
void __attribute__((stdcall)) fce_capture_log(const Wide *plugin_id, const Wide *message);

/* 0-argument ScriptLibs exports (ABI-safe across stdcall/cdecl) */
int FHDFCE_OnStartSession(void);
int FHDFCE_OnLoadCheck(void);
int FHDFCE_OnLoadCheckTest(void);
int FHDFCE_GetPopupPending(void);
int FHDFCE_MarkPopupShown(void);
const Wide *FHDFCE_GetPopupText(void);
const Wide *FHDFCE_GetStatsHeader(void);
int FHDFCE_RefreshReport(void);
int FHDFCE_GetPageIndex(void);
int FHDFCE_GetPageCount(void);
int FHDFCE_PrevPage(void);
int FHDFCE_NextPage(void);
int FHDFCE_OnCloseOverlay(void);
int fce_is_overlay_open(void);
void fce_on_save_mods_c(const Wide *save_mods, const Wide *current_mods);
void fce_set_overlay_open(int open_flag);
const Wide *fce_get_page_label(void);
const Wide *FHDFCE_GetPageText(void);

int FHDFCE_GetPresimDays(void);
int FHDFCE_DecPresimDays(void);
int FHDFCE_IncPresimDays(void);
int FHDFCE_GetFastSector(void);
int FHDFCE_ToggleFastSector(void);
int FHDFCE_GetFastFaction(void);
int FHDFCE_ToggleFastFaction(void);
int FHDFCE_GetFastRating(void);
int FHDFCE_ToggleFastRating(void);
int FHDFCE_GetGuardAvg(void);
int FHDFCE_ToggleGuardAvg(void);
int FHDFCE_GetFastRatio(void);
int FHDFCE_ToggleFastRatio(void);
int FHDFCE_GetGuardIcons(void);
int FHDFCE_ToggleGuardIcons(void);
int FHDFCE_GetGuardPilots(void);
int FHDFCE_ToggleGuardPilots(void);
int FHDFCE_GetGuardRecovery(void);
int FHDFCE_ToggleGuardRecovery(void);
int FHDFCE_GetOrphanMode(void);
int FHDFCE_CycleOrphanMode(void);
int FHDFCE_GetPopupEnabled(void);
int FHDFCE_TogglePopupEnabled(void);
int FHDFCE_GetRestartNeeded(void);
int FHDFCE_GetMainMenuMoved(void);
int FHDFCE_MarkMainMenuMoved(void);


int FHDFCE_GetSpeedup(void);
int FHDFCE_ToggleSpeedup(void);
int FHDFCE_GetErrorGuard(void);
int FHDFCE_ToggleErrorGuard(void);
int FHDFCE_ShowSafeView(void);
int FHDFCE_ShowRiskView(void);
int FHDFCE_ShowFixesView(void);
int FHDFCE_ShowLogView(void);
int FHDFCE_GetViewMode(void);
int FHDFCE_RunCleanNow(void);
const Wide *FHDFCE_GetCleanStatus(void);

int FHDFCE_ShowProfView(void);
int FHDFCE_GetAutoClean(void);
int FHDFCE_ToggleAutoClean(void);
const Wide *FHDFCE_GetRamText(void);

void fce_prof_begin(long long *t0);
void fce_turn_wait_end(long long t0);
extern Word32 g_fce_orbit_hits;
extern Word32 g_fce_orbit_misses;
extern Word32 g_fce_repel_calls;
extern Word32 g_fce_repel_skipped;
void fce_modlog_line(const Wide *tag, const Wide *message);
#endif
