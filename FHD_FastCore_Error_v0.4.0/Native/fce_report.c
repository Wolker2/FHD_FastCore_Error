#include "fc_resolver.h"
#include "fce_report.h"
#include "orphan_cleanup.h"

#define WINAPI __attribute__((stdcall))

typedef void *HANDLE;
#define INVALID_HANDLE_VALUE ((HANDLE)(Word32)0xFFFFFFFFu)
#define GENERIC_READ  0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define OPEN_EXISTING 3u
#define CREATE_ALWAYS 2u
#define OPEN_ALWAYS 4u
#define FILE_END 2u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu

typedef struct {
    Word32 dwFileAttributes;
    Word32 ftCreationTime[2];
    Word32 ftLastAccessTime[2];
    Word32 ftLastWriteTime[2];
    Word32 nFileSizeHigh;
    Word32 nFileSizeLow;
    Word32 dwReserved0;
    Word32 dwReserved1;
    Wide cFileName[260];
    Wide cAlternateFileName[14];
} WIN32_FIND_DATAW;

extern HANDLE WINAPI fce_CreateFileW(const Wide *, Word32, Word32, void *, Word32, Word32, HANDLE);
extern int WINAPI fce_ReadFile(HANDLE, void *, Word32, Word32 *, void *);
extern int WINAPI fce_WriteFile(HANDLE, const void *, Word32, Word32 *, void *);
extern int WINAPI fce_CloseHandle(HANDLE);
extern HANDLE WINAPI fce_FindFirstFileW(const Wide *, WIN32_FIND_DATAW *);
extern int WINAPI fce_FindNextFileW(HANDLE, WIN32_FIND_DATAW *);
extern int WINAPI fce_FindClose(HANDLE);
extern Word32 WINAPI fce_GetFileAttributesW(const Wide *);
extern Word32 WINAPI fce_SetFilePointer(HANDLE, int, int *, Word32);
extern Word32 WINAPI fce_GetTickCount(void);
extern int WINAPI fce_GlobalMemoryStatusEx(void *);
extern int WINAPI fce_QueryPerformanceCounter(long long *);
extern int WINAPI fce_QueryPerformanceFrequency(long long *);
extern void * WINAPI fce_GetModuleHandleW(const Wide *);
extern void * WINAPI fce_GetProcAddress(void *, const char *);
extern void * WINAPI fce_LoadLibraryA(const char *);
extern void * WINAPI fce_GlobalAlloc(Word32, Word32);
extern void * WINAPI fce_GlobalLock(void *);
extern int WINAPI fce_GlobalUnlock(void *);
extern void * WINAPI fce_GlobalFree(void *);

extern int WINAPI VirtualProtect(void *, Word32, Word32, Word32 *);


FceOptions g_fce_opts = {60, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
volatile int g_fce_restart_needed = 0;

enum {
    CAT_SCRIPT = 1,
    CAT_ARTEFACT = 2,
    CAT_MODULE = 3,
    CAT_SCENE = 4,
    CAT_ICON = 5,
    CAT_PORTRAIT = 6,
    CAT_BRIDGE = 7,
    CAT_CLEANUP = 8,
    CAT_OTHER = 9
};

enum {
    RISK_SAFE = 1,
    RISK_HIGH_DLL = 2,
    RISK_REMOVED_DISK = 3,
    RISK_HIGH_SCR = 4,
    RISK_HIGH_DATA = 5
};

enum {
    MAX_EVENTS = 256,
    MAX_MODS = 512,
    MAX_DISABLED = 512,
    ITEMS_PER_PAGE = 12
};

typedef struct {
    Word32 hash;
    unsigned char category;
    unsigned short count;
    Wide key[88];
    Wide mod_name[56];
} ReportEvent;

typedef struct {
    Wide path[64];      /* e.g. FHD_MODS\FHD_SomeMod */
    unsigned char risk; /* RISK_SAFE / RISK_HIGH_DLL / RISK_REMOVED_DISK */
} DisabledMod;

static VisualLog g_orig_log = 0;
static Wide g_game_root[260];
static Wide g_config_path[260];
static Wide g_session_path[260];
static Wide g_modlog_path[260];
static Word32 g_start_tick = 0;
static volatile int g_modlog_lock = 0;

static volatile int g_lock = 0;
static ReportEvent g_events[MAX_EVENTS];
static int g_event_count = 0;

static Wide g_active_mods[MAX_MODS][64];
static int g_active_mod_count = 0;

static Wide g_prev_mods[MAX_MODS][64];
static int g_prev_mod_count = 0;

static DisabledMod g_disabled[MAX_DISABLED];
static int g_disabled_count = 0;
static int g_has_save_diff = 0;

static int g_popup_pending = 0;
static int g_popup_test_mode = 0;
static int g_page_index = 1;
static int g_page_count = 1;
static int g_scroll_offset = 0;
static int g_overlay_open = 0;
enum { VIEW_SAFE = 0, VIEW_RISK = 1, VIEW_FIXES = 2, VIEW_LOG = 3, VIEW_PROF = 4 };
static int g_view_mode = VIEW_SAFE;
static unsigned int g_scan_star_tails = 0;
static unsigned int g_scan_ship_tails = 0;
/* Removed unused g_log_lines buffer (~48 KB BSS saved) */

typedef struct { Word32 bytes; Wide text[4096]; } FceWideBuf2048;
typedef struct { Word32 bytes; Wide text[256]; } FceWideBuf256;
static FceWideBuf2048 g_popup_store;
static FceWideBuf256 g_header_store;
static FceWideBuf2048 g_page_store;
static FceWideBuf256 g_clean_status_store;
static FceWideBuf256 g_ram_store;
#define g_ram_buf (g_ram_store.text)
#define g_clean_status (g_clean_status_store.text)
#define g_popup_buf (g_popup_store.text)
#define g_header_buf (g_header_store.text)
#define g_page_buf (g_page_store.text)
static unsigned char g_io_buf[32768];

static void lock_acquire(void)
{
    while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE)) { __asm__ __volatile__("pause"); }
}

static void lock_release(void)
{
    __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE);
}

static int wlen(const Wide *s)
{
    int n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static void wcopy(Wide *dst, int cap, const Wide *src)
{
    int i = 0;
    if (cap <= 0) return;
    if (src) {
        while (src[i] && i < cap - 1) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = 0;
}

static int wappend(Wide *dst, int pos, int cap, const Wide *src)
{
    if (!src || cap <= 0) return pos;
    while (*src && pos < cap - 1) {
        dst[pos++] = *src++;
    }
    dst[pos] = 0;
    return pos;
}

static int wappend_int(Wide *dst, int pos, int cap, int v)
{
    Wide tmp[16];
    int idx = 15;
    unsigned int u;
    tmp[idx] = 0;
    if (v < 0) {
        pos = wappend(dst, pos, cap, L"-");
        u = (unsigned int)(-(v + 1)) + 1u;
    } else {
        u = (unsigned int)v;
    }
    do {
        tmp[--idx] = (Wide)(L'0' + (u % 10u));
        u /= 10u;
    } while (u && idx > 0);
    return wappend(dst, pos, cap, tmp + idx);
}

static Wide wlower(Wide c)
{
    if (c >= L'A' && c <= L'Z') return (Wide)(c + 32);
    if (c >= 0x0410 && c <= 0x042F) return (Wide)(c + 32);
    if (c == 0x0401) return 0x0451;
    return c;
}

static int wstarts_ci(const Wide *s, const Wide *prefix)
{
    int i = 0;
    if (!s || !prefix) return 0;
    while (prefix[i]) {
        if (wlower(s[i]) != wlower(prefix[i])) return 0;
        ++i;
    }
    return i;
}

static int weq_ci(const Wide *a, const Wide *b)
{
    int i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (wlower(a[i]) != wlower(b[i])) return 0;
        ++i;
    }
    return a[i] == 0 && b[i] == 0;
}

static int wcontains_ci(const Wide *hay, const Wide *needle)
{
    int nlen = wlen(needle);
    if (!hay || !nlen) return 0;
    for (int i = 0; hay[i]; ++i) {
        int j = 0;
        while (j < nlen && hay[i + j] && wlower(hay[i + j]) == wlower(needle[j])) ++j;
        if (j == nlen) return 1;
    }
    return 0;
}

static int is_russian(void)
{
    FcWord32 va = fc_va(0x81cf48u);
    if (!va) return 1;
    const Wide *lang = *(const Wide *const *)va;
    if (!lang) return 1;
    return wstarts_ci(lang, L"russian") > 0;
}

static Word32 fnv1a_ci(Word32 seed, const Wide *s)
{
    Word32 h = seed;
    if (!s) return h;
    for (int i = 0; s[i]; ++i) {
        h ^= (Word32)wlower(s[i]);
        h *= 16777619u;
    }
    return h;
}

static const Wide *mod_basename(const Wide *mod_path)
{
    const Wide *last = mod_path;
    for (int i = 0; mod_path[i]; ++i) {
        if (mod_path[i] == L'\\' || mod_path[i] == L'/')
            last = mod_path + i + 1;
    }
    return last;
}

static int dir_exists(const Wide *path)
{
    Word32 attr = fce_GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static int file_exists(const Wide *path)
{
    Word32 attr = fce_GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static int dir_has_pattern(const Wide *dir_path, const Wide *mask)
{
    Wide pattern[260];
    int p = 0;
    p = wappend(pattern, p, 260, dir_path);
    p = wappend(pattern, p, 260, mask);
    WIN32_FIND_DATAW fd;
    HANDLE h = fce_FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        fce_FindClose(h);
        return 1;
    }
    return 0;
}

static int dir_has_dll(const Wide *dir_path)
{
    return dir_has_pattern(dir_path, L"\\*.dll");
}

static int mod_has_scr_name(const Wide *mod_dir, const Wide *script_key)
{
    /* script_key may be "Script.Mod_X" or "Mod_X" */
    const Wide *base = script_key;
    int off = wstarts_ci(script_key, L"Script.");
    if (off > 0) base = script_key + off;
    if (!base[0]) return 0;

    static const Wide *const subdirs[] = {
        L"\\DATA\\", L"\\DATA\\Script\\", L"\\DATA\\Scripts\\", L"\\Matrix\\"
    };
    Wide path[260];
    for (int i = 0; i < 4; ++i) {
        int p = 0;
        p = wappend(path, p, 260, mod_dir);
        p = wappend(path, p, 260, subdirs[i]);
        p = wappend(path, p, 260, base);
        p = wappend(path, p, 260, L".scr");
        Word32 attr = fce_GetFileAttributesW(path);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY))
            return 1;
    }
    return 0;
}

