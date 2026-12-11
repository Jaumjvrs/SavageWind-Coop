// Data root and shipped resources (runtime/paths.h).
#include <SDL3/SDL.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "game_files.h"
#include "imageload.h"
#include "paths.h"
#include "platform.h"

static char g_root[1024], g_start[1024], g_exe_dir[1024];

#ifdef _WIN32
#define SEP "\\"
static bool is_link(const char *p) {  // symlink or junction
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}
static bool resolve(const char *p, char *out, size_t n) { return _fullpath(out, p, n) != NULL; }
#define path_eq(a, b) (_stricmp(a, b) == 0)
#else
#define SEP "/"
static bool is_link(const char *p) {
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
}
static bool resolve(const char *p, char *out, size_t n) {
    char buf[PATH_MAX];
    if (!realpath(p, buf)) return false;
    snprintf(out, n, "%s", buf);
    return true;
}
#define path_eq(a, b) (strcmp(a, b) == 0)
#endif

static bool is_dir(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static void mkdirs(const char *path) {
    char p[1024];
    snprintf(p, sizeof p, "%s", path);
    for (char *c = p + 1; *c; c++)
        if (*c == '/' || *c == '\\') { char s = *c; *c = 0; mkdir(p, 0755); *c = s; }
    mkdir(p, 0755);
}

static bool writable(const char *dir) {
    char t[1100];
    snprintf(t, sizeof t, "%s" SEP ".write_test", dir);
    FILE *f = fopen(t, "wb");
    if (!f) return false;
    fclose(f);
    remove(t);
    return true;
}

static void fail(const char *msg) {
    fprintf(stderr, "%s\n", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Savage Wind", msg, NULL);
    exit(1);
}

static bool g_dev;  // the data root is the starting folder because it has extracted/ (a source checkout)
bool rt_dev_mode(void) { return g_dev; }

// The data root as rules 1-3 of paths.h choose it, from the starting folder and the executable's folder.
static void choose_root(char *root, size_t n, bool *dev, const char *start, const char *exe_dir) {
    const char *env = getenv("SAVAGEWIND_DATA_ROOT");
    if (dev) *dev = false;
    if (env && *env) snprintf(root, n, "%s", env);
    else if (is_dir("extracted")) {  // dev / portable: as before
        snprintf(root, n, "%s", start);
        if (dev) *dev = true;
    } else {
#ifdef _WIN32
        snprintf(root, n, "%s", exe_dir);
#elif defined(__linux__)
        // (the AppImage is read-only): $XDG_DATA_HOME/savagewind, ~/.local/share/savagewind by default
        const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
        (void)exe_dir;
        if (xdg && *xdg == '/') snprintf(root, n, "%s/savagewind", xdg);
        else snprintf(root, n, "%s/.local/share/savagewind", home && *home ? home : "/tmp");
#else
        const char *home = getenv("HOME");
        (void)exe_dir;
        snprintf(root, n, "%s/Library/Application Support/" RT_BUNDLE_ID, home && *home ? home : "/tmp");
#endif
    }
}

static void exe_folder(char *out, size_t n) {
    if (!plat_exe_path(out, n)) return;
    char *s = strrchr(out, '/'), *b = strrchr(out, '\\');
    if (b > s) s = b;
    if (s) *s = 0;
}

bool rt_peek_data_root(char *out, size_t n) {
    char start[1024], exe[1024] = "";
    if (!getcwd(start, sizeof start)) return false;
    exe_folder(exe, sizeof exe);
    choose_root(out, n, NULL, start, exe);
    return out[0] != 0;
}

void rt_paths_init(void) {
    if (!getcwd(g_start, sizeof g_start)) g_start[0] = 0;
    exe_folder(g_exe_dir, sizeof g_exe_dir);
    char root[1024];
    choose_root(root, sizeof root, &g_dev, g_start, g_exe_dir);
    mkdirs(root);
    char msg[1400];
    if (!is_dir(root) || !writable(root) || chdir(root) != 0) {
#ifdef _WIN32
        snprintf(msg, sizeof msg, "Savage Wind can't write to its folder:\n%s\n\nIt keeps game files, saves and settings "
                 "next to the program. Move the \"Savage Wind\" folder somewhere you can write to (e.g. Documents or "
                 "Desktop, not Program Files) and start it again.", root);
#else
        snprintf(msg, sizeof msg, "Savage Wind can't write to its data folder:\n%s", root);
#endif
        fail(msg);
    }
    if (!getcwd(g_root, sizeof g_root)) snprintf(g_root, sizeof g_root, "%s", root);
    fprintf(stderr, "[paths] data: %s\n", g_root);
}

const char *rt_data_root(void) { return g_root; }
const char *rt_start_dir(void) { return g_start; }

#ifdef _WIN32
static bool upscalers_fallback_on(void) {
    wchar_t v[8];
    DWORD n = GetEnvironmentVariableW(L"SAVAGEWIND_COOP_UPSCALERS", v, (DWORD)(sizeof v / sizeof *v));
    return !(n == 1 && v[0] == L'0');
}

static void trim_trailing_sep(wchar_t *s) {
    size_t len = wcslen(s);
    while (len > 1 && (s[len - 1] == L'\\' || s[len - 1] == L'/')) {
        if (len == 3 && s[1] == L':') break;
        s[--len] = 0;
    }
}

static bool win_is_dir(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool win_parent_dir(const wchar_t *in, int levels, wchar_t *out, size_t cap) {
    if (wcslen(in) >= cap) return false;
    wcscpy(out, in);
    trim_trailing_sep(out);
    for (int i = 0; i < levels; i++) {
        wchar_t *s = wcsrchr(out, L'\\'), *f = wcsrchr(out, L'/');
        if (f > s) s = f;
        if (!s || s == out) return false;
        *s = 0;
    }
    return out[0] != 0;
}

static bool win_has_extracted(const wchar_t *dir) {
    wchar_t p[MAX_PATH + 32];
    int n = _snwprintf(p, sizeof p / sizeof *p, L"%ls\\extracted", dir);
    return n > 0 && (size_t)n < sizeof p / sizeof *p && win_is_dir(p);
}

static void add_dll_dir(wchar_t dirs[4][MAX_PATH], int *nd, const wchar_t *cand) {
    if (*nd >= 4 || !cand || !cand[0] || wcslen(cand) >= MAX_PATH) return;
    wchar_t clean[MAX_PATH];
    wcscpy(clean, cand);
    trim_trailing_sep(clean);
    if (!clean[0]) return;
    for (int i = 0; i < *nd; i++)
        if (!_wcsicmp(dirs[i], clean)) return;
    wcscpy(dirs[(*nd)++], clean);
}

bool rt_win_dll_dir(int index, wchar_t *out, size_t cap) {
    if (index < 0 || !out || !cap) return false;
    wchar_t dirs[4][MAX_PATH];
    int nd = 0;
    wchar_t exe[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!len || len >= MAX_PATH) return false;
    while (len && exe[len - 1] != L'\\' && exe[len - 1] != L'/') len--;
    exe[len ? len - 1 : 0] = 0;
    add_dll_dir(dirs, &nd, exe);
    if (upscalers_fallback_on()) {
        wchar_t envdir[MAX_PATH];
        DWORD elen = GetEnvironmentVariableW(L"SAVAGEWIND_DLL_DIR", envdir, MAX_PATH);
        if (elen > 0 && elen < MAX_PATH && win_is_dir(envdir)) add_dll_dir(dirs, &nd, envdir);
        wchar_t p1[MAX_PATH], p3[MAX_PATH];
        if (win_parent_dir(exe, 1, p1, MAX_PATH) && win_has_extracted(p1)) add_dll_dir(dirs, &nd, p1);
        if (win_parent_dir(exe, 3, p3, MAX_PATH) && win_has_extracted(p3)) add_dll_dir(dirs, &nd, p3);
    }
    if (index >= nd) return false;
    if (wcslen(dirs[index]) >= cap) return false;
    wcscpy(out, dirs[index]);
    return true;
}

bool rt_win_find_dll(const wchar_t *file, wchar_t *out, size_t cap, wchar_t *dir_out, size_t dir_cap) {
    if (!file || !file[0] || !out || !cap) return false;
    wchar_t dir[MAX_PATH], cand[MAX_PATH + 64];
    for (int i = 0; rt_win_dll_dir(i, dir, MAX_PATH); i++) {
        int n = _snwprintf(cand, sizeof cand / sizeof *cand, L"%ls\\%ls", dir, file);
        if (n <= 0 || (size_t)n >= sizeof cand / sizeof *cand) continue;
        DWORD a = GetFileAttributesW(cand);
        if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) {
            if ((size_t)n >= cap) return false;
            wcscpy(out, cand);
            if (dir_out && dir_cap) {
                if (wcslen(dir) >= dir_cap) return false;
                wcscpy(dir_out, dir);
            }
            return true;
        }
    }
    return false;
}
#endif

bool rt_resource(const char *name, const char *dev_rel, char *out, size_t n) {
    char c[4][1100] = {{0}};
    if (name) {
        snprintf(c[0], sizeof c[0], "%s" SEP "%s", g_exe_dir, name);
        snprintf(c[1], sizeof c[1], "%s" SEP ".." SEP "Resources" SEP "%s", g_exe_dir, name);  // .app/Contents/Resources
    }
    if (dev_rel) {
        snprintf(c[2], sizeof c[2], "%s" SEP "%s", g_start, dev_rel);
        snprintf(c[3], sizeof c[3], "%s" SEP ".." SEP "%s", g_exe_dir, dev_rel);  // build/savagewind -> repo root
    }
    for (int i = 0; i < 4; i++)
        if (c[i][0] && exists(c[i])) return (size_t)snprintf(out, n, "%s", c[i]) < n;  // (as is: a venv python must stay a link)
#ifdef _WIN32
    if (name) {
        wchar_t wdir[MAX_PATH];
        for (int i = 1; rt_win_dll_dir(i, wdir, MAX_PATH); i++) {
            char udir[1024], p[1100];
            if (WideCharToMultiByte(CP_UTF8, 0, wdir, -1, udir, (int)sizeof udir, NULL, NULL) <= 0) continue;
            snprintf(p, sizeof p, "%s\\%s", udir, name);
            if (exists(p)) return (size_t)snprintf(out, n, "%s", p) < n;
        }
    }
#elif defined(__linux__)
    if (name) {
        const char *off = getenv("SAVAGEWIND_COOP_UPSCALERS");
        if (!off || strcmp(off, "0")) {
            char dirs[3][1024] = {{0}};
            int nd = 0;
            const char *envdir = getenv("SAVAGEWIND_DLL_DIR");
            if (envdir && *envdir && is_dir(envdir)) snprintf(dirs[nd++], sizeof dirs[0], "%s", envdir);
            if (g_exe_dir[0]) {
                char p1[1024], ext[1100];
                snprintf(p1, sizeof p1, "%s", g_exe_dir);
                char *sl = strrchr(p1, '/');
                if (sl && sl != p1) {
                    *sl = 0;
                    snprintf(ext, sizeof ext, "%s/extracted", p1);
                    if (is_dir(ext)) snprintf(dirs[nd++], sizeof dirs[0], "%s", p1);
                }
            }
            const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
            if (xdg && *xdg == '/') snprintf(dirs[nd++], sizeof dirs[0], "%s/savagewind", xdg);
            else if (home && *home) snprintf(dirs[nd++], sizeof dirs[0], "%s/.local/share/savagewind", home);
            for (int i = 0; i < nd; i++) {
                char p[1100];
                snprintf(p, sizeof p, "%s/%s", dirs[i], name);
                if (exists(p)) return (size_t)snprintf(out, n, "%s", p) < n;
            }
        }
    }
#endif
    return false;
}

// ---- game files
// game_dir must be <data root>/extracted, a real folder (a dev worktree's symlinked extracted/ is refused)
static bool game_dir_ok(const char *game_dir) {
    char want[1100], got[1100];
    snprintf(want, sizeof want, "%s" SEP "extracted", g_root);
    if (!g_root[0] || is_link(game_dir) || !resolve(game_dir, got, sizeof got)) return false;
    return path_eq(want, got);
}

bool rt_remove_game_file(const char *game_dir, const char *name) {
    bool known = false;
    for (size_t i = 0; i < sizeof GAME_FILES / sizeof *GAME_FILES; i++) known |= !strcmp(name, GAME_FILES[i]);
    if (!known || !game_dir_ok(game_dir)) {
        fprintf(stderr, "[paths] refusing to delete %s/%s (not app-created game files in the data root)\n", game_dir, name);
        return false;
    }
    char p[1100];
    snprintf(p, sizeof p, "%s" SEP "%s", game_dir, name);
    if (!exists(p) && !is_link(p)) return true;
    if (is_link(p)) {
        fprintf(stderr, "[paths] refusing to delete %s (a link)\n", p);
        return false;
    }
    return is_dir(p) ? plat_remove_tree(p) : remove(p) == 0;  // (plat_remove_tree doesn't follow links inside)
}

bool rt_is_link(const char *p) { return is_link(p); }

bool rt_remove_game_files(const char *game_dir) {
    if (!game_dir_ok(game_dir)) {
        fprintf(stderr, "[paths] refusing to delete game files in %s (not <data root>/extracted)\n", game_dir);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; i < sizeof GAME_FILES / sizeof *GAME_FILES; i++) ok &= rt_remove_game_file(game_dir, GAME_FILES[i]);
    rmdir(game_dir);  // only if empty: anything else in there stays
    return ok;
}

// The player's own start screen picture (runtime/ui/splash.mm): splash.jpg / splash.jpeg / splash.png in the data root
// (next to the exe; a source checkout's root). Never shipped and never tracked (.gitignore): whatever the player puts
// there, for themselves.
bool rt_user_splash(char *out, size_t n) {
    static const char *const names[] = {"splash.jpg", "splash.jpeg", "splash.png"};
    char p[1100];
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        snprintf(p, sizeof p, "%s" SEP "%s", g_root, names[i]);
        if (exists(p)) return (size_t)snprintf(out, n, "%s", p) < n;
    }
    return false;
}

// Window / Dock icon: icon.png shipped next to the exe or in the .app (none for a plain source build).
void rt_window_icon(SDL_Window *w) {
    char p[1100];
    if (!rt_resource("icon.png", NULL, p, sizeof p)) {
#ifdef _WIN32
        // No icon.png next to the exe (the co-op build): use the exe's own icon resource (windows.rc, ID 1), so the
        // title bar and taskbar show the Savage Wind icon instead of the blank default.
        HWND hw = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        HINSTANCE inst = GetModuleHandleW(NULL);
        HICON big = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                      GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
        HICON smicon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                        GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
        if (hw && big) SendMessageW(hw, WM_SETICON, ICON_BIG, (LPARAM)big);
        if (hw && smicon) SendMessageW(hw, WM_SETICON, ICON_SMALL, (LPARAM)smicon);
#endif
        return;
    }
    int iw, ih;
    unsigned char *px = rt_image_rgba(p, &iw, &ih);  // (not SDL_LoadPNG: that is SDL 3.4, the distributions ship 3.2)
    if (!px) return;
    SDL_Surface *s = SDL_CreateSurfaceFrom(iw, ih, SDL_PIXELFORMAT_RGBA32, px, iw * 4);
    if (s) SDL_SetWindowIcon(w, s), SDL_DestroySurface(s);
    rt_image_free(px);
}
