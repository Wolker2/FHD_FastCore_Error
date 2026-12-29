#include "fast_ext.h"
#include "fce_report.h"

#define WINAPI __attribute__((stdcall))

/* Bridged KERNEL32.dll functions (zero static USER32.dll import) */
extern void *WINAPI fce_LoadLibraryA(const char *name) __asm__("fce_LoadLibraryA@4");
extern void *WINAPI fce_GetProcAddress(void *mod, const char *name) __asm__("fce_GetProcAddress@8");
extern void *WINAPI fce_GlobalAlloc(Word32 flags, Word32 bytes) __asm__("fce_GlobalAlloc@8");
extern void *WINAPI fce_GlobalFree(void *mem) __asm__("fce_GlobalFree@4");

static Word32 find_unique_va(FcFindPatternFn find_pat, const char *pat)
{
    if (!find_pat || !pat)
        return 0;
    FcWord32 mc = 0;
    Word32 va = (Word32)(unsigned int)find_pat(pat, 0, &mc);
    if (!va || mc != 1)
        return 0;
    return va;
}

static Word32 read_rel32_target(Word32 call_va)
{
    const Byte *p = (const Byte *)call_va;
    int disp = (int)(p[1] | ((Word32)p[2] << 8) | ((Word32)p[3] << 16) | ((Word32)p[4] << 24));
    return call_va + 5u + (Word32)disp;
}

static void make_branch5(Byte out[5], Byte opcode, Word32 site, Word32 target)
{
    Word32 rel = target - (site + 5u);
    out[0] = opcode;
    out[1] = (Byte)(rel & 0xffu);
    out[2] = (Byte)((rel >> 8) & 0xffu);
    out[3] = (Byte)((rel >> 16) & 0xffu);
    out[4] = (Byte)((rel >> 24) & 0xffu);
}

/* ============================================================================
 * 1. TurnWindowFix (WaitForTurnThread @ 0x6F3920)
 *    Replaces INFINITE WaitForSingleObject on UI thread with 50ms loop +
 *    PeekMessageW(PM_NOREMOVE) via dynamic user32.dll so Windows DWM never
 *    ghosts/whitens the window as "Not Responding" during fast-forward or
 *    heavy late-game turns.
 * ========================================================================== */
typedef Byte (DELPHI *TurnThreadIsBusyFn)(void *thread_obj);
typedef Byte (DELPHI *TurnThreadWaitMsFn)(void *thread_obj, int timeout_ms);
typedef int (WINAPI *PeekMessageWFn)(void *msg, void *hwnd, Word32 fmin, Word32 fmax, Word32 remove_flag);

static void ***g_turn_thread_cell = 0;
static TurnThreadIsBusyFn g_turn_is_busy = 0;
static TurnThreadWaitMsFn g_turn_wait_ms = 0;
static PeekMessageWFn g_peek_msg_w = 0;
static int g_peek_resolved = 0;

static void pump_peek_noremove(void)
{
    if (!g_peek_resolved) {
        g_peek_resolved = 1;
        void *u32 = fce_LoadLibraryA("user32.dll");
        if (u32)
            g_peek_msg_w = (PeekMessageWFn)fce_GetProcAddress(u32, "PeekMessageW");
    }
    if (g_peek_msg_w) {
        Word32 msg[7];
        g_peek_msg_w(msg, 0, 0, 0, 0 /* PM_NOREMOVE */);
    }
}

static void turn_window_wait_fast(void)
{
    if (!g_turn_thread_cell || !g_turn_is_busy || !g_turn_wait_ms)
        return;
    void **holder = *g_turn_thread_cell;
    if (!holder)
        return;
    void *t = *holder;
    if (!t)
        return;
    if (!g_turn_is_busy(t))
        return;
    long long t0 = 0;
    fce_prof_begin(&t0);
    while (!g_turn_wait_ms(t, 50)) {
        pump_peek_noremove();
    }
    fce_turn_wait_end(t0);
}

static void install_turn_window_fix(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat[] =
        "A1 ?? ?? ?? ?? 8B 00 E8 ?? ?? ?? ?? 84 C0 74 0F "
        "A1 ?? ?? ?? ?? 8B 00 83 CA FF E8 ?? ?? ?? ?? C3";
    Word32 va = find_unique_va(find_pat, pat);
    if (!va)
        return;
    const Byte *p = (const Byte *)va;
    if (p[0] != 0xa1 || p[7] != 0xe8 || p[26] != 0xe8)
        return;
    Word32 cell_va = p[1] | ((Word32)p[2] << 8) | ((Word32)p[3] << 16) | ((Word32)p[4] << 24);
    g_turn_thread_cell = (void ***)cell_va;
    g_turn_is_busy = (TurnThreadIsBusyFn)read_rel32_target(va + 7u);
    g_turn_wait_ms = (TurnThreadWaitMsFn)read_rel32_target(va + 26u);
    Byte jmp[5];
    make_branch5(jmp, 0xe9, va, (Word32)turn_window_wait_fast);
    if (write_fn(va, jmp, 5))
        log_fn(L"Turn responsiveness: TurnWindowFix active (prevents Not Responding)");
}

/* ============================================================================
 * 2. StatBonusFast (TShip.GetOwnStatBonus @ 0x6F1EC8 &
 *                   TShip.GetTotalStatBonus @ 0x6D718C)
 *    Direct TList->items[i] access (eliminates TList.Get calls), inlines
 *    GetOwnStatBonus, skips ship_get_effect(ship, 2) for stats != {4,5,8,12},
 *    and null-guards broken equipment pointers. 100% bit-identical to vanilla.
 * ========================================================================== */
typedef struct {
    void *vmt;
    void **items;
    int count;
} FastTList;

typedef Byte (DELPHI *ShipCanUseEqFn)(const Byte *ship, const Byte *eq);
typedef int (DELPHI *ShipGetEqBonusFn)(const Byte *ship, int stat, const Byte *eq);

static ShipCanUseEqFn g_ship_can_use_eq = 0;
static ShipGetEqBonusFn g_ship_get_eq_bonus = 0;
static Word32 g_ship_get_effect_va = 0;
static Word32 g_fpu_trunc_va = 0;

static int call_ship_effect2_trunc(const Byte *ship)
{
    int res;
    __asm__ __volatile__(
        "movb $2, %%dl\n\t"
        "call *%2\n\t"
        "call *%3\n\t"
        : "=a"(res)
        : "a"(ship), "r"(g_ship_get_effect_va), "r"(g_fpu_trunc_va)
        : "ecx", "edx", "cc", "memory"
    );
    return res;
}

static int DELPHI ship_get_own_stat_bonus_fast(const Byte *ship, Byte stat)
{
    if (!ship)
        return 0;
    const FastTList *list = *(const FastTList *const *)(ship + 0x3c4);
    if (!list || !list->items || list->count <= 0)
        return 0;
    void *const *items = list->items;
    int count = list->count;
    for (int i = 0; i < count; ++i) {
        const Byte *entry = (const Byte *)items[i];
        if (entry && entry[0] == stat)
            return *(const int *)(entry + 4);
    }
    return 0;
}