static void attribute_mod_for_event(ReportEvent *ev)
{
    ev->mod_name[0] = 0;
    if (!g_game_root[0]) return;

    /* 1. Direct match against disabled mods on disk */
    for (int i = 0; i < g_disabled_count; ++i) {
        const Wide *mp = g_disabled[i].path;
        const Wide *bn = mod_basename(mp);
        if (wlen(bn) >= 4 && wcontains_ci(ev->key, bn)) {
            wcopy(ev->mod_name, 56, bn);
            return;
        }
        /* Strip leading "FHD_" / "Mod_" / "Xeno" for prefix matching */
        if (wstarts_ci(bn, L"FHD_") && wlen(bn) >= 7 && wcontains_ci(ev->key, bn + 4)) {
            wcopy(ev->mod_name, 56, bn);
            return;
        }
        if (ev->category == CAT_SCRIPT && g_disabled[i].risk != RISK_REMOVED_DISK) {
            Wide mod_dir[260];
            int p = 0;
            p = wappend(mod_dir, p, 260, g_game_root);
            p = wappend(mod_dir, p, 260, L"\\Mods\\");
            p = wappend(mod_dir, p, 260, mp);
            if (mod_has_scr_name(mod_dir, ev->key)) {
                wcopy(ev->mod_name, 56, bn);
                return;
            }
        }
    }

    /* 2. Special known case: EvoFemRangers */
    if (wcontains_ci(ev->key, L"PC_fem_rangers") || wcontains_ci(ev->key, L"EvoFemRangers")) {
        wcopy(ev->mod_name, 56, L"EvoFemRangers");
        return;
    }
}

static void reattribute_all_events(void)
{
    for (int i = 0; i < g_event_count; ++i) {
        if (!g_events[i].mod_name[0])
            attribute_mod_for_event(&g_events[i]);
    }
}

static void record_event(unsigned char cat, const Wide *key)
{
    if (!key || !key[0]) return;
    /* Trim trailing spaces/dots */
    Wide clean[88];
    wcopy(clean, 88, key);
    int n = wlen(clean);
    while (n > 0 && (clean[n - 1] == L' ' || clean[n - 1] == L'\r' || clean[n - 1] == L'\n'))
        clean[--n] = 0;
    if (!n) return;

    Word32 h = fnv1a_ci(2166136261u ^ ((Word32)cat << 24), clean);
    lock_acquire();
    for (int i = 0; i < g_event_count; ++i) {
        if (g_events[i].hash == h && g_events[i].category == cat && weq_ci(g_events[i].key, clean)) {
            if (g_events[i].count < 65000) g_events[i].count++;
            lock_release();
            return;
        }
    }
    if (g_event_count < MAX_EVENTS) {
        ReportEvent *ev = &g_events[g_event_count++];
        ev->hash = h;
        ev->category = cat;
        ev->count = 1;
        wcopy(ev->key, 88, clean);
        ev->mod_name[0] = 0;
        attribute_mod_for_event(ev);
    }
    lock_release();
}

void WINAPI fce_capture_log(const Wide *plugin_id, const Wide *message)
{
    if (g_orig_log)
        g_orig_log(plugin_id, message);
    if (!message || !message[0])
        return;

    int off;
    if ((off = wstarts_ci(message, L"Save recovery: skipped missing script ")) > 0 ||
        (off = wstarts_ci(message, L"Save recovery: missing file for installed script ")) > 0 ||
        (off = wstarts_ci(message, L"Save recovery: unreadable or unsupported script record ")) > 0) {
        record_event(CAT_SCRIPT, message + off);
    } else if (wstarts_ci(message, L"Save recovery: skipping PC_fem_rangers") > 0) {
        record_event(CAT_SCRIPT, L"PC_fem_rangers (EvoFemRangers)");
    } else if ((off = wstarts_ci(message, L"Save recovery: missing artefact definition ")) > 0) {
        record_event(CAT_ARTEFACT, message + off);
    } else if ((off = wstarts_ci(message, L"Save recovery: missing ")) > 0) {
        if (wcontains_ci(message, L"module"))
            record_event(CAT_MODULE, message + off);
        else
            record_event(CAT_SCENE, message + off);
    } else if ((off = wstarts_ci(message, L"Missing equipment image: ")) > 0 ||
               (off = wstarts_ci(message, L"Missing equipment animation: ")) > 0 ||
               (off = wstarts_ci(message, L"Missing equipment cursor: ")) > 0 ||
               (off = wstarts_ci(message, L"Missing award image: ")) > 0 ||
               (off = wstarts_ci(message, L"Empty award image: ")) > 0 ||
               (off = wstarts_ci(message, L"Missing award text: ")) > 0) {
        record_event(CAT_ICON, message + off);
    } else if ((off = wstarts_ci(message, L"Missing captain ")) > 0 ||
               (off = wstarts_ci(message, L"Missing pilot ")) > 0 ||
               (off = wstarts_ci(message, L"Missing portrait")) > 0) {
        record_event(CAT_PORTRAIT, message + off);
    } else if ((off = wstarts_ci(message, L"Missing bridge panel: ")) > 0 ||
               (off = wstarts_ci(message, L"Missing station ")) > 0) {
        record_event(CAT_BRIDGE, message + off);
    } else if ((off = wstarts_ci(message, L"Cleanup removed: ")) > 0 ||
               (off = wstarts_ci(message, L"Cleanup candidate: ")) > 0 ||
               (off = wstarts_ci(message, L"Cleanup blocked shot: ")) > 0) {
        record_event(CAT_CLEANUP, message + off);
    } else if ((off = wstarts_ci(message, L"Missing ")) > 0) {
        record_event(CAT_SCENE, message + off);
    }
}

static int parse_comma_list_w(const Wide *s, Wide out[][64], int max_out)
{
    int count = 0;
    if ((unsigned int)s < 0x10000u || !s[0]) return 0;
    int p = 0;
    while (s[p] && count < max_out) {
        while (s[p] == L' ' || s[p] == L'\t' || s[p] == L',') ++p;
        int st = p;
        while (s[p] && s[p] != L',' && s[p] != L'\r' && s[p] != L'\n') ++p;
        int en = p;
        while (en > st && (s[en - 1] == L' ' || s[en - 1] == L'\t')) --en;
        if (en > st) {
            int n = en - st;
            if (n > 63) n = 63;
            for (int k = 0; k < n; ++k) out[count][k] = s[st + k];
            out[count][n] = 0;
            count++;
        }
        if (s[p] == L',') ++p;
        else if (s[p] == L'\r' || s[p] == L'\n') break;
    }
    return count;
}

static int parse_mod_list_w(const Wide *buf, int wchars, Wide out[][64], int max_out)
{
    int count = 0;
    int pos = 0;
    /* Find "CurrentMod=" line */
    while (pos < wchars) {
        int line_start = pos;
        while (pos < wchars && buf[pos] != L'\r' && buf[pos] != L'\n') ++pos;
        int line_len = pos - line_start;
        while (pos < wchars && (buf[pos] == L'\r' || buf[pos] == L'\n')) ++pos;

        if (line_len > 11 && wstarts_ci(buf + line_start, L"CurrentMod=") > 0) {
            int p = line_start + 11;
            int end = line_start + line_len;
            while (p < end && count < max_out) {
                while (p < end && (buf[p] == L' ' || buf[p] == L'\t' || buf[p] == L',')) ++p;
                int s = p;
                while (p < end && buf[p] != L',') ++p;
                int e = p;
                while (e > s && (buf[e - 1] == L' ' || buf[e - 1] == L'\t')) --e;
                if (e > s) {
                    int n = e - s;
                    if (n > 63) n = 63;
                    for (int k = 0; k < n; ++k) out[count][k] = buf[s + k];
                    out[count][n] = 0;
                    count++;
                }
            }
            break;
        }
    }
    return count;
}

static int read_modcfg_file(const Wide *path, Wide out[][64], int max_out)
{
    HANDLE h = fce_CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    Word32 read_bytes = 0;
    int ok = fce_ReadFile(h, g_io_buf, sizeof(g_io_buf) - 2, &read_bytes, 0);
    fce_CloseHandle(h);
    if (!ok || read_bytes < 4) return 0;

    /* Check UTF-16LE BOM or UTF-16LE content */
    const Wide *wbuf = (const Wide *)g_io_buf;
    int wchars = (int)(read_bytes / 2);
    if (g_io_buf[0] == 0xFF && g_io_buf[1] == 0xFE) {
        wbuf += 1;
        wchars -= 1;
    } else if (g_io_buf[1] != 0) {
        /* ASCII fallback -> widen in-place into second half */
        static Wide ascii_tmp[16384];
        int n = (int)read_bytes;
        if (n > 16383) n = 16383;
        for (int i = 0; i < n; ++i) ascii_tmp[i] = (Wide)g_io_buf[i];
        ascii_tmp[n] = 0;
        return parse_mod_list_w(ascii_tmp, n, out, max_out);
    }
    return parse_mod_list_w(wbuf, wchars, out, max_out);
}

static void write_session_mods(Wide list[][64], int count)
{
    if (!g_session_path[0]) return;
    static Wide out_w[32768];
    int p = 0;
    out_w[p++] = 0xFEFF; /* UTF-16LE BOM */
    p = wappend(out_w, p, 32768, L"CurrentMod=");
    for (int i = 0; i < count; ++i) {
        if (i > 0) p = wappend(out_w, p, 32768, L", ");
        p = wappend(out_w, p, 32768, list[i]);
    }
    p = wappend(out_w, p, 32768, L"\r\n");

    HANDLE h = fce_CreateFileW(g_session_path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        Word32 written = 0;
        fce_WriteFile(h, out_w, (Word32)(p * 2), &written, 0);
        fce_CloseHandle(h);
    }
}

static unsigned char classify_disabled_mod(const Wide *mod_rel)
{
    Wide mod_dir[260];
    int p = 0;
    p = wappend(mod_dir, p, 260, g_game_root);
    p = wappend(mod_dir, p, 260, L"\\Mods\\");
    p = wappend(mod_dir, p, 260, mod_rel);
    if (!dir_exists(mod_dir))
        return RISK_REMOVED_DISK;

    /* 1. Scripts (*.scr) write active state & bindings into the save */
    static const Wide *const scr_dirs[] = {
        L"\\DATA\\Script", L"\\DATA\\Scripts", L"\\DATA", L"\\Matrix", L""
    };
    for (int i = 0; i < 5; ++i) {
        Wide sd[260];
        int sp = 0;
        sp = wappend(sd, sp, 260, mod_dir);
        sp = wappend(sd, sp, 260, scr_dirs[i]);
        if (dir_exists(sd) && dir_has_pattern(sd, L"\\*.scr"))
            return RISK_HIGH_SCR;
    }

    /* 2. Native DLL plugins */
    if (dir_has_dll(mod_dir))
        return RISK_HIGH_DLL;
    {
        Wide native_dir[260];
        int np = 0;
        np = wappend(native_dir, np, 260, mod_dir);
        np = wappend(native_dir, np, 260, L"\\Native");
        if (dir_exists(native_dir) && dir_has_dll(native_dir))
            return RISK_HIGH_DLL;
    }

    /* 3. Content definitions: CFG\Main.dat or DATA\*.pkg (ships, weapons, planets, arts, MMs) */
    {
        Wide main_dat[260];
        int mp = 0;
        mp = wappend(main_dat, mp, 260, mod_dir);
        mp = wappend(main_dat, mp, 260, L"\\CFG\\Main.dat");
        if (file_exists(main_dat))
            return RISK_HIGH_DATA;
    }
    /* Pure graphics/BG/portrait/cursor .pkg without SCR/Main.dat/DLL is SAFE */

    return RISK_SAFE;
}

static void fce_reset_prof_state(void);

