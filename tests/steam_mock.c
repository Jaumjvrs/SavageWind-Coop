// (coop-steam) A stand-in for Valve's steam_api64.dll / libsteam_api.so, for tests only (built by `make steam-mock`,
// loaded through SAVAGEWIND_STEAM_DLL). It exports the flat-API functions runtime/coop_steam.c uses and carries the
// messages over localhost UDP between processes:
//   STEAM_MOCK_ID       this process's fake SteamID64 (default 76561197960266729); it listens on 127.0.0.1 port
//                       58000 + (id % 1000), so a peer's port follows from its id
//   STEAM_MOCK_FRIENDS  comma-separated ids of "friends" (the menu's Steam host list)
//   STEAM_MOCK_DIR      a folder where rich presence is kept (<id>.rp, key=value lines), read by the friends
//   STEAM_MOCK_FAIL=1   SteamAPI_InitFlat fails with "no Steam client" (the error path)
// Messages from a peer that was not accepted yet are held and a session request is queued for SteamAPI_RunCallbacks,
// as Steam does; AcceptSessionWithUser (or sending to that peer) releases them. Wire format: 8-byte sender id, then the data.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define EXPORT __declspec(dllexport)
typedef SOCKET MockSocket;
static CRITICAL_SECTION cs;
static volatile LONG cs_init;
static void mlock(void) {
    if (InterlockedCompareExchange(&cs_init, 1, 0) == 0) InitializeCriticalSection(&cs), cs_init = 2;
    while (cs_init != 2) Sleep(0);
    EnterCriticalSection(&cs);
}
static void munlock(void) { LeaveCriticalSection(&cs); }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#define EXPORT __attribute__((visibility("default")))
typedef int MockSocket;
#define INVALID_SOCKET (-1)
#define closesocket close
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static void mlock(void) { pthread_mutex_lock(&mx); }
static void munlock(void) { pthread_mutex_unlock(&mx); }
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#pragma pack(push, 8)
#else
#pragma pack(push, 4)
#endif
typedef struct { int32_t type, cb_size; union { uint64_t steam_id64; uint8_t raw[128]; } u; } Identity;
typedef struct Msg Msg;
struct Msg {
    void *data; int32_t size; uint32_t conn; Identity peer; int64_t conn_user_data, usec_received, message_number;
    void (*free_data)(Msg *); void (*release)(Msg *); int32_t channel, flags; int64_t user_data; uint16_t lane, pad;
};
#pragma pack(pop)

static bool inited;
static uint64_t my_id;
static MockSocket sock = INVALID_SOCKET;
#define PEERS 32
static uint64_t accepted[PEERS], requested[PEERS];
#define QN 512
static struct Q { uint64_t from; int n; unsigned char d[2100]; } held[QN], ready_q[QN];
static int nheld, nready;
static Identity cb_ident[16];
static int ncb;
static int obj_msgs, obj_utils, obj_user, obj_friends;

static int port_of(uint64_t id) { return 58000 + (int)(id % 1000); }
static bool in_list(const uint64_t *l, uint64_t id) {
    for (int i = 0; i < PEERS; i++) if (l[i] == id) return true;
    return false;
}
static void add_list(uint64_t *l, uint64_t id) {
    if (in_list(l, id)) return;
    for (int i = 0; i < PEERS; i++) if (!l[i]) { l[i] = id; return; }
}
static void drain(void) {
    if (sock == INVALID_SOCKET) return;
    for (;;) {
        unsigned char b[2200];
        int n = (int)recv(sock, (char *)b, sizeof b, 0);
        if (n < 8) break;
        uint64_t from;
        memcpy(&from, b, 8);
        bool ok = in_list(accepted, from);
        struct Q *q = ok ? (nready < QN ? &ready_q[nready++] : NULL) : (nheld < QN ? &held[nheld++] : NULL);
        if (!q) continue;
        q->from = from;
        q->n = n - 8 > (int)sizeof q->d ? (int)sizeof q->d : n - 8;
        memcpy(q->d, b + 8, (size_t)q->n);
        if (!ok && !in_list(requested, from) && ncb < 16) {
            add_list(requested, from);
            Identity *id = &cb_ident[ncb++];
            memset(id, 0, sizeof *id);
            id->type = 16, id->cb_size = 8, id->u.steam_id64 = from;
        }
    }
}
static void accept_locked(uint64_t id) {
    add_list(accepted, id);
    int k = 0;
    for (int i = 0; i < nheld; i++) {
        if (held[i].from == id) { if (nready < QN) ready_q[nready++] = held[i]; }
        else held[k++] = held[i];
    }
    nheld = k;
}

