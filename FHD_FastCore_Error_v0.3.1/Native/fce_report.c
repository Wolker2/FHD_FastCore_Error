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
    RISK_REMOVED_DISK = 3
};

enum {
    MAX_EVENTS = 128,
    MAX_MODS = 192,
    MAX_DISABLED = 64,
    ITEMS_PER_PAGE = 17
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

static int g_popup_pending = 0;
static int g_popup_test_mode = 0;
static int g_page_index = 1;
static int g_page_count = 1;
enum { VIEW_SAFE = 0, VIEW_RISK = 1, VIEW_FIXES = 2, VIEW_LOG = 3 };
static int g_view_mode = VIEW_SAFE;
enum { MAX_LOG_LINES = 256, MAX_LOG_COLS = 96 };
static Wide g_log_lines[MAX_LOG_LINES][MAX_LOG_COLS];
static int g_log_line_count = 0;

typedef struct { Word32 bytes; Wide text[4096]; } FceWideBuf2048;
typedef struct { Word32 bytes; Wide text[256]; } FceWideBuf256;
static FceWideBuf2048 g_popup_store;
static FceWideBuf256 g_header_store;
static FceWideBuf2048 g_page_store;
static FceWideBuf256 g_clean_status_store;
#define g_clean_status (g_clean_status_store.text)
#define g_popup_buf (g_popup_store.text)
#define g_header_buf (g_header_store.text)
#define g_page_buf (g_page_store.text)
static unsigned char g_io_buf[32768];

static void lock_acquire(void)
{
    while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE)) {}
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

static int dir_has_dll(const Wide *dir_path)
{
    Wide pattern[260];
    int p = 0;
    p = wappend(pattern, p, 260, dir_path);
    p = wappend(pattern, p, 260, L"\\*.dll");
    WIN32_FIND_DATAW fd;
    HANDLE h = fce_FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        fce_FindClose(h);
        return 1;
    }
    return 0;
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
    static Wide out_w[16384];
    int p = 0;
    out_w[p++] = 0xFEFF; /* UTF-16LE BOM */
    p = wappend(out_w, p, 16384, L"CurrentMod=");
    for (int i = 0; i < count; ++i) {
        if (i > 0) p = wappend(out_w, p, 16384, L", ");
        p = wappend(out_w, p, 16384, list[i]);
    }
    p = wappend(out_w, p, 16384, L"\r\n");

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

    /* Check Native\*.dll and root *.dll */
    if (dir_has_dll(mod_dir))
        return RISK_HIGH_DLL;

    Wide native_dir[260];
    int np = 0;
    np = wappend(native_dir, np, 260, mod_dir);
    np = wappend(native_dir, np, 260, L"\\Native");
    if (dir_exists(native_dir) && dir_has_dll(native_dir))
        return RISK_HIGH_DLL;

    return RISK_SAFE;
}