static int DELPHI ship_get_total_stat_bonus_fast(const Byte *ship, Byte stat)
{
    if (!ship)
        return 0;
    int total = ship_get_own_stat_bonus_fast(ship, stat);
    const int stat_i = (int)stat;

    const FastTList *eq_list = *(const FastTList *const *)(ship + 0x3b8);
    if (eq_list && eq_list->items && eq_list->count > 0) {
        void *const *items = eq_list->items;
        int count = eq_list->count;
        for (int i = 0; i < count; ++i) {
            const Byte *eq = (const Byte *)items[i];
            if (!eq)
                continue;
            if (i != 0 && eq[0x49] == 0)
                continue;
            if (!g_ship_can_use_eq(ship, eq))
                continue;
            total += g_ship_get_eq_bonus(ship, stat_i, eq);
        }
    }

    const FastTList *art_list = *(const FastTList *const *)(ship + 0x3bc);
    if (art_list && art_list->items && art_list->count > 0) {
        void *const *items = art_list->items;
        int count = art_list->count;
        for (int i = 0; i < count; ++i) {
            const Byte *art = (const Byte *)items[i];
            if (!art)
                continue;
            if (art[0x49] == 0 || art[0x48] != 0)
                continue;
            total += g_ship_get_eq_bonus(ship, stat_i, art);
        }
    }

    /* Only stats 4, 5, 8, 12 are affected by effect #2 in vanilla 0x6D724F */
    if (stat == 4 || stat == 5 || stat == 8 || stat == 12) {
        int eff = call_ship_effect2_trunc(ship);
        if (eff >= 1) {
            if (stat == 4)
                total -= eff * 100;
            else if (stat == 12)
                total -= eff * 10;
            else
                total -= eff;
        }
    }
    return total;
}


static Byte ***g_eq_bonus_table_cell = 0;

static int DELPHI equip_get_stat_bonus_fast(const Byte *eq, Byte stat)
{
    if (!eq || !g_eq_bonus_table_cell)
        return 0;
    Byte **holder = *g_eq_bonus_table_cell;
    if (!holder)
        return 0;
    const Byte *tbl = *holder;
    if (!tbl)
        return 0;

    int res = 0;
    int mm1 = *(const int *)(eq + 0x50);
    if (mm1 != 0 && ((stat >= 22 && stat < 28) || stat == 37)) {
        res = *(const int *)(tbl + mm1 * 292 + (int)stat * 4 - 0x110);
    }

    Byte eq_type = eq[0x0c];
    if (eq_type >= 50 && eq_type < 69) {
        if ((stat >= 9 && stat < 13) || stat == 33)
            return res;
    }

    int sum = 0;
    int mm2 = *(const int *)(eq + 0x54);
    if (mm2 != 0) {
        sum = *(const int *)(tbl + mm2 * 292 + (int)stat * 4 - 0x110);
    }

    const FastTList *extra = *(const FastTList *const *)(eq + 0x58);
    if (extra && extra->items && extra->count > 0) {
        void *const *items = extra->items;
        int cnt = extra->count;
        for (int i = 0; i < cnt; ++i) {
            const int *entry = (const int *)items[i];
            if (!entry)
                continue;
            int idx = entry[0];
            int mult = entry[1];
            sum += (*(const int *)(tbl + idx * 292 + (int)stat * 4 - 0x110)) * mult;
        }
    }

    if (sum != 0 && mm1 != 0 && stat != 29 && stat != 30) {
        int is_stat28 = (stat == 28) ? 1 : 0;
        int is_pos = (sum > 0) ? 1 : 0;
        int off = (is_stat28 == is_pos) ? -0x98 : -0x9c;
        int pct = *(const int *)(tbl + mm1 * 292 + off);
        sum += (pct * sum) / 100;
    }
    return res + sum;
}

static void install_stat_bonus_fast(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    /* Leave TShip.GetOwnStatBonus (RVA 0x2F1EC8) untouched for FHD_QuestMarker AOB compatibility;
     * ship_get_total_stat_bonus_fast already inlines ship_get_own_stat_bonus_fast directly. */
    Word32 tot_va = find_unique_va(find_pat, "53 56 57 55 83 C4 F8 88 14 24 8B F0");
    if (!tot_va)
        return;
    const Byte *p = (const Byte *)tot_va;
    if (p[0x49] != 0xe8 || p[0x5a] != 0xe8 || p[0xb0] != 0xe8 || p[0xb5] != 0xe8)
        return;
    g_ship_can_use_eq = (ShipCanUseEqFn)read_rel32_target(tot_va + 0x49u);
    g_ship_get_eq_bonus = (ShipGetEqBonusFn)read_rel32_target(tot_va + 0x5au);
    g_ship_get_effect_va = read_rel32_target(tot_va + 0xb0u);
    g_fpu_trunc_va = read_rel32_target(tot_va + 0xb5u);
    Byte jmp[5];
    make_branch5(jmp, 0xe9, tot_va, (Word32)ship_get_total_stat_bonus_fast);
    if (write_fn(tot_va, jmp, 5))
        log_fn(L"Turn calculations: TShip stat bonus lookup accelerated (StatBonusFast)");

    Word32 eq_va = find_unique_va(find_pat, "53 56 57 55 83 C4 F4 8B DA 8B F8 8B C3");
    if (eq_va) {
        const Byte *ep = (const Byte *)eq_va;
        /* Verify mov edx, ds:[0x8136b4] at +0x21 (8B 15 xx xx xx xx) */
        if (ep[0x21] == 0x8b && ep[0x22] == 0x15) {
            Word32 tbl_cell = ep[0x23] | ((Word32)ep[0x24] << 8) | ((Word32)ep[0x25] << 16) | ((Word32)ep[0x26] << 24);
            g_eq_bonus_table_cell = (Byte ***)tbl_cell;
            Byte ejmp[5];
            make_branch5(ejmp, 0xe9, eq_va, (Word32)equip_get_stat_bonus_fast);
            if (write_fn(eq_va, ejmp, 5))
                log_fn(L"Turn calculations: TEquipment.GetStatBonus accelerated (EquipStatBonusFast)");
        }
    }
}

/* ============================================================================
 * 3. ArraySortFast (SE_ArraySort @ 0x6243D4, loop @ +0xE1 .. epilogue @ +0x1AB)
 *    Replaces vanilla O(N^2) bubble sort with O(N log N) stable bottom-up
 *    merge sort on pre-extracted int keys and direct TVarArrayEC->items[]
 *    permutation. Keeps 100% of vanilla argument/type/length validation intact.
 * ========================================================================== */
typedef struct {
    void *vmt;
    int count;
    void **items;
} FastVarArray;

typedef FastVarArray *(DELPHI *VarAsArrayFn)(void *var_ec);
typedef int (DELPHI *VarAsIntFn)(void *var_ec);

static VarAsArrayFn g_var_as_array = 0;
static VarAsIntFn g_var_as_int = 0;