EXPORT int SteamAPI_InitFlat(char *err) {
    const char *f = getenv("STEAM_MOCK_FAIL");
    if (f && !strcmp(f, "1")) { if (err) snprintf(err, 1024, "mock: Steam is not running"); return 2; }
    mlock();
    if (!inited) {
        const char *e = getenv("STEAM_MOCK_ID");
        my_id = e && *e ? strtoull(e, NULL, 10) : 76561197960266729ull;
#ifdef _WIN32
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
#endif
        sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        struct sockaddr_in a = {0};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons((uint16_t)port_of(my_id));
        if (sock == INVALID_SOCKET || bind(sock, (struct sockaddr *)&a, sizeof a)) {
            munlock();
            if (err) snprintf(err, 1024, "mock: port in use");
            return 1;
        }
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(sock, FIONBIO, &nb);
#else
        fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
#endif
        inited = true;
        fprintf(stderr, "[steam-mock] up on 127.0.0.1:%d\n", port_of(my_id));
    }
    munlock();
    return 0;
}
EXPORT bool SteamAPI_Init(void) { return SteamAPI_InitFlat(NULL) == 0; }
EXPORT bool SteamAPI_InitSafe(void) { return SteamAPI_Init(); }
EXPORT void SteamAPI_Shutdown(void) {}
// Session requests go to the function set for k_ESteamNetworkingConfig_Callback_MessagesSessionRequest (204), called
// from SteamAPI_RunCallbacks (outside the mock's lock: the handler calls AcceptSessionWithUser), as Steam does.
typedef void (*SessionRequestFn)(const Identity *request);
static SessionRequestFn on_request;
EXPORT bool SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValuePtr(void *self, int value, void *ptr) {
    (void)self;
    if (value == 204) on_request = (SessionRequestFn)ptr;
    return value == 204 || value == 205;
}
EXPORT void SteamAPI_RunCallbacks(void) {
    Identity pending[16];
    mlock();
    drain();
    int n = ncb;
    memcpy(pending, cb_ident, sizeof cb_ident[0] * (size_t)n);
    ncb = 0;
    munlock();
    for (int i = 0; i < n; i++) if (on_request) on_request(&pending[i]);
}
EXPORT void *SteamAPI_SteamNetworkingMessages_SteamAPI_v002(void) { return &obj_msgs; }
EXPORT void *SteamAPI_SteamNetworkingUtils_SteamAPI_v004(void) { return &obj_utils; }
EXPORT void *SteamAPI_SteamUser_v023(void) { return &obj_user; }
EXPORT void *SteamAPI_SteamFriends_v018(void) { return &obj_friends; }

EXPORT int SteamAPI_ISteamNetworkingMessages_SendMessageToUser(void *self, const Identity *to, const void *d, uint32_t n,
                                                               int flags, int ch) {
    (void)self, (void)flags, (void)ch;
    if (!inited || !to || to->type != 16 || n > 2100) return 2;
    mlock();
    accept_locked(to->u.steam_id64);  // (sending to a user accepts their session, as Steam does)
    unsigned char b[2200];
    memcpy(b, &my_id, 8);
    memcpy(b + 8, d, n);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port_of(to->u.steam_id64));
    int r = (int)sendto(sock, (const char *)b, (int)n + 8, 0, (struct sockaddr *)&a, sizeof a);
    munlock();
    return r == (int)n + 8 ? 1 : 2;
}
static void release(Msg *m) { free(m); }
EXPORT void SteamAPI_SteamNetworkingMessage_t_Release(Msg *m) { if (m) m->release(m); }
EXPORT int SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel(void *self, int ch, Msg **out, int max) {
    (void)self;
    if (ch != 0 || max <= 0) return 0;
    mlock();
    drain();
    int k = 0;
    while (k < max && nready > 0) {
        struct Q *q = &ready_q[0];
        Msg *m = calloc(1, sizeof *m + (size_t)q->n);
        m->data = (unsigned char *)(m + 1);
        memcpy(m->data, q->d, (size_t)q->n);
        m->size = q->n;
        m->peer.type = 16, m->peer.cb_size = 8, m->peer.u.steam_id64 = q->from;
        m->release = release;
        out[k++] = m;
        memmove(ready_q, ready_q + 1, sizeof ready_q[0] * (size_t)(nready - 1));
        nready--;
    }
    munlock();
    return k;
}
EXPORT bool SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser(void *self, const Identity *who) {
    (void)self;
    if (!who || who->type != 16) return false;
    mlock();
    accept_locked(who->u.steam_id64);
    munlock();
    fprintf(stderr, "[steam-mock] session accepted\n");
    return true;
}
EXPORT bool SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser(void *self, const Identity *who) {
    (void)self;
    if (!who) return false;
    mlock();
    for (int i = 0; i < PEERS; i++) {
        if (accepted[i] == who->u.steam_id64) accepted[i] = 0;
        if (requested[i] == who->u.steam_id64) requested[i] = 0;
    }
    munlock();
    return true;
}
EXPORT void SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess(void *self) { (void)self; }
EXPORT int SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus(void *self, void *details) { (void)self, (void)details; return 100; }
EXPORT uint64_t SteamAPI_ISteamUser_GetSteamID(void *self) { (void)self; return my_id; }

