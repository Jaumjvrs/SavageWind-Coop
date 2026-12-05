// Part of runtime/coop_steam.c (included at its end): Steam in a helper process of its own. (2026-12-04, STEAMPROC)
//
// Steam shows a player in "Spacewar" (app 480) until the PROCESS that called SteamAPI_Init ends: SteamAPI_Shutdown does
// not end it (Steam's gameprocess_log.txt, 2026-12-04: shut down after 30 s, tracked until the game was closed 3 minutes
// later). So the game never loads Steam itself: it starts this program again with --coop-steam-helper while it hosts or
// joins over Steam (or lists the hosts to join), and ends it afterwards. The helper runs the code above (be_*); the two
// talk over loopback UDP, every message opening with a random token the game gave the helper:
//   token u64, type u8, then
//   game -> helper: 'P' state (u8 hosting, u8 list wanted; every 0.5 s), 'S' steam id u64 + datagram, 'Q' quit
//   helper -> game: 'R' u8 ok + text (repeated until the first 'P'), 'D' steam id u64 + datagram, 'L' a log line,
//                   'F' the friends who host (CoopSteamFriend[])
// SAVAGEWIND_COOP_STEAMPROC=0: the old way, Steam inside the game process.
#ifdef _WIN32
typedef SOCKET SpSocket;
#define SP_BAD INVALID_SOCKET
#define sp_close closesocket
typedef int SpLen;
#else
typedef int SpSocket;
#define SP_BAD (-1)
#define sp_close close
typedef socklen_t SpLen;
#endif
#define SP_HEAD 9
#define SP_MAX 4096
#define SP_FRIENDS 32

static SpSocket sp_open(uint16_t *port) {
    SpSocket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == SP_BAD) return s;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    SpLen al = sizeof a;
    int big = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&big, sizeof big);
    bool ok = !bind(s, (struct sockaddr *)&a, sizeof a) && !(getsockname)(s, (struct sockaddr *)&a, &al);
#ifdef _WIN32
    u_long nb = 1;
    ok = ok && !ioctlsocket(s, FIONBIO, &nb);
#else
    ok = ok && !fcntl(s, F_SETFL, O_NONBLOCK) && !fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
    if (!ok) { sp_close(s); return SP_BAD; }
    *port = ntohs(a.sin_port);
    return s;
}
static void sp_put(SpSocket s, const struct sockaddr_in *to, uint64_t token, char type, const void *a, int an,
                   const void *b, int bn) {
    unsigned char w[SP_MAX];
    if (an < 0 || bn < 0 || SP_HEAD + an + bn > SP_MAX) return;
    memcpy(w, &token, 8);
    w[8] = (unsigned char)type;
    if (an) memcpy(w + SP_HEAD, a, (size_t)an);
    if (bn) memcpy(w + SP_HEAD + an, b, (size_t)bn);
    (sendto)(s, (const char *)w, SP_HEAD + an + bn, 0, (const struct sockaddr *)to, sizeof *to);
}
// One message from loopback with our token: its length after the head, or -1 (none waiting). Others are skipped.
static int sp_get(SpSocket s, uint64_t token, unsigned char w[SP_MAX], struct sockaddr_in *from) {
    for (int k = 0; k < 64; k++) {
        SpLen fl = sizeof *from;
        int n = (int)recvfrom(s, (char *)w, SP_MAX, 0, (struct sockaddr *)from, &fl);
        if (n < 0) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAECONNRESET) continue;  // (the other end's port closed: not an end of ours)
#endif
            return -1;
        }
        if (n >= SP_HEAD && !memcmp(w, &token, 8) && from->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) return n - SP_HEAD;
    }
    return -1;
}

// ---------------------------------------------------------------- the helper process
static SpSocket sph_sock = SP_BAD;
static struct sockaddr_in sph_game;
static uint64_t sph_token;
static void sph_log(const char *line) { sp_put(sph_sock, &sph_game, sph_token, 'L', line, (int)strlen(line), NULL, 0); }

int coop_steam_helper_main(int argc, char **argv) {  // --coop-steam-helper <port> <token> <the game's process id>
    if (argc < 5) return 2;
    uint16_t port;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return 2;
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(argv[4], NULL, 10));
    if (!parent) return 2;