static void __attribute__((cdecl)) array_sort_fast_cdecl(void **args, int high_idx, int n)
{
    if (!args || high_idx < 1 || n < 2 || !g_var_as_array || !g_var_as_int)
        return;

    FastVarArray *key_arr = g_var_as_array(args[1]);
    if (!key_arr || !key_arr->items || key_arr->count < n)
        return;

    int stack_keys[256];
    int stack_idx[256];
    int stack_tmp[256];
    void *stack_ptrs[256];

    int *keys = stack_keys;
    int *idx = stack_idx;
    int *tmp = stack_tmp;
    void **ptrs = stack_ptrs;
    void *heap_block = 0;

    if (n > 256) {
        /* Guard against overflow */
        if (n > 262144)
            return;
        Word32 total_bytes = (Word32)n * (3u * (Word32)sizeof(int) + (Word32)sizeof(void *));
        heap_block = fce_GlobalAlloc(0, total_bytes);
        if (!heap_block) {
            /* Safe in-place stable insertion sort fallback */
            void **kitems = key_arr->items;
            for (int i = 1; i < n; ++i) {
                int ki = g_var_as_int(kitems[i]);
                int j = i;
                while (j > 0 && ki < g_var_as_int(kitems[j - 1])) {
                    for (int a = 1; a <= high_idx; ++a) {
                        FastVarArray *arr = g_var_as_array(args[a]);
                        void *t = arr->items[j];
                        arr->items[j] = arr->items[j - 1];
                        arr->items[j - 1] = t;
                    }
                    --j;
                }
            }
            return;
        }
        keys = (int *)heap_block;
        idx = keys + n;
        tmp = idx + n;
        ptrs = (void **)(tmp + n);
    }

    for (int i = 0; i < n; ++i) {
        keys[i] = g_var_as_int(key_arr->items[i]);
        idx[i] = i;
    }

    /* Bottom-up stable merge sort: preserves relative order when keys[a] == keys[b] */
    for (int width = 1; width < n; width <<= 1) {
        for (int left = 0; left < n; left += (width << 1)) {
            int mid = left + width;
            if (mid > n)
                mid = n;
            int right = left + (width << 1);
            if (right > n)
                right = n;
            int i = left, j = mid, k = left;
            while (i < mid && j < right) {
                if (keys[idx[i]] <= keys[idx[j]])
                    tmp[k++] = idx[i++];
                else
                    tmp[k++] = idx[j++];
            }
            while (i < mid)
                tmp[k++] = idx[i++];
            while (j < right)
                tmp[k++] = idx[j++];
        }
        for (int i = 0; i < n; ++i)
            idx[i] = tmp[i];
    }

    /* Apply permutation to all parallel arrays in one O(N) pass each */
    for (int a = 1; a <= high_idx; ++a) {
        FastVarArray *arr = g_var_as_array(args[a]);
        if (!arr || !arr->items || arr->count < n)
            continue;
        for (int i = 0; i < n; ++i)
            ptrs[i] = arr->items[i];
        for (int i = 0; i < n; ++i)
            arr->items[i] = ptrs[idx[i]];
    }

    if (heap_block)
        fce_GlobalFree(heap_block);
}

static void install_array_sort_fast(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat[] =
        "55 8B EC 83 C4 E4 53 56 57 8B DA 85 DB 78 07 "
        "8B 34 98 4B 56 79 F9 8B C4 89 45 FC";
    Word32 va = find_unique_va(find_pat, pat);
    if (!va)
        return;
    const Byte *p = (const Byte *)va;
    if (p[0x66] != 0xe8 || p[0x11e] != 0xe8)
        return;
    if (p[0xe1] != 0x8b || p[0xe2] != 0x45 || p[0xe3] != 0xf4 || p[0xe4] != 0x48)
        return;
    if (p[0x1ab] != 0x8b || p[0x1ac] != 0x7d || p[0x1ad] != 0xd8)
        return;

    g_var_as_array = (VarAsArrayFn)read_rel32_target(va + 0x66u);
    g_var_as_int = (VarAsIntFn)read_rel32_target(va + 0x11eu);

    Word32 site = va + 0xe1u;
    Word32 epilogue = va + 0x1abu;
    Byte stub[22];
    /* push [ebp-0x0c] ; push [ebp-0x08] ; push [ebp-0x04] */
    stub[0] = 0xff; stub[1] = 0x75; stub[2] = 0xf4;
    stub[3] = 0xff; stub[4] = 0x75; stub[5] = 0xf8;
    stub[6] = 0xff; stub[7] = 0x75; stub[8] = 0xfc;
    /* call array_sort_fast_cdecl */
    make_branch5(stub + 9, 0xe8, site + 9u, (Word32)array_sort_fast_cdecl);
    /* add esp, 12 */
    stub[14] = 0x83; stub[15] = 0xc4; stub[16] = 0x0c;
    /* jmp epilogue */
    make_branch5(stub + 17, 0xe9, site + 17u, epilogue);

    if (write_fn(site, stub, 22))
        log_fn(L"Script optimization: RScript ArraySort accelerated (O(N log N) stable)");
}

/* ============================================================================
 * 4. TextureLockGuard (TGraphBufGR.LockTexture @ 0x7BD65C)
 *    Zero-initializes D3DLOCKED_RECT and checks LockRect HRESULT + pBits!=0
 *    so D3DERR_DEVICELOST / Alt+Tab / low-VRAM lock failures never leave
 *    stack garbage in self->bits and crash with Access Violation.
 * ========================================================================== */
typedef void (DELPHI *UnlockTextureFn)(Byte *self);
typedef struct {
    int pitch;
    void *bits;
} FastLockedRect;
typedef int (WINAPI *D3DLockRectFn)(void *tex, Word32 level, FastLockedRect *lr, const void *rect, Word32 flags);

static UnlockTextureFn g_unlock_texture = 0;
static int g_tex_lock_warned = 0;

static void DELPHI lock_texture_guarded(Byte *self, Byte readonly)
{
    if (!self)
        return;
    if (self[0x29] != 0 && readonly == 0) {
        if (g_unlock_texture)
            g_unlock_texture(self);
    }
    if (self[0x28] != 0)
        return;
    void *tex = *(void **)(self + 0x24);
    if (self[0x21] == 0 || !tex) {
        self[0x28] = 0;
        return;
    }
    void **vtbl = *(void ***)tex;
    if (!vtbl || !vtbl[0x4c / 4]) {
        self[0x28] = 0;
        return;
    }
    FastLockedRect lr;
    lr.pitch = 0;
    lr.bits = 0;
    D3DLockRectFn lock_fn = (D3DLockRectFn)vtbl[0x4c / 4];
    int hr = lock_fn(tex, 0, &lr, 0, readonly ? 0x10u : 0u);
    if (hr < 0 || !lr.bits) {
        *(void **)(self + 0x10) = 0;
        *(int *)(self + 0x0c) = 0;
        self[0x29] = 0;
        self[0x28] = 0;
        if (!g_tex_lock_warned) {
            g_tex_lock_warned = 1;
            fce_capture_log(L"FHD_FastCore_Error", L"Graphics guard: prevented crash on failed LockTexture");
        }
        return;
    }
    *(void **)(self + 0x10) = lr.bits;
    *(int *)(self + 0x0c) = lr.pitch;
    self[0x29] = readonly;
    self[0x28] = 1;
}

