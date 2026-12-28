/* SWMM+ (Revivedx/SWMMPlus) discovery & CLI support for Savage Wind Co-op.exe.
 * Included by launcher/coop_launcher.c after Path, join(), parent(), read_text(), trim(), env_zero().
 * Off switch: SAVAGEWIND_COOP_SWMMPLUS=0 (or SAVAGEWIND_COOP_MODS=0, or swmm_mods = 0 in savagewind.ini).
 */
#ifndef COOP_SWMM_PLUS_H
#define COOP_SWMM_PLUS_H

static BOOL swmm_plus_is_dir(const wchar_t *path) {
    if (!path || !*path) return FALSE;
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static BOOL swmm_plus_is_file(const wchar_t *path) {
    if (!path || !*path) return FALSE;
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static void swmm_plus_strip_trailing_sep(wchar_t *path) {
    size_t len = wcslen(path);
    while (len > 3 && (path[len - 1] == L'\\' || path[len - 1] == L'/')) path[--len] = 0;
}

static BOOL swmm_plus_same_dir(const wchar_t *a, const wchar_t *b) {
    if (!a || !*a || !b || !*b) return FALSE;
    Path fa, fb;
    DWORD na = GetFullPathNameW(a, _countof(fa), fa, NULL);
    DWORD nb = GetFullPathNameW(b, _countof(fb), fb, NULL);
    const wchar_t *pa = (na && na < _countof(fa)) ? fa : a;
    const wchar_t *pb = (nb && nb < _countof(fb)) ? fb : b;
    Path ca, cb;
    wcsncpy(ca, pa, _countof(ca) - 1); ca[_countof(ca) - 1] = 0;
    wcsncpy(cb, pb, _countof(cb) - 1); cb[_countof(cb) - 1] = 0;
    swmm_plus_strip_trailing_sep(ca);
    swmm_plus_strip_trailing_sep(cb);
    return !_wcsicmp(ca, cb);
}

#define SWMM_PATH_CAP (sizeof(Path) / sizeof(wchar_t))

static BOOL swmm_plus_safe_join(Path out, const wchar_t *base, const wchar_t *name) {
    if (!base || !*base || !name || !*name) return FALSE;
    size_t len = wcslen(base);
    const wchar_t *sep = (base[len - 1] == L'\\' || base[len - 1] == L'/') ? L"" : L"\\";
    return swprintf(out, SWMM_PATH_CAP, L"%ls%ls%ls", base, sep, name) >= 0;
}

/* Check savagewind.ini for swmm_mods = 0/false/off/no (data\savagewind.ini first, else game\savagewind.ini). */
static BOOL swmm_plus_ini_disabled(const wchar_t *data, const wchar_t *game) {
    Path ini = {0};
    if (data && *data && swmm_plus_safe_join(ini, data, L"savagewind.ini") && swmm_plus_is_file(ini)) {
        /* use data\savagewind.ini */
    } else if (game && *game && swmm_plus_safe_join(ini, game, L"savagewind.ini") && swmm_plus_is_file(ini)) {
        /* fallback to game\savagewind.ini */
    } else {
        return FALSE;
    }
    wchar_t *text = read_text(ini, 0);
    if (!text) return FALSE;
    BOOL disabled = FALSE;
    for (wchar_t *line = text, *next; line && *line; line = next) {
        next = wcschr(line, L'\n');
        if (next) *next++ = 0;
        wchar_t *eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq = 0;
        wchar_t *key = trim(line), *val = trim(eq + 1);
        if (!_wcsicmp(key, L"swmm_mods")) {
            disabled = (!_wcsicmp(val, L"0") || !_wcsicmp(val, L"false") ||
                        !_wcsicmp(val, L"off") || !_wcsicmp(val, L"no"));
        }
    }
    free(text);
    return disabled;
}

/* Returns TRUE if <dir>\savagewind-mods.txt exists and has >= 1 active mod line (non-empty after trim, not '#'). */
static BOOL swmm_plus_has_active_mods(const wchar_t *dir) {
    Path list;
    if (!swmm_plus_safe_join(list, dir, L"savagewind-mods.txt") || !swmm_plus_is_file(list)) return FALSE;
    wchar_t *text = read_text(list, 0);
    if (!text) return FALSE;
    BOOL active = FALSE;
    for (wchar_t *line = text, *next; line && *line; line = next) {
        next = wcschr(line, L'\n');
        if (next) *next++ = 0;
        wchar_t *t = trim(line);
        if (*t && *t != L'#') { active = TRUE; break; }
    }
    free(text);
    return active;
}

/* Hash savagewind-mods.txt contents into *hash so reordering equal-length lines always changes the fingerprint. */
static void swmm_plus_hash_list(const wchar_t *dir, unsigned long long *hash) {
    if (!dir || !*dir || !hash) return;
    Path list;
    if (!swmm_plus_safe_join(list, dir, L"savagewind-mods.txt") || !swmm_plus_is_file(list)) return;
    size_t len = 0;
    char *bytes = read_bytes(list, &len, 0);
    if (!bytes) return;
    unsigned long long e = 1469598103934665603ull;
    for (size_t i = 0; i < len; i++) e = (e ^ (unsigned char)bytes[i]) * 1099511628211ull;
    *hash ^= e;
    free(bytes);
}

/* Parse switch_config: (indent 0) -> deploy_config: (indent 2) -> output: (indent 4) from SWMM+ settings.yml. */
static BOOL swmm_plus_parse_deploy_dir(const wchar_t *yml_path, Path out) {
    *out = 0;
    wchar_t *text = read_text(yml_path, 0);
    if (!text) return FALSE;
    int depth = 0;
    for (wchar_t *line = text, *next; line && *line; line = next) {
        next = wcschr(line, L'\n');
        if (next) *next++ = 0;
        size_t len = wcslen(line);
        while (len > 0 && (line[len - 1] == L'\r' || line[len - 1] == L'\n')) line[--len] = 0;
        size_t ind = 0;
        while (line[ind] == L' ') ind++;
        if (!line[ind] || line[ind] == L'#') continue;
        wchar_t *key = line + ind;
        size_t klen = wcslen(key);
        while (klen > 0 && (key[klen - 1] == L' ' || key[klen - 1] == L'\t')) key[--klen] = 0;
        if (ind == 0) {
            depth = !wcscmp(key, L"switch_config:") ? 1 : 0;
        } else if (depth >= 1 && ind == 2) {
            depth = !wcscmp(key, L"deploy_config:") ? 2 : 1;
        } else if (depth == 2 && ind == 4 && !wcsncmp(key, L"output:", 7)) {
            wchar_t *v = key + 7;
            while (*v == L' ') v++;
            size_t vlen = wcslen(v);
            while (vlen > 0 && (v[vlen - 1] == L' ' || v[vlen - 1] == L'\t')) v[--vlen] = 0;
            size_t o = 0;
            if (vlen >= 2 && v[0] == L'\'' && v[vlen - 1] == L'\'') {
                for (size_t i = 1; i + 1 < vlen && o + 1 < SWMM_PATH_CAP; i++) {
                    out[o++] = v[i];
                    if (v[i] == L'\'' && v[i + 1] == L'\'') i++;
                }
                out[o] = 0;
            } else if (vlen >= 2 && v[0] == L'"' && v[vlen - 1] == L'"') {
                for (size_t i = 1; i + 1 < vlen && o + 1 < SWMM_PATH_CAP; i++) {
                    if (v[i] == L'\\' && i + 2 < vlen) i++;
                    out[o++] = v[i];
                }
                out[o] = 0;
            } else if (!wcscmp(v, L"null") || !wcscmp(v, L"~")) {
                *out = 0;
            } else if (vlen < SWMM_PATH_CAP) {
                wcscpy(out, v);
            }
            break;
        }
    }
    free(text);
    swmm_plus_strip_trailing_sep(out);
    return *out != 0;
}

static BOOL swmm_plus_mods(const wchar_t *coop, const wchar_t *game, const wchar_t *data,
                           const wchar_t *incoming_overlay, Path dir) {
    *dir = 0;
    if (env_zero(L"SAVAGEWIND_COOP_MODS") || env_zero(L"SAVAGEWIND_COOP_SWMMPLUS")) return FALSE;
    if (swmm_plus_ini_disabled(data, game)) return FALSE;

    /* 1. Direct SWMM+ launch: incoming SAVAGEWIND_ROMFS_OVERLAY pointing at a SWMM+ deploy folder. */
    if (incoming_overlay && *incoming_overlay && swmm_plus_is_dir(incoming_overlay)) {
        Path own_ov = {0};
        BOOL is_own = (coop && *coop && swmm_plus_safe_join(own_ov, coop, L"local\\overlay") &&
                       swmm_plus_same_dir(incoming_overlay, own_ov));
        if (!is_own && swmm_plus_has_active_mods(incoming_overlay) && wcslen(incoming_overlay) < SWMM_PATH_CAP) {
            wcscpy(dir, incoming_overlay);
            swmm_plus_strip_trailing_sep(dir);
            return TRUE;
        }
    }

    /* 2. SWMM+ settings.yml candidates in priority order. */
    Path cands[6];
    int nc = 0;
    Path tmp;

    DWORD n = GetEnvironmentVariableW(L"SAVAGEWIND_COOP_SWMM_YML", tmp, _countof(tmp));
    BOOL has_yml_env = (n > 0 && n < _countof(tmp));
    if (has_yml_env) wcscpy(cands[nc++], tmp);

    n = GetEnvironmentVariableW(L"SAVAGEWIND_SWMM", tmp, _countof(tmp));
    if (n > 0 && n < _countof(tmp)) {
        parent(tmp);
        Path cfg;
        if (*tmp && swmm_plus_safe_join(cfg, tmp, L"config") && swmm_plus_is_dir(cfg) &&
            swmm_plus_safe_join(cands[nc], cfg, L"settings.yml")) {
            nc++;
        }
    }

    if (game && *game && swmm_plus_safe_join(cands[nc], game, L"SWMM+\\config\\settings.yml")) nc++;
    if (game && *game) {
        wcscpy(tmp, game);
        parent(tmp);
        if (*tmp && swmm_plus_safe_join(cands[nc], tmp, L"SWMM+\\config\\settings.yml")) nc++;
    }
    if (coop && *coop && swmm_plus_safe_join(cands[nc], coop, L"SWMM+\\config\\settings.yml")) nc++;

    /* Skip %APPDATA%\SWMM\settings.yml only when a legacy loader.ini test explicitly sets SAVAGEWIND_COOP_SWMM_INI
       without SAVAGEWIND_COOP_SWMM_YML, so legacy tests remain isolated from host SWMM+ installs. */
    Path ini_env;
    DWORD has_ini_env = GetEnvironmentVariableW(L"SAVAGEWIND_COOP_SWMM_INI", ini_env, _countof(ini_env));
    if (has_yml_env || !has_ini_env) {
        n = GetEnvironmentVariableW(L"APPDATA", tmp, _countof(tmp));
        if (n > 0 && n < _countof(tmp) && swmm_plus_safe_join(cands[nc], tmp, L"SWMM\\settings.yml")) nc++;
    }

    for (int i = 0; i < nc; i++) {
        if (!swmm_plus_is_file(cands[i])) continue;
        Path out = {0};
        if (swmm_plus_parse_deploy_dir(cands[i], out) && swmm_plus_is_dir(out)) {
            if (swmm_plus_has_active_mods(out)) {
                wcscpy(dir, out);
                return TRUE;
            }
            /* settings.yml points to a valid deploy dir with 0 active mods -> all SWMM+ mods are disabled. */
            return FALSE;
        }
    }
    return FALSE;
}

/* Ignore CLI args that SWMM+ passes when launching Savage Wind (while still rejecting unknown -flags). */
static BOOL swmm_plus_ignore_arg(const wchar_t *arg) {
    if (!arg || !*arg) return FALSE;
    if (!_wcsicmp(arg, L"--play") || !_wcsicmp(arg, L"--skip-launcher") ||
        !_wcsicmp(arg, L"--no-launcher") || !_wcsicmp(arg, L"--game") || !_wcsicmp(arg, L"run"))
        return TRUE;
    if (arg[0] != L'-' && swmm_plus_is_dir(arg)) return TRUE;
    return FALSE;
}

#endif /* COOP_SWMM_PLUS_H */
