// (coop-steam, GitHub #29) Steam transport for co-op: see coop_steam.h.
//
// No Steamworks SDK here (it needs a partner login): the few flat-API functions and types used are declared below.
// Layouts from the public Steamworks.NET generated code (rlabrecque/Steamworks.NET, Runtime/autogen and
// types/SteamNetworkingTypes) and the SDK's steam_api_flat.h names (checked against the exports of a 2025
// steam_api64.dll: SteamAPI_InitFlat, SteamAPI_SteamNetworkingMessages_SteamAPI_v002, ..._SteamNetworkingUtils_SteamAPI_v004,
// SteamAPI_SteamUser_v023, SteamAPI_SteamFriends_v018). Windows packs Steam's structs to 8 (VALVE_CALLBACK_PACK_LARGE),
// Linux to 4: the offsets of every field read here are the same under both (asserted).
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#endif
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "coop_steam.h"
#include "coop_switch.h"
#include "rt.h"

// The Steam code below runs in a helper process (coop_steam_proc.inc, the public functions): its log lines go to the game.
static void (*steam_log_sink)(const char *line);
static void SLOG(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (steam_log_sink) steam_log_sink(line);
    else LOG("%s", line);
}

#define STEAM_APP_ID "480"  // Valve's Spacewar test app (players show as playing "Spacewar")

// ---- Steamworks types (see the top comment)
#ifdef _WIN32
#pragma pack(push, 8)
#else
#pragma pack(push, 4)
#endif
typedef struct {
    int32_t type;    // ESteamNetworkingIdentityType: k_ESteamNetworkingIdentityType_SteamID = 16
    int32_t cb_size; // the used bytes of the union (8 for a SteamID)
    union {
        uint64_t steam_id64;
        uint8_t raw[128];  // (generic string / bytes / IP address / reserved: 128 bytes in all)
    } u;
} SteamNetIdentity;
typedef struct SteamNetMessage SteamNetMessage;
struct SteamNetMessage {  // SteamNetworkingMessage_t
    void *data;
    int32_t size;
    uint32_t conn;                    // HSteamNetConnection
    SteamNetIdentity peer;            // m_identityPeer
    int64_t conn_user_data;
    int64_t usec_received;
    int64_t message_number;
    void (*free_data)(SteamNetMessage *);
    void (*release)(SteamNetMessage *);
    int32_t channel;
    int32_t flags;
    int64_t user_data;
    uint16_t lane;
    uint16_t pad;
};
#pragma pack(pop)
_Static_assert(sizeof(SteamNetIdentity) == 136, "SteamNetworkingIdentity is 136 bytes");
_Static_assert(offsetof(SteamNetIdentity, u) == 8, "SteamNetworkingIdentity: the union at 8");
_Static_assert(offsetof(SteamNetMessage, size) == 8, "SteamNetworkingMessage_t::m_cbSize at 8");
_Static_assert(offsetof(SteamNetMessage, peer) == 16, "SteamNetworkingMessage_t::m_identityPeer at 16");
_Static_assert(offsetof(SteamNetMessage, release) == 184, "SteamNetworkingMessage_t::m_pfnRelease at 184");

// Callbacks: SteamAPI_RunCallbacks (normal dispatch). Manual dispatch (SteamAPI_ManualDispatch_*) was tried first and
// does NOT work: Steam's own networking callbacks are then never run and the relay network stays at "fetch config"
// forever (2026-12-04, real Steam). The two session events come through the networking config callbacks instead,
// plain C function pointers that SteamAPI_RunCallbacks calls.
enum {
    ID_TYPE_STEAMID = 16,
    SEND_UNRELIABLE_NO_NAGLE = 1,
    SEND_AUTO_RESTART_BROKEN = 32,
    CONFIG_CB_SESSION_REQUEST = 204,   // ESteamNetworkingConfigValue: FnSteamNetworkingMessagesSessionRequest, called with
                                       // SteamNetworkingMessagesSessionRequest_t { SteamNetworkingIdentity m_identityRemote; }
    CONFIG_CB_SESSION_FAILED = 205,    // FnSteamNetworkingMessagesSessionFailed, called with
                                       // SteamNetworkingMessagesSessionFailed_t { SteamNetConnectionInfo_t m_info; }
    FAILED_END_REASON_AT = 180, // SteamNetConnectionInfo_t: identity 136, user data 8, listen socket 4, IP addr 18 + pad 2,
                                // POP ids 4 + 4, state 4 (at 176), end reason 4 (at 180)
    FRIEND_FLAG_IMMEDIATE = 4,
    RELAY_CURRENT = 100,        // ESteamNetworkingAvailability
};