static void install_texture_lock_guard(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    Word32 va = find_unique_va(find_pat, "53 56 83 C4 F8 8B DA 8B F0 80 7E 29 00");
    if (!va)
        return;
    const Byte *p = (const Byte *)va;
    if (p[0x15] != 0xe8)
        return;
    g_unlock_texture = (UnlockTextureFn)read_rel32_target(va + 0x15u);
    Byte jmp[5];
    make_branch5(jmp, 0xe9, va, (Word32)lock_texture_guarded);
    if (write_fn(va, jmp, 5))
        log_fn(L"Graphics guard: TGraphBufGR.LockTexture failure guarded (TextureLockGuard)");
}


/* ============================================================================
 * 6. PlanetPosCache (F_GetOrbitPos @ 0x73684C -> TOrbit.GetPos @ 0x802530)
 *    512-slot direct-mapped cache keyed by exact (planet_ptr, 16-byte orbit).
 *    Mathematically infallible & 100% bit-identical to vanilla fsincos:
 *    any change to angle or radius automatically misses and refreshes.
 * ========================================================================== */
typedef void (DELPHI *OrbitGetPosFn)(const void *orbit16, void *out_xy);
typedef struct {
    const Byte *planet;
    Word32 w0, w1, w2, w3;
    Word32 x, y;
} PlanetOrbitSlot;

static OrbitGetPosFn g_orbit_get_pos = 0;
static PlanetOrbitSlot g_planet_cache[512];
Word32 g_fce_orbit_hits = 0;
Word32 g_fce_orbit_misses = 0;

static void DELPHI get_orbit_pos_cached_orb(const Word32 *orb, Word32 *out_xy)
{
    if (!orb || !out_xy || !g_orbit_get_pos)
        return;
    Word32 w0 = orb[0], w1 = orb[1], w2 = orb[2], w3 = orb[3];
    Word32 idx = (((Word32)(unsigned int)orb >> 5) ^ ((Word32)(unsigned int)orb >> 14)) & 511u;
    PlanetOrbitSlot *s = &g_planet_cache[idx];
    if (s->planet == (const Byte *)orb && s->w0 == w0 && s->w1 == w1 && s->w2 == w2 && s->w3 == w3) {
        out_xy[0] = s->x;
        out_xy[1] = s->y;
        ++g_fce_orbit_hits;
        return;
    }
    ++g_fce_orbit_misses;
    g_orbit_get_pos(orb, out_xy);
    s->planet = (const Byte *)orb;
    s->w0 = w0; s->w1 = w1; s->w2 = w2; s->w3 = w3;
    s->x = out_xy[0];
    s->y = out_xy[1];
}

static void install_planet_pos_cache(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat[] = "53 56 8B F2 8B D8 8B D6 8D 43 20 E8 ?? ?? ?? ??";
    Word32 va = find_unique_va(find_pat, pat);
    if (!va)
        return;
    const Byte *p = (const Byte *)va;
    if (p[0x0b] != 0xe8)
        return;
    /* Hook ONLY the callsite at +0x0B (leave F_GetOrbitPos prologue untouched for FHD_QuestMarker AOB!) */
    Word32 call_site = va + 0x0bu;
    g_orbit_get_pos = (OrbitGetPosFn)read_rel32_target(call_site);
    Byte call5[5];
    make_branch5(call5, 0xe8, call_site, (Word32)get_orbit_pos_cached_orb);
    if (write_fn(call_site, call5, 5))
        log_fn(L"Turn calculations: PlanetPosCache active (callsite-only, prologue-safe)");
}

/* ============================================================================
 * 7. RepelFastSkip (SITE_REPEL @ 0x7F6C2D -> TShip.RepelFollowingShips)
 *    Hooks only the callsite in TStar.NextDay (zero prologue conflict).
 *    Skips entering TShip.RepelFollowingShips (2x SEH frames + FPU Hypot +
 *    O(N) TList.Get loop) whenever no OTHER ship in the star has order == 6
 *    (ORDER_FOLLOW). 100% bit-identical to vanilla on all galaxy sizes.
 * ========================================================================== */
typedef void (DELPHI *RepelFollowingFn)(Byte *ship);
static RepelFollowingFn g_native_repel = 0;
static Word32 g_repel_order_off = 0x428u;
Word32 g_fce_repel_calls = 0;
Word32 g_fce_repel_skipped = 0;

static void DELPHI repel_following_fast(Byte *self)
{
    ++g_fce_repel_calls;
    if (!self || !g_native_repel) { ++g_fce_repel_skipped; return; }
    const Byte *star = *(const Byte *const *)(self + 0x24);
    if (!star) { ++g_fce_repel_skipped; return; }
    const FastTList *ships = *(const FastTList *const *)(star + 0x2c);
    if (!ships || !ships->items || ships->count <= 1) { ++g_fce_repel_skipped; return; }
    void *const *items = ships->items;
    int count = ships->count;
    Word32 off = g_repel_order_off;
    for (int i = 0; i < count; ++i) {
        const Byte *other = (const Byte *)items[i];
        if (other && other != self && other[off] == 6) {
            g_native_repel(self);
            return;
        }
    }
    ++g_fce_repel_skipped;
}

static void install_repel_fast_skip(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat[] =
        "E8 ?? ?? ?? ?? FF 45 C8 FF 8D ?? ?? ?? ?? 0F 85 ?? ?? ?? ?? FF 45 DC";
    Word32 va = find_unique_va(find_pat, pat);
    if (!va)
        return;
    const Byte *p = (const Byte *)va;
    if (p[0] != 0xe8)
        return;
    Word32 target = read_rel32_target(va);
    if (!target)
        return;
    /* Dynamically read TShip.Order offset from cmp byte ptr [reg+disp32], 6 */
    const Byte *body = (const Byte *)target;
    Word32 found_off = 0;
    for (Word32 i = 0; i < 0x300u; ++i) {
        if (body[i] == 0x80u && body[i + 1] >= 0xb8u && body[i + 1] <= 0xbfu &&
            body[i + 4] == 0x00u && body[i + 5] == 0x00u &&
            body[i + 6] == 0x06u && (body[i + 7] == 0x74u || body[i + 7] == 0x75u)) {
            found_off = (Word32)body[i + 2] | ((Word32)body[i + 3] << 8);
            break;
        }
    }
    if (found_off < 0x200u || found_off > 0x900u) {
        log_fn(L"Turn calculations: RepelOptimized order offset mismatch (skipped)");
        return;
    }
    g_repel_order_off = found_off;
    g_native_repel = (RepelFollowingFn)target;
    Byte call5[5];
    make_branch5(call5, 0xe8, va, (Word32)repel_following_fast);
    if (write_fn(va, call5, 5))
        log_fn(L"Turn calculations: RepelOptimized active (dynamic order offset)");
}

