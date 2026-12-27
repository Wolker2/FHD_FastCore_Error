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
    int fast_turn_clicks;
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
int FHDFCE_GetFastTurnClicks(void);
int FHDFCE_ToggleFastTurnClicks(void);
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

void fce_modlog_line(const Wide *tag, const Wide *message);
#endif