typedef int (*FnInitFlat)(char *err1024);  // ESteamAPIInitResult: 0 OK, 1 failed, 2 no Steam client, 3 version mismatch
typedef bool (*FnInitBool)(void);
typedef void (*FnVoid)(void);
typedef bool (*FnSetGlobalPtr)(void *self, int value, void *ptr);
typedef void *(*FnAccessor)(void);
typedef int (*FnSendToUser)(void *self, const SteamNetIdentity *to, const void *data, uint32_t size, int flags, int channel);
typedef int (*FnReceive)(void *self, int channel, SteamNetMessage **out, int max);
typedef bool (*FnSession)(void *self, const SteamNetIdentity *who);
typedef void (*FnRelease)(SteamNetMessage *m);
typedef void (*FnSelf)(void *self);
typedef int (*FnRelayStatus)(void *self, void *details);
typedef uint64_t (*FnGetSteamId)(void *self);
typedef int (*FnFriendCount)(void *self, int flags);
typedef uint64_t (*FnFriendByIndex)(void *self, int i, int flags);
typedef const char *(*FnFriendName)(void *self, uint64_t id);
typedef const char *(*FnFriendRp)(void *self, uint64_t id, const char *key);
typedef void (*FnFriendReq)(void *self, uint64_t id);
typedef bool (*FnSetRp)(void *self, const char *key, const char *value);

static struct {
    FnInitFlat init_flat;
    FnInitBool init, init_safe;
    FnVoid run_callbacks, shutdown;
    FnSetGlobalPtr set_global_ptr;
    FnSendToUser send;
    FnReceive receive;
    FnSession accept, close;
    FnRelease release;
    FnSelf relay_init, clear_rp;
    FnRelayStatus relay_status;
    FnGetSteamId steam_id;
    FnFriendCount friend_count;
    FnFriendByIndex friend_at;
    FnFriendName friend_name;
    FnFriendRp friend_rp;
    FnFriendReq friend_req;
    FnSetRp set_rp;
} api;
static void *msgs_if, *utils_if, *user_if, *friends_if;
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static bool tried, ready;
static char init_error[160];
static int relay_said = -1000;

// ---- the peer table: fake address 240.0.0.<n> <-> SteamID64
#define PEERS 250
static uint64_t peer_id[PEERS + 1];  // [n]: the peer at 240.0.0.n (0: free)
static bool peer_said[PEERS + 1];

int coop_steam_env(void) {
    const char *v = sw_text(STEAM);
    if (!v || !*v) return -1;
    return strcmp(v, "0") ? 1 : 0;
}

// An individual Steam account id: universe 1 (public), type 1 (individual), instance 1 (desktop), a nonzero account
static bool id_plausible(uint64_t id) { return (id >> 32) == 0x01100001u && (uint32_t)id != 0; }

bool coop_steam_parse_peer(const char *s, uint64_t *id) {
    if (!s || strncmp(s, "steam:", 6)) return false;
    s += 6;
    if (!*s) return false;
    uint64_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > (UINT64_MAX - 9) / 10) return false;
        v = v * 10 + (uint64_t)(*s - '0');
    }
    if (!id_plausible(v)) return false;
    *id = v;
    return true;
}

// For the log: the account id with all but its first 5 digits hidden (every public id starts 7656119...)
static const char *id_masked(uint64_t id, char out[24]) {
    char d[24];
    snprintf(d, sizeof d, "%llu", (unsigned long long)id);
    size_t n = strlen(d);
    for (size_t i = 5; i < n; i++) d[i] = 'x';
    snprintf(out, 24, "%s", d);
    return out;
}