#endif
    sph_token = strtoull(argv[3], NULL, 16);
    sph_game.sin_family = AF_INET;
    sph_game.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sph_game.sin_port = htons((uint16_t)atoi(argv[2]));
    if ((sph_sock = sp_open(&port)) == SP_BAD) return 2;
    steam_log_sink = sph_log;
    char why[160] = "";
    unsigned char ok = be_init(why, sizeof why);
    bool heard = false, hosting = false, quit = false;
    uint64_t said = 0, listed = 0, start = plat_now_ns();
    static unsigned char w[SP_MAX];
    while (!quit) {
        uint64_t t = plat_now_ns();
#ifdef _WIN32
        if (WaitForSingleObject(parent, 0) != WAIT_TIMEOUT) break;
#else
        if (getppid() != (pid_t)atoi(argv[4])) break;
#endif
        if (!heard) {
            if (t - start > 20000000000ull) break;
            if (t - said > 100000000ull) said = t, sp_put(sph_sock, &sph_game, sph_token, 'R', &ok, 1, why, (int)strlen(why));
        }
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(sph_sock, &fds);
        struct timeval tv = {0, 1000};  // (Steam's messages are polled)
        select((int)sph_sock + 1, &fds, NULL, NULL, &tv);
        struct sockaddr_in from;
        int n;
        for (int k = 0; k < 256 && !quit && (n = sp_get(sph_sock, sph_token, w, &from)) >= 0; k++) {
            const unsigned char *d = w + SP_HEAD;
            if (w[8] == 'Q') quit = true;
            else if (w[8] == 'P' && n == 2) {
                heard = true;
                if (!ok) quit = true;
                else if ((d[0] != 0) != hosting) be_set_hosting(hosting = d[0] != 0);
                if (ok && d[1] && plat_now_ns() - listed > 1000000000ull) {
                    listed = plat_now_ns();
                    static CoopSteamFriend f[SP_FRIENDS];
                    memset(f, 0, sizeof f);
                    int nf = be_hosts(f, SP_FRIENDS);
                    sp_put(sph_sock, &sph_game, sph_token, 'F', f, nf * (int)sizeof f[0], NULL, 0);
                }
            } else if (w[8] == 'S' && n > 8 && ok) {
                uint64_t id;
                memcpy(&id, d, 8);
                be_send(be_addr_of(id), d + 8, n - 8);
            }
        }
        if (!ok || quit) continue;
        be_poll();
        uint32_t ip;
        static unsigned char m[2048];
        for (int k = 0; k < 256 && (n = be_recv(m, (int)sizeof m, &ip)) >= 0; k++)
            if (n <= (int)sizeof m) sp_put(sph_sock, &sph_game, sph_token, 'D', &peer_id[ip & 0xFFu], 8, m, n);
    }
    if (ok) be_session_end();  // (sessions closed, rich presence cleared, Steam shut down)
    return 0;
}

// ---------------------------------------------------------------- the game's side
static pthread_mutex_t sp_mx = PTHREAD_MUTEX_INITIALIZER;
static SpSocket sp_sock = SP_BAD;
static uint64_t sp_token;
static struct sockaddr_in sp_helper;  // (sin_port 0: not heard yet)
static bool sp_ready, sp_hosting, sp_session;
static char sp_error[160];
static uint64_t sp_fail_ns, sp_list_ns, sp_ping_ns, sp_peer[PEERS + 1];
static CoopSteamFriend sp_friends[SP_FRIENDS];
static int sp_nfriends;
// datagrams taken while the socket was read for something else (a ring; the net thread empties it)
#define SP_QUEUE 512
static struct { uint32_t ip; int len; unsigned char data[2048]; } *sp_queue;
static unsigned sp_qr, sp_qw;
#ifdef _WIN32
static HANDLE sp_proc;
#else
static pid_t sp_proc;
#endif