void fce_on_save_mods_c(const Wide *save_mods, const Wide *current_mods)
{
    fce_reset_prof_state();
    g_prev_mod_count = parse_comma_list_w(save_mods, g_prev_mods, MAX_MODS);
    g_active_mod_count = parse_comma_list_w(current_mods, g_active_mods, MAX_MODS);
    g_disabled_count = 0;
    for (int i = 0; i < g_prev_mod_count; ++i) {
        int found = 0;
        for (int j = 0; j < g_active_mod_count; ++j) {
            if (weq_ci(g_prev_mods[i], g_active_mods[j])) {
                found = 1;
                break;
            }
        }
        if (!found && g_disabled_count < MAX_DISABLED) {
            wcopy(g_disabled[g_disabled_count].path, 64, g_prev_mods[i]);
            g_disabled[g_disabled_count].risk = classify_disabled_mod(g_prev_mods[i]);
            g_disabled_count++;
        }
    }
    g_has_save_diff = 1;
    lock_acquire();
    reattribute_all_events();
    lock_release();
}

static void refresh_disabled_mods(void)
{
    if (g_has_save_diff) return;
    if (!g_game_root[0]) return;
    Wide modcfg_path[260];
    int p = 0;
    p = wappend(modcfg_path, p, 260, g_game_root);
    p = wappend(modcfg_path, p, 260, L"\\Mods\\ModCFG.txt");

    g_active_mod_count = read_modcfg_file(modcfg_path, g_active_mods, MAX_MODS);
    g_prev_mod_count = read_modcfg_file(g_session_path, g_prev_mods, MAX_MODS);

    g_disabled_count = 0;
    for (int i = 0; i < g_prev_mod_count; ++i) {
        int found = 0;
        for (int j = 0; j < g_active_mod_count; ++j) {
            if (weq_ci(g_prev_mods[i], g_active_mods[j])) {
                found = 1;
                break;
            }
        }
        if (!found && g_disabled_count < MAX_DISABLED) {
            wcopy(g_disabled[g_disabled_count].path, 64, g_prev_mods[i]);
            g_disabled[g_disabled_count].risk = classify_disabled_mod(g_prev_mods[i]);
            g_disabled_count++;
        }
    }

    /* If no previous snapshot existed yet, seed it now */
    if (g_prev_mod_count == 0 && g_active_mod_count > 0) {
        write_session_mods(g_active_mods, g_active_mod_count);
    }

    lock_acquire();
    reattribute_all_events();
    lock_release();
}

static void save_ini_file(void)
{
    if (!g_config_path[0]) return;
    char buf[1024];
    int p = 0;

    static const char hdr[] =
        "[Plugin]\r\nEnabled=1\r\nDll=FHD_FastCore_Error.FHDPlugin.dll\r\n\r\n[FastCore]\r\n";
    for (int i = 0; hdr[i]; ++i) buf[p++] = hdr[i];

    const char *keys[12] = {
        "PresimDays=",
        "FastSectorSearch=",
        "FastFactionCount=",
        "FastRangerRating=",
        "GuardEmptyRangerAverages=",
        "FastFactionRatio=",
        "GuardItemIcons=",
        "GuardPilotImages=",
        "GuardSaveRecovery=",
        "OrphanCleanup=",
        "ShowLoadPopup=",
        "AutoClean="
    };
    int vals[12] = {
        g_fce_opts.presim_days,
        g_fce_opts.fast_sector,
        g_fce_opts.fast_faction,
        g_fce_opts.fast_rating,
        g_fce_opts.guard_avg,
        g_fce_opts.fast_ratio,
        g_fce_opts.guard_icons,
        g_fce_opts.guard_pilots,
        g_fce_opts.guard_recovery,
        g_fce_opts.orphan_cleanup,
        g_fce_opts.show_load_popup,
        g_fce_opts.auto_clean
    };

    for (int k = 0; k < 12; ++k) {
        for (int i = 0; keys[k][i]; ++i) buf[p++] = keys[k][i];
        char num[16];
        int ni = 15;
        int v = vals[k];
        num[ni] = 0;
        do {
            num[--ni] = (char)('0' + (v % 10));
            v /= 10;
        } while (v > 0 && ni > 0);
        while (num[ni]) buf[p++] = num[ni++];
        buf[p++] = '\r';
        buf[p++] = '\n';
    }

    HANDLE h = fce_CreateFileW(g_config_path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        Word32 written = 0;
        fce_WriteFile(h, buf, (Word32)p, &written, 0);
        fce_CloseHandle(h);
    }
}


static int utf16_to_utf8(const Wide *src, unsigned char *dst, int cap)
{
    int p = 0;
    if (!src || cap <= 0) return 0;
    for (int i = 0; src[i] && p < cap - 4; ++i) {
        Word32 ch = src[i];
        if (ch < 0x80u) {
            dst[p++] = (unsigned char)ch;
        } else if (ch < 0x800u) {
            dst[p++] = (unsigned char)(0xC0u | (ch >> 6));
            dst[p++] = (unsigned char)(0x80u | (ch & 0x3Fu));
        } else {
            dst[p++] = (unsigned char)(0xE0u | (ch >> 12));
            dst[p++] = (unsigned char)(0x80u | ((ch >> 6) & 0x3Fu));
            dst[p++] = (unsigned char)(0x80u | (ch & 0x3Fu));
        }
    }
    return p;
}

void fce_modlog_line(const Wide *tag, const Wide *message)
{
    if (!g_modlog_path[0] || !message) return;
    while (__sync_lock_test_and_set(&g_modlog_lock, 1)) { __asm__ __volatile__("pause"); }
    HANDLE h = fce_CreateFileW(g_modlog_path, GENERIC_WRITE, FILE_SHARE_READ, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        fce_SetFilePointer(h, 0, 0, FILE_END);
        unsigned char line[1024];
        int p = 0;
        Word32 dt_ms = fce_GetTickCount() - g_start_tick;
        line[p++] = '[';
        line[p++] = '+';
        char num[16];
        int nlen = 0;
        if (dt_ms == 0) num[nlen++] = '0';
        else {
            Word32 v = dt_ms;
            while (v > 0 && nlen < 12) { num[nlen++] = (char)('0' + (v % 10)); v /= 10; }
        }
        while (nlen > 0) line[p++] = (unsigned char)num[--nlen];
        line[p++] = 'm'; line[p++] = 's'; line[p++] = ']'; line[p++] = ' ';
        if (tag && tag[0]) {
            line[p++] = '[';
            p += utf16_to_utf8(tag, line + p, (int)sizeof(line) - p - 16);
            line[p++] = ']'; line[p++] = ' ';
        }
        p += utf16_to_utf8(message, line + p, (int)sizeof(line) - p - 4);
        line[p++] = '\r';
        line[p++] = '\n';
        Word32 written = 0;
        fce_WriteFile(h, line, (Word32)p, &written, 0);
        fce_CloseHandle(h);
    }
    __sync_lock_release(&g_modlog_lock);
}

static void fce_modlog_init(const Wide *config_path)
{
    g_start_tick = fce_GetTickCount();
    wcopy(g_modlog_path, 260, config_path);
    /* Strip filename */
    int s1 = -1;
    for (int i = 0; g_modlog_path[i]; ++i)
        if (g_modlog_path[i] == L'\\' || g_modlog_path[i] == L'/') s1 = i;
    if (s1 > 0) {
        /* Strip Native dir */
        int s2 = -1;
        for (int i = 0; i < s1; ++i)
            if (g_modlog_path[i] == L'\\' || g_modlog_path[i] == L'/') s2 = i;
        int cut = (s2 >= 0) ? (s2 + 1) : (s1 + 1);
        g_modlog_path[cut] = 0;
        wappend(g_modlog_path, cut, 260, L"FHD_FastCore_Error.log");
    } else {
        wcopy(g_modlog_path, 260, L"FHD_FastCore_Error.log");
    }
    HANDLE h = fce_CreateFileW(g_modlog_path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        static const unsigned char bom_hdr[] =
            "\xEF\xBB\xBF=== FHD_FastCore_Error v0.4.0 session log (overwritten every launch) ===\r\n";
        Word32 w = 0;
        fce_WriteFile(h, bom_hdr, (Word32)(sizeof(bom_hdr) - 1), &w, 0);
        fce_CloseHandle(h);
    }
}

void fce_report_init(const Wide *game_root, const Wide *config_path, VisualLog orig_log)
{
    fce_modlog_init(config_path);
    g_orig_log = orig_log;
    wcopy(g_game_root, 260, game_root);
    wcopy(g_config_path, 260, config_path);

    /* session_mods.txt next to config_path */
    wcopy(g_session_path, 260, config_path);
    int last_slash = -1;
    for (int i = 0; g_session_path[i]; ++i) {
        if (g_session_path[i] == L'\\' || g_session_path[i] == L'/')
            last_slash = i;
    }
    if (last_slash >= 0) {
        g_session_path[last_slash + 1] = 0;
        wappend(g_session_path, last_slash + 1, 260, L"session_mods.txt");
    } else {
        g_session_path[0] = 0;
    }

    refresh_disabled_mods();
}

static void fce_diag(const Wide *msg)
{
    if (msg) fce_modlog_line(L"UI", msg);
    if (g_orig_log && msg)
        g_orig_log(L"FHD_FastCore_Error", msg);
}

static const Wide *cat_label(unsigned char cat, int ru)
{
    switch (cat) {
    case CAT_SCRIPT:   return ru ? L"Скрипт" : L"Script";
    case CAT_ARTEFACT: return ru ? L"Артефакт" : L"Artefact";
    case CAT_MODULE:   return ru ? L"Модуль" : L"Module";
    case CAT_SCENE:    return ru ? L"Сцена" : L"Scene";
    case CAT_ICON:     return ru ? L"Иконка" : L"Icon";
    case CAT_PORTRAIT: return ru ? L"Портрет" : L"Portrait";
    case CAT_BRIDGE:   return ru ? L"Мостик" : L"Bridge";
    case CAT_CLEANUP:  return ru ? L"Очистка" : L"Cleanup";
    default:           return ru ? L"Ресурс" : L"Resource";
    }
}

/* load_log_lines removed (unused) */

static int count_safe_mods(void)
{
    int c = 0;
    for (int i = 0; i < g_disabled_count; ++i)
        if (g_disabled[i].risk == RISK_SAFE) c++;
    return c;
}

static int count_risk_mods(void)
{
    int c = 0;
    for (int i = 0; i < g_disabled_count; ++i)
        if (g_disabled[i].risk != RISK_SAFE) c++;
    return c;
}


/* ================= Script Turn Profiler + AutoClean ================= */
enum { MAX_PROF_SCRIPTS = 256 };
typedef struct {
    Word32 hash;
    Wide name[56];
    Word32 cur_us;
    Word32 last_us;
    Word32 max_us;
} ProfEntry;

static volatile int g_prof_lock = 0;
static ProfEntry g_prof[MAX_PROF_SCRIPTS];
static int g_prof_count = 0;
static int g_prof_last_turn = -1;
static int g_auto_last_clean_turn = -1;
static long long g_qpc_freq = 0;
static Word32 g_qpc_khz = 0;
static Word32 g_prof_total_last_us = 0;
static Word32 g_turn_wait_last_us = 0;
static Word32 g_turn_wait_max_us = 0;
static Word32 g_turn_wait_sum_ms = 0;
static Word32 g_turn_wait_cnt = 0;
static const Wide *g_prof_ptr_k[256];
static short g_prof_ptr_v[256];