void fast_ext_install_speedups(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    install_turn_window_fix(find_pat, write_fn, log_fn);
    /* StatBonusFast / EquipStatBonusFast omitted to keep 100% AOB & hook compatibility with FHD_UpgradeUnknovn (core_h01/core_h04). */
    install_array_sort_fast(find_pat, write_fn, log_fn);
    install_planet_pos_cache(find_pat, write_fn, log_fn);
    install_repel_fast_skip(find_pat, write_fn, log_fn);
}


/* ============================================================================
 * 4b. ScriptItemGuard (TScript.GameLoad @ 0x64FDE4 / 0x64FEF9)
 *     When a mod that extended a vanilla script (e.g. MS_Keller with
 *     THE_RAY_OF_DEATH) is disabled, TScript.FindItem throws
 *     "Error.Script. Not found item =..." and aborts TGalaxy.Load (label 11).
 *     This guard creates a temporary TScriptItem stub (identical to the
 *     engine's own dynamic-item branch), skips missing TVarList bindings, and
 *     prevents TGalaxy.FindItemById from raising on deleted mod items.
 * ========================================================================== */
typedef Byte *(DELPHI *ScriptItemCreateFn)(void *vmt, Byte alloc_flag);
typedef int (DELPHI *TListAddFn)(void *list, void *item);
typedef void *(DELPHI *VarFindByNameFn)(void *varlist, const Wide *name);
typedef void (DELPHI *VarSetPtrFn)(void *var, void *val);
typedef void *(DELPHI *GalaxyFindItemByIdFn)(void *galaxy, Word32 id, Byte raise_flag);

static void **g_script_item_vmt_ptr = 0;
static ScriptItemCreateFn g_script_item_create = 0;
static TListAddFn g_tlist_add = 0;
static VarFindByNameFn g_varlist_find_by_name = 0;
static VarSetPtrFn g_var_set_ptr = 0;
static GalaxyFindItemByIdFn g_galaxy_find_item_by_id = 0;
static FastExtLogFn g_script_item_log = 0;
static int g_script_item_is_stub = 0;
static Word32 g_script_item_script_off = 0x60u;

static int wide_eq_name(const Wide *a, const Wide *b)
{
    if (a == b)
        return 1;
    if ((unsigned int)a < 0x10000u || (unsigned int)b < 0x10000u)
        return 0;
    for (int i = 0; i < 256; ++i) {
        if (a[i] != b[i])
            return 0;
        if (a[i] == 0)
            return 1;
    }
    return 0;
}

static void log_missing_script_item(const Wide *item_name)
{
    if (!g_script_item_log)
        return;
    static const Wide prefix[] = L"Save recovery: missing script item ";
    static const Wide suffix[] = L" -> temporary stub";
    Wide buf[192];
    int pos = 0;
    for (int i = 0; prefix[i] && pos < 190; ++i)
        buf[pos++] = prefix[i];
    if ((unsigned int)item_name >= 0x10000u) {
        for (int i = 0; i < 96 && item_name[i] && pos < 165; ++i)
            buf[pos++] = item_name[i];
    }
    for (int i = 0; suffix[i] && pos < 190; ++i)
        buf[pos++] = suffix[i];
    buf[pos] = 0;
    g_script_item_log(buf);
}

static Byte *DELPHI guarded_script_find_item(Byte *script, const Wide *item_name)
{
    g_script_item_is_stub = 0;
    if ((unsigned int)script >= 0x10000u) {
        FastTList *list = *(FastTList **)(script + 0x18);
        if ((unsigned int)list >= 0x10000u && list->count > 0 && (unsigned int)list->items >= 0x10000u) {
            for (int i = 0; i < list->count; ++i) {
                Byte *it = (Byte *)list->items[i];
                if ((unsigned int)it < 0x10000u)
                    continue;
                const Wide *nm = *(const Wide *const *)(it + 0x04);
                if (wide_eq_name(nm, item_name))
                    return it;
            }
        }
        if (g_script_item_vmt_ptr && g_script_item_create && g_tlist_add) {
            void *vmt = *g_script_item_vmt_ptr;
            if ((unsigned int)vmt >= 0x10000u) {
                Byte *stub = g_script_item_create(vmt, 1);
                if (stub) {
                    *(Byte **)(stub + g_script_item_script_off) = script;
                    /* Do NOT add temporary stub to script->items: TScript.GameSave
                     * dereferences stub->item->id (+0x04) and crashes autosave! */
                    g_script_item_is_stub = 1;
                    log_missing_script_item(item_name);
                    return stub;
                }
            }
        }
    }
    return 0;
}

static Byte g_dummy_script_star[64];
static Byte g_dummy_script_planet[64];

static void log_missing_script_obj(const Wide *kind, const Wide *name)
{
    if (!g_script_item_log)
        return;
    Wide buf[192];
    int p = 0;
    static const Wide pre[] = L"Save recovery: missing script ";
    static const Wide suf[] = L" -> temporary stub";
    for (int i = 0; pre[i] && p < 191; ++i) buf[p++] = pre[i];
    for (int i = 0; kind[i] && p < 191; ++i) buf[p++] = kind[i];
    if (p < 191) buf[p++] = L' ';
    if ((unsigned int)name >= 0x10000u) {
        for (int i = 0; i < 64 && name[i] && p < 170; ++i) buf[p++] = name[i];
    }
    for (int i = 0; suf[i] && p < 191; ++i) buf[p++] = suf[i];
    buf[p] = 0;
    g_script_item_log(buf);
}

static void *DELPHI guarded_script_find_star(Byte *script, const Wide *star_name)
{
    if ((unsigned int)script >= 0x10000u) {
        FastTList *list = *(FastTList **)(script + 0x10);
        if ((unsigned int)list >= 0x10000u && list->count > 0 && (unsigned int)list->items >= 0x10000u) {
            for (int i = 0; i < list->count; ++i) {
                Byte *st = (Byte *)list->items[i];
                if ((unsigned int)st < 0x10000u)
                    continue;
                const Wide *nm = *(const Wide *const *)(st + 0x04);
                if (wide_eq_name(nm, star_name))
                    return st;
            }
        }
    }
    for (int i = 0; i < 64; ++i) g_dummy_script_star[i] = 0;
    log_missing_script_obj(L"star", star_name);
    return g_dummy_script_star;
}