static bool sp_on(void) {
    static int on = -1;
    if (on < 0) on = !(getenv("SAVAGEWIND_COOP_STEAMPROC") && !strcmp(getenv("SAVAGEWIND_COOP_STEAMPROC"), "0"));
    return on;
}
static bool sp_alive(void) {
    if (!sp_proc) return false;
#ifdef _WIN32
    if (WaitForSingleObject(sp_proc, 0) == WAIT_TIMEOUT) return true;
    CloseHandle(sp_proc);
#else
    if (waitpid(sp_proc, NULL, WNOHANG) == 0) return true;
#endif
    sp_proc = 0;
    return false;
}
static bool sp_spawn(uint16_t port) {
#ifdef _WIN32
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 128];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    swprintf(cmd, MAX_PATH + 128, L"\"%ls\" --coop-steam-helper %u %llx %lu", exe, port, (unsigned long long)sp_token,
             GetCurrentProcessId());
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    sp_proc = pi.hProcess;
    return true;
#elif defined(__linux__)
    char a[3][32];
    snprintf(a[0], 32, "%u", port);
    snprintf(a[1], 32, "%llx", (unsigned long long)sp_token);
    snprintf(a[2], 32, "%d", (int)getpid());
    char *av[] = {"/proc/self/exe", "--coop-steam-helper", a[0], a[1], a[2], NULL};
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0) return false;
    exe[n] = 0;
    av[0] = exe;
    // (0.4.0 Linux build: posix_spawn_file_actions_addclosefrom_np needs _GNU_SOURCE and glibc 2.34, and a player's
    // older glibc would refuse to start the game: not used; the helper inherits the game's descriptors, harmless)
    extern char **environ;
    pid_t pid;
    int rc = posix_spawn(&pid, exe, NULL, NULL, av, environ);
    if (rc) return false;
    sp_proc = pid;
    return true;
#else
    (void)port;
    return false;