static void prof_lock_acq(void) { while (__atomic_exchange_n(&g_prof_lock, 1, __ATOMIC_ACQUIRE)) { __asm__ __volatile__("pause"); } }
static void prof_lock_rel(void) { __atomic_store_n(&g_prof_lock, 0, __ATOMIC_RELEASE); }

static void fce_reset_prof_state(void)
{
    prof_lock_acq();
    for (int i = 0; i < 256; ++i) { g_prof_ptr_k[i] = 0; g_prof_ptr_v[i] = -1; }
    g_prof_count = 0;
    g_prof_last_turn = -1;
    g_auto_last_clean_turn = -1;
    g_prof_total_last_us = 0;
    g_turn_wait_last_us = 0;
    g_turn_wait_max_us = 0;
    g_turn_wait_sum_ms = 0;
    g_turn_wait_cnt = 0;
    g_fce_orbit_hits = 0;
    g_fce_orbit_misses = 0;
    g_fce_repel_calls = 0;
    g_fce_repel_skipped = 0;
    prof_lock_rel();
}

void fce_turn_wait_end(long long t0)
{
    if (!g_qpc_khz) return;
    long long t1 = 0;
    fce_QueryPerformanceCounter(&t1);
    long long dt = t1 - t0;
    if (dt < 0) dt = 0;
    Word32 dt32 = (dt > 0x003FFFFFLL) ? 0x003FFFFFu : (Word32)dt;
    Word32 us = (dt32 * 1000u) / g_qpc_khz;
    if (us < 500u) return; /* ignore sub-0.5ms non-turn waits */
    g_turn_wait_last_us = us;
    if (us > g_turn_wait_max_us) g_turn_wait_max_us = us;
    g_turn_wait_sum_ms += (us / 1000u);
    ++g_turn_wait_cnt;
}

void fce_prof_begin(long long *t0)
{
    if (!g_qpc_khz) {
        fce_QueryPerformanceFrequency(&g_qpc_freq);
        Word32 khz = (Word32)g_qpc_freq / 1000u;
        g_qpc_khz = khz ? khz : 1u;
    }
    fce_QueryPerformanceCounter(t0);
}

void fce_prof_end(const Wide *script_name, long long t0)
{
    if (!script_name || !script_name[0] || !g_qpc_khz) return;
    long long t1 = 0;
    fce_QueryPerformanceCounter(&t1);
    long long dt = t1 - t0;
    if (dt < 0) dt = 0;
    Word32 dt32 = (dt > 0x003FFFFFLL) ? 0x003FFFFFu : (Word32)dt;
    Word32 us = (dt32 * 1000u) / g_qpc_khz;

    /* Check current galaxy turn using cached global VA */
    static FcWord32 g_prof_gal_va = 0;
    if (!g_prof_gal_va) g_prof_gal_va = fc_va(0x81d2a0u);
    int cur_turn = -1;
    Byte *galaxy = g_prof_gal_va ? *(Byte *volatile *)g_prof_gal_va : 0;
    if (galaxy) cur_turn = *(const int *)(galaxy + 0x4c);

    int trigger_auto = 0;
    prof_lock_acq();
    if (cur_turn >= 0 && cur_turn != g_prof_last_turn) {
        if (g_prof_last_turn >= 0) {
            Word32 tot = 0;
            for (int i = 0; i < g_prof_count; ++i) {
                g_prof[i].last_us = g_prof[i].cur_us;
                if (g_prof[i].cur_us > g_prof[i].max_us) g_prof[i].max_us = g_prof[i].cur_us;
                tot += g_prof[i].cur_us;
                g_prof[i].cur_us = 0;
            }
            g_prof_total_last_us = tot;
        }
        g_prof_last_turn = cur_turn;
        if (g_fce_opts.auto_clean && cur_turn > 365 &&
            (g_auto_last_clean_turn < 0 || cur_turn - g_auto_last_clean_turn >= 60)) {
            g_auto_last_clean_turn = cur_turn;
            trigger_auto = 1;
        }
    }

    /* O(1) pointer fast-path: avoids wstarts_ci / fnv1a_ci / weq_ci on hot turn path */
    Word32 pslot = (((Word32)(unsigned int)script_name) >> 4) & 255u;
    int found = -1;
    if (g_prof_ptr_k[pslot] == script_name) {
        found = (int)g_prof_ptr_v[pslot];
    } else {
        int off = wstarts_ci(script_name, L"Script.");
        const Wide *sname = off > 0 ? (script_name + off) : script_name;
        Word32 h = fnv1a_ci(2166136261u, sname);
        for (int i = 0; i < g_prof_count; ++i) {
            if (g_prof[i].hash == h && weq_ci(g_prof[i].name, sname)) {
                found = i;
                break;
            }
        }
        if (found < 0 && g_prof_count < MAX_PROF_SCRIPTS) {
            found = g_prof_count++;
            g_prof[found].hash = h;
            wcopy(g_prof[found].name, 56, sname);
            g_prof[found].cur_us = 0;
            g_prof[found].last_us = 0;
            g_prof[found].max_us = 0;
        }
        if (found >= 0) {
            g_prof_ptr_k[pslot] = script_name;
            g_prof_ptr_v[pslot] = (short)found;
        }
    }
    if (found >= 0) {
        g_prof[found].cur_us += us;
        if (g_prof[found].cur_us > g_prof[found].max_us)
            g_prof[found].max_us = g_prof[found].cur_us;
    }
    prof_lock_rel();

    if (trigger_auto) {
        unsigned int m = 0, a = 0, d = 0, n = 0;
        orphan_cleanup_extended_now(&m, &a, &d, &n, 1);
        if (m + a + d + n > 0) {
            fce_modlog_line(L"AUTO", L"Periodic auto-clean executed (heavy debris/news threshold reached)");
        }
    }
}

static int count_cleanup_events(void)
{
    int c = 0;
    for (int i = 0; i < g_event_count; ++i)
        if (g_events[i].category == CAT_CLEANUP) c++;
    return c;
}

static int total_report_rows(void)
{
    int rows = 0;
    if (g_view_mode == VIEW_SAFE) rows = count_safe_mods();
    else if (g_view_mode == VIEW_RISK) rows = count_risk_mods();
    else if (g_view_mode == VIEW_FIXES) rows = g_event_count;
    else if (g_view_mode == VIEW_PROF) rows = g_prof_count;
    else rows = count_cleanup_events();
    return rows > 0 ? rows : 1;
}

static void update_page_bounds(void)
{
    int rows = total_report_rows();
    int max_off = rows > ITEMS_PER_PAGE ? (rows - ITEMS_PER_PAGE) : 0;
    if (g_scroll_offset < 0) g_scroll_offset = 0;
    if (g_scroll_offset > max_off) g_scroll_offset = max_off;
    g_page_count = (rows + ITEMS_PER_PAGE - 1) / ITEMS_PER_PAGE;
    if (g_page_count < 1) g_page_count = 1;
    g_page_index = (g_scroll_offset / ITEMS_PER_PAGE) + 1;
    if (g_scroll_offset > 0 && g_scroll_offset == max_off)
        g_page_index = g_page_count;
    if (g_page_index < 1) { g_scroll_offset = 0; g_page_index = 1; }
    if (g_page_index > g_page_count) g_page_index = g_page_count;
}

/* ================= ScriptLibs 0-arg Exports ================= */

int FHDFCE_OnStartSession(void)
{
    fce_reset_prof_state();
    g_has_save_diff = 0;
    g_disabled_count = 0;
    lock_acquire();
    g_event_count = 0;
    lock_release();
    refresh_disabled_mods();
    if (g_active_mod_count > 0)
        write_session_mods(g_active_mods, g_active_mod_count);
    g_popup_pending = 0;
    fce_modlog_line(L"EVENT", L"BV.OnStart -> session_mods.txt updated");
    return g_active_mod_count;
}

int FHDFCE_OnLoadCheck(void)
{
    refresh_disabled_mods();
    update_page_bounds();
    if (!g_fce_opts.show_load_popup) {
        g_popup_pending = 0;
        return 0;
    }
    int critical_cnt = 0;
    for (int i = 0; i < g_disabled_count; ++i) {
        if (g_disabled[i].risk != RISK_SAFE)
            critical_cnt++;
    }
    if (critical_cnt > 0) {
        g_popup_test_mode = 0;
        g_popup_pending = 1;
        fce_diag(L"UI: OnLoad detected critical disabled mods -> popup armed");
        return 1;
    }
    if (g_disabled_count > 0 || g_event_count > 0) {
        fce_diag(L"UI: OnLoad found no critical disabled mods -> popup skipped");
    } else if (g_active_mod_count > 0) {
        /* Update baseline snapshot when loaded cleanly */
        write_session_mods(g_active_mods, g_active_mod_count);
    }
    g_popup_pending = 0;
    return 0;
}

int FHDFCE_OnLoadCheckTest(void)
{
    int real_hit = FHDFCE_OnLoadCheck();
    if (real_hit) return 1;
    if (!g_fce_opts.show_load_popup) return 0;
    g_popup_test_mode = 1;
    g_popup_pending = 1;
    fce_diag(L"UI: OnLoad (TestMode=1) -> test popup armed for first turn");
    return 1;
}

int FHDFCE_GetPopupPending(void)
{
    if (g_popup_pending) fce_modlog_line(L"EVENT", L"OnMouseEnterCode -> GetPopupPending() == 1 (triggering MessageBox)");
    return g_popup_pending;
}

int FHDFCE_MarkPopupShown(void)
{
    g_popup_pending = 0;
    fce_diag(L"UI: Post-load popup shown once");
    return 1;
}