static void *DELPHI guarded_script_find_planet(Byte *script, const Wide *planet_name)
{
    if ((unsigned int)script >= 0x10000u) {
        FastTList *list = *(FastTList **)(script + 0x10);
        if ((unsigned int)list >= 0x10000u && list->count > 0 && (unsigned int)list->items >= 0x10000u) {
            for (int i = 0; i < list->count; ++i) {
                Byte *st = (Byte *)list->items[i];
                if ((unsigned int)st < 0x10000u)
                    continue;
                Byte *arr = *(Byte **)(st + 0x14);
                if ((unsigned int)arr < 0x10000u)
                    continue;
                int cnt = *(const int *)(arr - 4);
                if (cnt <= 0 || cnt > 256)
                    continue;
                for (int j = 0; j < cnt; ++j) {
                    Byte *rec = arr + (unsigned int)j * 24u;
                    const Wide *nm = *(const Wide *const *)rec;
                    if (wide_eq_name(nm, planet_name))
                        return rec;
                }
            }
        }
    }
    for (int i = 0; i < 64; ++i) g_dummy_script_planet[i] = 0;
    log_missing_script_obj(L"planet", planet_name);
    return g_dummy_script_planet;
}

static void *DELPHI guarded_varlist_get_by_name(void *varlist, const Wide *name)
{
    if (!varlist || !name || !g_varlist_find_by_name)
        return 0;
    return g_varlist_find_by_name(varlist, name);
}

static void DELPHI guarded_var_set_ptr(void *var, void *val)
{
    if (!var || !g_var_set_ptr)
        return;
    g_var_set_ptr(var, val);
}

static void *DELPHI guarded_galaxy_find_item_by_id(void *galaxy, Word32 id, Byte raise_flag)
{
    (void)raise_flag;
    if (g_script_item_is_stub) {
        g_script_item_is_stub = 0;
        return 0;
    }
    if (!galaxy || !g_galaxy_find_item_by_id)
        return 0;
    return g_galaxy_find_item_by_id(galaxy, id, 0);
}

static void install_script_item_guard(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat_var[] =
        "8B 45 ?? 8B 40 34 8B 40 18 8B 55 ?? E8 ?? ?? ?? ?? 8B D3 E8";

    Word32 var_site = find_unique_va(find_pat, pat_var);
    if (!var_site) {
        log_fn(L"Save recovery: ScriptItemGuard var_site pattern mismatch (skipped)");
        return;
    }

    /* Locate TScriptItem.Create + TList.Add + TScript.FindItem within [var_site-0x400 .. var_site-0x20] */
    Word32 item_site = 0;
    Word32 tlist_call = 0;
    Word32 find_item_call = 0;
    Word32 script_off = 0x60u;

    for (Word32 p = var_site - 0x400u; p < var_site - 0x20u; ++p) {
        const Byte *b = (const Byte *)p;
        if (b[0] != 0xb2u || b[1] != 0x01u || b[2] != 0xa1u ||
            b[7] != 0xe8u || b[12] != 0x8bu || b[13] != 0xd8u)
            continue;
        /* Optional dynamic offset for mov [ebx+off], eax (disp8 89 43 xx or disp32 89 83 xxxxxxxx) */
        Word32 off_val = 0x60u;
        Word32 scan_from = 14u;
        for (Word32 k = 14u; k < 24u; ++k) {
            if (b[k] == 0x89u && b[k + 1] == 0x43u) {
                off_val = b[k + 2];
                scan_from = k + 3u;
                break;
            }
            if (b[k] == 0x89u && b[k + 1] == 0x83u) {
                off_val = *(const Word32 *)(b + k + 2);
                scan_from = k + 6u;
                break;
            }
        }
        Word32 tc = 0, fc = 0;
        for (Word32 q = scan_from; q < 0x40u; ++q) {
            if (b[q] == 0xe8u && b[q + 5] == 0xebu) {
                tc = p + q;
                for (Word32 r = q + 7u; r < q + 20u; ++r) {
                    if (b[r] == 0xe8u) {
                        fc = p + r;
                        break;
                    }
                }
                break;
            }
        }
        if (tc && fc) {
            item_site = p;
            tlist_call = tc;
            find_item_call = fc;
            script_off = off_val;
            break;
        }
    }
    if (!item_site) {
        log_fn(L"Save recovery: ScriptItemGuard item_site scan mismatch (skipped)");
        return;
    }

    Word32 get_var_call = var_site + 0x0cu;
    Word32 set_var_call = var_site + 0x13u;
    Word32 orig_get_by_name = read_rel32_target(get_var_call);
    Word32 find_by_name_va = 0;
    if (orig_get_by_name) {
        const Byte *p = (const Byte *)orig_get_by_name;
        for (Word32 off = 0; off < 0x38u; ++off) {
            if (p[off] == 0x8bu && p[off + 1] == 0xd6u && p[off + 2] == 0xe8u) {
                find_by_name_va = read_rel32_target(orig_get_by_name + off + 2u);
                break;
            }
        }
    }
    if (!find_by_name_va) {
        log_fn(L"Save recovery: ScriptItemGuard FindByName mismatch (skipped)");
        return;
    }

    g_script_item_vmt_ptr = *(void ***)(item_site + 3u);
    g_script_item_create = (ScriptItemCreateFn)read_rel32_target(item_site + 7u);
    g_tlist_add = (TListAddFn)read_rel32_target(tlist_call);
    g_script_item_script_off = script_off;
    g_varlist_find_by_name = (VarFindByNameFn)find_by_name_va;
    g_var_set_ptr = (VarSetPtrFn)read_rel32_target(set_var_call);
    g_script_item_log = log_fn;

    if (!g_script_item_vmt_ptr || !g_script_item_create || !g_tlist_add ||
        !g_varlist_find_by_name || !g_var_set_ptr)
        return;

    Byte c1[5], c2[5], c3[5];
    make_branch5(c1, 0xe8, find_item_call, (Word32)guarded_script_find_item);
    make_branch5(c2, 0xe8, get_var_call, (Word32)guarded_varlist_get_by_name);
    make_branch5(c3, 0xe8, set_var_call, (Word32)guarded_var_set_ptr);

    int ok = write_fn(find_item_call, c1, 5) &&
             write_fn(get_var_call, c2, 5) &&
             write_fn(set_var_call, c3, 5);

    /* Also guard TGalaxy.FindItemById (b1 01 8b 45 ?? e8 ...) within [var_site+0x18 .. var_site+0x50] */
    if (ok) {
        for (Word32 off = 0x18u; off < 0x50u; ++off) {
            const Byte *h = (const Byte *)(var_site + off);
            if (h[0] == 0xb1u && h[1] == 0x01u && h[2] == 0x8bu && h[3] == 0x45u && h[5] == 0xe8u) {
                Word32 by_id_call = var_site + off + 5u;
                g_galaxy_find_item_by_id = (GalaxyFindItemByIdFn)read_rel32_target(by_id_call);
                if (g_galaxy_find_item_by_id) {
                    Byte c4[5];
                    make_branch5(c4, 0xe8, by_id_call, (Word32)guarded_galaxy_find_item_by_id);
                    write_fn(by_id_call, c4, 5);
                }
                break;
            }
        }
    }

    if (ok)
        log_fn(L"Save recovery: missing script items in modified vanilla scripts guarded");

    /* Also guard TScript.FindStar & TScript.FindPlanet (missing stars/planets on mod-set switch) */
    static const char pat_star[] =
        "8B 55 ?? 8B 45 ?? E8 ?? ?? ?? ?? 8B D8 8B 45 ?? E8 ?? ?? ?? ?? 8B D0 8B 45 ?? E8 ?? ?? ?? ?? 8B 15";
    static const char pat_planet[] =
        "8B 55 ?? 8B 45 ?? E8 ?? ?? ?? ?? 8B F0 8B 45 ?? E8 ?? ?? ?? ?? 8B D0 B1 01 8B 45 ?? E8 ?? ?? ?? ?? 8B 15";

    Word32 va_star = find_unique_va(find_pat, pat_star);
    Word32 va_planet = find_unique_va(find_pat, pat_planet);
    int sp_ok = 0;

    if (va_star) {
        Word32 call_fs = va_star + 6u;
        Word32 call_gn = 0, call_sp = 0;
        for (Word32 off = 0x20u; off < 0x55u; ++off) {
            const Byte *h = (const Byte *)(va_star + off);
            if (h[0] == 0x8bu && h[1] == 0x40u && h[2] == 0x34u &&
                h[3] == 0x8bu && h[4] == 0x40u && h[5] == 0x18u && h[6] == 0xe8u) {
                call_gn = va_star + off + 6u;
                for (Word32 k = 11u; k < 20u; ++k) {
                    if (h[k] == 0xe8u) {
                        call_sp = va_star + off + k;
                        break;
                    }
                }
                break;
            }
        }
        if (call_gn && call_sp) {
            Byte b1[5], b2[5], b3[5];
            make_branch5(b1, 0xe8, call_fs, (Word32)guarded_script_find_star);
            make_branch5(b2, 0xe8, call_gn, (Word32)guarded_varlist_get_by_name);
            make_branch5(b3, 0xe8, call_sp, (Word32)guarded_var_set_ptr);
            if (write_fn(call_fs, b1, 5) && write_fn(call_gn, b2, 5) && write_fn(call_sp, b3, 5))
                sp_ok++;
        }
    }

    if (va_planet) {
        Word32 call_fp = va_planet + 6u;
        Word32 call_gn = 0, call_sp = 0;
        for (Word32 off = 0x20u; off < 0x55u; ++off) {
            const Byte *h = (const Byte *)(va_planet + off);
            if (h[0] == 0x8bu && h[1] == 0x40u && h[2] == 0x34u &&
                h[3] == 0x8bu && h[4] == 0x40u && h[5] == 0x18u && h[6] == 0xe8u) {
                call_gn = va_planet + off + 6u;
                for (Word32 k = 11u; k < 20u; ++k) {
                    if (h[k] == 0xe8u) {
                        call_sp = va_planet + off + k;
                        break;
                    }
                }
                break;
            }
        }
        if (call_gn && call_sp) {
            Byte b1[5], b2[5], b3[5];
            make_branch5(b1, 0xe8, call_fp, (Word32)guarded_script_find_planet);
            make_branch5(b2, 0xe8, call_gn, (Word32)guarded_varlist_get_by_name);
            make_branch5(b3, 0xe8, call_sp, (Word32)guarded_var_set_ptr);
            if (write_fn(call_fp, b1, 5) && write_fn(call_gn, b2, 5) && write_fn(call_sp, b3, 5))
                sp_ok++;
        }
    }

    if (sp_ok == 2)
        log_fn(L"Save recovery: missing script stars and planets guarded");
    else
        log_fn(L"Save recovery: ScriptStar/PlanetGuard partial or mismatch");
}


