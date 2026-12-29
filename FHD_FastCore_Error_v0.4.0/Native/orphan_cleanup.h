#ifndef ORPHAN_CLEANUP_H
#define ORPHAN_CLEANUP_H

#include "resource_guard.h"

void set_orphan_cleanup(int mode, VisualLog log);
void cleanup_saved_world_entry(void);
void cleanup_saved_image_entry(void);
void cleanup_combat_shot_entry(void);
void cleanup_missiles_open_scene_entry(void);
void cleanup_missiles_refresh_scene_entry(void);
void countable_unit_size_entry(void);
void countable_merge_weight_entry(void);
void guarded_countable_pickup(const Byte *frame);

int orphan_cleanup_live_now(unsigned int *out_missiles, unsigned int *out_awards);

int orphan_cleanup_extended_now(unsigned int *out_missiles, unsigned int *out_awards, unsigned int *out_debris, unsigned int *out_news, int auto_only_if_heavy);

int orphan_scan_script_tails(unsigned int *out_star_tails, unsigned int *out_ship_tails, int do_clean);

#endif