const Wide *FHDFCE_GetPopupText(void)
{
    int ru = is_russian();
    int p = 0;
    int safe_cnt = 0, risk_cnt = 0, rem_cnt = 0;
    for (int i = 0; i < g_disabled_count; ++i) {
        if (g_disabled[i].risk == RISK_SAFE) safe_cnt++;
        else if (g_disabled[i].risk == RISK_REMOVED_DISK) rem_cnt++;
        else risk_cnt++;
    }

    p = wappend(g_popup_buf, p, 2048,
        L"<color=0,65,145>FHD FastCore Error v0.4.0</color>\r\n\r\n");

    if (g_disabled_count == 0 && g_event_count == 0) {
        if (g_popup_test_mode) {
            p = wappend(g_popup_buf, p, 2048,
                ru ? L"<color=145,75,0>[ТЕСТОВЫЙ РЕЖИМ]</color>\r\n"
                   : L"<color=145,75,0>[TEST MODE]</color>\r\n");
        }
        p = wappend(g_popup_buf, p, 2048,
            ru ? L"Отключённых модов и пропавших ресурсов в этом сейве не обнаружено — загрузка прошла чисто.\r\n\r\n"
               : L"No disabled mods or missing resources were detected in this save — load is clean.\r\n\r\n");
    } else {
        if (g_disabled_count > 0) {
            p = wappend(g_popup_buf, p, 2048,
                ru ? L"Обнаружены моды, отключённые посреди партии:\r\n"
                   : L"Mods disabled mid-playthrough detected:\r\n");

            if (safe_cnt > 0) {
                p = wappend(g_popup_buf, p, 2048,
                    ru ? L"<color=0,115,45>Безопасно перехвачены FastCore Error:</color> "
                       : L"<color=0,115,45>Safely neutralized by FastCore Error:</color> ");
                int shown = 0;
                for (int i = 0; i < g_disabled_count && shown < 5; ++i) {
                    if (g_disabled[i].risk == RISK_SAFE) {
                        if (shown > 0) p = wappend(g_popup_buf, p, 2048, L", ");
                        p = wappend(g_popup_buf, p, 2048, mod_basename(g_disabled[i].path));
                        shown++;
                    }
                }
                if (safe_cnt > shown) {
                    p = wappend(g_popup_buf, p, 2048, L" (+");
                    p = wappend_int(g_popup_buf, p, 2048, safe_cnt - shown);
                    p = wappend(g_popup_buf, p, 2048, L")");
                }
                p = wappend(g_popup_buf, p, 2048, L"\r\n");
            }

            if (risk_cnt > 0) {
                p = wappend(g_popup_buf, p, 2048,
                    ru ? L"<color=185,20,20>ВНИМАНИЕ — вмешиваются в сейв/DLL (риск поломки):</color> "
                       : L"<color=185,20,20>WARNING — native DLL/save hooks (corruption risk):</color> ");
                int shown = 0;
                for (int i = 0; i < g_disabled_count && shown < 5; ++i) {
                    if (g_disabled[i].risk != RISK_SAFE && g_disabled[i].risk != RISK_REMOVED_DISK) {
                        if (shown > 0) p = wappend(g_popup_buf, p, 2048, L", ");
                        p = wappend(g_popup_buf, p, 2048, mod_basename(g_disabled[i].path));
                        shown++;
                    }
                }
                if (risk_cnt > shown) {
                    p = wappend(g_popup_buf, p, 2048, L" (+");
                    p = wappend_int(g_popup_buf, p, 2048, risk_cnt - shown);
                    p = wappend(g_popup_buf, p, 2048, L")");
                }
                p = wappend(g_popup_buf, p, 2048, L"\r\n");
            }

            if (rem_cnt > 0) {
                p = wappend(g_popup_buf, p, 2048,
                    ru ? L"<color=145,75,0>Удалены с диска (статус DLL неизвестен):</color> "
                       : L"<color=145,75,0>Removed from disk (DLL status unknown):</color> ");
                int shown = 0;
                for (int i = 0; i < g_disabled_count && shown < 4; ++i) {
                    if (g_disabled[i].risk == RISK_REMOVED_DISK) {
                        if (shown > 0) p = wappend(g_popup_buf, p, 2048, L", ");
                        p = wappend(g_popup_buf, p, 2048, mod_basename(g_disabled[i].path));
                        shown++;
                    }
                }
                p = wappend(g_popup_buf, p, 2048, L"\r\n");
            }
            p = wappend(g_popup_buf, p, 2048, L"\r\n");
        }

        if (g_event_count > 0) {
            p = wappend(g_popup_buf, p, 2048,
                ru ? L"Уникальных исправлений и подмен: <color=0,65,145>"
                   : L"Unique fixes & fallbacks: <color=0,65,145>");
            p = wappend_int(g_popup_buf, p, 2048, g_event_count);
            p = wappend(g_popup_buf, p, 2048, L"</color>\r\n\r\n");
        }
    }

    p = wappend(g_popup_buf, p, 2048,
        ru ? L"<color=145,75,0>Полная информация и управление — в Настройках игры (кнопка Fast).</color>"
           : L"<color=145,75,0>Full details and controls — in Game Settings (Fast button).</color>");
    g_popup_store.bytes = (Word32)(p * 2);
    return g_popup_buf;
}

