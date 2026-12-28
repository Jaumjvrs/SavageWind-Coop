// Part of runtime/coop.c (included there, same translation unit).
// Everything this game keeps about ONE other player: their avatar and all that goes with it (gear, clothes, horse, effects,
// sounds, collision body). Each player has a PlayerState of their own: rp_partner for the world partner, multi_ctx[] for
// the others (coop/multi.inc). The avatar code reaches it through rp, so it serves every player without knowing which.
//
// Something new that is remembered per player goes in here. A plain static in the avatar code is shared by all of them.

#define ASTREE_N (COOP_AS_SLOTS * COOP_AS_LAYERS)
#define ASTREE_TARGETS (1 + COOP_ARMOR_SLOTS)
#define EAR_TARGETS 2        // the avatar, its head armor puppet
#define EAR_ROWS 160
#define HORSE_PARTS 4        // body, mane, saddle, reins
#define CYC_BONES 3          // (coop/cyclefx.inc) Wheel_F, Wheel_R, Handle
#define FIK_N 7
#define HN_N 5

// One actor of ours beside an avatar: a weapon, a piece of armor, a sound or effect carrier.
struct Pup { uint64_t actor, unit, retry_ns; uint32_t id, area; unsigned frames; bool said; uint8_t bow_pose; char name[48]; uint64_t bind; };  // (bind: HAIRBIND)
// The bind of a held item to the avatar's hand.
struct WBind { uint64_t mem, actor; bool connected; float off[12], prev_off[12], prev_bone[12]; bool have_prev; unsigned n; };
// An actor's effect (or sound) properties, found by name.
struct FxMap { uint64_t ui; int idx[COOP_FX_PROPS]; int type[COOP_FX_PROPS]; int found; };
// One bone modifier of ours, with the matrix it wrote last.
struct RagNode { uint64_t node; bool on, failed; float d[12]; bool have_d; };