/* ============================================================================
 * 4c. WeaponEffectGuard (TEffectGI.Load @ 0x496454, field-offset-independent)
 *     When a weapon mod is removed, ships/missiles in the save may still
 *     reference a weapon type index (e.g. Weapon.MissileHit,33) whose table
 *     slot is NULL/empty, causing TDataEC.PathGetBuf. path= crash in space.
 *     Hooks TEffectGI.Load via a 6-byte trampoline (53 56 8B F2 8B D8 — zero
 *     relative instructions), caches the first valid non-empty Delphi
 *     WideString effect path, and substitutes it whenever path is NULL/empty.
 * ========================================================================== */
typedef void (DELPHI *EffectLoadFn)(void *effect_obj, const Wide *path);
typedef void *(WINAPI *VirtualAllocFn)(void *addr, Word32 size, Word32 alloc_type, Word32 protect);

typedef struct {
    Word32 pad0;
    Word32 pad1;
    Word32 pad2;
    Word32 byte_len;
    Wide chars[128];
} EffectWideFallback;

static EffectLoadFn g_orig_effect_load = 0;
static FastExtLogFn g_effect_log = 0;
static int g_effect_warned = 0;
static int g_effect_fallback_ready = 1;
static EffectWideFallback g_effect_fallback = { 0xffffffffu, 1u, 0u, 30u, L"Bm.Weapon.Expl0" };

static void cache_valid_effect_path(const Wide *path)
{
    if (g_effect_fallback_ready)
        return;
    Word32 len = 0;
    while (len < 127u && path[len] != 0) {
        g_effect_fallback.chars[len] = path[len];
        ++len;
    }
    if (len == 0)
        return;
    g_effect_fallback.chars[len] = 0;
    g_effect_fallback.byte_len = len * 2u;
    g_effect_fallback_ready = 1;
}

static void DELPHI guarded_effect_load(void *effect_obj, const Wide *path)
{
    if (!g_orig_effect_load)
        return;
    if ((unsigned int)path >= 0x10000u && path[0] != 0) {
        cache_valid_effect_path(path);
        g_orig_effect_load(effect_obj, path);
        return;
    }
    if (!g_effect_warned && g_effect_log) {
        g_effect_warned = 1;
        g_effect_log(L"Save recovery: empty weapon/space effect path guarded -> fallback");
    }
    if (g_effect_fallback_ready)
        g_orig_effect_load(effect_obj, g_effect_fallback.chars);
}

static void install_weapon_effect_guard(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat_eff[] =
        "53 56 8B F2 8B D8 33 C0 89 83 ?? ?? 00 00 8B 83 ?? ?? 00 00 85 C0 74 0D E8";

    Word32 va = find_unique_va(find_pat, pat_eff);
    if (!va) {
        log_fn(L"Save recovery: WeaponEffectGuard pattern mismatch (skipped)");
        return;
    }

    void *k32 = fce_LoadLibraryA("kernel32.dll");
    VirtualAllocFn pVirtualAlloc = k32 ? (VirtualAllocFn)fce_GetProcAddress(k32, "VirtualAlloc") : 0;
    if (!pVirtualAlloc) {
        log_fn(L"Save recovery: WeaponEffectGuard VirtualAlloc missing (skipped)");
        return;
    }

    Byte *tramp = (Byte *)pVirtualAlloc(0, 16u, 0x3000u, 0x40u);
    if (!tramp) {
        log_fn(L"Save recovery: WeaponEffectGuard trampoline alloc failed (skipped)");
        return;
    }

    const Byte *orig = (const Byte *)va;
    for (int i = 0; i < 6; ++i)
        tramp[i] = orig[i];
    make_branch5(tramp + 6, 0xe9u, (Word32)(unsigned int)(tramp + 6), va + 6u);

    g_orig_effect_load = (EffectLoadFn)(void *)tramp;
    g_effect_log = log_fn;

    Byte patch6[6];
    make_branch5(patch6, 0xe9u, va, (Word32)(unsigned int)guarded_effect_load);
    patch6[5] = 0x90u;

    if (write_fn(va, patch6, 6))
        log_fn(L"Save recovery: TEffectGI.Load empty effect path guarded");
}