static void *sym(void *lib, const char *name) {
#ifdef _WIN32
    return (void *)GetProcAddress((HMODULE)lib, name);
#else
    return dlsym(lib, name);
#endif
}
static void *sym_any(void *lib, const char *const *names) {
    for (; *names; names++) {
        void *p = sym(lib, *names);
        if (p) return p;
    }
    return NULL;
}

#ifdef _WIN32
#define STEAM_LIB_NAME L"steam_api64.dll"
static void *try_load(const wchar_t *path) { return (void *)LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); }
static void *load_library(const char **where) {
    const wchar_t *env = _wgetenv(L"SAVAGEWIND_STEAM_DLL");
    if (env && *env) {
        *where = "SAVAGEWIND_STEAM_DLL";
        return try_load(env);
    }
    wchar_t dir[MAX_PATH + 64];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return NULL;
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (!slash) return NULL;
    // the program's folder (a player's Co-op folder), then two up (a source build: coop-dev\upstream\build)
    for (int up = 0; up < 2; up++) {
        wchar_t path[MAX_PATH + 64];
        swprintf(path, MAX_PATH + 64, L"%.*ls\\%ls%ls", (int)(slash - dir), dir, up ? L"..\\..\\" : L"", STEAM_LIB_NAME);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) continue;
        void *lib = try_load(path);
        *where = up ? "the Co-op folder" : "the program's folder";
        if (lib) return lib;
    }
    *where = "nowhere";
    return NULL;
}
// Valve's library prints the player's full SteamID to stdout while it loads and starts ("Caching Steam ID: ..."), and
// stdout is savagewind.log: point the process's standard handles at NUL meanwhile. The library has its own C runtime,
// which takes its handles when it loads, so it stays quiet after; ours keeps the log (its fds hold their own handles).
typedef struct { HANDLE out, err, nul; } Quiet;
static void quiet_begin(Quiet *q) {
    q->out = GetStdHandle(STD_OUTPUT_HANDLE);
    q->err = GetStdHandle(STD_ERROR_HANDLE);
    q->nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (q->nul == INVALID_HANDLE_VALUE) return;
    SetStdHandle(STD_OUTPUT_HANDLE, q->nul);
    SetStdHandle(STD_ERROR_HANDLE, q->nul);
}
static void quiet_end(Quiet *q) {  // (the NUL handle stays open: the library's runtime may keep using it)
    if (q->nul == INVALID_HANDLE_VALUE) return;
    SetStdHandle(STD_OUTPUT_HANDLE, q->out);
    SetStdHandle(STD_ERROR_HANDLE, q->err);
}
static void set_app_env(void) {
    SetEnvironmentVariableA("SteamAppId", STEAM_APP_ID);
    SetEnvironmentVariableA("SteamGameId", STEAM_APP_ID);
    _putenv("SteamAppId=" STEAM_APP_ID);
    _putenv("SteamGameId=" STEAM_APP_ID);
}
#else
#ifdef __APPLE__
#define STEAM_LIB_NAME "libsteam_api.dylib"  // (macOS: play_coop.sh sets SAVAGEWIND_STEAM_DLL; /proc below just fails)
#else
#define STEAM_LIB_NAME "libsteam_api.so"
#endif
static void *load_library(const char **where) {
    const char *env = getenv("SAVAGEWIND_STEAM_DLL");
    if (env && *env) {
        *where = "SAVAGEWIND_STEAM_DLL";
        return dlopen(env, RTLD_NOW | RTLD_LOCAL);
    }
    char dir[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", dir, sizeof dir - 1);
    if (n <= 0) return NULL;
    dir[n] = 0;
    char *slash = strrchr(dir, '/');
    if (!slash) return NULL;
    *slash = 0;
    for (int up = 0; up < 2; up++) {
        char path[PATH_MAX + 32];
        snprintf(path, sizeof path, "%s/%s%s", dir, up ? "../../" : "", STEAM_LIB_NAME);
        if (access(path, R_OK)) continue;
        void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        *where = up ? "the Co-op folder" : "the program's folder";
        if (lib) return lib;
    }
    *where = "nowhere";
    return NULL;
}
// Valve's library prints the player's full SteamID to stdout while it loads and starts, and stdout/stderr are
// savagewind.log: point both at /dev/null meanwhile (log lines of other threads in that short window are lost too).
typedef struct { int out, err; } Quiet;
static void quiet_begin(Quiet *q) {
    fflush(stdout);
    fflush(stderr);
    q->out = dup(STDOUT_FILENO);
    q->err = dup(STDERR_FILENO);
    int nul = open("/dev/null", O_WRONLY);
    if (nul < 0) return;
    dup2(nul, STDOUT_FILENO);
    dup2(nul, STDERR_FILENO);
    close(nul);
}
static void quiet_end(Quiet *q) {
    fflush(stdout);
    fflush(stderr);
    if (q->out >= 0) { dup2(q->out, STDOUT_FILENO); close(q->out); }
    if (q->err >= 0) { dup2(q->err, STDERR_FILENO); close(q->err); }
}
static void set_app_env(void) {
    setenv("SteamAppId", STEAM_APP_ID, 1);
    setenv("SteamGameId", STEAM_APP_ID, 1);
}
#endif

// (init_steps runs with the standard handles pointed away from the log, see quiet_begin: it logs nothing itself)
static const char *lib_where = "nowhere";
static int init_flat_result;
static bool fail(const char *why) {
    snprintf(init_error, sizeof init_error, "%s", why);
    return false;
}

static void on_session_request(const void *request);
static void on_session_failed(const void *failed);

static bool init_steps(void) {
    void *lib = load_library(&lib_where);
    if (!lib) {
        lib_where = "nowhere";
        return fail("no Steam game with steam_api64.dll found (run the co-op setup again)");
    }
    static const char *const n_msgs[] = {"SteamAPI_SteamNetworkingMessages_SteamAPI_v002", NULL};
    static const char *const n_utils[] = {"SteamAPI_SteamNetworkingUtils_SteamAPI_v004", "SteamAPI_SteamNetworkingUtils_SteamAPI_v003", NULL};
    static const char *const n_user[] = {"SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v022", "SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020", NULL};
    static const char *const n_friends[] = {"SteamAPI_SteamFriends_v018", "SteamAPI_SteamFriends_v017", NULL};
    api.init_flat = (FnInitFlat)sym(lib, "SteamAPI_InitFlat");
    api.init = (FnInitBool)sym(lib, "SteamAPI_Init");
    api.init_safe = (FnInitBool)sym(lib, "SteamAPI_InitSafe");
    api.run_callbacks = (FnVoid)sym(lib, "SteamAPI_RunCallbacks");
    api.shutdown = (FnVoid)sym(lib, "SteamAPI_Shutdown");
    api.set_global_ptr = (FnSetGlobalPtr)sym(lib, "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValuePtr");
    api.send = (FnSendToUser)sym(lib, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
    api.receive = (FnReceive)sym(lib, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
    api.accept = (FnSession)sym(lib, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser");
    api.close = (FnSession)sym(lib, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser");
    api.release = (FnRelease)sym(lib, "SteamAPI_SteamNetworkingMessage_t_Release");
    api.relay_init = (FnSelf)sym(lib, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess");
    api.relay_status = (FnRelayStatus)sym(lib, "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus");
    api.steam_id = (FnGetSteamId)sym(lib, "SteamAPI_ISteamUser_GetSteamID");
    api.friend_count = (FnFriendCount)sym(lib, "SteamAPI_ISteamFriends_GetFriendCount");
    api.friend_at = (FnFriendByIndex)sym(lib, "SteamAPI_ISteamFriends_GetFriendByIndex");
    api.friend_name = (FnFriendName)sym(lib, "SteamAPI_ISteamFriends_GetFriendPersonaName");
    api.friend_rp = (FnFriendRp)sym(lib, "SteamAPI_ISteamFriends_GetFriendRichPresence");
    api.friend_req = (FnFriendReq)sym(lib, "SteamAPI_ISteamFriends_RequestFriendRichPresence");
    api.set_rp = (FnSetRp)sym(lib, "SteamAPI_ISteamFriends_SetRichPresence");
    api.clear_rp = (FnSelf)sym(lib, "SteamAPI_ISteamFriends_ClearRichPresence");
    FnAccessor a_msgs = (FnAccessor)sym_any(lib, n_msgs), a_utils = (FnAccessor)sym_any(lib, n_utils);
    FnAccessor a_user = (FnAccessor)sym_any(lib, n_user), a_friends = (FnAccessor)sym_any(lib, n_friends);
    if ((!api.init_flat && !api.init && !api.init_safe) || !api.run_callbacks || !api.set_global_ptr || !api.send ||
        !api.receive || !api.accept || !a_msgs || !a_utils || !a_user || !api.steam_id)
        return fail("the Steam library is too old (no networking messages): run the co-op setup again");
    set_app_env();
    bool ok;
    char err[1024] = "";
    if (api.init_flat) {
        init_flat_result = api.init_flat(err);
        ok = init_flat_result == 0;
    } else {
        ok = api.init ? api.init() : api.init_safe();
    }
    if (!ok)
        return fail(err[0] && strstr(err, "running") ? "Steam is not running (start Steam and log in)"
                                                     : "Steam did not start (is Steam running and logged in?)");
    msgs_if = a_msgs();
    utils_if = a_utils();
    user_if = a_user();
    friends_if = a_friends ? a_friends() : NULL;
    if (!msgs_if || !utils_if || !user_if) return fail("Steam networking is not available");
    if (!api.set_global_ptr(utils_if, CONFIG_CB_SESSION_REQUEST, (void *)on_session_request) ||
        !api.set_global_ptr(utils_if, CONFIG_CB_SESSION_FAILED, (void *)on_session_failed))
        return fail("Steam networking callbacks could not be set");
    if (api.relay_init) api.relay_init(utils_if);  // (starts now, so the first message does not wait)
    return true;
}

static bool init_locked(void) {
    Quiet q;
    quiet_begin(&q);
    bool ok = init_steps();
    quiet_end(&q);
    if (strcmp(lib_where, "nowhere")) SLOG("[coop] steam: library loaded from %s\n", lib_where);
    if (init_flat_result) SLOG("[coop] steam: SteamAPI_InitFlat result %d\n", init_flat_result);
    if (!ok) {
        SLOG("[coop] steam: unavailable: %s\n", init_error);
        return false;
    }
    char m[24];
    SLOG("[coop] steam: init OK (%s), our account %s, relay network access started\n",
        api.init_flat ? "InitFlat" : "Init", id_masked(api.steam_id(user_if), m));
    return true;
}

static bool be_init(char *err, size_t cap) {
    pthread_mutex_lock(&mx);
    if (!tried) {
        tried = true;
        ready = init_locked();
    }
    bool ok = ready;
    if (!ok && err && cap) snprintf(err, cap, "%s", init_error);
    pthread_mutex_unlock(&mx);
    return ok;
}

static bool be_ready(void) {
    pthread_mutex_lock(&mx);
    bool r = ready;
    pthread_mutex_unlock(&mx);
    return r;
}

static void identity_of(uint64_t id, SteamNetIdentity *out) {
    memset(out, 0, sizeof *out);
    out->type = ID_TYPE_STEAMID;
    out->cb_size = 8;
    out->u.steam_id64 = id;
}

static uint32_t addr_of_locked(uint64_t id) {
    int free_n = 0;
    for (int n = 1; n <= PEERS; n++) {
        if (peer_id[n] == id) return COOP_STEAM_FAKE_NET | (uint32_t)n;
        if (!peer_id[n] && !free_n) free_n = n;
    }
    if (!free_n) return 0;
    peer_id[free_n] = id;
    peer_said[free_n] = false;
    return COOP_STEAM_FAKE_NET | (uint32_t)free_n;
}

static uint32_t be_addr_of(uint64_t id) {
    pthread_mutex_lock(&mx);
    uint32_t a = id_plausible(id) ? addr_of_locked(id) : 0;
    pthread_mutex_unlock(&mx);
    return a;
}

static int be_send(uint32_t ip, const void *buf, int len) {
    int r = -1;
    pthread_mutex_lock(&mx);
    uint32_t n = ip & 0xFFu;
    if (ready && coop_steam_is_fake(ip) && n >= 1 && n <= PEERS && peer_id[n] && len >= 0) {
        SteamNetIdentity to;
        identity_of(peer_id[n], &to);
        int res = api.send(msgs_if, &to, buf, (uint32_t)len, SEND_UNRELIABLE_NO_NAGLE | SEND_AUTO_RESTART_BROKEN, 0);
        r = res == 1 ? len : -1;  // (EResult 1: k_EResultOK)
        if (res != 1) {
            static uint64_t said_ns;
            uint64_t t = plat_now_ns();
            if (!said_ns || t - said_ns > 10000000000ull) said_ns = t, SLOG("[coop] steam: send to peer #%u failed (result %d)\n", n, res);
        }
    }
    pthread_mutex_unlock(&mx);
    return r;
}

static int be_recv(unsigned char *buf, int cap, uint32_t *from) {
    int r = -1;
    pthread_mutex_lock(&mx);
    while (ready && r < 0) {
        SteamNetMessage *m = NULL;
        if (api.receive(msgs_if, 0, &m, 1) != 1 || !m) break;
        if (m->peer.type == ID_TYPE_STEAMID && id_plausible(m->peer.u.steam_id64) && m->size >= 0) {
            uint32_t a = addr_of_locked(m->peer.u.steam_id64);
            if (a) {
                uint32_t n = a & 0xFFu;
                if (!peer_said[n]) peer_said[n] = true, SLOG("[coop] steam: first message from steam peer #%u\n", n);
                int k = m->size < cap ? m->size : cap;
                memcpy(buf, m->data, (size_t)k);
                *from = a;
                r = m->size;
            }
        }
        if (api.release) api.release(m);
        else if (m->release) m->release(m);
    }
    pthread_mutex_unlock(&mx);
    return r;
}

// (lock held) Steam's queued callbacks: session requests accepted, failures logged, the rest freed unread
// The session callbacks run inside SteamAPI_RunCallbacks, which pump_locked calls with mx held (in_pump). Should Steam
// ever call them from another thread, they take mx themselves.
static _Thread_local bool in_pump;

static void on_session_request(const void *request) {
    bool lock = !in_pump;
    if (lock) pthread_mutex_lock(&mx);
    SteamNetIdentity who;
    memcpy(&who, request, sizeof who);
    if (who.type == ID_TYPE_STEAMID && id_plausible(who.u.steam_id64)) {
        // Every request is accepted: the room-code tag (coop_net.c) drops strangers' datagrams anyway.
        uint32_t a = addr_of_locked(who.u.steam_id64);
        bool ok = api.accept(msgs_if, &who);
        SLOG("[coop] steam: session request from steam peer #%u: %s\n", a & 0xFFu, ok ? "accepted" : "accept failed");
    }
    if (lock) pthread_mutex_unlock(&mx);
}

static bool hosting_now, in_session;
static char join_rp[40];
static uint64_t join_seen[8];
static bool join_ok[8];

static void on_session_failed(const void *failed) {
    bool lock = !in_pump;
    if (lock) pthread_mutex_lock(&mx);
    SteamNetIdentity who;
    int32_t reason;
    memcpy(&who, failed, sizeof who);
    memcpy(&reason, (const unsigned char *)failed + FAILED_END_REASON_AT, sizeof reason);
    uint32_t n = 0;
    for (int i = 1; i <= PEERS; i++)
        if (who.type == ID_TYPE_STEAMID && peer_id[i] == who.u.steam_id64) n = (uint32_t)i;
    if (who.type == ID_TYPE_STEAMID && id_plausible(who.u.steam_id64)) {
        if (ready && msgs_if && api.close) api.close(msgs_if, &who);
        if (n) peer_said[n] = false;
        for (int s = 0; s < 8; s++)
            if (join_seen[s] == who.u.steam_id64) join_ok[s] = false;
    }
    SLOG("[coop] steam: session with steam peer #%u failed (end reason %d); closed for reconnect\n", n, (int)reason);
    if (lock) pthread_mutex_unlock(&mx);
}

static void pump_locked(void) {
    in_pump = true;
    api.run_callbacks();
    in_pump = false;
}

// (JOINRP, 2026-12-06, first real two-PC tests: the guest sent for minutes and Steam refused with result 25 (queue
// full), while the host never logged a session request, with and without the helper: Steam's session-request callback
// did not reach the host.) A handshake that needs no callback: the guest's rich presence says "join:<host id>"; the
// host looks through its friends every 2 s and accepts (AcceptSessionWithUser) the session of a friend who says so.
// The guest accepts the host's side too. Logs say whether the host saw the request and whether a session was pending.
static void join_handshake_locked(void) {
    static uint64_t next_ns, asked_ns;
    uint64_t t = plat_now_ns();
    if (t < next_ns) return;
    next_ns = t + 2000000000ull;
    if (!friends_if || !msgs_if || !api.accept) return;
    if (!hosting_now) {
        if (!peer_id[1]) return;  // (a guest: its host is peer #1 once it sends; the helper process has no session flag)
        char want[40];
        snprintf(want, sizeof want, "join:%llu", (unsigned long long)peer_id[1]);
        if (strcmp(want, join_rp) && api.set_rp) {
            api.set_rp(friends_if, "swcoop", want);
            api.set_rp(friends_if, "status", "Joining a Savage Wind co-op game");
            snprintf(join_rp, sizeof join_rp, "%s", want);
            SLOG("[coop] steam: rich presence set (joining steam peer #1)\n");
        }
        SteamNetIdentity who;
        identity_of(peer_id[1], &who);
        api.accept(msgs_if, &who);
        return;
    }
    if (!user_if || !api.steam_id || !api.friend_count || !api.friend_at || !api.friend_rp) return;
    char want[40];
    snprintf(want, sizeof want, "join:%llu", (unsigned long long)api.steam_id(user_if));
    bool ask = !asked_ns || t - asked_ns > 10000000000ull;
    if (ask) asked_ns = t;
    int n = api.friend_count(friends_if, FRIEND_FLAG_IMMEDIATE);
    for (int i = 0; i < n; i++) {
        uint64_t id = api.friend_at(friends_if, i, FRIEND_FLAG_IMMEDIATE);
        if (!id_plausible(id)) continue;
        if (ask && api.friend_req) api.friend_req(friends_if, id);
        const char *v = api.friend_rp(friends_if, id, "swcoop");
        if (!v || strcmp(v, want)) continue;
        SteamNetIdentity who;
        identity_of(id, &who);
        bool ok = api.accept(msgs_if, &who);
        int s = 0;
        while (s < 8 && join_seen[s] && join_seen[s] != id) s++;
        if (s == 8) continue;
        bool first = !join_seen[s];
        if (first || (ok && !join_ok[s])) {
            join_seen[s] = id;
            join_ok[s] = join_ok[s] || ok;
            uint32_t a = addr_of_locked(id);
            SLOG("[coop] steam: steam peer #%u asks to join us (its rich presence): session %s\n", a & 0xFFu,
                ok ? "accepted" : "not pending (its messages have not reached us yet)");
        }
    }
}

static void be_poll(void) {
    pthread_mutex_lock(&mx);
    if (!ready) {
        pthread_mutex_unlock(&mx);
        return;
    }
    pump_locked();
    join_handshake_locked();
    if (utils_if && api.relay_status) {
        static uint64_t next_ns;
        uint64_t t = plat_now_ns();
        if (t >= next_ns) {
            next_ns = t + 1000000000ull;
            // SteamRelayNetworkStatus_t: availability, ping measuring, network config, any relay, debug text [256]
            unsigned char details[1024];
            memset(details, 0, sizeof details);
            int s = api.relay_status(utils_if, details);
            int config, any;
            memcpy(&config, details + 8, 4);
            memcpy(&any, details + 12, 4);
            static int config_said, any_said;
            if (s != relay_said || config != config_said || any != any_said) {
                relay_said = s, config_said = config, any_said = any;
                char why[128];
                int k = 0;
                for (const unsigned char *c = details + 16; *c && k < (int)sizeof why - 1 && c < details + 16 + 256; c++)
                    why[k++] = *c >= 32 && *c < 127 ? (char)*c : ' ';
                why[k] = 0;
                SLOG("[coop] steam: relay network %s (%d; config %d, relays %d)%s%s\n",
                    s == RELAY_CURRENT ? "ready" : s < 0 ? "trouble" : "starting", s, config, any, k ? ": " : "", why);
            }
        }
    }
    pthread_mutex_unlock(&mx);
}

static void be_set_hosting(bool on) {
    pthread_mutex_lock(&mx);
    hosting_now = on;
    if (!on) memset(join_seen, 0, sizeof join_seen), memset(join_ok, 0, sizeof join_ok), join_rp[0] = 0;
    if (ready && friends_if && api.set_rp) {
        if (on) {
            api.set_rp(friends_if, "swcoop", "host");
            api.set_rp(friends_if, "status", "Hosting Savage Wind co-op");
        } else if (api.clear_rp) {
            api.clear_rp(friends_if);
        } else {
            api.set_rp(friends_if, "swcoop", "");
            api.set_rp(friends_if, "status", "");
        }
        SLOG("[coop] steam: rich presence %s\n", on ? "set (hosting)" : "cleared");
    }
    pthread_mutex_unlock(&mx);
}

// (2026-12-04, user: still shown in Spacewar after stopping hosting, until the game quit) Stopping shut Steam down,
// but the co-op setup page (Steam mode) initialises it again for its host list. Now: no session and the list not
// asked for 20 s: shut down again.
static uint64_t list_ns;
static void be_session_begin(void) {
    pthread_mutex_lock(&mx);
    in_session = true;
    pthread_mutex_unlock(&mx);
}
static void shutdown_locked(const char *why) {
    if (!ready || !api.shutdown) return;
    api.shutdown();
    ready = tried = false;
    msgs_if = utils_if = user_if = friends_if = NULL;
    relay_said = -1000;
    list_ns = 0;
    SLOG("[coop] steam: shut down (%s; Steam no longer shows us in game)\n", why);
}
static void be_idle(void) {
    static uint64_t next_ns;
    uint64_t t = plat_now_ns();
    if (t < next_ns) return;
    next_ns = t + 1000000000ull;
    pthread_mutex_lock(&mx);
    if (ready && !in_session && list_ns && t - list_ns > 20000000000ull) shutdown_locked("only the menu's host list used it");
    pthread_mutex_unlock(&mx);
}
static void be_session_end(void) {
    pthread_mutex_lock(&mx);
    for (int n = 1; n <= PEERS; n++) {
        if (!peer_id[n]) continue;
        if (ready && api.close) {
            SteamNetIdentity who;
            identity_of(peer_id[n], &who);
            api.close(msgs_if, &who);
        }
        peer_id[n] = 0, peer_said[n] = false;
    }
    pthread_mutex_unlock(&mx);
    be_set_hosting(false);
    // (2026-12-04, play test: still shown in Spacewar after hosting stopped) Steam shows the player in the game (app
    // 480, Spacewar) for as long as the API is initialised, not only while hosting: shut it down with the session.
    // The next Steam session or the co-op menu's host list initialises it again (coop_steam_init: tried is reset).
    pthread_mutex_lock(&mx);
    in_session = false;
    shutdown_locked("the session ended");
    pthread_mutex_unlock(&mx);
}

static int be_hosts(CoopSteamFriend *out, int max) {
    int k = 0;
    pthread_mutex_lock(&mx);
    list_ns = plat_now_ns();
    if (ready && friends_if && api.friend_count && api.friend_at && api.friend_rp) {
        pump_locked();  // (rich presence updates arrive through the pipe)
        int n = api.friend_count(friends_if, FRIEND_FLAG_IMMEDIATE);
        static uint64_t asked_ns;  // (friends' rich presence asked for at most every 30 s)
        uint64_t t = plat_now_ns();
        bool ask = !asked_ns || t - asked_ns > 30000000000ull;
        if (ask) asked_ns = t;
        for (int i = 0; i < n && k < max; i++) {
            uint64_t id = api.friend_at(friends_if, i, FRIEND_FLAG_IMMEDIATE);
            if (!id_plausible(id)) continue;
            if (ask && api.friend_req) api.friend_req(friends_if, id);
            const char *v = api.friend_rp(friends_if, id, "swcoop");
            if (!v || strcmp(v, "host")) continue;
            const char *name = api.friend_name ? api.friend_name(friends_if, id) : NULL;
            out[k].id = id;
            snprintf(out[k].name, sizeof out[k].name, "%s", name && *name ? name : "?");
            k++;
        }
    }
    pthread_mutex_unlock(&mx);
    return k;
}

#include "coop_steam_proc.inc"