#endif
}
static void sp_stop(const char *why) {  // (lock held)
    bool was = sp_alive();
    if (was) {
        if (sp_helper.sin_port) sp_put(sp_sock, &sp_helper, sp_token, 'Q', NULL, 0, NULL, 0);
        for (int i = 0; i < 100 && sp_alive(); i++) {
            struct timespec ts = {0, 20000000};
            nanosleep(&ts, NULL);
        }
        if (sp_alive()) {
#ifdef _WIN32
            TerminateProcess(sp_proc, 1);
            WaitForSingleObject(sp_proc, 2000);
            CloseHandle(sp_proc);
#else
            kill(sp_proc, SIGKILL);
            waitpid(sp_proc, NULL, 0);
#endif
            sp_proc = 0;
        }
        LOG("[coop] steam: helper ended (%s; Steam no longer shows us in game)\n", why);
    }
    if (sp_sock != SP_BAD) sp_close(sp_sock);
    sp_sock = SP_BAD;
    sp_ready = false;
    sp_helper.sin_port = 0;
    sp_nfriends = 0;
    sp_qr = sp_qw = 0;
}
static bool sp_begin(void) {  // (lock held) the helper started, or already running
    if (sp_alive()) return true;
    uint64_t t = plat_now_ns();
    if (sp_sock != SP_BAD) {  // (it ended by itself)
        if (sp_ready) LOG("[coop] steam: the helper ended by itself\n"), sp_fail_ns = t;
        sp_stop("gone");
    }
#ifdef _WIN32
    static bool wsa_up;
    WSADATA wsa;
    if (!wsa_up && WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
    wsa_up = true;
#endif
    uint16_t port = 0;
    if (!sp_queue) sp_queue = malloc(SP_QUEUE * sizeof *sp_queue);
    sp_error[0] = 0;
    sp_sock = sp_open(&port);
    // (any process of this PC may send to the socket: the token keeps a stranger's datagrams out)
    sp_token = (t * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)(uintptr_t)&t << 17) ^ ((uint64_t)port << 48) ^ (uint64_t)time(NULL);
    if (!sp_queue || sp_sock == SP_BAD || !sp_spawn(port)) {
        snprintf(sp_error, sizeof sp_error, "the Steam helper could not start");
        LOG("[coop] steam: %s\n", sp_error);
        if (sp_sock != SP_BAD) sp_close(sp_sock);
        sp_sock = SP_BAD;
        sp_fail_ns = t;
        return false;
    }
    return true;
}
static uint32_t sp_addr(uint64_t id) {  // (as addr_of_locked: our own table)
    int free_n = 0;
    for (int n = 1; n <= PEERS; n++) {
        if (sp_peer[n] == id) return COOP_STEAM_FAKE_NET | (uint32_t)n;
        if (!sp_peer[n] && !free_n) free_n = n;
    }
    if (!free_n) return 0;
    sp_peer[free_n] = id;
    return COOP_STEAM_FAKE_NET | (uint32_t)free_n;
}
static void sp_ping(void) {
    unsigned char st[2] = {sp_hosting, sp_list_ns && !sp_session};
    sp_ping_ns = plat_now_ns();
    if (sp_helper.sin_port) sp_put(sp_sock, &sp_helper, sp_token, 'P', st, 2, NULL, 0);
}
static void sp_pump(void) {  // (lock held) everything the helper sent; a ping when due
    if (sp_sock == SP_BAD) return;
    static unsigned char w[SP_MAX];
    struct sockaddr_in from;
    int n;
    for (int k = 0; k < 1024 && (n = sp_get(sp_sock, sp_token, w, &from)) >= 0; k++) {
        const unsigned char *d = w + SP_HEAD;
        if (w[8] == 'R' && n >= 1 && !sp_ready && !sp_error[0]) {
            sp_helper = from;
            sp_ready = d[0] != 0;
            if (!sp_ready) {
                snprintf(sp_error, sizeof sp_error, "%.*s", n - 1, n > 1 ? (const char *)d + 1 : "");
                if (!sp_error[0]) snprintf(sp_error, sizeof sp_error, "Steam did not start");
                sp_fail_ns = plat_now_ns();
            }
            sp_ping();
        } else if (w[8] == 'L') {
            LOG("%.*s", n, (const char *)d);
        } else if (w[8] == 'F' && n % (int)sizeof sp_friends[0] == 0 && n <= (int)sizeof sp_friends) {
            memcpy(sp_friends, d, (size_t)n);
            sp_nfriends = n / (int)sizeof sp_friends[0];
            for (int i = 0; i < sp_nfriends; i++) sp_friends[i].name[sizeof sp_friends[i].name - 1] = 0;
        } else if (w[8] == 'D' && n > 8 && n - 8 <= (int)sizeof sp_queue[0].data && sp_qw - sp_qr < SP_QUEUE) {
            uint64_t id;
            memcpy(&id, d, 8);
            uint32_t ip = id_plausible(id) ? sp_addr(id) : 0;
            if (!ip) continue;
            sp_queue[sp_qw % SP_QUEUE].ip = ip;
            sp_queue[sp_qw % SP_QUEUE].len = n - 8;
            memcpy(sp_queue[sp_qw % SP_QUEUE].data, d + 8, (size_t)(n - 8));
            sp_qw++;
        }
    }
    if (sp_ready && plat_now_ns() - sp_ping_ns > 500000000ull) sp_ping();
}