static void refresh_disabled_mods(void)
{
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
        "FastTurnClicks="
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
        g_fce_opts.fast_turn_clicks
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
    while (__sync_lock_test_and_set(&g_modlog_lock, 1)) {}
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
            "\xEF\xBB\xBF=== FHD_FastCore_Error v0.3.1 session log (overwritten every launch) ===\r\n";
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

static void load_log_lines(void)
{
    g_log_line_count = 0;
    if (!g_modlog_path[0]) return;
    HANDLE h = fce_CreateFileW(g_modlog_path, GENERIC_READ, FILE_SHARE_READ | 0x00000002u, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    Word32 read_bytes = 0;
    int ok = fce_ReadFile(h, g_io_buf, sizeof(g_io_buf) - 1, &read_bytes, 0);
    fce_CloseHandle(h);
    if (!ok || read_bytes == 0) return;

    Word32 i = 0;
    if (read_bytes >= 3 && g_io_buf[0] == 0xEF && g_io_buf[1] == 0xBB && g_io_buf[2] == 0xBF)
        i = 3;

    int col = 0;
    int started = 0;
    while (i < read_bytes && g_log_line_count < MAX_LOG_LINES) {
        unsigned char b = g_io_buf[i++];
        if (b == 0x0Du) continue;
        if (b == 0x0Au) {
            if (started) {
                g_log_lines[g_log_line_count][col] = 0;
                g_log_line_count++;
                col = 0;
                started = 0;
            }
            continue;
        }
        started = 1;
        Wide wc = (Wide)b;
        if ((b & 0xE0u) == 0xC0u && i < read_bytes) {
            unsigned char b2 = g_io_buf[i++];
            wc = (Wide)(((Word32)(b & 0x1Fu) << 6) | (Word32)(b2 & 0x3Fu));
        } else if ((b & 0xF0u) == 0xE0u && i + 1 < read_bytes) {
            unsigned char b2 = g_io_buf[i++];
            unsigned char b3 = g_io_buf[i++];
            wc = (Wide)(((Word32)(b & 0x0Fu) << 12) | ((Word32)(b2 & 0x3Fu) << 6) | (Word32)(b3 & 0x3Fu));
        }
        if (col < MAX_LOG_COLS - 1) {
            g_log_lines[g_log_line_count][col++] = wc;
        }
    }
    if (started && g_log_line_count < MAX_LOG_LINES) {
        g_log_lines[g_log_line_count][col] = 0;
        g_log_line_count++;
    }
}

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
    else rows = count_cleanup_events();
    return rows > 0 ? rows : 1;
}

static void update_page_bounds(void)
{
    int rows = total_report_rows();
    g_page_count = (rows + ITEMS_PER_PAGE - 1) / ITEMS_PER_PAGE;
    if (g_page_count < 1) g_page_count = 1;
    if (g_page_index < 1) g_page_index = 1;
    if (g_page_index > g_page_count) g_page_index = g_page_count;
}

/* ================= ScriptLibs 0-arg Exports ================= */

int FHDFCE_OnStartSession(void)
{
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
        if (g_disabled[i].risk == RISK_HIGH_DLL || g_disabled[i].risk == RISK_REMOVED_DISK)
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
        else if (g_disabled[i].risk == RISK_HIGH_DLL) risk_cnt++;
        else rem_cnt++;
    }

    p = wappend(g_popup_buf, p, 2048,
        L"<color=0,65,145>FHD FastCore Error v0.3.1</color>\r\n\r\n");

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
                    if (g_disabled[i].risk == RISK_HIGH_DLL) {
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
            p = wappend(g_header_buf, p, 256, L"[Остатки модов] Найдено/удалено записей: ");
            p = wappend_int(g_header_buf, p, 256, cl_cnt);
        } else {
            p = wappend(g_header_buf, p, 256, L"[Mod Remnants] Found/cleaned entries: ");
            p = wappend_int(g_header_buf, p, 256, cl_cnt);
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
    g_page_index = 1;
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
    update_page_bounds();
    if (g_page_index > 1) g_page_index--;
    return g_page_index;
}

int FHDFCE_NextPage(void)
{
    update_page_bounds();
    if (g_page_index < g_page_count) g_page_index++;
    return g_page_index;
}

const Wide *FHDFCE_GetPageText(void)
{
    int ru = is_russian();
    update_page_bounds();
    int p = 0;
    int cap = 4096;

    if (g_view_mode == VIEW_LOG) {
        int cl_total = count_cleanup_events();
        if (cl_total == 0) {
            p = wappend(g_page_buf, p, cap,
                ru ? L"Битых остатков модов (осиротевших ракет, наград, выстрелов и иконок) не обнаружено."
                   : L"No broken mod remnants (orphaned missiles, awards, shots or UI overrides) found.");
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
        int start = (g_page_index - 1) * ITEMS_PER_PAGE;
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
        int start = (g_page_index - 1) * ITEMS_PER_PAGE;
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
        int start = (g_page_index - 1) * ITEMS_PER_PAGE;
        int end = start + ITEMS_PER_PAGE;
        int seen = 0, out_n = 0;
        for (int i = 0; i < g_disabled_count; ++i) {
            if (g_disabled[i].risk == RISK_SAFE) continue;
            if (seen >= start && seen < end) {
                if (out_n > 0) p = wappend(g_page_buf, p, cap, L"\r\n");
                if (g_disabled[i].risk == RISK_HIGH_DLL) {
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
    int start = (g_page_index - 1) * ITEMS_PER_PAGE;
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

int FHDFCE_GetFastTurnClicks(void) { return g_fce_opts.fast_turn_clicks; }
int FHDFCE_ToggleFastTurnClicks(void) { g_fce_opts.fast_turn_clicks = !g_fce_opts.fast_turn_clicks; g_fce_restart_needed = 1; save_ini_file(); return g_fce_opts.fast_turn_clicks; }

int FHDFCE_GetRestartNeeded(void) { return g_fce_restart_needed; }

static volatile int g_mm_pos_moved = 0;
int FHDFCE_GetMainMenuMoved(void) { return g_mm_pos_moved; }
int FHDFCE_MarkMainMenuMoved(void) { g_mm_pos_moved = 1; fce_modlog_line(L"UI", L"MainForm aligned FAST button & overlay for current resolution"); return 1; }

/* ================= Unified UI Controls (TEST16) ================= */

int FHDFCE_GetSpeedup(void)
{
    return (g_fce_opts.fast_sector || g_fce_opts.fast_faction || g_fce_opts.fast_rating ||
            g_fce_opts.guard_avg || g_fce_opts.fast_ratio || g_fce_opts.fast_turn_clicks) ? 1 : 0;
}

int FHDFCE_ToggleSpeedup(void)
{
    int nv = FHDFCE_GetSpeedup() ? 0 : 1;
    g_fce_opts.fast_sector = nv;
    g_fce_opts.fast_faction = nv;
    g_fce_opts.fast_rating = nv;
    g_fce_opts.guard_avg = nv;
    g_fce_opts.fast_ratio = nv;
    g_fce_opts.fast_turn_clicks = nv;
    g_fce_restart_needed = 1;
    save_ini_file();
    fce_modlog_line(L"UI", nv ? L"Game Speedup -> ON" : L"Game Speedup -> OFF");
    return nv;
}

int FHDFCE_GetErrorGuard(void)
{
    return (g_fce_opts.guard_icons || g_fce_opts.guard_pilots ||
            g_fce_opts.guard_recovery || g_fce_opts.show_load_popup) ? 1 : 0;
}

int FHDFCE_ToggleErrorGuard(void)
{
    int nv = FHDFCE_GetErrorGuard() ? 0 : 1;
    g_fce_opts.guard_icons = nv;
    g_fce_opts.guard_pilots = nv;
    g_fce_opts.guard_recovery = nv;
    g_fce_opts.show_load_popup = nv;
    g_fce_restart_needed = 1;
    save_ini_file();
    fce_modlog_line(L"UI", nv ? L"Error Interception -> ON" : L"Error Interception -> OFF");
    return nv;
}

int FHDFCE_ShowSafeView(void)
{
    g_view_mode = VIEW_SAFE;
    g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_ShowRiskView(void)
{
    g_view_mode = VIEW_RISK;
    g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_ShowFixesView(void)
{
    g_view_mode = VIEW_FIXES;
    g_page_index = 1;
    refresh_disabled_mods();
    update_page_bounds();
    return g_view_mode;
}

int FHDFCE_ShowLogView(void)
{
    g_view_mode = VIEW_LOG;
    g_page_index = 1;
    load_log_lines();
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

    unsigned int missiles_del = 0, awards_del = 0;
    int ran = orphan_cleanup_live_now(&missiles_del, &awards_del);
    int p = 0;
    if (ran) {
        if (ru) {
            p = wappend(g_clean_status, p, 256, L"Очистка выполнена: удалено ракет ");
            p = wappend_int(g_clean_status, p, 256, (int)missiles_del);
            p = wappend(g_clean_status, p, 256, L", наград ");
            p = wappend_int(g_clean_status, p, 256, (int)awards_del);
            p = wappend(g_clean_status, p, 256, L". Автоочистка при загрузке включена.");
        } else {
            p = wappend(g_clean_status, p, 256, L"Cleanup complete: removed ");
            p = wappend_int(g_clean_status, p, 256, (int)missiles_del);
            p = wappend(g_clean_status, p, 256, L" missiles, ");
            p = wappend_int(g_clean_status, p, 256, (int)awards_del);
            p = wappend(g_clean_status, p, 256, L" awards. Auto-clean enabled.");
        }
        fce_modlog_line(L"CLEANUP", g_clean_status);
    } else {
        wcopy(g_clean_status, 256,
            ru ? L"Сейв не загружен — включена автоочистка остатков при следующей загрузке сейва."
               : L"No save loaded — auto-clean of mod remnants is now enabled for next load.");
        p = wlen(g_clean_status);
        fce_modlog_line(L"CLEANUP", g_clean_status);
    }
    g_clean_status_store.bytes = (Word32)(p * 2);
    if (g_view_mode == VIEW_LOG) {
        load_log_lines();
        update_page_bounds();
    }
    return ran ? (int)(missiles_del + awards_del) : -1;
}

const Wide *FHDFCE_GetCleanStatus(void)
{
    return g_clean_status;
}