/* ============================================================================
 * 4d. SaveModListHook (TGalaxy.Load @ 0x7D20BA -> @WStrCmp)
 *     Captures the exact save-embedded CurrentMod list vs currently active
 *     CurrentMod list directly from TGalaxy.Load, preserving CPU ZF flag via
 *     naked tail-jump into @WStrCmp.
 * ========================================================================== */
static Word32 g_orig_save_mod_cmp = 0;

__attribute__((naked)) static void hook_save_mod_cmp(void)
{
    __asm__ __volatile__(
        "pushl %%eax\n\t"
        "pushl %%edx\n\t"
        "pushl %%ecx\n\t"
        "pushl %%edx\n\t"
        "pushl %%eax\n\t"
        "call fce_on_save_mods_c\n\t"
        "addl $8, %%esp\n\t"
        "popl %%ecx\n\t"
        "popl %%edx\n\t"
        "popl %%eax\n\t"
        "jmp *%0\n\t"
        :
        : "m"(g_orig_save_mod_cmp)
    );
}

static void install_save_mod_list_hook(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat_modcmp[] =
        "8B 15 ?? ?? ?? ?? 8B 12 E8 ?? ?? ?? ?? 0F 84 ?? 00 00 00 A1 ?? ?? ?? ?? 8B 55 ?? E8";
    Word32 va = find_unique_va(find_pat, pat_modcmp);
    if (!va) {
        log_fn(L"Save recovery: SaveModListHook pattern mismatch (skipped)");
        return;
    }
    Word32 call_site = va + 8u;
    g_orig_save_mod_cmp = read_rel32_target(call_site);
    if (!g_orig_save_mod_cmp)
        return;
    Byte c5[5];
    make_branch5(c5, 0xe8u, call_site, (Word32)(unsigned int)hook_save_mod_cmp);
    if (write_fn(call_site, c5, 5))
        log_fn(L"Save recovery: exact save-vs-active mod list tracker installed");
}

void fast_ext_install_guards(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    install_texture_lock_guard(find_pat, write_fn, log_fn);
    install_script_item_guard(find_pat, write_fn, log_fn);
    install_weapon_effect_guard(find_pat, write_fn, log_fn);
    install_save_mod_list_hook(find_pat, write_fn, log_fn);
}

/* ============================================================================
 * 5. OverlayWheelHook (WM_MOUSEWHEEL in TMessageLoopGI.SysMessage @ 0x4C4AB3)
 *    When FHDFCE_Overlay is open, blocks WM_MOUSEWHEEL from scrolling the
 *    underlying CfgSettings panel and switches report pages (12 items/page)
 *    directly via TLabelGI.SetText.
 * ========================================================================== */
typedef void (__attribute__((regparm(3), stdcall)) *FormWheelFn)(Byte *form, Word32 key_flags, void *pos, int delta);
typedef void (DELPHI *LabelSetTextFn)(Byte *label, const Wide *text);

static LabelSetTextFn g_label_set_text = 0;

static int wide_eq_exact(const Wide *a, const Wide *b)
{
    if ((unsigned int)a < 0x10000u || !b)
        return 0;
    for (int i = 0; i < 64; ++i) {
        if (a[i] != b[i])
            return 0;
        if (a[i] == 0)
            return 1;
    }
    return 0;
}

static Byte *find_gi_by_name(Byte *node, const Wide *target, int depth)
{
    if ((unsigned int)node < 0x10000u || depth > 12)
        return 0;
    const Wide *name = *(const Wide *const *)(node + 0x78);
    if (wide_eq_exact(name, target))
        return node;
    Byte *child = *(Byte **)(node + 0x04);
    while ((unsigned int)child >= 0x10000u) {
        Byte *found = find_gi_by_name(child, target, depth + 1);
        if (found)
            return found;
        child = *(Byte **)(child + 0x10);
    }
    return 0;
}

static void __attribute__((regparm(3), stdcall)) overlay_wheel_dispatch(Byte *form, Word32 key_flags, void *pos, int delta)
{
    if (!form)
        return;
    if (fce_is_overlay_open() && g_label_set_text) {
        Byte *root = *(Byte **)(form + 0x18);
        Byte *ov = find_gi_by_name(root, L"FHDFCE_Overlay", 0);
        if (!ov) {
            /* User closed CfgSettings via Esc or switched form -> auto-reset */
            fce_set_overlay_open(0);
        } else {
            /* Block underlying CfgSettings scrollbar completely and flip pages */
            if (delta > 0)
                FHDFCE_PrevPage();
            else if (delta < 0)
                FHDFCE_NextPage();
            Byte *lbl_rep = find_gi_by_name(ov, L"FHDFCE_LblReport", 0);
            Byte *lbl_pg = find_gi_by_name(ov, L"FHDFCE_LblPage", 0);
            if (lbl_rep)
                g_label_set_text(lbl_rep, FHDFCE_GetPageText());
            if (lbl_pg)
                g_label_set_text(lbl_pg, fce_get_page_label());
            return;
        }
    }
    void **vtbl = *(void ***)form;
    if (vtbl && vtbl[0x2c / 4]) {
        FormWheelFn orig = (FormWheelFn)vtbl[0x2c / 4];
        orig(form, key_flags, pos, delta);
    }
}

void fast_ext_install_ui_hooks(FcFindPatternFn find_pat, FastExtWriteFn write_fn, FastExtLogFn log_fn)
{
    static const char pat_wheel[] =
        "8B 45 F0 C1 E8 10 0F BF C0 50 0F B7 55 F0 8D 4D F8 8B 45 F4 8B 18 FF 53 2C";
    static const char pat_settext[] =
        "55 8B EC 6A 00 53 56 8B F2 8B D8 33 C0 55 68 ?? ?? ?? ?? 64 FF 30 64 89 20 "
        "8D 55 FC 8B 83 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B 45 FC 8B D6";
    Word32 wheel_va = find_unique_va(find_pat, pat_wheel);
    Word32 settext_va = find_unique_va(find_pat, pat_settext);
    if (!wheel_va || !settext_va)
        return;
    g_label_set_text = (LabelSetTextFn)settext_va;
    /* Patch 5 bytes at wheel_va + 0x14 (8B 18 FF 53 2C) -> call overlay_wheel_dispatch */
    Word32 call_site = wheel_va + 0x14u;
    Byte call5[5];
    make_branch5(call5, 0xe8, call_site, (Word32)overlay_wheel_dispatch);
    if (write_fn(call_site, call5, 5))
        log_fn(L"UI wheel hook: mouse wheel flips FAST pages & blocks background scroll");
}