bool coop_steam_init(char *err, size_t cap) {
    if (!sp_on()) return be_init(err, cap);
    pthread_mutex_lock(&sp_mx);
    bool up = sp_begin();
    for (uint64_t t = plat_now_ns(); up && !sp_ready && !sp_error[0];) {
        sp_pump();
        if (sp_ready || sp_error[0]) break;
        if (!sp_alive() || plat_now_ns() - t > 15000000000ull) snprintf(sp_error, sizeof sp_error, "the Steam helper did not answer");
        struct timespec ts = {0, 10000000};
        nanosleep(&ts, NULL);
    }
    bool ok = sp_ready;
    if (!ok) {
        if (err && cap) snprintf(err, cap, "%s", sp_error);
        sp_stop("Steam is not available");
    }
    pthread_mutex_unlock(&sp_mx);
    return ok;
}
bool coop_steam_ready(void) {
    if (!sp_on()) return be_ready();
    pthread_mutex_lock(&sp_mx);
    bool r = sp_ready;
    pthread_mutex_unlock(&sp_mx);
    return r;
}
uint32_t coop_steam_addr_of(uint64_t id) {
    if (!sp_on()) return be_addr_of(id);
    pthread_mutex_lock(&sp_mx);
    uint32_t a = id_plausible(id) ? sp_addr(id) : 0;
    pthread_mutex_unlock(&sp_mx);
    return a;
}
int coop_steam_send(uint32_t ip, const void *buf, int len) {
    if (!sp_on()) return be_send(ip, buf, len);
    int r = -1;
    uint32_t n = ip & 0xFFu;
    pthread_mutex_lock(&sp_mx);
    if (sp_ready && coop_steam_is_fake(ip) && n >= 1 && n <= PEERS && sp_peer[n] && len >= 0) {
        sp_put(sp_sock, &sp_helper, sp_token, 'S', &sp_peer[n], 8, buf, len);
        r = len;
    }
    pthread_mutex_unlock(&sp_mx);
    return r;
}
int coop_steam_recv(unsigned char *buf, int cap, uint32_t *from) {
    if (!sp_on()) return be_recv(buf, cap, from);
    int r = -1;
    pthread_mutex_lock(&sp_mx);
    if (sp_qr != sp_qw) {
        r = sp_queue[sp_qr % SP_QUEUE].len;
        *from = sp_queue[sp_qr % SP_QUEUE].ip;
        memcpy(buf, sp_queue[sp_qr % SP_QUEUE].data, (size_t)(r < cap ? r : cap));
        sp_qr++;
    }
    pthread_mutex_unlock(&sp_mx);
    return r;
}
void coop_steam_poll(void) {
    if (!sp_on()) { be_poll(); return; }
    pthread_mutex_lock(&sp_mx);
    // (the helper went mid-session, e.g. Steam was closed: a new one every 10 s until Steam is back)
    if (sp_session && !sp_alive() && plat_now_ns() - sp_fail_ns > 10000000000ull) sp_begin();
    sp_pump();
    pthread_mutex_unlock(&sp_mx);
}
void coop_steam_set_hosting(bool on) {
    if (!sp_on()) { be_set_hosting(on); return; }
    pthread_mutex_lock(&sp_mx);
    sp_hosting = on;
    sp_ping();
    pthread_mutex_unlock(&sp_mx);
}
void coop_steam_session_begin(void) {
    if (!sp_on()) { be_session_begin(); return; }
    pthread_mutex_lock(&sp_mx);
    sp_session = true;
    pthread_mutex_unlock(&sp_mx);
}
void coop_steam_session_end(void) {
    if (!sp_on()) { be_session_end(); return; }
    pthread_mutex_lock(&sp_mx);
    sp_session = sp_hosting = false;
    sp_list_ns = 0;
    sp_stop("the session ended");
    memset(sp_peer, 0, sizeof sp_peer);
    pthread_mutex_unlock(&sp_mx);
}
void coop_steam_idle(void) {
    if (!sp_on()) { be_idle(); return; }
    if (pthread_mutex_trylock(&sp_mx)) return;  // (each frame: never waits)
    if (!sp_session && sp_sock != SP_BAD) {
        sp_pump();
        if (sp_error[0]) sp_stop("Steam is not available");
        else if (plat_now_ns() - sp_list_ns > 10000000000ull) sp_list_ns = 0, sp_stop("the list of hosts was closed");
    }
    pthread_mutex_unlock(&sp_mx);
}
int coop_steam_hosts(CoopSteamFriend *out, int max) {  // (never waits: the list fills in once the helper answers)
    if (!sp_on()) return be_init(NULL, 0) ? be_hosts(out, max) : 0;
    pthread_mutex_lock(&sp_mx);
    uint64_t t = plat_now_ns();
    sp_list_ns = t;
    if (!sp_alive() && (!sp_fail_ns || t - sp_fail_ns > 15000000000ull)) sp_begin();
    sp_pump();
    int n = sp_nfriends < max ? sp_nfriends : max;
    memcpy(out, sp_friends, (size_t)n * sizeof out[0]);
    pthread_mutex_unlock(&sp_mx);
    return n;
}