typedef struct PlayerState {
    // coop/avatar.inc
    struct {
        uint64_t actor;
        unsigned frames;     // since it was created
        uint64_t retry_ns;   // no new attempt before this
        float pos[3], yaw;   // drawn (smoothed toward the received state)
        int anim;            // COOP_ANIM_* playing, -1: none yet
        int look;            // (104; 109) the partner's look this figure was made for (0: Link's figure)
        uint32_t area;       // the area it was created in (a stage load deletes it)
        uint64_t unit;       // its proc unit and id when created (avatar_alive: the game's handle test)
        uint32_t unit_id;
        char as[32];         // the AS it plays in slot 0
        uint8_t anim_seq;    // (protocol 19) action sequence counter
        int anim_upper;      // (protocol 22) COOP_ANIM_UPPER_* playing, 0: none
        uint8_t anim_upper_seq; // (protocol 22) upper action sequence counter
        char as_upper[32];   // (protocol 22) the AS it plays in slot 1
        char as_face[40];    // (protocol 25) the face AS it plays in slot 3
        float mtx_prev[12];  // its matrix before this frame's move (the one its bones were last computed with)
        bool have_prev;
        bool dressed, shown; // (DRESSED) every clothes puppet it wants is there and posed; it was put in sight since
        uint64_t born_ns;
    } avatar;

    // coop/astree.inc
    struct {
        bool active;                 // the avatar plays the trees now
        uint16_t as[ASTREE_N];       // what the avatar plays per slot / layer
        uint8_t seq[ASTREE_N];
        CoopAsTree rx;               // the inputs it gets (also written again after the NPC's own update, hook below)
        volatile uint64_t targets[ASTREE_TARGETS];  // the avatar and its armor puppets (read by the hook)
        volatile int have;
        volatile unsigned hook_hits;
        const char *clip_seen[ASTREE_TARGETS][COOP_AS_SLOTS][COOP_AS_LAYERS];
        uint8_t clip_check[ASTREE_TARGETS][COOP_AS_SLOTS][COOP_AS_LAYERS], clip_replayed[ASTREE_TARGETS][COOP_AS_SLOTS][COOP_AS_LAYERS];
        const char *clip_back[ASTREE_TARGETS][COOP_AS_SLOTS][COOP_AS_LAYERS];
        struct { bool active, had; uint8_t seq, kind; uint64_t start_ns; } eat;  // (protocol 81, coop/eat.inc)
        struct { const char *as; bool seen, done; uint16_t face; uint8_t miss; } idf;  // (idlehair) the idle fidget the avatar plays for the sender
    } astree;
    struct { uint16_t as; uint8_t seq, replays, ended_frames; bool idle; } astree_end;
    unsigned astree_charge_lv;                         // (protocol 47) the partner's last charge level (grass.inc)
    struct NodePosAvatar {
        int choice;
        uint64_t at_ns;
        bool seen;
        unsigned probe;
    } nodepos_avatar;

    // coop/avatar.inc
    struct Pup gear_pup[COOP_GEAR_COUNT], armor_pup[COOP_ARMOR_SLOTS], held_pup[COOP_HELD_ITEMS];
    struct { uint64_t actor; uint32_t id; int frames; bool fired; } gtail;
    struct {
        uint64_t start_ns;
        bool was, lit;
        unsigned shown;
        int tint, tint_frames;
        uint64_t tint_actor, tint_armors[COOP_ARMOR_SLOTS];
        uint8_t tint_stains[COOP_ARMOR_SLOTS];  // (104) the partner's real armor dyes last applied (armor_real_stain)
    } hurt_flash;
    char outfit_done[COOP_ARMOR_SLOTS * 48];
    bool armor_resync;  // a new armor puppet is ready: replay the avatar's AS on everyone (same phase)
    struct Pup glidefx_pup;
    struct {
        struct Pup p[2];
        float rel[2][12], last[2][12];
        bool rel_ok[2], have_last[2];
        unsigned said;
    } pouch;
    struct {
        uint64_t mem;                 // 2 targets x 2 accessors, then the bone names (SafeStrings + text)
        uint64_t acc[EAR_TARGETS];    // each target's accessor pair now (a fresh block per actor, see ears_attach)
        uint64_t actor[EAR_TARGETS];  // what each pair is registered on
        unsigned id[EAR_TARGETS];     // (its actor id: a new actor at the same address gets new accessors)
        int rows;                     // coop_ear_rotate.txt: armor name -> degrees
        struct { char name[40]; float deg[3]; } row[EAR_ROWS];
        char shown[40];
    } ears;

    // coop/horse.inc
    struct {
        struct Pup p[HORSE_PARTS];
        uint8_t as[COOP_HORSE_SLOTS], seq[COOP_HORSE_SLOTS];
        bool ready[HORSE_PARTS];            // (playing the horse's AS: replay all when one becomes ready)
        float pos[3], rot[9], rel[12];
        bool placed, rel_have, riding;
        float mtx_prev[12];
        bool have_prev;
        CoopHorse rx;
        volatile uint64_t targets[HORSE_PARTS];
        volatile int have;
        char want[HORSE_PARTS][48];
        bool want_ok[HORSE_PARTS];
        int kind;                           // MOUNT_* of the shown body (from its name)
        struct {                            // (coop/cyclefx.inc) the Master Cycle puppet's wheels / handlebar
            uint64_t actor, node[CYC_BONES];
            bool on[CYC_BONES], failed[CYC_BONES], axis_ok[CYC_BONES], have_prev, fake_have;
            float axis[CYC_BONES][3], spin_f, spin_r, steer, prev[12], fake[12];
            float done[CYC_BONES], h0[2], steer_seen;  // (angle already applied per bone; handle rest direction)
        } cyc;
    } hr;

    // coop/ragdoll.inc
    struct {
        uint64_t actor;                         // the avatar these nodes are for
        struct RagNode n[COOP_POSE_BONES];
        int parent[COOP_POSE_BONES];            // list index of the nearest listed ancestor, -1 = the actor frame
        bool parents_done;
        float w;                                // blend weight 0..1
        float q[COOP_POSE_BONES][4], root[3];   // smoothed target
        uint32_t mask;
        bool have_target;
        uint64_t last_ns;
    } rag;
    struct { uint64_t actor; uint64_t node[COOP_POSE_BONES]; bool on[COOP_POSE_BONES], failed[COOP_POSE_BONES]; } rag_pup[COOP_ARMOR_SLOTS];

    // coop/aim.inc
    struct {
        uint64_t node, actor;  // our modifier (guest memory, fresh per avatar actor) and the actor it is on (0 = none)
        bool on;               // linked into actor's list
        float pitch, yaw;      // smoothed degrees
        float az;              // smoothed degrees: on horseback (no yaw) the pitch axis turned toward the aim
        float d[12];           // the D written last (have_d: applied since: the bone as read carries it)
        bool have_d;
        uint64_t last_ns;
    } aim;
    struct { uint64_t node, actor; bool on, failed; } aim_pup[COOP_ARMOR_SLOTS];

    // coop/avatarfx.inc
    struct FxMap fx_avatar_map;
    struct { uint64_t h, actor; bool on; float prev[3], fwd[2]; unsigned said; } rip;
    uint64_t rip_water_set;  // (the avatar we marked as in the water)
    struct { uint64_t h[2], actor; uint16_t as; uint8_t seq, active; bool charged; unsigned said; } wfx;

    // coop/avatarsnd.inc
    struct Pup step_pup;
    struct FxMap snd_avatar_map;
    struct {
        float floor[2];  // per foot: its lowest ankle height above the avatar's root lately
        bool up[2];      // lifted since its last step
        uint64_t last_ns[2], land_ns;
        float prev_pos[3];
        uint64_t prev_ns;
        unsigned fired;
    } steps;

    // coop.c
    struct {
        uint64_t avatar_last_ns;                                        // avatar_frame
        float lead_y, lead_vy; uint64_t lead_ns; bool lead_have;        // avatar_frame (vertical lead, 2026-11-21)
        bool uw_zeroed[1 + COOP_ARMOR_SLOTS]; uint64_t uw_was[1 + COOP_ARMOR_SLOTS];  // astree_upper_weight
        bool ha_set[1 + COOP_ARMOR_SLOTS]; uint64_t ha_was[1 + COOP_ARMOR_SLOTS];     // astree_horse_aim
        float ha_w01_was[1 + COOP_ARMOR_SLOTS];
        float rh_last[3]; bool rh_have_last;                            // horse_reins_hands
        uint64_t hf_twin_ns; bool hf_twin; uint64_t hf_last_ns;         // horse_frame
        uint8_t hf_shown_coat, hf_shown_socks; unsigned hf_tick;
        unsigned cf_last; bool cf_armed; uint8_t cf_seq_was; uint64_t cf_h;  // charge_fx
        uint64_t rp_refire_ns;                                          // ripple_frame
        bool fx_swim_fix;                                               // avatarfx.inc (per avatar)
        bool fx_wade;                                                   // avatarfx.inc: the partner wades (WADE)
        float fx_wade_last; uint64_t fx_wade_ns;                        // avatarfx.inc: last wading depth, when seen
        struct { uint64_t actor; bool swim; unsigned splashes; float vmin; uint64_t vmin_t; int vhold; uint32_t vbits; } af_s;  // avatarfx_frame
        struct { float vprev, vmin, land_v; uint64_t vmin_t, land_t, jump_t; unsigned n; bool land_pend; } af_w;  // avatarfx.inc wadesplash_frame
        uint16_t st_was_as; uint8_t st_was_seq;                         // steps_frame
        uint16_t sw_was[2]; uint8_t sw_was_seq[2]; int sw_was_anim; uint8_t sw_was_anim_seq;  // swings_frame
        uint16_t gs_was[COOP_AS_SLOTS * COOP_AS_LAYERS]; uint8_t gs_was_seq[COOP_AS_SLOTS * COOP_AS_LAYERS];  // gearsnd_frame
        int gs_was_up; uint8_t gs_was_up_seq; uint64_t gs_ns[4];
        uint64_t as_ns[4], glide_h; bool gliding;                       // actsnd_frame (PARTNERSND2)
        uint16_t ac_was[COOP_AS_SLOTS * COOP_AS_LAYERS]; uint8_t ac_was_seq[COOP_AS_SLOTS * COOP_AS_LAYERS];
        bool mg_on, mg_moving; float mg_tip[3]; uint64_t mg_h, mg_move_h, mg_ns, mg_still_ns;  // magne_snd_frame (PARTNERSND3)
        uint8_t es_seq; bool es_had; int es_next; uint64_t es_start_ns, es_end_ns; uint8_t es_kind;  // eat_snd_frame
        float cl_prev[4][3], cl_peak[4]; uint64_t cl_ns[4], cl_prev_ns; bool cl_have;
        int ss_was; uint64_t ice_h, fire_h, shock_h, shock_end_ns;                                           // status_frame
        uint32_t status_unit; bool fire_shown, ice_shown;
    } avl;

    // coop/objects.inc
    struct {
        uint64_t actor, bactor, rb, body, look_ns;  // (actor: the avatar; bactor: its body actor Dm_CoopBody)
        bool on, parked, said;
        float last[3], rs_last[3];  // (the avatar's drawn position, and the last received one)
        bool rs_have;
        uint64_t last_ns, off_until_ns, soft_until_ns;  // (soft: JUMPSOFT)
    } col;
    struct Pup body_pup;
    struct { uint64_t bactor, rb, body, look_ns, last_ns, off_until_ns; bool on, parked, said; float last[3]; } hcol;
    struct Pup hbody_pup;

    // coop/grass.inc
    struct {
        uint8_t seq;
        bool have_prev;
        float tip_prev[3];
        unsigned cuts, said, rustles, rustle_said;
        char no_cut_said[32];
    } grass;

    // coop/magbeam.inc
    struct {
        uint64_t handle;  // reusable guest return buffer, two words
        uint64_t retry_ns;
        bool showing;
    } magbeam;

    // coop/stasisfx.inc
    struct {
        uint64_t handles;  // 16-byte start handle followed by the 32-byte effect pair for the arrow
        uint32_t hash, area;
        uint16_t serial;
        unsigned chain_wait;
        bool chain_started;
        uint64_t retry_ns;
        CoopStasisFx arrow;
    } stasisfx;

    // coop/champ.inc
    struct {
        uint64_t mem;     // 5 effect handles of 0x20 (hle_alloc: never freed, kept over a multi context reset)
        uint64_t actor;
        bool on[4], init;
        uint8_t count;
        uint16_t use_was;
        uint64_t retry_ns[4];
        unsigned said;
    } champ;

    // coop/fire.inc
    struct { uint64_t h, actor, retry_ns; uint32_t id; int kind, want; uint8_t tries; bool playing; unsigned said; } fire_torch;

    // coop/grip.inc
    struct {
        uint64_t actor, last_ns, said_ns;
        float w;       // blend weight 0..1
        float q[4];    // the full turn (before blending), kept while blending out
        bool have_q;
        float d[12];   // the D written last on the avatar (the bone as read carries it)
        bool have_d;
    } grip;
    struct { uint64_t node, actor; bool on, failed; } grip_node[1 + COOP_ARMOR_SLOTS];  // [0] avatar, [1..] armor

    // coop/avatar.inc
    struct { struct Pup pup; uint64_t h; bool on; } boltfx;
    struct Pup quiver_pup;  // (QUIVER, gear_frame)
    struct Pup nock_pup;  // (NOCK, gear_frame)
    bool upper_hold_in_hand;  // (HOLDUPPER) set by gear_frame, read by coop/astree.inc astree_upper_weight
    struct WBind wbinds[3];

    // coop/footik.inc
    struct {
        uint64_t actor;
        struct RagNode n[FIK_N];
        struct { uint64_t actor; uint64_t node[FIK_N]; bool on[FIK_N], failed[FIK_N]; } pup[COOP_ARMOR_SLOTS];
        float w, o[2], tilt[2];
        float last_target[2];     // (log) the ankle heights aimed at last frame
        bool have_last;
        uint64_t last_ns, log_ns;
        uint64_t ray_mem;
    } fik;

    // coop/ragdoll.inc
    struct { uint64_t actor; uint32_t id; struct RagNode n[HN_N]; float dprev[HN_N][12]; bool have_prev[HN_N]; } hn;

    // coop/avatar.inc
    struct { uint64_t actor, h; bool on; } chemfx;

    // coop/avatarsnd.inc
    struct Pup magne_snd_pup, eat_snd_pup;

    // coop/avatar.inc
    struct { CoopGear shown[COOP_GEAR_COUNT]; uint8_t held_n[COOP_GEAR_COUNT]; } gearlag;
} PlayerState;

// A player nothing is known of yet.
#define PLAYER_FRESH {.avl = {.sw_was_anim = -1}, .nodepos_avatar = {.choice = -1}, .ears = {.rows = -1}}

static PlayerState rp_partner = PLAYER_FRESH;  // the world partner
// The player being worked on. The partner, except on the game thread while multi_run does another player. Every thread has
// its own rp: the game's worker threads, which call our hooks at any time, always see the partner.
static _Thread_local PlayerState *rp = &rp_partner;