const Wide *FHDFCE_GetStatsHeader(void)
{
    int ru = is_russian();
    int safe_cnt = count_safe_mods();
    int risk_cnt = count_risk_mods();
    int p = 0;
    if (g_view_mode == VIEW_LOG) {
        int cl_cnt = count_cleanup_events();
        if (ru) {
            p = wappend(g_header_buf, p, 256, L"[Остатки] Записей: ");
            p = wappend_int(g_header_buf, p, 256, cl_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Хвосты: звёзд ");
            p = wappend_int(g_header_buf, p, 256, (int)g_scan_star_tails);
            p = wappend(g_header_buf, p, 256, L", NPC ");
            p = wappend_int(g_header_buf, p, 256, (int)g_scan_ship_tails);
        } else {
            p = wappend(g_header_buf, p, 256, L"[Remnants] Entries: ");
            p = wappend_int(g_header_buf, p, 256, cl_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Tails: stars ");
            p = wappend_int(g_header_buf, p, 256, (int)g_scan_star_tails);
            p = wappend(g_header_buf, p, 256, L", NPC ");
            p = wappend_int(g_header_buf, p, 256, (int)g_scan_ship_tails);
        }
    } else if (g_view_mode == VIEW_PROF) {
        Word32 sc_ms = g_prof_total_last_us / 1000u;
        Word32 sc_dec = (g_prof_total_last_us % 1000u) / 100u;
        if (g_turn_wait_cnt > 0) {
            Word32 tw_us = g_turn_wait_last_us;
            Word32 eng_us = (tw_us > g_prof_total_last_us) ? (tw_us - g_prof_total_last_us) : 0u;
            if (ru) {
                p = wappend(g_header_buf, p, 256, L"[Тормоза] Ход: ");
                p = wappend_int(g_header_buf, p, 256, (int)(tw_us / 1000u));
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)((tw_us % 1000u) / 100u));
                p = wappend(g_header_buf, p, 256, L" мс (скрипты: ");
                p = wappend_int(g_header_buf, p, 256, (int)sc_ms);
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)sc_dec);
                p = wappend(g_header_buf, p, 256, L" | движок/сейв: ");
                p = wappend_int(g_header_buf, p, 256, (int)(eng_us / 1000u));
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)((eng_us % 1000u) / 100u));
                p = wappend(g_header_buf, p, 256, L" мс)");
            } else {
                p = wappend(g_header_buf, p, 256, L"[Profiler] Turn: ");
                p = wappend_int(g_header_buf, p, 256, (int)(tw_us / 1000u));
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)((tw_us % 1000u) / 100u));
                p = wappend(g_header_buf, p, 256, L" ms (scripts: ");
                p = wappend_int(g_header_buf, p, 256, (int)sc_ms);
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)sc_dec);
                p = wappend(g_header_buf, p, 256, L" | engine/save: ");
                p = wappend_int(g_header_buf, p, 256, (int)(eng_us / 1000u));
                p = wappend(g_header_buf, p, 256, L".");
                p = wappend_int(g_header_buf, p, 256, (int)((eng_us % 1000u) / 100u));
                p = wappend(g_header_buf, p, 256, L" ms)");
            }
        } else if (ru) {
            p = wappend(g_header_buf, p, 256, L"[Тормоза] Скриптов: ");
            p = wappend_int(g_header_buf, p, 256, g_prof_count);
            p = wappend(g_header_buf, p, 256, L"  |  Скрипты хода: ");
            p = wappend_int(g_header_buf, p, 256, (int)sc_ms);
            p = wappend(g_header_buf, p, 256, L".");
            p = wappend_int(g_header_buf, p, 256, (int)sc_dec);
            p = wappend(g_header_buf, p, 256, L" мс");
        } else {
            p = wappend(g_header_buf, p, 256, L"[Profiler] Scripts: ");
            p = wappend_int(g_header_buf, p, 256, g_prof_count);
            p = wappend(g_header_buf, p, 256, L"  |  Scripts turn: ");
            p = wappend_int(g_header_buf, p, 256, (int)sc_ms);
            p = wappend(g_header_buf, p, 256, L".");
            p = wappend_int(g_header_buf, p, 256, (int)sc_dec);
            p = wappend(g_header_buf, p, 256, L" ms");
        }
    } else {
        const Wide *tab = ru
            ? (g_view_mode == VIEW_SAFE ? L"[Безопасно откл.] " : (g_view_mode == VIEW_RISK ? L"[Опасно откл.] " : L"[Перехваты] "))
            : (g_view_mode == VIEW_SAFE ? L"[Safe disabled] " : (g_view_mode == VIEW_RISK ? L"[Risk disabled] " : L"[Intercepts] "));
        p = wappend(g_header_buf, p, 256, tab);
        if (ru) {
            p = wappend(g_header_buf, p, 256, L"Безопасно: ");
            p = wappend_int(g_header_buf, p, 256, safe_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Опасно: ");
            p = wappend_int(g_header_buf, p, 256, risk_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Перехваты: ");
            p = wappend_int(g_header_buf, p, 256, g_event_count);
        } else {
            p = wappend(g_header_buf, p, 256, L"Safe: ");
            p = wappend_int(g_header_buf, p, 256, safe_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Risk: ");
            p = wappend_int(g_header_buf, p, 256, risk_cnt);
            p = wappend(g_header_buf, p, 256, L"  |  Intercepts: ");
            p = wappend_int(g_header_buf, p, 256, g_event_count);
        }
    }
    g_header_store.bytes = (Word32)(p * 2);
    return g_header_buf;
}

int FHDFCE_RefreshReport(void)
{
    g_overlay_open = 1;
    g_scroll_offset = 0; g_page_index = 1;
    g_clean_status[0] = 0;
    g_clean_status_store.bytes = 0;
    refresh_disabled_mods();
    g_view_mode = count_risk_mods() > 0 ? VIEW_RISK : VIEW_SAFE;
    update_page_bounds();
    fce_diag(L"UI: Fast settings panel opened / report refreshed");
    return g_page_count;
}

int FHDFCE_GetPageIndex(void) { update_page_bounds(); return g_page_index; }
int FHDFCE_GetPageCount(void) { update_page_bounds(); return g_page_count; }

int FHDFCE_PrevPage(void)
{
    g_scroll_offset -= ITEMS_PER_PAGE;
    update_page_bounds();
    return g_page_index;
}

int FHDFCE_NextPage(void)
{
    g_scroll_offset += ITEMS_PER_PAGE;
    update_page_bounds();
    return g_page_index;
}

int FHDFCE_OnCloseOverlay(void)
{
    g_overlay_open = 0;
    return 1;
}

int fce_is_overlay_open(void)
{
    return g_overlay_open;
}

void fce_set_overlay_open(int open_flag)
{
    g_overlay_open = open_flag ? 1 : 0;
}

static struct { Word32 bytes; Wide text[48]; } g_wheel_page_store;
#define g_wheel_page_buf (g_wheel_page_store.text)

const Wide *fce_get_page_label(void)
{
    update_page_bounds();
    int p = 0;
    p = wappend(g_wheel_page_buf, p, 48, is_russian() ? L"Стр. " : L"Page ");
    p = wappend_int(g_wheel_page_buf, p, 48, g_page_index);
    p = wappend(g_wheel_page_buf, p, 48, L"/");
    p = wappend_int(g_wheel_page_buf, p, 48, g_page_count);
    g_wheel_page_store.bytes = (Word32)(p * 2);
    return g_wheel_page_buf;
}

const Wide *FHDFCE_GetPageText(void)
{
    int ru = is_russian();
    update_page_bounds();
    int p = 0;
    int cap = 4096;

    if (g_view_mode == VIEW_PROF) {
        if (g_prof_count == 0) {
            wcopy(g_page_buf, cap,
                ru ? L"Данных профилировщика пока нет.\r\nЗагрузите сейв и сделайте хотя бы 1 игровой ход, чтобы увидеть время работы скриптов."
                   : L"No profiler data yet.\r\nLoad a save and advance at least 1 turn to see script timings.");
            g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
            return g_page_buf;
        }
        int order[MAX_PROF_SCRIPTS];
        prof_lock_acq();
        int n = g_prof_count;
        for (int i = 0; i < n; ++i) order[i] = i;
        /* Simple insertion sort by last_us desc, then max_us desc */
        for (int i = 1; i < n; ++i) {
            int key = order[i];
            Word32 kl = g_prof[key].last_us ? g_prof[key].last_us : g_prof[key].cur_us;
            Word32 km = g_prof[key].max_us;
            int j = i - 1;
            while (j >= 0) {
                int oj = order[j];
                Word32 ol = g_prof[oj].last_us ? g_prof[oj].last_us : g_prof[oj].cur_us;
                Word32 om = g_prof[oj].max_us;
                if (ol > kl || (ol == kl && om >= km)) break;
                order[j + 1] = oj;
                --j;
            }
            order[j + 1] = key;
        }
        int start = g_scroll_offset;
        int end = start + ITEMS_PER_PAGE;
        if (end > n) end = n;
        for (int k = start; k < end; ++k) {
            if (k > start) p = wappend(g_page_buf, p, cap, L"\r\n");
            const ProfEntry *pe = &g_prof[order[k]];
            Word32 val = pe->last_us ? pe->last_us : pe->cur_us;
            Word32 ms = val / 1000u;
            Word32 dec = (val % 1000u) / 100u;
            Word32 mms = pe->max_us / 1000u;
            Word32 mdec = (pe->max_us % 1000u) / 100u;
            const Wide *col = (ms >= 50u) ? L"<color=255,95,95>" : ((ms >= 10u) ? L"<color=255,215,90>" : L"<color=110,245,175>");
            p = wappend(g_page_buf, p, cap, col);
            p = wappend(g_page_buf, p, cap, L"[");
            p = wappend_int(g_page_buf, p, cap, (int)ms);
            p = wappend(g_page_buf, p, cap, L".");
            p = wappend_int(g_page_buf, p, cap, (int)dec);
            p = wappend(g_page_buf, p, cap, ru ? L" мс]</color> " : L" ms]</color> ");
            p = wappend(g_page_buf, p, cap, pe->name);
            p = wappend(g_page_buf, p, cap, ru ? L"  <color=145,180,210>(макс: " : L"  <color=145,180,210>(max: ");
            p = wappend_int(g_page_buf, p, cap, (int)mms);
            p = wappend(g_page_buf, p, cap, L".");
            p = wappend_int(g_page_buf, p, cap, (int)mdec);
            p = wappend(g_page_buf, p, cap, ru ? L" мс)</color>" : L" ms)</color>");
        }
        prof_lock_rel();
        g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
        return g_page_buf;
    }

    if (g_view_mode == VIEW_LOG) {
        int cl_total = count_cleanup_events();
        if (cl_total == 0) {
            if (g_scan_star_tails > 0 || g_scan_ship_tails > 0) {
                p = wappend(g_page_buf, p, cap,
                    ru ? L"<color=255,215,90>Найдены осиротевшие скриптовые хвосты удалённых модов:</color>\r\n"
                       : L"<color=255,215,90>Orphaned script tails from removed mods detected:</color>\r\n");
                p = wappend(g_page_buf, p, cap, ru ? L"  • Зависшая защита на звёздах: " : L"  - Stale star protection flags: ");
                p = wappend_int(g_page_buf, p, cap, (int)g_scan_star_tails);
                p = wappend(g_page_buf, p, cap, ru ? L"\r\n  • Битые привязки NPC-кораблей: " : L"\r\n  - Orphaned NPC ship bindings: ");
                p = wappend_int(g_page_buf, p, cap, (int)g_scan_ship_tails);
                p = wappend(g_page_buf, p, cap,
                    ru ? L"\r\nНажмите «Очистить», чтобы безопасно снять эти хвосты."
                       : L"\r\nClick Clean to safely remove these tails.");
            } else {
                p = wappend(g_page_buf, p, cap,
                    ru ? L"Битых остатков модов и осиротевших скриптовых хвостов не обнаружено."
                       : L"No broken mod remnants or orphaned script tails found.");
            }
            if (g_clean_status[0]) {
                p = wappend(g_page_buf, p, cap, L"\r\n\r\n<color=120,255,160>");
                p = wappend(g_page_buf, p, cap, g_clean_status);
                p = wappend(g_page_buf, p, cap, L"</color>");
            }
            p = wappend(g_page_buf, p, cap,
                ru ? L"\r\n\r\n<color=150,185,215>Подробный технический журнал сохраняется в FHD_FastCore_Error.log.</color>"
                   : L"\r\n\r\n<color=150,185,215>Full technical log is saved to FHD_FastCore_Error.log.</color>");
            g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
            return g_page_buf;
        }
        int start = g_scroll_offset;
        int end = start + ITEMS_PER_PAGE;
        int seen = 0, out_n = 0;
        lock_acquire();
        for (int i = 0; i < g_event_count; ++i) {
            if (g_events[i].category != CAT_CLEANUP) continue;
            if (seen >= start && seen < end) {
                if (out_n > 0) p = wappend(g_page_buf, p, cap, L"\r\n");
                p = wappend(g_page_buf, p, cap, ru ? L"<color=90,255,130>[Остаток]</color> " : L"<color=90,255,130>[Remnant]</color> ");
                p = wappend(g_page_buf, p, cap, g_events[i].key);
                if (g_events[i].count > 1) {
                    p = wappend(g_page_buf, p, cap, L" (x");
                    p = wappend_int(g_page_buf, p, cap, (int)g_events[i].count);
                    p = wappend(g_page_buf, p, cap, L")");
                }
                out_n++;
            }
            seen++;
        }
        lock_release();
        g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
        return g_page_buf;
    }

    if (g_view_mode == VIEW_SAFE) {
        int total = count_safe_mods();
        if (total == 0) {
            wcopy(g_page_buf, cap,
                ru ? L"Безопасно отключённых модов не зафиксировано."
                   : L"No safely disabled mods recorded.");
            g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
            return g_page_buf;
        }
        int start = g_scroll_offset;
        int end = start + ITEMS_PER_PAGE;
        int seen = 0, out_n = 0;
        for (int i = 0; i < g_disabled_count; ++i) {
            if (g_disabled[i].risk != RISK_SAFE) continue;
            if (seen >= start && seen < end) {
                if (out_n > 0) p = wappend(g_page_buf, p, cap, L"\r\n");
                p = wappend(g_page_buf, p, cap, ru ? L"<color=90,255,130>[БЕЗОПАСЕН]</color> " : L"<color=90,255,130>[SAFE]</color> ");
                p = wappend(g_page_buf, p, cap, g_disabled[i].path);
                out_n++;
            }
            seen++;
        }
        g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
        return g_page_buf;
    }

    if (g_view_mode == VIEW_RISK) {
        int total = count_risk_mods();
        if (total == 0) {
            wcopy(g_page_buf, cap,
                ru ? L"Опасно отключённых модов (с DLL или удалённых с диска) не обнаружено."
                   : L"No risky disabled mods (with DLL or removed from disk) detected.");
            g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
            return g_page_buf;
        }
        int start = g_scroll_offset;
        int end = start + ITEMS_PER_PAGE;
        int seen = 0, out_n = 0;
        for (int i = 0; i < g_disabled_count; ++i) {
            if (g_disabled[i].risk == RISK_SAFE) continue;
            if (seen >= start && seen < end) {
                if (out_n > 0) p = wappend(g_page_buf, p, cap, L"\r\n");
                if (g_disabled[i].risk == RISK_HIGH_SCR) {
                    p = wappend(g_page_buf, p, cap, ru ? L"<color=255,95,95>[РИСК: SCR]</color> " : L"<color=255,95,95>[RISK: SCR]</color> ");
                } else if (g_disabled[i].risk == RISK_HIGH_DATA) {
                    p = wappend(g_page_buf, p, cap, ru ? L"<color=255,155,70>[РИСК: DATA]</color> " : L"<color=255,155,70>[RISK: DATA]</color> ");
                } else if (g_disabled[i].risk == RISK_HIGH_DLL) {
                    p = wappend(g_page_buf, p, cap, ru ? L"<color=255,95,95>[РИСК: DLL]</color> " : L"<color=255,95,95>[RISK: DLL]</color> ");
                } else {
                    p = wappend(g_page_buf, p, cap, ru ? L"<color=255,200,80>[УДАЛЁН]</color> " : L"<color=255,200,80>[REMOVED]</color> ");
                }
                p = wappend(g_page_buf, p, cap, g_disabled[i].path);
                out_n++;
            }
            seen++;
        }
        g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
        return g_page_buf;
    }

    /* VIEW_FIXES */
    if (g_event_count == 0) {
        wcopy(g_page_buf, cap,
            ru ? L"Перехваченных ошибок скриптов и пропавших ресурсов не зафиксировано."
               : L"No intercepted script errors or missing resources recorded.");
        g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
        return g_page_buf;
    }
    int start = g_scroll_offset;
    int end = start + ITEMS_PER_PAGE;
    if (end > g_event_count) end = g_event_count;
    lock_acquire();
    for (int idx = start; idx < end; ++idx) {
        if (idx > start) p = wappend(g_page_buf, p, cap, L"\r\n");
        const ReportEvent *ev = &g_events[idx];
        p = wappend(g_page_buf, p, cap, L"<color=0,200,255>[");
        p = wappend(g_page_buf, p, cap, cat_label(ev->category, ru));
        p = wappend(g_page_buf, p, cap, L"]</color> ");
        if (ev->mod_name[0]) {
            p = wappend(g_page_buf, p, cap, L"<color=255,215,0>");
            p = wappend(g_page_buf, p, cap, ev->mod_name);
            p = wappend(g_page_buf, p, cap, L"</color> — ");
        }
        p = wappend(g_page_buf, p, cap, ev->key);
        if (ev->count > 1) {
            p = wappend(g_page_buf, p, cap, L" (x");
            p = wappend_int(g_page_buf, p, cap, (int)ev->count);
            p = wappend(g_page_buf, p, cap, L")");
        }
    }
    lock_release();
    g_page_store.bytes = (Word32)(wlen(g_page_buf) * 2);
    return g_page_buf;
}

/* ================= Settings Getters & Toggles ================= */

int FHDFCE_GetPresimDays(void) { return g_fce_opts.presim_days; }
int FHDFCE_DecPresimDays(void)
{
    if (g_fce_opts.presim_days > 60) {
        g_fce_opts.presim_days -= 20;
        if (g_fce_opts.presim_days < 60) g_fce_opts.presim_days = 60;
        g_fce_restart_needed = 1;
        save_ini_file();
    }
    return g_fce_opts.presim_days;
}
int FHDFCE_IncPresimDays(void)
{
    if (g_fce_opts.presim_days < 300) {
        g_fce_opts.presim_days += 20;
        if (g_fce_opts.presim_days > 300) g_fce_opts.presim_days = 300;
        g_fce_restart_needed = 1;
        save_ini_file();
    }
    return g_fce_opts.presim_days;
}

int FHDFCE_GetFastSector(void) { return g_fce_opts.fast_sector; }
int FHDFCE_ToggleFastSector(void) { g_fce_opts.fast_sector = !g_fce_opts.fast_sector; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.fast_sector; }

int FHDFCE_GetFastFaction(void) { return g_fce_opts.fast_faction; }
int FHDFCE_ToggleFastFaction(void) { g_fce_opts.fast_faction = !g_fce_opts.fast_faction; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.fast_faction; }

int FHDFCE_GetFastRating(void) { return g_fce_opts.fast_rating; }
int FHDFCE_ToggleFastRating(void) { g_fce_opts.fast_rating = !g_fce_opts.fast_rating; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.fast_rating; }

int FHDFCE_GetGuardAvg(void) { return g_fce_opts.guard_avg; }
int FHDFCE_ToggleGuardAvg(void) { g_fce_opts.guard_avg = !g_fce_opts.guard_avg; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.guard_avg; }

int FHDFCE_GetFastRatio(void) { return g_fce_opts.fast_ratio; }
int FHDFCE_ToggleFastRatio(void) { g_fce_opts.fast_ratio = !g_fce_opts.fast_ratio; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.fast_ratio; }

int FHDFCE_GetGuardIcons(void) { return g_fce_opts.guard_icons; }
int FHDFCE_ToggleGuardIcons(void) { g_fce_opts.guard_icons = !g_fce_opts.guard_icons; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.guard_icons; }

int FHDFCE_GetGuardPilots(void) { return g_fce_opts.guard_pilots; }
int FHDFCE_ToggleGuardPilots(void) { g_fce_opts.guard_pilots = !g_fce_opts.guard_pilots; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.guard_pilots; }

int FHDFCE_GetGuardRecovery(void) { return g_fce_opts.guard_recovery; }
int FHDFCE_ToggleGuardRecovery(void) { g_fce_opts.guard_recovery = !g_fce_opts.guard_recovery; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.guard_recovery; }

int FHDFCE_GetOrphanMode(void) { return g_fce_opts.orphan_cleanup; }
int FHDFCE_CycleOrphanMode(void)
{
    g_fce_opts.orphan_cleanup = (g_fce_opts.orphan_cleanup + 1) % 3;
    set_orphan_cleanup(g_fce_opts.orphan_cleanup, fce_capture_log);
    save_ini_file();
    return g_fce_opts.orphan_cleanup;
}

int FHDFCE_GetPopupEnabled(void) { return g_fce_opts.show_load_popup; }
int FHDFCE_TogglePopupEnabled(void)
{
    g_fce_opts.show_load_popup = !g_fce_opts.show_load_popup;
    save_ini_file();
    return g_fce_opts.show_load_popup;
}


int FHDFCE_GetRestartNeeded(void) { return g_fce_restart_needed; }

static volatile int g_mm_pos_moved = 0;
int FHDFCE_GetMainMenuMoved(void) { return g_mm_pos_moved; }
int FHDFCE_MarkMainMenuMoved(void) { g_mm_pos_moved = 1; fce_modlog_line(L"UI", L"MainForm aligned FAST button & overlay for current resolution"); return 1; }

/* ================= Unified UI Controls (TEST16) ================= */

int FHDFCE_GetSpeedup(void)
{
    return (g_fce_opts.fast_sector || g_fce_opts.fast_faction || g_fce_opts.fast_rating ||
            g_fce_opts.guard_avg || g_fce_opts.fast_ratio) ? 1 : 0;
}

int FHDFCE_ToggleSpeedup(void)
{
    int nv = FHDFCE_GetSpeedup() ? 0 : 1;
    g_fce_opts.fast_sector = nv;
    g_fce_opts.fast_faction = nv;
    g_fce_opts.fast_rating = nv;
    g_fce_opts.guard_avg = nv;
    g_fce_opts.fast_ratio = nv;
    g_fce_restart_needed = 1;
    save_ini_file();
    fce_modlog_line(L"UI", nv ? L"Game Speedup -> ON" : L"Game Speedup -> OFF");
    return nv;
}

int FHDFCE_GetErrorGuard(void)
{
    return (g_fce_opts.guard_icons || g_fce_opts.guard_pilots || g_fce_opts.guard_recovery) ? 1 : 0;
}

int FHDFCE_ToggleErrorGuard(void)
{
    int nv = FHDFCE_GetErrorGuard() ? 0 : 1;
    g_fce_opts.guard_icons = nv;
    g_fce_opts.guard_pilots = nv;
    g_fce_opts.guard_recovery = nv;
    g_fce_restart_needed = 1;
    save_ini_file();
    fce_modlog_line(L"UI", nv ? L"Error Interception -> ON" : L"Error Interception -> OFF");
    return nv;
}

int FHDFCE_ShowSafeView(void)
{
    g_view_mode = VIEW_SAFE;
    g_scroll_offset = 0; g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_ShowRiskView(void)
{
    g_view_mode = VIEW_RISK;
    g_scroll_offset = 0; g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_ShowFixesView(void)
{
    g_view_mode = VIEW_FIXES;
    g_scroll_offset = 0; g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}


static Wide g_clip_buf[4096];

static int fce_copy_to_clipboard(const Wide *text)
{
    if (!text || !text[0]) return 0;
    void *u32 = fce_LoadLibraryA("user32.dll");
    if (!u32) return 0;
    typedef int (WINAPI *OpenClipFn)(void *);
    typedef int (WINAPI *EmptyClipFn)(void);
    typedef void * (WINAPI *SetClipFn)(Word32, void *);
    typedef int (WINAPI *CloseClipFn)(void);
    OpenClipFn pOpen = (OpenClipFn)fce_GetProcAddress(u32, "OpenClipboard");
    EmptyClipFn pEmpty = (EmptyClipFn)fce_GetProcAddress(u32, "EmptyClipboard");
    SetClipFn pSet = (SetClipFn)fce_GetProcAddress(u32, "SetClipboardData");
    CloseClipFn pClose = (CloseClipFn)fce_GetProcAddress(u32, "CloseClipboard");
    if (!pOpen || !pEmpty || !pSet || !pClose) return 0;

    int len = wlen(text);
    Word32 bytes = (Word32)((len + 1) * 2);
    void *hmem = fce_GlobalAlloc(0x0002u, bytes); /* GMEM_MOVEABLE */
    if (!hmem) return 0;
    Wide *dst = (Wide *)fce_GlobalLock(hmem);
    if (!dst) { fce_GlobalFree(hmem); return 0; }
    for (int i = 0; i <= len; ++i) dst[i] = text[i];
    fce_GlobalUnlock(hmem);

    if (!pOpen(0)) { fce_GlobalFree(hmem); return 0; }
    pEmpty();
    if (!pSet(13u, hmem)) { /* CF_UNICODETEXT */
        pClose();
        fce_GlobalFree(hmem);
        return 0;
    }
    pClose();
    return 1;
}

static void fce_build_and_copy_summary(void)
{
    int ru = is_russian();
    int p = 0;
    const int cap = 4096;

    p = wappend(g_clip_buf, p, cap, L"=== FHD_FastCore_Error v0.4.0 ===\r\n");

    /* RAM / LAA */
    typedef struct {
        Word32 dwLength, dwMemoryLoad;
        unsigned long long ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile,
                           ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
    } MemEx;
    MemEx ms;
    for (unsigned int i = 0; i < sizeof(ms); ++i) ((unsigned char *)&ms)[i] = 0;
    ms.dwLength = sizeof(ms);
    if (fce_GlobalMemoryStatusEx(&ms)) {
        Word32 tot = (Word32)(ms.ullTotalVirtual >> 20);
        Word32 used = (Word32)((ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20);
        p = wappend(g_clip_buf, p, cap, L"RAM: ");
        p = wappend_int(g_clip_buf, p, cap, (int)used);
        p = wappend(g_clip_buf, p, cap, L" / ");
        p = wappend_int(g_clip_buf, p, cap, (int)tot);
        p = wappend(g_clip_buf, p, cap, tot > 2500u ? L" MB (LAA)\r\n" : L" MB (NO LAA!)\r\n");
    }

    /* Options */
    p = wappend(g_clip_buf, p, cap, ru ? L"Настройки: Дни=" : L"Options: Warmup=");
    p = wappend_int(g_clip_buf, p, cap, g_fce_opts.presim_days);
    p = wappend(g_clip_buf, p, cap, ru ? L", Ускорение=" : L", Speedup=");
    p = wappend_int(g_clip_buf, p, cap, FHDFCE_GetSpeedup());
    p = wappend(g_clip_buf, p, cap, ru ? L", Перехват=" : L", ErrorGuard=");
    p = wappend_int(g_clip_buf, p, cap, FHDFCE_GetErrorGuard());
    p = wappend(g_clip_buf, p, cap, ru ? L", Окно=" : L", Popup=");
    p = wappend_int(g_clip_buf, p, cap, g_fce_opts.show_load_popup);
    p = wappend(g_clip_buf, p, cap, ru ? L", Автоочистка=" : L", AutoClean=");
    p = wappend_int(g_clip_buf, p, cap, g_fce_opts.auto_clean);
    p = wappend(g_clip_buf, p, cap, L"\r\n");

    /* Disabled mods & intercepts & tails */
    int safe_c = count_safe_mods();
    int risk_c = count_risk_mods();
    p = wappend(g_clip_buf, p, cap, ru ? L"Отключено модов: Безопасно=" : L"Disabled mods: Safe=");
    p = wappend_int(g_clip_buf, p, cap, safe_c);
    p = wappend(g_clip_buf, p, cap, ru ? L", Опасно=" : L", Risk=");
    p = wappend_int(g_clip_buf, p, cap, risk_c);
    p = wappend(g_clip_buf, p, cap, ru ? L" | Перехватов=" : L" | Intercepts=");
    p = wappend_int(g_clip_buf, p, cap, g_event_count);
    p = wappend(g_clip_buf, p, cap, L"\r\n");

    p = wappend(g_clip_buf, p, cap, ru ? L"Скриптовые хвосты: звёзд=" : L"Orphaned script tails: stars=");
    p = wappend_int(g_clip_buf, p, cap, (int)g_scan_star_tails);
    p = wappend(g_clip_buf, p, cap, ru ? L", NPC-кораблей=" : L", NPC ships=");
    p = wappend_int(g_clip_buf, p, cap, (int)g_scan_ship_tails);
    p = wappend(g_clip_buf, p, cap, ru ? L" | Записей очистки=" : L" | Cleanup entries=");
    p = wappend_int(g_clip_buf, p, cap, count_cleanup_events());
    p = wappend(g_clip_buf, p, cap, L"\r\n");

    /* Native turn-phase timing & speedup hit rates */
    if (g_turn_wait_cnt > 0) {
        Word32 tw_us = g_turn_wait_last_us;
        Word32 eng_us = (tw_us > g_prof_total_last_us) ? (tw_us - g_prof_total_last_us) : 0u;
        Word32 avg_ms = g_turn_wait_sum_ms / g_turn_wait_cnt;
        p = wappend(g_clip_buf, p, cap, ru ? L"Фазы хода: Всего=" : L"Turn phases: Total=");
        p = wappend_int(g_clip_buf, p, cap, (int)(tw_us / 1000u));
        p = wappend(g_clip_buf, p, cap, L".");
        p = wappend_int(g_clip_buf, p, cap, (int)((tw_us % 1000u) / 100u));
        p = wappend(g_clip_buf, p, cap, ru ? L" ms (средн " : L" ms (avg ");
        p = wappend_int(g_clip_buf, p, cap, (int)avg_ms);
        p = wappend(g_clip_buf, p, cap, ru ? L" ms, макс " : L" ms, max ");
        p = wappend_int(g_clip_buf, p, cap, (int)(g_turn_wait_max_us / 1000u));
        p = wappend(g_clip_buf, p, cap, ru ? L" ms) | Скрипты=" : L" ms) | Scripts=");
        p = wappend_int(g_clip_buf, p, cap, (int)(g_prof_total_last_us / 1000u));
        p = wappend(g_clip_buf, p, cap, L".");
        p = wappend_int(g_clip_buf, p, cap, (int)((g_prof_total_last_us % 1000u) / 100u));
        p = wappend(g_clip_buf, p, cap, ru ? L" ms | Движок/сейв=" : L" ms | Engine/save=");
        p = wappend_int(g_clip_buf, p, cap, (int)(eng_us / 1000u));
        p = wappend(g_clip_buf, p, cap, L".");
        p = wappend_int(g_clip_buf, p, cap, (int)((eng_us % 1000u) / 100u));
        p = wappend(g_clip_buf, p, cap, L" ms\r\n");
    }
    {
        Word32 ot = g_fce_orbit_hits + g_fce_orbit_misses;
        Word32 op = ot ? ((g_fce_orbit_hits * 100u) / ot) : 0u;
        Word32 rt = g_fce_repel_calls;
        Word32 rp = rt ? ((g_fce_repel_skipped * 100u) / rt) : 0u;
        p = wappend(g_clip_buf, p, cap, L"Speedups: PlanetPosCache=");
        p = wappend_int(g_clip_buf, p, cap, (int)op);
        p = wappend(g_clip_buf, p, cap, L"% (");
        p = wappend_int(g_clip_buf, p, cap, (int)g_fce_orbit_hits);
        p = wappend(g_clip_buf, p, cap, L"/");
        p = wappend_int(g_clip_buf, p, cap, (int)ot);
        p = wappend(g_clip_buf, p, cap, L"), RepelSkip=");
        p = wappend_int(g_clip_buf, p, cap, (int)rp);
        p = wappend(g_clip_buf, p, cap, L"% (");
        p = wappend_int(g_clip_buf, p, cap, (int)g_fce_repel_skipped);
        p = wappend(g_clip_buf, p, cap, L"/");
        p = wappend_int(g_clip_buf, p, cap, (int)rt);
        p = wappend(g_clip_buf, p, cap, L")\r\n");
    }

    /* Top 5 slowest scripts */
    if (g_prof_count > 0) {
        p = wappend(g_clip_buf, p, cap, ru ? L"Топ скриптов хода (Тормоза):\r\n" : L"Top turn scripts (Profiler):\r\n");
        int order[MAX_PROF_SCRIPTS];
        prof_lock_acq();
        int n = g_prof_count;
        for (int i = 0; i < n; ++i) order[i] = i;
        for (int i = 1; i < n; ++i) {
            int key = order[i];
            Word32 kl = g_prof[key].last_us ? g_prof[key].last_us : g_prof[key].cur_us;
            int j = i - 1;
            while (j >= 0) {
                int oj = order[j];
                Word32 ol = g_prof[oj].last_us ? g_prof[oj].last_us : g_prof[oj].cur_us;
                if (ol >= kl) break;
                order[j + 1] = oj; --j;
            }
            order[j + 1] = key;
        }
        int top = n < 5 ? n : 5;
        for (int k = 0; k < top; ++k) {
            const ProfEntry *pe = &g_prof[order[k]];
            Word32 val = pe->last_us ? pe->last_us : pe->cur_us;
            p = wappend(g_clip_buf, p, cap, L"  - ");
            p = wappend(g_clip_buf, p, cap, pe->name);
            p = wappend(g_clip_buf, p, cap, L": ");
            p = wappend_int(g_clip_buf, p, cap, (int)(val / 1000u));
            p = wappend(g_clip_buf, p, cap, L".");
            p = wappend_int(g_clip_buf, p, cap, (int)((val % 1000u) / 100u));
            p = wappend(g_clip_buf, p, cap, L" ms (max ");
            p = wappend_int(g_clip_buf, p, cap, (int)(pe->max_us / 1000u));
            p = wappend(g_clip_buf, p, cap, L".");
            p = wappend_int(g_clip_buf, p, cap, (int)((pe->max_us % 1000u) / 100u));
            p = wappend(g_clip_buf, p, cap, L" ms)\r\n");
        }
        prof_lock_rel();
    }

    int copied = fce_copy_to_clipboard(g_clip_buf);
    int sp = 0;
    if (copied) {
        sp = wappend(g_clean_status, sp, 256,
            ru ? L"Диагностическая сводка скопирована в буфер обмена."
               : L"Diagnostic summary copied to clipboard.");
        fce_modlog_line(L"UI", L"Diagnostic summary copied to clipboard (CF_UNICODETEXT)");
    } else {
        sp = wappend(g_clean_status, sp, 256,
            ru ? L"Отчёт об остатках обновлён (буфер обмена недоступен)."
               : L"Remnants report updated (clipboard unavailable).");
    }
    g_clean_status_store.bytes = (Word32)(sp * 2);
}

int FHDFCE_ShowLogView(void)
{
    g_view_mode = VIEW_LOG;
    g_scroll_offset = 0; g_page_index = 1;
    orphan_scan_script_tails(&g_scan_star_tails, &g_scan_ship_tails, 0);
    fce_build_and_copy_summary();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_GetViewMode(void)
{
    return g_view_mode;
}

int FHDFCE_RunCleanNow(void)
{
    int ru = is_russian();
    g_fce_opts.orphan_cleanup = 2;
    set_orphan_cleanup(2, fce_capture_log);
    save_ini_file();

    unsigned int m_del = 0, a_del = 0, d_del = 0, n_del = 0;
    unsigned int st_del = 0, sh_del = 0;
    int ran = orphan_cleanup_extended_now(&m_del, &a_del, &d_del, &n_del, 0);
    if (ran) {
        orphan_scan_script_tails(&st_del, &sh_del, 1);
        g_scan_star_tails = 0;
        g_scan_ship_tails = 0;
    }
    int p = 0;
    if (ran) {
        if (ru) {
            p = wappend(g_clean_status, p, 256, L"Очищено: ракет ");
            p = wappend_int(g_clean_status, p, 256, (int)m_del);
            p = wappend(g_clean_status, p, 256, L", наград ");
            p = wappend_int(g_clean_status, p, 256, (int)a_del);
            p = wappend(g_clean_status, p, 256, L", мусора ");
            p = wappend_int(g_clean_status, p, 256, (int)d_del);
            p = wappend(g_clean_status, p, 256, L", новостей ");
            p = wappend_int(g_clean_status, p, 256, (int)n_del);
            p = wappend(g_clean_status, p, 256, L", хвостов ");
            p = wappend_int(g_clean_status, p, 256, (int)(st_del + sh_del));
            p = wappend(g_clean_status, p, 256, L".");
        } else {
            p = wappend(g_clean_status, p, 256, L"Cleaned: ");
            p = wappend_int(g_clean_status, p, 256, (int)m_del);
            p = wappend(g_clean_status, p, 256, L" missiles, ");
            p = wappend_int(g_clean_status, p, 256, (int)a_del);
            p = wappend(g_clean_status, p, 256, L" awards, ");
            p = wappend_int(g_clean_status, p, 256, (int)d_del);
            p = wappend(g_clean_status, p, 256, L" debris, ");
            p = wappend_int(g_clean_status, p, 256, (int)n_del);
            p = wappend(g_clean_status, p, 256, L" news, ");
            p = wappend_int(g_clean_status, p, 256, (int)(st_del + sh_del));
            p = wappend(g_clean_status, p, 256, L" tails.");
        }
        fce_modlog_line(L"CLEANUP", g_clean_status);
    } else {
        wcopy(g_clean_status, 256,
            ru ? L"Сейв не загружен — автоочистка при загрузке включена."
               : L"No save loaded — auto-clean on next save load enabled.");
        p = wlen(g_clean_status);
        fce_modlog_line(L"CLEANUP", g_clean_status);
    }
    g_clean_status_store.bytes = (Word32)(p * 2);
    update_page_bounds();
    return ran ? (int)(m_del + a_del + d_del + n_del) : -1;
}

int FHDFCE_ShowProfView(void)
{
    g_view_mode = VIEW_PROF;
    g_scroll_offset = 0; g_page_index = 1;
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_GetAutoClean(void)
{
    return g_fce_opts.auto_clean ? 1 : 0;
}

int FHDFCE_ToggleAutoClean(void)
{
    g_fce_opts.auto_clean = g_fce_opts.auto_clean ? 0 : 1;
    save_ini_file();
    fce_modlog_line(L"UI", g_fce_opts.auto_clean ? L"Auto-clean -> ON" : L"Auto-clean -> OFF");
    return g_fce_opts.auto_clean;
}

const Wide *FHDFCE_GetRamText(void)
{
    typedef struct {
        Word32 dwLength;
        Word32 dwMemoryLoad;
        unsigned long long ullTotalPhys;
        unsigned long long ullAvailPhys;
        unsigned long long ullTotalPageFile;
        unsigned long long ullAvailPageFile;
        unsigned long long ullTotalVirtual;
        unsigned long long ullAvailVirtual;
        unsigned long long ullAvailExtendedVirtual;
    } MemStatusEx;
    MemStatusEx ms;
    for (unsigned int i = 0; i < sizeof(ms); ++i) ((unsigned char *)&ms)[i] = 0;
    ms.dwLength = sizeof(ms);
    int ru = is_russian();
    int p = 0;
    if (fce_GlobalMemoryStatusEx(&ms)) {
        Word32 tot_mb = (Word32)(ms.ullTotalVirtual >> 20);
        Word32 used_mb = (Word32)((ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20);
        int has_laa = (tot_mb > 2500u);
        int warn = (!has_laa) || (tot_mb > 0 && used_mb * 100u >= tot_mb * 75u);
        p = wappend(g_ram_buf, p, 256, warn ? L"<color=255,105,105>RAM: " : L"<color=120,235,190>RAM: ");
        p = wappend_int(g_ram_buf, p, 256, (int)used_mb);
        p = wappend(g_ram_buf, p, 256, L" / ");
        p = wappend_int(g_ram_buf, p, 256, (int)tot_mb);
        p = wappend(g_ram_buf, p, 256, ru ? L" МБ " : L" MB ");
        p = wappend(g_ram_buf, p, 256, has_laa ? L"(LAA)</color>" : (ru ? L"(НЕТ LAA!)</color>" : L"(NO LAA!)</color>"));
    } else {
        wcopy(g_ram_buf, 256, L"");
    }
    g_ram_store.bytes = (Word32)(p * 2);
    return g_ram_buf;
}

const Wide *FHDFCE_GetCleanStatus(void)
{
    return g_clean_status;
}