// ---- friends and rich presence
static uint64_t friend_at(int i) {
    const char *e = getenv("STEAM_MOCK_FRIENDS");
    for (int k = 0; e && *e; k++) {
        uint64_t id = strtoull(e, NULL, 10);
        if (k == i) return id;
        e = strchr(e, ',');
        if (e) e++;
    }
    return 0;
}
EXPORT const char *SteamAPI_ISteamFriends_GetPersonaName(void *self) { (void)self; return "Mock player"; }
EXPORT int SteamAPI_ISteamFriends_GetFriendCount(void *self, int flags) {
    (void)self, (void)flags;
    int n = 0;
    while (friend_at(n)) n++;
    return n;
}
EXPORT uint64_t SteamAPI_ISteamFriends_GetFriendByIndex(void *self, int i, int flags) { (void)self, (void)flags; return friend_at(i); }
EXPORT const char *SteamAPI_ISteamFriends_GetFriendPersonaName(void *self, uint64_t id) {
    (void)self;
    static char b[64];
    snprintf(b, sizeof b, "Mock friend %u", (unsigned)(id % 1000));
    return b;
}
static void rp_path(uint64_t id, char *out, size_t cap) {
    const char *d = getenv("STEAM_MOCK_DIR");
    snprintf(out, cap, "%s/%llu.rp", d && *d ? d : ".", (unsigned long long)id);
}
EXPORT const char *SteamAPI_ISteamFriends_GetFriendRichPresence(void *self, uint64_t id, const char *key) {
    (void)self;
    static char v[256];
    v[0] = 0;
    char p[600], line[300];
    rp_path(id, p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return v;
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            snprintf(v, sizeof v, "%s", line + kl + 1);
            v[strcspn(v, "\r\n")] = 0;
        }
    fclose(f);
    return v;
}
EXPORT void SteamAPI_ISteamFriends_RequestFriendRichPresence(void *self, uint64_t id) { (void)self, (void)id; }
static char rp_keys[8][64], rp_vals[8][256];
static void rp_write(void) {
    char p[600];
    rp_path(my_id, p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < 8; i++) if (rp_keys[i][0] && rp_vals[i][0]) fprintf(f, "%s=%s\n", rp_keys[i], rp_vals[i]);
    fclose(f);
}
EXPORT bool SteamAPI_ISteamFriends_SetRichPresence(void *self, const char *key, const char *val) {
    (void)self;
    mlock();
    int slot = -1;
    for (int i = 0; i < 8 && slot < 0; i++) if (!strcmp(rp_keys[i], key)) slot = i;
    for (int i = 0; i < 8 && slot < 0; i++) if (!rp_keys[i][0]) slot = i;
    if (slot >= 0) {
        snprintf(rp_keys[slot], sizeof rp_keys[slot], "%s", key);
        snprintf(rp_vals[slot], sizeof rp_vals[slot], "%s", val ? val : "");
        rp_write();
    }
    munlock();
    return slot >= 0;
}
EXPORT void SteamAPI_ISteamFriends_ClearRichPresence(void *self) {
    (void)self;
    mlock();
    memset(rp_keys, 0, sizeof rp_keys);
    char p[600];
    rp_path(my_id, p, sizeof p);
    remove(p);
    munlock();
}
