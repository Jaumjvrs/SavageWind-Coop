// Co-op networking (experimental): one UDP link between two game instances, each sending its player's state and
// receiving the other's. Off unless SAVAGEWIND_COOP_PORT or SAVAGEWIND_COOP_PEER is set.
//
//   SAVAGEWIND_COOP_PORT=<port>      UDP port to listen on (default 47000 when only the peer is given: any port)
//   SAVAGEWIND_COOP_PEER=<ip>:<port> where the other instance listens. Without it this side waits and answers whoever
//                                    sends to it first (the host: only the guest needs the host's address, e.g. its
//                                    Tailscale IP).
//   SAVAGEWIND_COOP_SIM=<delay ms>[,<jitter ms>[,<loss %>]]   (tests only) a bad network on the receiving side:
//                                    each packet is lost with that chance, else held for delay +- jitter ms (so
//                                    some arrive out of order), e.g. 150,50,10. Set it on both sides for both ways.
//
// A thread sends the local snapshot (written by the game thread, coop_net_set_local) 20 times a second and keeps the
// newest valid packet from the peer (coop_net_get_remote). Packets carry a sequence number; older ones are dropped.
// Nothing here touches guest memory.
#include <stdarg.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET CoopSocket;
#define COOP_BAD_SOCKET INVALID_SOCKET
#define coop_close closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>
typedef int CoopSocket;
#define COOP_BAD_SOCKET (-1)
#define coop_close close
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "coop_net.h"
#include "coop_switch.h"
#include "coop_upnp.h"
#include "coop_steam.h"
#include "rt.h"

#define COOP_MAGIC 0x4f435753u  // "SWCO"
#define COOP_VERSION 130 // (130: BOSSFX dedicated "SWCX" datagram (CoopFxPacket 196 B), ROOM "SWCM" datagram + ready bit in CoopNameEntry.tint bit 3, GONESESSION '?' query in CoopGone.flag[95], FARSHOT COOP_ARROW_FLY_GONE 3; 129: BEASTWP, reliable event COOP_EV_BEAST_WP 56 (GitHub #159: Dark Beast Ganon's open weak points); 128: SMALLKEY, an EV_ITEM named "SmallKey" after a share is the map's small-key count (GitHub #31: a shrine / Divine Beast chest key); an older game would put it in the pouch; 127: FOUNDRUPEES, an EV_ITEM named "CurrentRupee" after a share is wallet rupees (GitHub #131: a chest's rupee, a quest's pay); an older game would put it in the pouch; 126: EWLOOSE, reliable event COOP_EV_ENEMY_WEAPON_REST 55 (GitHub #111 bug 4: where an enemy's weapon lies that fell out of its hand, or that it holds it again); 125: TREELIVE, reliable event COOP_EV_TREE_LIVE 52 (trees still cut / damaged within 150 m of the sender); FRUITONE, reliable event COOP_EV_FRUIT 54 (a tree's fallen fruit); TREEDROP, CoopDrop flags TREE 4 / LIVE 8 (PR 106 by Witredd, 124 there); 124: ENEMYRAG, an eleventh datagram kind "SWCD" CoopEnemyPosePacket 432 B (GitHub #104: a dying or knocked-down (flag COOP_EPOSE_DOWN) enemy's ragdoll pose from the game that runs it, up to 2 enemies); 123: BOLTWARN, state packet aim_flags bit COOP_AIM_BOLTWARN 8 (#31-a: a storm warns the sender's own gear; the partner shows the sparks); 122: PING (120, reliable event COOP_EV_PING 50, #87: a spot pointed at with the scope) merged with STORYSPOT; 121: STORYSPOT, reliable event COOP_EV_STORYREQ 51 (#91: a shared cutscene's start matrix, so the other game's camera matches); 119: SWORDBOLT, reliable event COOP_EV_DROPBOLT 49 (#31: the host's storm warns / strikes a shared dropped item; the copy in the other game gets the same); 118: HOSTSAVE, host option bit COOP_SHARE_OPT_HOSTSAVE 0x80 in the name packet ("Host saves for everyone") and reliable event COOP_EV_HOSTSAVE 48 (the host saved / loads: the guests save / load the matching save); 117: LIVEWORLD, host option bit COOP_HOST_OPT2_LIVEWORLD 0x40 in the name packet (#70: the host's "Live world in menus" for everyone); 116: ONEWORLD, reliable events COOP_EV_GONE 46 (a placed enemy / breakable's "gone" game flag) and COOP_EV_ENEMY_WEAPON 47 (an enemy's weapon in slot 0/1, WEAPONSYNC), enemy flag COOP_ENEMY_NOTICED bit 20 (NOTICE); 115: MTUCHUNK, "SWCK" 2-part chunks of datagrams over 1160 B when a peer gets no full-size packets (issue #28, PR 55); 114: PARTYHUD, reliable event COOP_EV_VITALS 45 (issue #42: partners' hearts and stamina panel); 113: BULLETTIME, reliable event COOP_EV_BULLET 44 (issue #43: slow motion shared with close partners); 112: road travellers + donkeys (ROADNPC; Npc_Road_ spawn names) and the fire event's blue-flame flag (#37, Hateno lanterns); 111: more host options + Coliseum Lynel level in the name packet; 110: RUPEEFIX + KOROKAPPEAR; 109: LOOKS, a player's look index (0 Link, 1..15 the overlay's look) in the name entry's tint high nibble; see the history below) // 4: session identity and reciprocal acknowledgement; 5: enemy positions; 6: enemy AS; 7: body pos+rot;
                        // 8: sword attack anims; 9: enemy ownership flags; 10: hour of day;
                        // 11: weapon name in the state packet; 12: run-time enemies (names), reliable events;
                        // 13: world events carry their area; 14: shared physics objects (branch coop) / the avatar's
                        // gear, armor and more anim states (branch coop-avatar); 15: both merged;
                        // 16: floor switch events (EV_SWITCH 5: pressed/released in the sender's game); 17: hit switch events
                        // (EV_SWITCH_HIT 6); 18: shared cutscenes (EV_STORY 7);
                        // 19: animation overhaul (action-instance counter anim_seq, expanded combat combos/parry/dodge/death anims);
                        // 20: weapon throw aim/throw and object carry/throw anims, micro tap-walk sliding fix;
                        // 21: visible carried props (remote bombs, barrels, pots, rocks carried overhead in COOP_GEAR_CARRIED);
                        // 22: multi-layer skeletal slot blending (anim_upper in slot 1 concurrently with locomotion);
                        // 23: movement anim states (shield surf, ladder, slide, tumble, wall jump, push, tired, brake);
                        // 24: item and Sheikah Slate anim states, rune/item upper-body states;
                        // 25: face AS index (face) in the state packet's tail padding;
                        // 26: more anim states (talk, doors, mount, sand seal, warp, frozen, knocked down, swim/climb extras);
                        // 27: idle anim states (random fidgets, hot/cold, lock-on stance, hurt);
                        // 28: more anim states (jump / horseback attacks, horse extras, put down, climb extras, selfie, turns);
                        // 29: tree mode: AS input table + AS per slot/layer in a fifth datagram kind ("SWCA", CoopAsTree)
                        // 30: carried shared objects (COOP_OBJ_CARRIED flag) + EV_OBJ 8 (release pose/velocity, broken)
                        // 31: friendly fire / area effects: EV 9 COOP_EV_AREAFX (a remote bomb's blast)
                        // 32: dropped / thrown items shared (EV 10 COOP_EV_DROP, EV 11 COOP_EV_DROP_GONE), thrown
                        //     weapon hits (COOP_EV_AREAFX kind 3)
                        // 33: the sender's lying / rolling remote bombs in the state packet (CoopBomb bombs[2], 712 B)
                        // 34: CoopBomb + vel[3] (the receiver extrapolates; 64 B each, state packet 736 B); CoopDrop +
                        //     flags/pad (80 B): a drop sent before it came to rest (menu drop, in the air) and its update
                        // 35: arrow hits on the other player (COOP_EV_AREAFX kind 1, flags = arrow type); same sizes
                        // 36: Divine Beast moving parts (EV 12 COOP_EV_BEAST_ROT: a rotate tag's angle, 12 B)
                        // 37: waiting for the partner before a shared cutscene (EV 13 EV_STORY_ACK, 100 B)
                        // 38: (castle branch)
                        // 39: the player's effect-set (ELink) properties in the tree packet (CoopAsTree 256 B, SWCA 288 B);
                        //     (coop-polish, same number: unmerged) the rider's horse in the state packet (CoopHorse
                        //     296 B, state packet 1032 B)
                        // 40: (reserved for a parallel branch)
                        // 41: motion-control shrine platforms (EV 15 COOP_EV_GYRO: a DungeonRotateTagGyro's rotation, 48 B)
                        // 42: (skipped: numbered while three branches were built in parallel)
                        // 43: runes: COOP_OBJ_STASIS (a shared object frozen by the sender's Stasis) and Cryonis ice
                        //     blocks (EV 17 COOP_EV_ICE: create with matrix / gone, 60 B)
                        // 44: horse flags COOP_HORSE_HAND_L / HAND_R (which hands hold the reins; same layout)
                        // 45: CoopHorse pad -> coat (coat frame + 1) / socks (socks frame + 1, colour AS kind << 5);
                        //     state packet pad_tail -> aim_pitch / aim_yaw / aim_flags (upper-body aim)
                        // 47: CoopAsTree pad -> charge (spin-attack charge level 0..2, for the ChargeLvUp sparks; same size)
                        // 46: CoopAsTree pad -> horse_aim (the horseback bow body-twist clip's frame * 64 + 1; same size)
                        // 48: ragdoll pose: a sixth datagram kind ("SWCR", CoopPose 200 B, packet 232 B) while the
                        //     sender's Link is knocked down (Havok ragdoll)
                        // 49: gear slot COOP_GEAR_SLATE (the Sheikah Slate) + held[5] (items held in the hands from the
                        //     inventory, relative to the CarryBox): state packet 1032 -> 1344 B
                        // 50: COOP_EV_AREAFX kind 4 = an enemy's arrow (run in the sender's game) hit the other
                        //     player's avatar (flags = arrow type); state flag COOP_FLAG_HURT; same sizes
                        // 51: COOP_EV_AREAFX kind 5 = an enemy's shot (rock / fireball / ice / shock ball) hit the
                        //     other player's avatar (flags = COOP_SHOT_* class | COOP_SHOT_KNOCK); same sizes
                        // 52: enemy shots flying in the sender's game, shown by the other game (CoopShotView shots[3]
                        //     in the state packet: 1344 -> 1424 B)
                        // 53: the join code: every datagram ends with an 8-byte SipHash tag keyed by SAVAGEWIND_COOP_CODE
                        //     (all sizes + 8 on the wire; a wrong tag is dropped before parsing)
                        // 54: trees cut down (event 18 COOP_EV_TREE, 24 B: HashId, area, fall direction, instant)
                        // 55: enemy entry flags COOP_ENEMY_LOOK / _LOOK_PARTNER / _LOOK_BATTLE (whom its head looks at)
                        // 56: enemy entry flag COOP_ENEMY_MTXPOS (animal without a body: matrix position); event 19
                        //     COOP_EV_CRITTER (a placed bird / fish / insect caught or killed)
                        // 57: (coop-multi) more than two players: state packet + origin / your_id / role / players
                        //     (+4 pad: 1424 -> 1432 B); SWCA and SWCR reserved8 -> origin; the host relays guests'
                        //     state / tree / pose
                        // 58: (coop-n2) the world shared with every player: role bit COOP_ROLE_WORLD; the host keeps
                        //     enemies and events per guest and sends each guest a merged enemy packet (the others'
                        //     damage summed, the runner's position relayed); CoopEvent.type's high byte = the origin
                        //     player of a relayed event; run-time ids (enemies, drops, ice) carry the guest's id
                        // 59: (coop-n3) physics objects shared with every world player: CoopObject.pad -> pid (the
                        //     owner); the host sends each guest a merged object view (up to two SWCB datagrams) and
                        //     relays EV_OBJ (release / broken) to every world guest with its origin
                        // 60: (coop-n4) events aimed at one player (a hit on that player's avatar): a guest's event
                        //     whose CoopEvent.type high byte names another player is passed by the host to that player
                        //     only (with the sender as origin), never applied by the host; same datagram sizes
                        // 61: (coop-n6) enemy entry flags COOP_ENEMY_LOOK_PID + player id (bits 12..15): the player an
                        //     enemy looks at, by id, the same for every receiver (the host relays it unchanged); and
                        //     the host's per-guest enemy packet lists what that guest has loaded first; same sizes
                        // 62: (coop-menu) player names + ping: a seventh datagram kind "SWCN" (CoopNamePacket, 272 B)
                        //     twice a second; the co-op menu starts the network on demand (no wire change)
                        // 63: guest state carries a short-lived return-address proof; SWCV sends the challenge
                        // 64: the state carries the sender's Magnesis beam contact point
                        // 65: (coop-looks) the name entry's flags byte is that player's tunic colour (COOP_TINT_*,
                        //     < COOP_TINT_COUNT); same sizes
                        // 66: (coop-stasis) the state carries the sender's Stasis lock and strike arrow (1456 -> 1464)
                        // 67: (coop-sounds; 66 is stasis) reliable event COOP_EV_TRUNK (felled tree trunks lie the same way in both games)
                        // 68: reliable event COOP_EV_TREE_HIT (remaining life of a standing tree)
                        // 69: host weather, climate and blood moon counter (also the enemy damage generation)
                        // 72: (coop-avlook) gear bone COOP_BONE_ARM_R (a held two-handed sword / hammer rides the
                        //     forearm: the player's right wrist is not where its animation puts it); same sizes
                        // 73: host bloody-day state replaces the climate byte (state packet still 1464 bytes)
                        // 74: (coop-grass2) reliable event COOP_EV_ARROW_FLY (partner's arrows visible in flight); same sizes
                        // 75: (coop-objects2) reliable event COOP_EV_CHEST_SHUT 23 (a chest closed again with its item
                        //     refused); a chest's items are shared as soon as they reach the pouch; same sizes
                        // 76: ecosystem catchables, guest catch IDs and host roster in reliable events
                        // 80: (coop-fauna) host fauna snapshot datagram "SWCF" (birds, fish, insects near the guest)
                        //     and reliable event COOP_EV_FAUNA_GONE 26 (one caught / killed)
                        // 81: (coop-eat) the tree carries what the sender eats / drinks from the menu (eat, eat_seq; was fx_pad)
                        // 82: (coop-fire) reliable event COOP_EV_FIRE 27 (a campfire / cooking pot / torch stand
                        //     lit or put out) and state flag COOP_FLAG_BURNING (the weapon in hand burns); same sizes
                        // 83: (coop-grassfire) reliable event COOP_EV_GRASSFIRE 28 (grass set on fire there); same sizes
                        // 84: enemy snapshots carry elemental status flags; same sizes
                        // 85: enemy Stasis remaining time in the Stasis snapshot's spare byte
                        // 86: (coop-water) reliable event COOP_EV_WATERPUZ 29 (shrine water wheels / capstans,
                        //     dynamic water / lava levels, and timed switches: SwitchTimer / SwitchTimeLimited /
                        //     SwitchTimeLag); same datagram sizes
                        // 89: (coop-champ) CoopAsTree eat_pad -> champ (Champion abilities: Daruk's shield shown,
                        //     Urbosa / Mipha / Revali / shield-break use counters); same datagram sizes
                        // 90: (coop-beams) reliable event COOP_EV_BEAM 33 (a Guardian's targeting laser and beam
                        //     shot, drawn / flown in the other games); same datagram sizes
                        // 92: (coop-horse2) CoopHorse may carry a sand seal / Sidon / Master Cycle / wild deer or
                        //     bear (kind from the body name, AS index into that kind's table); same layout and sizes
                        // 93: (coop-storm, was 88) host-only COOP_EV_LIGHTNING 30 (native strike position and impact time)
                        // 94: COOP_OBJ_RAIL 8: the host's shrine rail lifts (their phase) in the object list; same sizes
                        // 95: state flags for Link's friendly elemental arrow reactions; same datagram sizes
                        // 96: (coop-mapmark, was 95) reliable event COOP_EV_MAPMARK 34 (a map stamp / pin placed or
                        //     removed, shared by the placer's "Shared map markers" setting); same datagram sizes
                        // 97: (coop-dishgive, was 95) COOP_EV_DISH 35 / DISH_RESULT 36 (cooked dish transfers, receipts); same datagram sizes
                        //     and (DISHINV): player names are UTF-8 (name packet check); a dish offer /
                        //     result names giver and receiver ids (old pad bytes) and goes to one player only
                        //     (guest -> guest through the host); same datagram and event sizes
                        // 98: COOP_FLAG_BLUE_FIRE qualifies COOP_FLAG_BURNING; same datagram and event sizes
                        // 99: addressed shrine door progress and native elevator rides for partners already aboard
                        // 100: (public 0.1.0, security review 3) the room-code key is stretched (2^20 SipHash rounds): a
                        //      captured datagram no longer lets someone guess the 8-letter code offline in hours;
                        //      same datagram sizes (a 99 peer just looks like a wrong code)
                        // 101: (ENEMYHP) the host's name list carries its enemy life percent per extra player (the
                        //      old pad2 field; same datagram sizes); guests use the host's
                        // 102: (HELDROT) a held item carries its rotation in the hand (int16 quaternion in the
                        //      name's last 8 bytes, names now < 24 chars); same datagram sizes
                        //      and (DROPVEL) a dropped / thrown item still moving carries its speed (CoopDrop 80 -> 92 B):
                        //      the copy flies on instead of falling straight down
                        // 103: (REVIVE) the host's name list carries its "When a player dies" choice (the old pad2);
                        //      reliable event COOP_EV_REVIVE 39 (downed / up / revive / die); same datagram sizes
                        // 104: (LOOK) a name entry's tint byte carries the player's look in bit 4 (0 Link, 1 the mods'
                        //      look, e.g. SWMM Linkle): the partner figures follow it; same datagram sizes;
                        //      an armor name's byte 30 (COOP_ARMOR_STAIN) carries that piece's real dye + 1
                        // 105: (coop-voice) proximity voice chat: ninth datagram kind "SWCS" (CoopVoicePacket, 192 B),
                        //      unreliable 20 ms Opus frames relayed by the host; off by default
                        // 106: (REVIVE_SOLO) fourth "When a player dies" choice COOP_REVIVE_WINDOW_SOLO (3): 30 s
                        //      revive window where only the dead player gets Game Over; CoopNamePacket.revive <= 4;
                        //      (RESPAWN, #8) CoopNamePacket.respawn: host choice after Game Over (partner / death / save);
                        //      (Issue #9) CoopNamePacket.share_opts (shared progression & shared inventory) +
                        //      reliable event COOP_EV_SHAREDINV 40; same datagram sizes
                        // 107: (0.3.2: VOICE_RANGE + REST + SHAREDINV) CoopNamePacket.share_opts carries host
                        //      voice_range (bits 3..4) and rest_mode (bit 5, Vote / Host only); reliable event
                        //      COOP_EV_REST 41 (campfire/inn rest vote & shared clock advance); CoopSharedInv
                        //      reconciliation kinds (COOP_SINV_SYNC_REQ/ITEM_FLOOR/KOROK_COUNT); same datagram sizes
                        // 108: (0.3.2b: RUPEES + SHAREDISH + THROWPOSE) CoopNamePacket.share_opts bit 6 = host "Share
                        //      rupees"; CoopSharedInv rupee kinds 6/7 (delta / floor); reliable event
                        //      COOP_EV_SHAREDINV_DISH 42 (cooked dish multiset sync, CoopSharedDish 68 B); CoopDrop
                        //      carries its orientation quaternion + angular velocity (92 -> 112 B); same datagram sizes
                        // 109: (LOOKS) CoopNameEntry.tint holds the player's look index (0 Link, 1..15 the overlay's
                        //      look <n>) in its high nibble and the tunic colour in its low one (was bit 4 = one look)
                        // 110: (RUPEEFIX + KOROKAPPEAR) reliable event COOP_EV_KOROK 43 (CoopKorok 24 B: a hidden
                        //      Korok appeared, a close partner makes it appear too); same datagram sizes. Bumped also
                        //      so a fixed build never plays with a 0.3.3 one (whose rupee sync echoes changes)
                        // 111: (#22/#23, coop-lynel) CoopNamePacket.revive's high byte carries more host options:
                        //      COOP_HOST_OPT2_* (shared cutscenes off, player damage off) and the host's Coliseum
                        //      Lynel level (BattleArena_Level1..4, bits 3..5); same datagram sizes
                        // 112: (2026-12-04) CoopFire.flags bit 0 COOP_FIRE_BLUE (#37: Hateno blue-flame lanterns lit
                        //      blue on the other side); road travellers + run-time donkeys share the run-time enemy
                        //      entries (ROADNPC, Npc_Road_ spawn names); same datagram sizes
                        // 116: (ONEWORLD) reliable events COOP_EV_GONE 46 (a placed enemy / breakable's "gone" game
                        //      flag) and COOP_EV_ENEMY_WEAPON 47 (the weapon an enemy holds in slot 0/1 in the game
                        //      that runs it); (NOTICE) enemy flag COOP_ENEMY_NOTICED (bit 20); same datagram sizes
                        // 118: (HOSTSAVE, #80 idea) CoopNamePacket.share_opts bit 7 = the host's "Host saves for
                        //      everyone"; reliable event COOP_EV_HOSTSAVE 48 (CoopHostSave: manual save / autosave /
                        //      load + a save id); same datagram sizes
                        // 119: (SWORDBOLT, #31) reliable event COOP_EV_DROPBOLT 49 (CoopDropBolt: the host's storm
                        //      warns / strikes a shared dropped item; the copy gets the same); same datagram sizes
                        // 121: (STORYSPOT, #91) reliable event COOP_EV_STORYREQ 51 (CoopStoryReq: a shared cutscene's
                        //      start matrix, sent before EV_STORY); same datagram sizes (120 is the PING branch's)
                        // 120: (PING, #87) reliable event COOP_EV_PING 50 (CoopPing: a marker one player put on a
                        //      spot, shown to the others in the same area for a while, or taken away); same datagram
                        //      sizes
                        // 122: PING (120) and STORYSPOT (121) merged: both events; same datagram sizes
                        // 123: (BOLTWARN) see the version line
                        // 125: (TREELIVE) reliable event COOP_EV_TREE_LIVE 52: the trees the sender still has cut down
                        //      or damaged within 150 m of its Link (pages of 13, every 2 s); same datagram sizes
                        //      (FRUITONE) reliable event COOP_EV_FRUIT 54: a tree's fallen fruit (where it rests,
                        //      its fall, still lying there, picked up); (TREEDROP) CoopDrop flags TREE 4 / LIVE 8: an
                        //      item a tree dropped, shared at any distance; same datagram sizes
                        // 126: (EWLOOSE) reliable event COOP_EV_ENEMY_WEAPON_REST 55: an enemy's slot-0 weapon lying
                        //      loose (still linked to the slot) at a pose, or back in its hand; same datagram sizes
#define SEND_INTERVAL_MS 50

typedef struct {
    uint32_t magic;
    uint8_t version, flags;
    uint16_t anim;
    uint32_t seq;
    float pos[3], yaw, speed;
    uint32_t area;
    uint8_t anim_seq;          // (19) action-instance counter (increments on every action/attack start)
    uint8_t anim_upper_seq;    // (22) upper-body action counter
    uint16_t anim_upper;       // (22) upper-body action state (COOP_ANIM_UPPER_*)
    uint64_t session, echo;
    char weapon[32];  // (11) NUL-terminated actor name of the held weapon, letters/digits/_ only, or ""
    CoopGear gear[COOP_GEAR_COUNT];    // (14) same name rules; bone < COOP_BONE_COUNT; rel finite, |x| < 100
    char armor[COOP_ARMOR_SLOTS][32];  // (14) same name rules
    uint8_t face;                      // (25) face AS index, < COOP_FACE_COUNT
    int8_t aim_pitch, aim_yaw;         // (45) upper-body aim (CoopState): pitch -90..90, yaw from the body
    uint8_t aim_flags;                 // (45) COOP_AIM_*
    CoopBomb bombs[COOP_BOMBS];        // (33) coop_bomb_ok each
    CoopHorse horse;                   // (39, coop-polish) coop_horse_ok
    CoopHeldItem held[COOP_HELD_ITEMS];  // (49) held_ok each
    CoopShotView shots[COOP_SHOT_VIEWS];  // (52) coop_shot_view_ok each
    // (56, in what was the tail padding) origin: the id of the player this state describes (a guest's state relayed
    // by the host carries the guest's id); your_id / role / players: from the host only (origin 0): the receiver's
    // id, COOP_ROLE_PARTNER when the receiver is the host's world partner, bit mask of the ids connected now.
    uint8_t origin, your_id, role, players;
    uint8_t weather;  // (69) 0 unknown, otherwise game index + 1
    uint8_t moon_day;  // (73) COOP_MOON_DAY_*
    uint16_t bloodmoon;  // (69) host's running count of blood moon cutscenes
    uint64_t challenge;  // (63) guest's proof for its current endpoint, never relayed
    float magbeam_tip[3];  // (64) world-space contact on the object when COOP_FLAG_MAGBEAM is set
    CoopStasisFx stasisfx;  // (66) replaces pad64 and keeps the tagged packet within 1472 bytes
} CoopPacket;  // little-endian, same ABI on supported 64-bit hosts
#define COOP_ROLE_PARTNER 1u
#define COOP_ROLE_WORLD 2u  // (58) the host shares the world with every guest (SAVAGEWIND_COOP_MULTIWORLD, default on)
_Static_assert(sizeof(CoopGear) == 84, "co-op gear layout");
_Static_assert(sizeof(CoopBomb) == 64, "co-op bomb layout");
_Static_assert(sizeof(CoopHorse) == 296, "co-op horse layout");
_Static_assert(sizeof(CoopHeldItem) == 44, "co-op held item layout");
_Static_assert(sizeof(CoopShotView) == 28, "co-op shot view layout");
_Static_assert(sizeof(CoopStasisFx) == 12 && sizeof(CoopPacket) == 1464, "co-op state wire layout (66)");

static bool name_ok_n(const char *w, int cap) {
    for (int i = 0; i < cap; i++) {
        char ch = w[i];
        if (!ch) return true;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return false;
}
static bool mtx_ok(const float m[12], float pos_max) {
    for (int i = 0; i < 12; i++) {
        float lim = (i & 3) == 3 ? pos_max : 1.5f;
        if (!isfinite(m[i]) || fabsf(m[i]) > lim) return false;
    }
    return true;
}
bool coop_horse_ok(const CoopHorse *h) {
    if (!h->flags) {  // (no horse: everything zero)
        static const CoopHorse zero;
        return !memcmp(h, &zero, sizeof zero);
    }
    if ((h->flags & ~COOP_HORSE_FLAGS) || !(h->flags & COOP_HORSE_SHOWN) || h->n_in > COOP_HORSE_INPUTS) return false;
    if ((h->socks >> 5) >= COOP_HORSE_COAT_KINDS) return false;
    if (!h->body[0] || !name_ok_n(h->body, sizeof h->body) || !name_ok_n(h->mane, sizeof h->mane) ||
        !name_ok_n(h->saddle, sizeof h->saddle) || !name_ok_n(h->reins, sizeof h->reins))
        return false;
    if (!mtx_ok(h->mtx, 100000) || !mtx_ok(h->rel, 10)) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(h->vel[i]) || fabsf(h->vel[i]) > 20) return false;
    for (int i = 0; i < COOP_HORSE_SLOTS; i++)
        if (h->as[i] >= COOP_HORSE_AS_COUNT) return false;
    for (int i = 0; i < COOP_HORSE_INPUTS; i++) {
        int k = h->in_kind[i];
        if (i >= h->n_in) {
            if (k || h->in_val[i]) return false;
            continue;
        }
        if (k >= 66 || k == 21 || (k >= 44 && k <= 62) || k == 64) return false;  // (float / int kinds only)
        if (k < 30) {
            float f;
            memcpy(&f, &h->in_val[i], 4);
            if (!isfinite(f) || fabsf(f) > 100000) return false;
        }
    }
    return true;
}

bool coop_shot_view_ok(const CoopShotView *v) {
    if (v->kind >= COOP_SHOTV_KINDS || v->pad[0] || v->pad[1] || v->pad[2]) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(v->pos[i]) || fabsf(v->pos[i]) > 100000 || !isfinite(v->vel[i]) || fabsf(v->vel[i]) > 200)
            return false;
    return true;
}

bool coop_bomb_ok(const CoopBomb *b) {
    if (b->kind >= COOP_BOMB_KINDS || b->pad[0] || b->pad[1] || b->pad[2]) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(b->pos[i]) || fabsf(b->pos[i]) > 100000 || !isfinite(b->vel[i]) || fabsf(b->vel[i]) > 100)
            return false;
    for (int i = 0; i < 9; i++)
        if (!isfinite(b->rot[i]) || fabsf(b->rot[i]) > 1.5f) return false;
    return true;
}

// (The receiver builds a file name from it: only an actor-name alphabet, terminated within the field.)
static bool weapon_name_ok(const char *w) {
    for (int i = 0; i < 32; i++) {
        char ch = w[i];
        if (!ch) return true;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return false;
}

static bool gear_ok(const CoopGear *g) {
    if (!weapon_name_ok(g->name) || g->bone >= COOP_BONE_COUNT) return false;
    for (int i = 0; i < 12; i++)
        if (!isfinite(g->rel[i]) || fabsf(g->rel[i]) > 100) return false;
    return true;
}
static bool held_ok(const CoopHeldItem *h) {
    if (!memchr(h->name, 0, sizeof h->name) || !weapon_name_ok(h->name)) return false;
    if (h->rot[0] || h->rot[1] || h->rot[2] || h->rot[3]) {  // (102) a unit quaternion (int16 rounding allowed)
        float n = 0;
        for (int i = 0; i < 4; i++) n += (h->rot[i] / 32767.0f) * (h->rot[i] / 32767.0f);
        if (n < 0.9f || n > 1.1f) return false;
    }
    for (int i = 0; i < 3; i++)
        if (!isfinite(h->pos[i]) || fabsf(h->pos[i]) > 5) return false;
    return true;
}

// The shared enemies' damage totals and positions: a second datagram kind, same session rules as the state packet.
#define COOP_ENEMY_MAGIC 0x45435753u  // "SWCE"
typedef struct {
    uint32_t magic;
    uint8_t version, count;
    uint16_t generation;
    uint32_t seq;
    float hour;  // (protocol 10) the sender's hour of day 0..24, negative: unknown (was reserved)
    uint64_t session, echo;
    CoopEnemyDamage e[COOP_ENEMY_MAX];
    CoopSpawnName names[COOP_SPAWN_NAMES];  // (12) actor names of run-time enemies (id 0: unused)
} CoopEnemyPacket;
_Static_assert(sizeof(CoopEnemyPacket) == 32 + 72 * COOP_ENEMY_MAX + 48 * COOP_SPAWN_NAMES, "co-op enemy wire layout");
#define REMOTE_ENEMIES 256  // (full: the longest-unheard entry is replaced)

// Reliable events: a third datagram kind. Each packet carries the oldest unacknowledged events (resent every
// packet until acknowledged) and the id of the last event received in order from the peer.
#define COOP_EVENT_MAGIC 0x56435753u  // "SWCV"
#define EVENTS_PER_PACKET 8
typedef struct { uint32_t id; uint16_t type, len; uint8_t data[COOP_EVENT_DATA]; } CoopEvent;
typedef struct {
    uint32_t magic;
    uint8_t version, count;
    uint16_t reserved;
    uint32_t ack;  // the last event id received in order from the peer (0: none)
    uint32_t pad;
    uint64_t session, echo;
    CoopEvent e[EVENTS_PER_PACKET];
} CoopEventPacket;
_Static_assert(sizeof(CoopEvent) == 124 && sizeof(CoopEventPacket) == 32 + 124 * EVENTS_PER_PACKET, "co-op event wire layout");
// Shared physics objects (protocol 14): a fourth datagram kind, same session rules.
#define COOP_OBJ_MAGIC 0x42435753u  // "SWCB"
typedef struct {
    uint32_t magic;
    uint8_t version, count;
    uint16_t reserved;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    CoopObject o[COOP_OBJ_MAX];
} CoopObjPacket;
_Static_assert(sizeof(CoopObject) == 48 && sizeof(CoopObjPacket) == 32 + 48 * COOP_OBJ_MAX, "co-op object wire layout");
#define REMOTE_OBJECTS 256
// (protocol 29) Tree mode: a fifth datagram kind, same session rules; newest seq wins.
#define COOP_ASTREE_MAGIC 0x41435753u  // "SWCA"
typedef struct {
    uint32_t magic;
    uint8_t version, origin;  // (56) origin: the player id it describes (was reserved8)
    uint16_t reserved;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    CoopAsTree t;
} CoopAsTreePacket;
_Static_assert(sizeof(CoopAsTree) == 256 && sizeof(CoopAsTreePacket) == 32 + 256, "co-op AS tree wire layout");
_Static_assert(sizeof(CoopAsTreePacket) != sizeof(CoopObjPacket) && sizeof(CoopAsTreePacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopAsTreePacket) != sizeof(CoopEnemyPacket) && sizeof(CoopAsTreePacket) != sizeof(CoopPacket), "distinct sizes");
_Static_assert(sizeof(CoopPacket) != sizeof(CoopObjPacket) && sizeof(CoopPacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopPacket) != sizeof(CoopEnemyPacket), "distinct sizes (protocol 33 state packet)");
// (protocol 48) Ragdoll pose: a sixth datagram kind, same session rules; newest seq wins.
#define COOP_POSE_MAGIC 0x52435753u  // "SWCR"
typedef struct {
    uint32_t magic;
    uint8_t version, origin;  // (56) origin: the player id it describes (was reserved8)
    uint16_t reserved;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    CoopPose pose;
} CoopPosePacket;
_Static_assert(sizeof(CoopPose) == 200 && sizeof(CoopPosePacket) == 32 + 200, "co-op ragdoll pose wire layout");
_Static_assert(sizeof(CoopPosePacket) != sizeof(CoopObjPacket) && sizeof(CoopPosePacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopPosePacket) != sizeof(CoopEnemyPacket) && sizeof(CoopPosePacket) != sizeof(CoopPacket) &&
               sizeof(CoopPosePacket) != sizeof(CoopAsTreePacket), "distinct sizes (protocol 48 pose packet)");
// (protocol 124, ENEMYRAG) Dying enemies' ragdoll poses: world data from a world link, newest seq per link wins.
#define COOP_EPOSE_MAGIC 0x44435753u  // "SWCD"
typedef struct {
    uint32_t magic;
    uint8_t version, count, pad8;
    uint8_t pad8b;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    CoopEnemyPose p[COOP_EPOSE_MAX];
} CoopEnemyPosePacket;
_Static_assert(sizeof(CoopEnemyPose) == 200 && sizeof(CoopEnemyPosePacket) == 32 + 200 * COOP_EPOSE_MAX,
               "co-op enemy pose wire layout (124)");
_Static_assert(sizeof(CoopEnemyPosePacket) != sizeof(CoopObjPacket) && sizeof(CoopEnemyPosePacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopEnemyPosePacket) != sizeof(CoopEnemyPacket) && sizeof(CoopEnemyPosePacket) != sizeof(CoopPacket) &&
               sizeof(CoopEnemyPosePacket) != sizeof(CoopAsTreePacket) && sizeof(CoopEnemyPosePacket) != sizeof(CoopPosePacket),
               "distinct sizes (protocol 124 enemy pose packet)");
// (protocol 62) Player names and ping: a seventh datagram kind, same session rules (coop_net.h CoopLobbyEntry).
#define COOP_NAME_MAGIC 0x4e435753u  // "SWCN"
typedef struct {
    uint8_t pid;        // the player this entry names (< COOP_MAX_PLAYERS; a guest's own entry: its id, or 0xff unknown)
    uint8_t tint;       // (65) that player's tunic colour (< COOP_TINT_COUNT) | (109) their look index (< 16) << 4
    uint16_t ping_ms;   // from the host: that player's round trip to it (0xffff unknown)
    char name[COOP_NAME_LEN];  // NUL-terminated UTF-8 (coop_name_ok)
} CoopNameEntry;
typedef struct {
    uint32_t magic;
    uint8_t version, count, respawn, share_opts;  // count <= COOP_MAX_PLAYERS; (106) host respawn (<= 3) + share_opts (0x07), guest 0
    uint64_t session, echo;
    uint64_t t_ns;          // the sender's clock as it sent this
    uint64_t echo_t_ns;     // the receiver's t_ns heard last (0: none)
    uint32_t echo_hold_us;  // how long the sender held that one before this send
    uint16_t enemy_hp;      // (101, ENEMYHP) host: its enemy life percent per extra player + 1 (1: off, <= 401); guest: 0
    uint16_t revive;        // (103, REVIVE) host: its COOP_REVIVE_* + 1 (<= COOP_REVIVE_MODES); guest: 0
    CoopNameEntry e[COOP_MAX_PLAYERS];
} CoopNamePacket;
_Static_assert(sizeof(CoopNameEntry) == 28 && sizeof(CoopNamePacket) == 48 + 28 * COOP_MAX_PLAYERS, "co-op name wire layout");
_Static_assert(sizeof(CoopNamePacket) != sizeof(CoopObjPacket) && sizeof(CoopNamePacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopNamePacket) != sizeof(CoopEnemyPacket) && sizeof(CoopNamePacket) != sizeof(CoopPacket) &&
               sizeof(CoopNamePacket) != sizeof(CoopAsTreePacket) && sizeof(CoopNamePacket) != sizeof(CoopPosePacket),
               "distinct sizes (protocol 62 name packet)");
#define COOP_CHALLENGE_MAGIC 0x56435753u  // "SWCV"
typedef struct {
    uint32_t magic;
    uint8_t version, pad[3];
    uint64_t session, cookie;
} CoopChallenge;
_Static_assert(sizeof(CoopChallenge) == 24 && sizeof(CoopChallenge) < sizeof(CoopPacket) &&
               sizeof(CoopChallenge) < sizeof(CoopEnemyPacket) && sizeof(CoopChallenge) < sizeof(CoopObjPacket) &&
               sizeof(CoopChallenge) < sizeof(CoopEventPacket) && sizeof(CoopChallenge) < sizeof(CoopNamePacket) &&
               sizeof(CoopChallenge) < sizeof(CoopPosePacket) && sizeof(CoopChallenge) < sizeof(CoopAsTreePacket),
               "challenge is distinct and smaller than a state datagram");
// (protocol 80, coop-fauna) The host's small animals near the guest: an eighth datagram kind, host -> partner only.
#define COOP_FAUNA_MAGIC 0x46435753u  // "SWCF"
typedef struct {
    uint32_t magic;
    uint8_t version, reserved8;
    uint16_t reserved;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    CoopFauna f;
} CoopFaunaPacket;
_Static_assert(sizeof(CoopFaunaAnimal) == 20 && sizeof(CoopFauna) == 24 + 20 * COOP_FAUNA_MAX &&
               sizeof(CoopFaunaPacket) == 32 + sizeof(CoopFauna), "co-op fauna wire layout");
_Static_assert(sizeof(CoopFaunaPacket) != sizeof(CoopObjPacket) && sizeof(CoopFaunaPacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopFaunaPacket) != sizeof(CoopEnemyPacket) && sizeof(CoopFaunaPacket) != sizeof(CoopPacket) &&
               sizeof(CoopFaunaPacket) != sizeof(CoopAsTreePacket) && sizeof(CoopFaunaPacket) != sizeof(CoopPosePacket) &&
               sizeof(CoopFaunaPacket) != sizeof(CoopNamePacket) && sizeof(CoopFaunaPacket) != sizeof(CoopChallenge),
               "distinct sizes (protocol 80 fauna packet)");
// (protocol 105, coop-voice) Proximity voice chat: a ninth datagram kind, unreliable 20 ms Opus frames.
#define COOP_VOICE_MAGIC 0x53435753u  // "SWCS"
typedef struct {
    uint32_t magic;
    uint8_t version, origin, flags, len;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    uint8_t data[COOP_VOICE_MAX_BYTES];
} CoopVoicePacket;
_Static_assert(sizeof(CoopVoicePacket) == 32 + COOP_VOICE_MAX_BYTES && sizeof(CoopVoicePacket) == 192, "co-op voice wire layout");
_Static_assert(sizeof(CoopVoicePacket) != sizeof(CoopObjPacket) && sizeof(CoopVoicePacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopVoicePacket) != sizeof(CoopEnemyPacket) && sizeof(CoopVoicePacket) != sizeof(CoopPacket) &&
               sizeof(CoopVoicePacket) != sizeof(CoopAsTreePacket) && sizeof(CoopVoicePacket) != sizeof(CoopPosePacket) &&
               sizeof(CoopVoicePacket) != sizeof(CoopNamePacket) && sizeof(CoopVoicePacket) != sizeof(CoopChallenge) &&
               sizeof(CoopVoicePacket) != sizeof(CoopFaunaPacket),
               "distinct sizes (protocol 105 voice packet)");
_Static_assert(sizeof(CoopEnemyPosePacket) != sizeof(CoopNamePacket) && sizeof(CoopEnemyPosePacket) != sizeof(CoopChallenge) &&
               sizeof(CoopEnemyPosePacket) != sizeof(CoopFaunaPacket) && sizeof(CoopEnemyPosePacket) != sizeof(CoopVoicePacket),
               "distinct sizes (protocol 124 enemy pose packet, the later kinds)");
static bool coop_voice_packet_ok(const CoopVoicePacket *v) {
    if (v->magic != COOP_VOICE_MAGIC || v->version != COOP_VERSION || v->origin >= COOP_MAX_PLAYERS ||
        (v->flags & ~COOP_VOICE_F_END) || v->pad || v->len > COOP_VOICE_MAX_BYTES || !v->session)
        return false;
    if (!v->len && !(v->flags & COOP_VOICE_F_END)) return false;
    for (int i = v->len; i < COOP_VOICE_MAX_BYTES; i++)
        if (v->data[i]) return false;
    return true;
}
#define VOICE_RX_RING 64
static struct {
    int origin;
    uint32_t seq;
    uint8_t flags, len;
    uint8_t data[COOP_VOICE_MAX_BYTES];
} voice_rx[VOICE_RX_RING];
static uint32_t voice_rx_r, voice_rx_w;
// (protocol 130, BOSSFX) Dedicated unreliable boss attack effects datagram ("SWCX"), separate from voice.
#define COOP_FX_MAGIC 0x58435753u  // "SWCX"
typedef struct {
    uint32_t magic;
    uint8_t version, origin, flags, len;
    uint32_t seq;
    uint32_t pad;
    uint64_t session, echo;
    uint8_t data[COOP_FX_MAX_BYTES];
} CoopFxPacket;
_Static_assert(sizeof(CoopFxPacket) == 32 + COOP_FX_MAX_BYTES && sizeof(CoopFxPacket) == 200, "co-op fx wire layout (130)");
_Static_assert(sizeof(CoopFxPacket) != sizeof(CoopObjPacket) && sizeof(CoopFxPacket) != sizeof(CoopEventPacket) &&
               sizeof(CoopFxPacket) != sizeof(CoopEnemyPacket) && sizeof(CoopFxPacket) != sizeof(CoopPacket) &&
               sizeof(CoopFxPacket) != sizeof(CoopAsTreePacket) && sizeof(CoopFxPacket) != sizeof(CoopPosePacket) &&
               sizeof(CoopFxPacket) != sizeof(CoopNamePacket) && sizeof(CoopFxPacket) != sizeof(CoopChallenge) &&
               sizeof(CoopFxPacket) != sizeof(CoopFaunaPacket) && sizeof(CoopFxPacket) != sizeof(CoopVoicePacket) &&
               sizeof(CoopFxPacket) != sizeof(CoopEnemyPosePacket),
               "distinct sizes (protocol 130 boss fx packet)");
static bool coop_fx_packet_ok(const CoopFxPacket *f) {
    if (f->magic != COOP_FX_MAGIC || f->version != COOP_VERSION || f->origin >= COOP_MAX_PLAYERS ||
        f->flags || f->pad || !f->len || f->len > COOP_FX_MAX_BYTES || !f->session)
        return false;
    for (int i = f->len; i < COOP_FX_MAX_BYTES; i++)
        if (f->data[i]) return false;
    return true;
}
static struct { int origin, len; uint8_t data[COOP_FX_MAX_BYTES]; } fx_rx[32];
static uint32_t fx_rx_r, fx_rx_w;
static uint32_t local_fx_seq;
#define MAX2(a, b) ((a) > (b) ? (a) : (b))
// (49: the state packet, 1344 B, is now the largest kind)
#define MAX_DATAGRAM MAX2(sizeof(CoopPacket), MAX2(sizeof(CoopEnemyPacket), sizeof(CoopEventPacket)))
_Static_assert(MAX_DATAGRAM >= sizeof(CoopPacket), "the receive buffer holds a state packet");
_Static_assert(MAX_DATAGRAM >= sizeof(CoopFaunaPacket), "the receive buffer holds a fauna packet");
#define EVENT_QUEUE 128

static uint64_t local_session, peer_session;
static uint64_t challenge_key[2], guest_challenge;

// (protocol 53, 2026-11-15, user: playing over the internet with a forwarded port, no VPN) The join code. Every
// datagram ends with an 8-byte tag: SipHash-2-4 of the datagram under a key made from SAVAGEWIND_COOP_CODE (the
// same word typed on both PCs; empty = no code, then both must have none). A datagram whose tag does not match is
// dropped before anything reads it, so a stranger who finds the open port cannot join or send the game anything.
// (It does not hide the traffic and does not stop someone who can see and replay it; the session ids, sequence
// numbers and field checks stay as before.)
#define COOP_TAG 8
static uint64_t code_k0, code_k1;
static inline uint64_t rotl64(uint64_t x, int b) { return (x << b) | (x >> (64 - b)); }
#define SIPROUND do { v0 += v1; v1 = rotl64(v1, 13); v1 ^= v0; v0 = rotl64(v0, 32); v2 += v3; v3 = rotl64(v3, 16); \
    v3 ^= v2; v0 += v3; v3 = rotl64(v3, 21); v3 ^= v0; v2 += v1; v1 = rotl64(v1, 17); v1 ^= v2; v2 = rotl64(v2, 32); } while (0)
static uint64_t siphash24(uint64_t k0, uint64_t k1, const unsigned char *in, size_t len) {
    uint64_t v0 = 0x736f6d6570736575ull ^ k0, v1 = 0x646f72616e646f6dull ^ k1;
    uint64_t v2 = 0x6c7967656e657261ull ^ k0, v3 = 0x7465646279746573ull ^ k1;
    size_t end = len & ~(size_t)7;
    for (size_t i = 0; i < end; i += 8) {
        uint64_t m = 0;
        for (int j = 7; j >= 0; j--) m = (m << 8) | in[i + j];
        v3 ^= m; SIPROUND; SIPROUND; v0 ^= m;
    }
    uint64_t b = (uint64_t)len << 56;
    for (size_t j = 0; j < (len & 7); j++) b |= (uint64_t)in[end + j] << (8 * j);
    v3 ^= b; SIPROUND; SIPROUND; v0 ^= b;
    v2 ^= 0xff; SIPROUND; SIPROUND; SIPROUND; SIPROUND;
    return v0 ^ v1 ^ v2 ^ v3;
}
// The key from the code: two SipHashes of it under fixed keys (spaces around it and letter case do not matter).
static void code_key_derive(const char *code, uint64_t *out0, uint64_t *out1) {
    unsigned char c[64];
    size_t n = 0;
    while (code && (*code == ' ' || *code == '\t')) code++;
    for (; code && *code && n < sizeof c; code++) c[n++] = (unsigned char)(*code >= 'A' && *code <= 'Z' ? *code + 32 : *code);
    while (n && (c[n - 1] == ' ' || c[n - 1] == '\t' || c[n - 1] == '\r' || c[n - 1] == '\n')) n--;
    uint64_t k0 = siphash24(0x5361766167655769ull, 0x6e64436f6f704b30ull, c, n);
    uint64_t k1 = siphash24(0x5361766167655769ull, 0x6e64436f6f704b31ull, c, n);
    // (protocol 100) Stretch it: about 2^20 SipHashes (tens of ms once per start) per guess, so the 40-bit generated
    // code can't be brute-forced offline from one captured datagram. Worked out in locals: a running network thread
    // never sees a half-stretched key (the unit test re-keys while it runs; that failed on a slow CI machine).
    for (uint32_t i = 0; i < (1u << 20); i++) {
        uint64_t next = siphash24(k0, k1, c, n);
        k1 = siphash24(k1, k0, c, n) ^ i;
        k0 = next;
    }
    *out0 = k0, *out1 = k1;
}
static void code_key_init(const char *code) { code_key_derive(code, &code_k0, &code_k1); }
static void tag_put(unsigned char *p, uint64_t t) { for (int i = 0; i < 8; i++) p[i] = (unsigned char)(t >> (8 * i)); }
// (coop-steam) the session runs over Steam too: peers at a fake 240.0.0.<n> address are Steam users (coop_steam.h)
static _Atomic bool steam_on;
// (issue #28) VPNs (Radmin, WireGuard/Tailscale) and PPPoE often have MTU 1280-1420 and drop fragmented UDP.
// CoopPacket (1464+8 B) and CoopEnemyPacket (1472+8 B) exceed that while small handshake/name packets get through,
// leaving peers connected yet invisible to each other. Split >COOP_MTU_PAYLOAD datagrams into <=1184 B UDP chunks
// automatically when a peer fails to deliver large packets within 2.5 s (or EMSGSIZE, or SAVAGEWIND_COOP_MTU=1).
#define COOP_FRAG_MAGIC 0x4b435753u  // "SWCK"
#define COOP_ROOM_MAGIC 0x4d435753u  // "SWCM"
#define COOP_MTU_PAYLOAD 1160        // 16 hdr + 1160 payload + 8 tag = 1184 B UDP (1212 B IPv4)
#define COOP_MTU_PEERS 16
#define COOP_FRAG_SLOTS 8
typedef struct {
    uint32_t magic;
    uint8_t version, part_idx, part_cnt, pad;
    uint32_t msg_id;
    uint16_t total_len, chunk_len;
} CoopFragHdr;
_Static_assert(sizeof(CoopFragHdr) == 16, "co-op frag header layout");

static struct {
    uint32_t ip;
    uint16_t port;
    bool used, chunk_on, peer_chunked, logged;
    uint64_t first_big_tx_ns, last_big_tx_ns, last_big_rx_ns, big_stall_ns, last_use_ns;
} mtu_peers[COOP_MTU_PEERS];
static uint32_t mtu_msg_seq;
static pthread_mutex_t mtu_lock = PTHREAD_MUTEX_INITIALIZER;

static int mtu_env_mode(void) {
    static _Atomic int m = -1;
    if (m < 0) {
        const char *e = sw_text(MTU);
        m = !e || !*e ? 2 : (e[0] == '0' ? 0 : 1);  // 0 off, 1 force, 2 auto (default)
    }
    return m;
}
static int mtu_slot_locked(const struct sockaddr_in *a, uint64_t now) {
    uint32_t ip = a->sin_addr.s_addr;
    uint16_t port = a->sin_port;
    int free_i = -1, oldest = 0;
    for (int i = 0; i < COOP_MTU_PEERS; i++) {
        if (mtu_peers[i].used && mtu_peers[i].ip == ip && mtu_peers[i].port == port) {
            mtu_peers[i].last_use_ns = now;
            return i;
        }
        if (!mtu_peers[i].used && free_i < 0) free_i = i;
        if (mtu_peers[i].last_use_ns < mtu_peers[oldest].last_use_ns) oldest = i;
    }
    int k = free_i >= 0 ? free_i : oldest;
    memset(&mtu_peers[k], 0, sizeof mtu_peers[k]);
    mtu_peers[k].used = true, mtu_peers[k].ip = ip, mtu_peers[k].port = port, mtu_peers[k].last_use_ns = now;
    return k;
}
static void mtu_note_rx(const struct sockaddr_in *from, int n, bool was_chunk) {
    uint64_t now = plat_now_ns();
    pthread_mutex_lock(&mtu_lock);
    int k = mtu_slot_locked(from, now);
    if (was_chunk) {
        mtu_peers[k].peer_chunked = true;
        mtu_peers[k].chunk_on = true;
        mtu_peers[k].big_stall_ns = 0;
    } else if (n >= (int)sizeof(CoopPacket)) {
        // (only a full-size state packet proves the path: through a VPN with MTU 1280-1420 the mid-size ones, 1161 B and
        // up, still arrive while every state packet is lost; they kept chunking off, seen live with 1300 B passing)
        mtu_peers[k].last_big_rx_ns = now;
        mtu_peers[k].big_stall_ns = 0;
        if (!mtu_peers[k].peer_chunked) {
            mtu_peers[k].chunk_on = false;
            mtu_peers[k].logged = false;
        }
    }
    pthread_mutex_unlock(&mtu_lock);
}
static void mtu_note_rebind(const struct sockaddr_in *old_a, const struct sockaddr_in *new_a) {
    if (old_a->sin_addr.s_addr == new_a->sin_addr.s_addr && old_a->sin_port == new_a->sin_port) return;
    uint64_t now = plat_now_ns();
    pthread_mutex_lock(&mtu_lock);
    bool chunk = false, pchunk = false;
    for (int i = 0; i < COOP_MTU_PEERS; i++)
        if (mtu_peers[i].used && mtu_peers[i].ip == old_a->sin_addr.s_addr && mtu_peers[i].port == old_a->sin_port) {
            chunk = mtu_peers[i].chunk_on, pchunk = mtu_peers[i].peer_chunked;
            break;
        }
    if (chunk) {
        int k = mtu_slot_locked(new_a, now);
        mtu_peers[k].chunk_on = true;
        mtu_peers[k].peer_chunked = mtu_peers[k].peer_chunked || pchunk;
    }
    pthread_mutex_unlock(&mtu_lock);
}
static const char *ip_masked(const struct in_addr *a, char out[INET_ADDRSTRLEN]);
static bool mtu_want_chunk(const struct sockaddr_in *to, int len) {
    if (len <= COOP_MTU_PAYLOAD) return false;
    int mode = mtu_env_mode();
    if (mode == 0) return false;
    if (mode == 1) return true;
    uint64_t now = plat_now_ns();
    bool chunk = false;
    int say = 0;
    pthread_mutex_lock(&mtu_lock);
    int k = mtu_slot_locked(to, now);
    if (!mtu_peers[k].first_big_tx_ns) mtu_peers[k].first_big_tx_ns = now;
    if (!mtu_peers[k].chunk_on) {
        if (!mtu_peers[k].last_big_rx_ns) {
            if (now - mtu_peers[k].first_big_tx_ns > 2500000000ull) {
                mtu_peers[k].chunk_on = true;
                if (!mtu_peers[k].logged) mtu_peers[k].logged = true, say = 1;
            }
        } else if (now - mtu_peers[k].last_big_rx_ns > 2500000000ull) {
            // Mid-session PMTU blackhole: full-size packets worked earlier, then stopped arriving while we
            // keep sending big datagrams continuously (e.g., VPN/tunnel/NAT reroute). Switch to <=1200B chunks.
            if (!mtu_peers[k].big_stall_ns || now - mtu_peers[k].last_big_tx_ns > 1000000000ull)
                mtu_peers[k].big_stall_ns = now;
            if (now - mtu_peers[k].big_stall_ns > 2500000000ull) {
                mtu_peers[k].chunk_on = true;
                if (!mtu_peers[k].logged) mtu_peers[k].logged = true, say = 2;
            }
        } else {
            mtu_peers[k].big_stall_ns = 0;
        }
    }
    mtu_peers[k].last_big_tx_ns = now;
    chunk = mtu_peers[k].chunk_on;
    pthread_mutex_unlock(&mtu_lock);
    if (say) {
        char ip[INET_ADDRSTRLEN];
        ip_masked(&to->sin_addr, ip);
        LOG("[coop] net: %s:%u %s (VPN/MTU drop?): switching to <=1200B chunks\n",
            ip, (unsigned)ntohs(to->sin_port),
            say == 2 ? "stopped receiving full-size packets for 2.5 s" : "received no full-size packets after 2.5 s");
    }
    return chunk;
}
static int coop_sendto_raw(CoopSocket s, const void *buf, int len, const struct sockaddr_in *to) {
    unsigned char w[2048];
    if (len < 0 || len + COOP_TAG > (int)sizeof w) return -1;
    memcpy(w, buf, (size_t)len);
    tag_put(w + len, siphash24(code_k0, code_k1, w, (size_t)len));
    if (steam_on && coop_steam_is_fake(ntohl(to->sin_addr.s_addr))) {
        int r = coop_steam_send(ntohl(to->sin_addr.s_addr), w, len + COOP_TAG);
        return r == len + COOP_TAG ? len : r;
    }
    int r = (int)sendto(s, (const char *)w, len + COOP_TAG, 0, (const struct sockaddr *)to, sizeof *to);
    return r == len + COOP_TAG ? len : r;
}
static int coop_sendto_chunked(CoopSocket s, const void *buf, int len, const struct sockaddr_in *to) {
    uint32_t mid;
    pthread_mutex_lock(&mtu_lock);
    mid = ++mtu_msg_seq;
    pthread_mutex_unlock(&mtu_lock);
    int half = (len + 1) / 2;
    if (half > COOP_MTU_PAYLOAD) return -1;
    const unsigned char *p = (const unsigned char *)buf;
    unsigned char pkt[sizeof(CoopFragHdr) + COOP_MTU_PAYLOAD];
    for (int i = 0; i < 2; i++) {
        int off = i == 0 ? 0 : half;
        int clen = i == 0 ? half : len - half;
        CoopFragHdr h = {COOP_FRAG_MAGIC, COOP_VERSION, (uint8_t)i, 2, 0, mid, (uint16_t)len, (uint16_t)clen};
        memcpy(pkt, &h, sizeof h);
        memcpy(pkt + sizeof h, p + off, (size_t)clen);
        int r = coop_sendto_raw(s, pkt, (int)sizeof h + clen, to);
        if (r != (int)sizeof h + clen) return r;
    }
    return len;
}
// Send one datagram with its tag (the size seen by the receiver: len + COOP_TAG).
static int coop_sendto(CoopSocket s, const void *buf, int len, const struct sockaddr_in *to) {
    if (len > COOP_MTU_PAYLOAD && !(steam_on && coop_steam_is_fake(ntohl(to->sin_addr.s_addr)))) {
        if (mtu_want_chunk(to, len)) return coop_sendto_chunked(s, buf, len, to);
        int r = coop_sendto_raw(s, buf, len, to);
        if (r < 0) {
#include <stdarg.h>
#ifdef _WIN32
            bool msgsize = WSAGetLastError() == WSAEMSGSIZE;
#else
            bool msgsize = errno == EMSGSIZE;
#endif
            if (msgsize && mtu_env_mode() != 0) {
                pthread_mutex_lock(&mtu_lock);
                int k = mtu_slot_locked(to, plat_now_ns());
                mtu_peers[k].chunk_on = true;
                pthread_mutex_unlock(&mtu_lock);
                return coop_sendto_chunked(s, buf, len, to);
            }
        }
        return r;
    }
    return coop_sendto_raw(s, buf, len, to);
}
// The received datagram's length without its tag, or -1 when the tag is wrong (another join code, or not ours).
static int tag_check(const unsigned char *w, int n) {
    if (n < COOP_TAG + 8) return -1;
    unsigned char t[8];
    tag_put(t, siphash24(code_k0, code_k1, w, (size_t)(n - COOP_TAG)));
    return memcmp(t, w + n - COOP_TAG, 8) ? -1 : n - COOP_TAG;
}
static uint32_t code_rejected;  // (tests, log)
bool coop_log_detail(void) {
    static _Atomic int on = -1;
    if (on < 0) {
        const char *c = getenv("SAVAGEWIND_CONTROL"), *l = sw_text(LOG);
        on = l && !strcmp(l, "player") ? 0 : (c && *c) || (l && !strcmp(l, "detail"));  // ("player": a dev run as a player's)
    }
    return on;
}
// Logs are shared when asking for help: an address is written with its second half hidden ("203.0.x.x").
static const char *ip_masked(const struct in_addr *a, char out[INET_ADDRSTRLEN]) {
    char ip[INET_ADDRSTRLEN] = "";
    inet_ntop(AF_INET, (void *)a, ip, sizeof ip);
    char *dot = strchr(ip, '.');
    if (dot) dot = strchr(dot + 1, '.');
    if (!dot) return strcpy(out, "?");
    snprintf(out, INET_ADDRSTRLEN, "%.*s.x.x", (int)(dot - ip), ip);
    return out;
}
_Static_assert(MAX_DATAGRAM + COOP_TAG <= 2048, "coop_sendto's buffer holds the largest datagram and its tag");
typedef struct Retired { uint64_t session; struct Retired *next; } Retired;
static Retired *retired; // process lifetime: never accept delayed packets from a replaced session

static bool magbeam_ok(const CoopPacket *p) {
    if (!(p->flags & COOP_FLAG_MAGBEAM))
        return !p->magbeam_tip[0] && !p->magbeam_tip[1] && !p->magbeam_tip[2];
    if (!(p->flags & COOP_FLAG_IN_WORLD) || !p->area) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(p->magbeam_tip[i]) || fabsf(p->magbeam_tip[i]) > 100000) return false;
    return coop_magbeam_dist2(p->magbeam_tip, p->pos) <= COOP_MAGBEAM_RANGE * COOP_MAGBEAM_RANGE;
}

static bool stasisfx_ok(const CoopPacket *p) {
    const CoopStasisFx *s = &p->stasisfx;
    if (s->flags & ~(COOP_STASISFX_ARROW | COOP_STASISFX_VISIBLE | COOP_STASISFX_START)) return false;
    if (s->hash) {
        if (!s->serial || !p->area || !(p->flags & COOP_FLAG_IN_WORLD)) return false;
    } else if (s->serial || s->flags || s->foe_ticks) return false;
    int x = s->direction[0], y = s->direction[1], z = s->direction[2];
    if (!(s->flags & COOP_STASISFX_ARROW)) return !(s->flags & COOP_STASISFX_VISIBLE) && !s->charge && !x && !y && !z;
    int length2 = x * x + y * y + z * z;
    return s->charge >= 1 && s->charge <= 100 && x >= -127 && y >= -127 && z >= -127 &&
           length2 >= 126 * 126 && length2 <= 128 * 128;
}

static bool packet_valid(const CoopPacket *p) {
    if (p->magic != COOP_MAGIC || p->version != COOP_VERSION || !p->session ||
        ((p->flags & COOP_FLAG_BLUE_FIRE) &&
         (p->flags & (COOP_FLAG_BURNING | COOP_FLAG_IN_WORLD)) != (COOP_FLAG_BURNING | COOP_FLAG_IN_WORLD)) ||
        ((p->flags & COOP_FLAG_LINK_ELEM) && !(p->flags & COOP_FLAG_IN_WORLD)) || p->anim >= COOP_ANIM_COUNT ||
        p->anim_upper >= COOP_ANIM_UPPER_COUNT || p->face >= COOP_FACE_COUNT || !weapon_name_ok(p->weapon) ||
        (p->aim_flags & ~COOP_AIM_FLAGS) || p->aim_pitch < -90 || p->aim_pitch > 90 || p->aim_yaw < -127 ||
        !weapon_name_ok(p->armor[0]) || !weapon_name_ok(p->armor[1]) || !weapon_name_ok(p->armor[2]) ||
        !isfinite(p->yaw) || fabsf(p->yaw) > 360 || !isfinite(p->speed) || p->speed < 0 || p->speed > 1000 ||
        p->weather > COOP_WEATHER_TYPES || p->moon_day > COOP_MOON_DAY_ON ||
        (p->origin && (p->weather || p->moon_day || p->bloodmoon)) || p->origin >= COOP_MAX_PLAYERS ||
        p->your_id >= COOP_MAX_PLAYERS || (p->role & ~(COOP_ROLE_PARTNER | COOP_ROLE_WORLD)))  // (56, 58)
        return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(p->pos[i]) || fabsf(p->pos[i]) > 100000) return false;
    if (!magbeam_ok(p) || !stasisfx_ok(p)) return false;
    for (int i = 0; i < COOP_GEAR_COUNT; i++)
        if (!gear_ok(&p->gear[i])) return false;
    for (int i = 0; i < COOP_BOMBS; i++)
        if (!coop_bomb_ok(&p->bombs[i])) return false;
    if (!coop_horse_ok(&p->horse)) return false;
    for (int i = 0; i < COOP_HELD_ITEMS; i++)
        if (!held_ok(&p->held[i])) return false;
    for (int i = 0; i < COOP_SHOT_VIEWS; i++)
        if (!coop_shot_view_ok(&p->shots[i])) return false;
    return true;
}

static bool session_retired(uint64_t session) {
    for (Retired *r = retired; r; r = r->next) if (r->session == session) return true;
    return false;
}

static bool adopt_session(uint64_t session) {
    if (peer_session == session) return true;
    if (session_retired(session)) return false;
    if (peer_session) {
        Retired *r = malloc(sizeof *r);
        if (!r) return false;
        *r = (Retired){peer_session, retired};
        retired = r;
    }
    peer_session = session;
    return true;
}

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CoopState local;
static uint32_t sent, received;
static uint8_t sent_weather, sent_moon_day;
static _Atomic bool running;  // (read by every thread; written with `lock` and `session_lock` held)
static bool have_peer, host_mode;  // host_mode: no SAVAGEWIND_COOP_PEER, the peer is whoever calls
static struct sockaddr_in peer;
static CoopSocket sock = COOP_BAD_SOCKET;

// (protocol 56) What we know of each other player, by player id: their newest state packet and what came with it,
// their AS tree and ragdoll pose. The partner's view is views[partner_pid] (the old single "remote").
typedef struct {
    CoopState st;
    CoopBomb bombs[COOP_BOMBS];
    CoopShotView shots[COOP_SHOT_VIEWS];
    CoopHorse horse;
    uint64_t at_ns;  // when the newest state packet arrived (0: none yet)
    uint32_t seq;
    CoopAsTree astree;
    uint32_t astree_seq;
    uint64_t astree_ns;  // 0: none
    CoopPose pose;
    uint32_t pose_seq;
    uint64_t pose_ns;    // 0: none
} PlayerView;
static PlayerView views[COOP_MAX_PLAYERS];
static int my_id = -1;        // host: 0 (coop_net_init); guest: as the host says (your_id)
static int partner_pid = -1;  // the world partner's id: host: its partner guest; guest: 0 while the host says so
static bool guest_partner = true;  // guest: the host's role bit (an extra guest has no world partner)
static bool guest_world_all;       // (58) guest: the host shares the world with every guest (COOP_ROLE_WORLD)
// (58) SAVAGEWIND_COOP_MULTIWORLD=0: the world is shared with the partner only (the phase-1 extras). The host's
// setting decides for everyone; a guest with it off still keeps its world to itself.
static bool multiworld_on(void) {
    static _Atomic int on = -1;
    if (on < 0) on = sw_on(MULTIWORLD);
    return on;
}
static uint8_t players_mask;       // guest: the ids the host says are connected
// host: each guest's connection, by its id (the partner's too: conn[partner_pid] mirrors peer / peer_session)
static struct {
    bool used;
    struct sockaddr_in addr;
    uint64_t session, last_ns, restarted_ns;
} conn[COOP_MAX_PLAYERS];
static int view_pid = -1;  // (game thread) coop_net_view

// (62) names and ping (lock held): by player id; name_t / name_t_at: the newest t_ns heard from that player (a guest:
// [0] = the host's) and when, echoed back so the sender can time the round trip
static char names[COOP_MAX_PLAYERS][COOP_NAME_LEN];
static int pings[COOP_MAX_PLAYERS] = {-1, -1, -1, -1, -1, -1, -1, -1};
static uint64_t name_t[COOP_MAX_PLAYERS], name_t_at[COOP_MAX_PLAYERS], name_changed_ns[COOP_MAX_PLAYERS];
static char local_name[COOP_NAME_LEN];
static bool readies[COOP_MAX_PLAYERS], local_ready;  // (130, ROOM) "ready" in the lobby
static uint8_t tints[COOP_MAX_PLAYERS], local_tint;  // (65) tunic colours by player id, ours
// (109, LOOKS) The tunic byte carries the player's look index in its high nibble and the tint in its low nibble:
// look 0 = Link, 1..15 = the overlay's look <n> (coop_look/, coop_look2/, ...; fs.c). (104/108 used bit 4 only.)
#define COOP_LOOK_SHIFT 4
static uint8_t looks[COOP_MAX_PLAYERS], local_look;  // (104) look index by player id, ours
// (101, ENEMYHP) enemy life percent per extra player: ours (a host sends it), the host's (a guest; -1 not heard yet)
static int local_enemy_hp = 0, host_enemy_hp = -1;
static int local_revive = 0, host_revive = -1;  // (103) COOP_REVIVE_*
static int local_respawn = 0, host_respawn = -1;  // (106) COOP_RESPAWN_*
#define COOP_SHARE_OPT_KNOWN        1u
#define COOP_SHARE_OPT_PROG         2u
#define COOP_SHARE_OPT_INV          4u
#define COOP_SHARE_OPT_VRANGE_SHIFT 3u
#define COOP_SHARE_OPT_VRANGE_MASK  0x18u  // (107) host voice_range (0..3)
#define COOP_SHARE_OPT_REST_HOST    0x20u  // (107) host rest_mode (0 Vote, 1 Host only)
#define COOP_SHARE_OPT_RUPEES       0x40u  // (108) host "Share rupees"
#define COOP_SHARE_OPT_HOSTSAVE     0x80u  // (118) host "Host saves for everyone"
#define COOP_SHARE_OPT_MASK         0xffu
static int local_share_prog = 0, host_share_prog = -1;  // (106, Issue #9)
static int local_share_inv = 0, host_share_inv = -1;    // (106, Issue #9)
static int local_share_rupees = 0, host_share_rupees = -1;  // (108)
static int local_share_buffs = 0, host_share_buffs = -1;    // (#192, FOODBUFF)
static int local_share_upgrades = 1, host_share_upgrades = -1;  // (#193, SHAREUPGRADES; default on)
static int local_voice_range = 1, host_voice_range = -1;  // (107) 0..3 (default 1 = 30 m)
static int local_rest_mode = 0, host_rest_mode = -1;      // (107) COOP_REST_*
static int local_hostsave = 0, host_hostsave = -1;        // (118) "Host saves for everyone"
// (111) shared cutscenes / player damage (1 on), the Coliseum Lynel level (0..4): ours, the host's (-1 not heard)
static int local_story = 1, host_story = -1, local_pvp = 1, host_pvp = -1, local_arena = 0, host_arena = -1, local_liveworld = 0, host_liveworld = -1, local_lwhits = 1, host_lwhits = -1;
static void view_reset(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return;
    memset(&views[pid], 0, sizeof views[pid]);
    names[pid][0] = 0, readies[pid] = false, tints[pid] = 0, looks[pid] = 0, pings[pid] = -1, name_t[pid] = name_t_at[pid] = name_changed_ns[pid] = 0;
}
// (lock held) The view the partner calls read now: coop_net_view's player, else the partner's (NULL: none).
static PlayerView *view_cur(void) {
    int pid = view_pid >= 0 ? view_pid : partner_pid;
    return pid >= 0 && pid < COOP_MAX_PLAYERS ? &views[pid] : NULL;
}
static double age_of(uint64_t at_ns) {
    uint64_t now = plat_now_ns();
    return now > at_ns ? (now - at_ns) / 1e9 : 0;
}

void coop_net_view(int pid) { view_pid = pid >= 0 ? pid : -1; }  // (>= COOP_MAX_PLAYERS: nobody)
int coop_net_my_id(void) {
    pthread_mutex_lock(&lock);
    int id = my_id;
    pthread_mutex_unlock(&lock);
    return id;
}
int coop_net_partner_id(void) {
    pthread_mutex_lock(&lock);
    int id = partner_pid;
    pthread_mutex_unlock(&lock);
    return id;
}
uint32_t coop_net_players(double max_age_s) {
    uint32_t m = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < COOP_MAX_PLAYERS; i++)
        if (i != my_id && views[i].at_ns && age_of(views[i].at_ns) <= max_age_s) m |= 1u << i;
    pthread_mutex_unlock(&lock);
    return m;
}

void coop_net_set_local(const CoopState *s) {
    pthread_mutex_lock(&lock);
    local = *s;
    pthread_mutex_unlock(&lock);
}

static CoopBomb local_bombs[COOP_BOMBS];  // (protocol 33)
void coop_net_set_bombs(const CoopBomb *b, int n) {
    pthread_mutex_lock(&lock);
    memset(local_bombs, 0, sizeof local_bombs);
    for (int i = 0; i < n && i < COOP_BOMBS; i++)
        if (coop_bomb_ok(&b[i])) local_bombs[i] = b[i];
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_bombs(CoopBomb out[COOP_BOMBS], double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->at_ns != 0;
    if (ok) {
        memcpy(out, v->bombs, sizeof v->bombs);
        if (age_s) *age_s = age_of(v->at_ns);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

static CoopShotView local_shots[COOP_SHOT_VIEWS];  // (protocol 52)
void coop_net_set_shot_views(const CoopShotView *v, int n) {
    pthread_mutex_lock(&lock);
    memset(local_shots, 0, sizeof local_shots);
    for (int i = 0; i < n && i < COOP_SHOT_VIEWS; i++)
        if (coop_shot_view_ok(&v[i])) local_shots[i] = v[i];
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_shot_views(CoopShotView out[COOP_SHOT_VIEWS], double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->at_ns != 0;
    if (ok) {
        memcpy(out, v->shots, sizeof v->shots);
        if (age_s) *age_s = age_of(v->at_ns);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

static CoopHorse local_horse;  // (39, coop-polish)
void coop_net_set_horse(const CoopHorse *h) {
    pthread_mutex_lock(&lock);
    if (h && coop_horse_ok(h)) local_horse = *h;
    else memset(&local_horse, 0, sizeof local_horse);
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_horse(CoopHorse *out, double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->at_ns != 0;
    if (ok) {
        *out = v->horse;
        if (age_s) *age_s = age_of(v->at_ns);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

bool coop_net_get_remote(CoopState *out, double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->at_ns != 0;
    if (ok) {
        *out = v->st;
        if (age_s) *age_s = age_of(v->at_ns);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

bool coop_net_get_host(CoopState *out, double *age_s, uint64_t *session) {
    pthread_mutex_lock(&lock);
    bool ok = !host_mode && views[0].at_ns;
    if (ok) {
        *out = views[0].st;
        *age_s = age_of(views[0].at_ns);
        *session = peer_session;
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

// The host's clock (plat_now_ns there): the host's own; a guest's estimate from the host's ping/name packet (its clock
// has a different epoch), 0 when not known.
uint64_t coop_net_host_clock_ns(void) {
    if (host_mode) return plat_now_ns();
    pthread_mutex_lock(&lock);
    uint64_t elapsed = plat_now_ns() - name_t_at[0];
    uint64_t estimate = name_t[0] && elapsed < 5000000000ull ? name_t[0] + elapsed : 0;
    pthread_mutex_unlock(&lock);
    return estimate;
}

// A strike's time (the host's clock) within 1 s of now. (GUESTBOLT, 2026-12-06) also on the host, for a guest's strike.
bool coop_net_lightning_recent(uint64_t at_ns) {
    uint64_t estimate = coop_net_host_clock_ns();
    return estimate && (at_ns > estimate ? at_ns - estimate < 1000000000ull : estimate - at_ns < 1000000000ull);
}

void coop_net_stats(uint32_t *s, uint32_t *r, bool *peer_known) {
    pthread_mutex_lock(&lock);
    *s = sent, *r = received, *peer_known = have_peer;
    pthread_mutex_unlock(&lock);
}

bool coop_net_on(void) { return running; }

static CoopEnemyDamage local_enemies[COOP_ENEMY_LOCAL_MAX];  // (n6: the host's list may be longer than a packet)
static uint16_t enemy_generation;
static int local_enemy_count;
static float local_hour = -1, remote_hour = -1;  // hour of day (enemy packet), -1: unknown
static uint64_t remote_hour_ns;
static CoopSpawnName local_names[COOP_SPAWN_NAMES];
#define REMOTE_NAMES 128
static CoopSpawnName remote_names[REMOTE_NAMES];
static int remote_name_next;  // (ring: the oldest name is replaced)

// (58) The world data of one link: a guest: wl[0] = the host; the host: wl[g] = guest g (every guest that shares the
// world: the partner, and with SAVAGEWIND_COOP_MULTIWORLD every guest). Its enemy entries and the reliable events
// to / from it. (Before 58 there was one of each: the partner's.)
typedef struct {
    CoopEnemyDamage en[REMOTE_ENEMIES];  // (full: the longest-unheard entry is replaced)
    uint32_t pos_seq[REMOTE_ENEMIES];    // packet seq of each position (newest wins)
    uint64_t pos_at[REMOTE_ENEMIES];     // when it arrived (0: never)
    uint64_t heard[REMOTE_ENEMIES];      // when the link last sent this enemy at all
    uint32_t flags_seq[REMOTE_ENEMIES];  // packet seq of the flags kept in en[].flags
    uint32_t dmg_floor[REMOTE_ENEMIES];      // (#80 SAVELOADHP) the total when we loaded a save: only damage past it counts here
    int n;
    CoopEvent out[EVENT_QUEUE];  // unacknowledged, oldest first
    int out_count;
    uint32_t out_next_id;        // restarts at 1 for every new session of the link
    uint32_t in_last;            // the last event id taken in order from the link
    uint64_t ack_until_ns;       // keep sending event packets (with our ack) until then
} WorldLink;
static WorldLink wl[COOP_MAX_PLAYERS];
// Reliable events received in order, not yet taken by the game thread (from every link; type's high byte = origin).
static CoopEvent in_events[EVENT_QUEUE];
static int in_count;
static uint32_t relay_dropped;  // (58, host) relayed events another guest's full queue could not take

static void ol_reset(int L);
static void link_reset(int L) {  // (lock held) a new session of the link: its world data starts again
    if (L < 0 || L >= COOP_MAX_PLAYERS) return;
    WorldLink *w = &wl[L];
    w->n = 0, w->out_count = 0, w->out_next_id = 1, w->in_last = 0, w->ack_until_ns = 0;
    ol_reset(L);
}
// host (lock held): does guest g share the world with us?
static bool conn_recent(int g, uint64_t now);
static bool link_world(int g) {
    return g > 0 && g < COOP_MAX_PLAYERS && conn_recent(g, plat_now_ns()) && (g == partner_pid || multiworld_on());
}
// host (lock held): does guest g keep a place in our world, silent or not? What happens while it is silent waits in its
// event queue for its return (PR 165 follow-up: link_world alone dropped everything after 30 s of silence).
static bool link_kept(int g) {
    return g > 0 && g < COOP_MAX_PLAYERS && conn[g].used && conn[g].session && (g == partner_pid || multiworld_on());
}
// (lock held) the links that hold world data now
static bool link_on(int L) {
    if (!host_mode) return L == 0 && guest_partner;
    return link_world(L);
}

// (58) Which events stay between the host and one guest (the partner) instead of going to every player: a hit on the
// other player's avatar (it names the receiver's own Link), and (only without MULTIWORLD, 59) the shared physics
// objects' events. Everything else is a world event: the host relays it to every other guest, whose
// game checks it like one of the host's (distance to its own Link, area...).
#define EV_NUM_OBJ 8  // (runtime/coop/objects.inc EV_OBJ)
static bool ev_pairwise(uint16_t type, const uint8_t *data, int len) {
    if (type == COOP_EV_WILD_POLL || type == COOP_EV_WILD_ROSTER) return true;
    if (type == COOP_EV_DISH || type == COOP_EV_DISH_RESULT) return true;
    if (type == COOP_EV_SHRINE_RIDE || type == COOP_EV_SHRINE_DOOR) return true;
    if ((type & 0xff) == EV_NUM_OBJ) return !multiworld_on();  // (59: objects shared with every world player)
    if ((type & 0xff) == COOP_EV_AREAFX) return !(len >= 1 && data[0] == COOP_AREAFX_BOMB);
    return false;
}
// (lock held) queue an event on one link; origin: who it comes from (0: us / the host)
static bool link_push(int L, uint16_t type, const void *data, int len, int origin) {
    WorldLink *w = &wl[L];
    if (w->out_count >= EVENT_QUEUE) return false;
    if (!w->out_next_id) w->out_next_id = 1;
    CoopEvent *e = &w->out[w->out_count++];
    memset(e, 0, sizeof *e);
    e->id = w->out_next_id++, e->type = (uint16_t)((type & 0xff) | (origin << 8)), e->len = (uint16_t)len;
    memcpy(e->data, data, (size_t)len);
    return true;
}

static bool lightning_payload_ok(const void *data, int len) {
    CoopLightning e;
    if (len != sizeof e) return false;
    memcpy(&e, data, sizeof e);
    return coop_lightning_ok(&e);
}

_Static_assert(sizeof(CoopShrineRide) == 16 && sizeof(CoopShrineDoor) == 16 && 16 <= COOP_EVENT_DATA,
               "co-op shrine event layout");
static bool shrine_pos_ok(const float pos[3]) {
    for (int i = 0; i < 3; i++)
        if (!isfinite(pos[i]) || fabsf(pos[i]) > 10000.0f) return false;
    return true;
}
bool coop_shrine_ride_ok(const CoopShrineRide *ride) {
    return ride->hash && shrine_pos_ok(ride->pos);
}
bool coop_shrine_door_ok(const CoopShrineDoor *door) {
    return (door->dungeon <= COOP_SHRINE_MAX || door->dungeon == COOP_SHRINE_DOOR_SCENE) && shrine_pos_ok(door->pos);
}
static bool shrine_type(uint16_t type) {
    return type == COOP_EV_SHRINE_RIDE || type == COOP_EV_SHRINE_DOOR;
}
static bool shrine_payload_ok(uint16_t type, const void *data, int len) {
    if (type == COOP_EV_SHRINE_RIDE) {
        CoopShrineRide ride;
        if (len != sizeof ride) return false;
        memcpy(&ride, data, sizeof ride);
        return coop_shrine_ride_ok(&ride);
    }
    CoopShrineDoor door;
    if (len != sizeof door) return false;
    memcpy(&door, data, sizeof door);
    return coop_shrine_door_ok(&door);
}

_Static_assert(sizeof(CoopDishOffer) == 96 && sizeof(CoopDishResult) == 32 &&
               sizeof(CoopDishOffer) <= COOP_EVENT_DATA, "co-op dish wire layout");

bool coop_dish_offer_ok(const CoopDishOffer *offer) {
    const CoopDish *dish = &offer->dish;
    const char *end = memchr(dish->name, 0, sizeof dish->name);
    if (!offer->from || offer->from == offer->to || !offer->id || !offer->area || offer->pad[0] || offer->pad[1] ||
        offer->from_pid >= COOP_MAX_PLAYERS || offer->to_pid >= COOP_MAX_PLAYERS || offer->from_pid == offer->to_pid ||
        !end || end == dish->name + 10 || strncmp(dish->name, "Item_Cook_", 10)) return false;
    for (const char *p = dish->name + 10; p < end; p++) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_')) return false;
    }
    return dish->hearts >= 0 && dish->hearts <= 120 &&
           dish->seconds >= 0 && dish->seconds <= 1800 &&
           dish->price >= 0 && dish->price <= 99999 &&
           dish->effect >= -1 && dish->effect <= 32 &&
           isfinite(dish->level) && dish->level >= 0 && dish->level <= 120 && dish->level == truncf(dish->level);
}

bool coop_dish_result_ok(const CoopDishResult *result) {
    return result->from && result->to && result->from != result->to && result->id &&
           result->accepted <= 1 && !result->pad[0] && !result->pad[1] && result->from_pid < COOP_MAX_PLAYERS &&
           result->to_pid < COOP_MAX_PLAYERS && result->from_pid != result->to_pid;
}

static bool dish_type(uint16_t type) {
    return type == COOP_EV_DISH || type == COOP_EV_DISH_RESULT;
}

// (DISHINV, lock held) Player pid's session as we know it: the host knows every guest's; a guest only the host's
// (0 for another guest). 0 too while there is no world link to pid.
static bool dish_link(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || pid == my_id || my_id < 0 || !local_session) return false;
    if (host_mode) return pid > 0 && link_world(pid) && (pid != partner_pid || (have_peer && peer_session));
    return have_peer && peer_session && guest_partner && (pid == 0 || guest_world_all);
}
static uint64_t dish_session_of(int pid) {
    if (!dish_link(pid)) return 0;
    return host_mode ? conn[pid].session : pid == 0 ? peer_session : 0;
}
bool coop_net_dish_session(int pid, uint64_t *ours, uint64_t *theirs) {
    pthread_mutex_lock(&lock);
    bool ok = dish_link(pid);
    *ours = local_session, *theirs = dish_session_of(pid);
    pthread_mutex_unlock(&lock);
    return ok;
}
static bool dish_parse(uint16_t type, const void *data, int len, CoopDishOffer *o, CoopDishResult *r) {
    if (type == COOP_EV_DISH) {
        if (len != sizeof *o) return false;
        memcpy(o, data, sizeof *o);
        return coop_dish_offer_ok(o);
    }
    if (len != sizeof *r) return false;
    memcpy(r, data, sizeof *r);
    return coop_dish_result_ok(r);
}
// (lock held) Ours to send to player pid: from us (session and id), to pid (its session where we know it; a guest's
// offer to another guest has to = 0).
static bool dish_send_ok(int pid, uint16_t type, const void *data, int len) {
    CoopDishOffer o;
    CoopDishResult r;
    if (!dish_link(pid) || !dish_parse(type, data, len, &o, &r)) return false;
    uint64_t them = dish_session_of(pid);
    if (type == COOP_EV_DISH)
        return o.from == local_session && o.from_pid == my_id && o.to_pid == pid && (them ? o.to == them : !o.to);
    return r.from == local_session && r.from_pid == my_id && r.to_pid == pid && (!them || r.to == them);
}
// (host, lock held) Guest L's dish event for guest target: from L (its session) to target; an offer gets target's
// session filled in (data is changed), a result must already name it.
static bool dish_relay_ok(int L, int target, uint16_t type, uint8_t *data, int len) {
    CoopDishOffer o;
    CoopDishResult r;
    if (target <= 0 || target >= COOP_MAX_PLAYERS || target == L || !dish_link(target) || !link_world(L) ||
        !dish_parse(type, data, len, &o, &r)) return false;
    uint64_t them = conn[target].session;
    if (type == COOP_EV_DISH) {
        if (o.from != conn[L].session || o.from_pid != L || o.to_pid != target || (o.to && o.to != them)) return false;
        o.to = them;
        memcpy(data, &o, sizeof o);
        return true;
    }
    return r.from == conn[L].session && r.from_pid == L && r.to_pid == target && r.to == them;
}
// (lock held) A dish event for us from player origin (host: guest origin's session; a guest: the host's session when
// the host sent it, else the host checked the sender when it passed it on).
static bool dish_recv_ok(int origin, uint16_t type, const void *data, int len) {
    CoopDishOffer o;
    CoopDishResult r;
    if (origin < 0 || origin >= COOP_MAX_PLAYERS || origin == my_id || !dish_link(origin) ||
        !dish_parse(type, data, len, &o, &r)) return false;
    uint64_t from_s = host_mode ? conn[origin].session : origin == 0 ? peer_session : 0;
    uint64_t from = type == COOP_EV_DISH ? o.from : r.from, to = type == COOP_EV_DISH ? o.to : r.to;
    int from_pid = type == COOP_EV_DISH ? o.from_pid : r.from_pid, to_pid = type == COOP_EV_DISH ? o.to_pid : r.to_pid;
    return to == local_session && to_pid == my_id && from_pid == origin && (!from_s || from == from_s);
}

bool coop_net_send_event(uint16_t type, const void *data, int len) {
    if (len < 0 || len > COOP_EVENT_DATA || type > 0xff) return false;
    if (dish_type(type) || shrine_type(type)) return false;  // addressed to one player
    pthread_mutex_lock(&lock);
    bool ok = false;
    if (type == COOP_EV_LIGHTNING && (!host_mode || !lightning_payload_ok(data, len))) {
        pthread_mutex_unlock(&lock);
        return false;
    }
    if (!host_mode) {
        ok = have_peer && peer_session && guest_partner && link_push(0, type, data, len, 0);
    } else {
        bool pair = ev_pairwise(type, data, len);
        for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
            if (!link_kept(g) || (pair && g != partner_pid)) continue;
            if (g == partner_pid && !(have_peer && peer_session)) continue;
            if (link_push(g, type, data, len, 0)) ok = true;
        }
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

// (60) An event for one player only: pid 0 = the host, else that guest. The host queues it on that guest's link; a
// guest sends it to the host with the target in the type's high byte (0: the host itself), and the host passes it on
// to that guest with our id as origin (take_events). Only to a player whose world is shared with ours.
bool coop_net_send_event_to(int pid, uint16_t type, const void *data, int len) {
    if (len < 0 || len > COOP_EVENT_DATA || type > 0xff || pid < 0 || pid >= COOP_MAX_PLAYERS) return false;
    pthread_mutex_lock(&lock);
    // (GUESTBOLT) a guest sends its own strikes to the host only (pid 0), never passed on to another guest
    if ((type == COOP_EV_LIGHTNING && ((!host_mode && pid != 0) || !lightning_payload_ok(data, len))) ||
        (shrine_type(type) && !shrine_payload_ok(type, data, len)) ||
        (dish_type(type) && !dish_send_ok(pid, type, data, len))) {
        pthread_mutex_unlock(&lock);
        return false;
    }
    bool ok = false;
    if (!host_mode) {
        ok = pid != my_id && have_peer && peer_session && guest_partner && link_push(0, type, data, len, pid);
    } else if (pid > 0 && link_kept(pid) && (pid != partner_pid || (have_peer && peer_session))) {
        ok = link_push(pid, type, data, len, 0);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

bool coop_net_next_event_from(uint16_t *type, void *data, int *len, int *origin) {
    pthread_mutex_lock(&lock);
    bool ok = in_count > 0;
    if (ok) {
        *type = in_events[0].type & 0xff, *len = in_events[0].len;
        if (origin) *origin = in_events[0].type >> 8;
        memcpy(data, in_events[0].data, COOP_EVENT_DATA);
        memmove(in_events, in_events + 1, sizeof *in_events * (size_t)--in_count);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}
bool coop_net_next_event(uint16_t *type, void *data, int *len) { return coop_net_next_event_from(type, data, len, NULL); }

// (lock held) Link L's ack drops our delivered events; its events are taken in order (a gap waits for the resend).
// Host: an event from guest L is ours to apply (origin L) and, unless pairwise, goes on to every other world guest.
static void take_events(int L, const CoopEventPacket *p) {
    WorldLink *w = &wl[L];
    int drop = 0;
    while (drop < w->out_count && (int32_t)(p->ack - w->out[drop].id) >= 0) drop++;
    if (drop) memmove(w->out, w->out + drop, sizeof *w->out * (size_t)(w->out_count -= drop));
    for (int i = 0; i < p->count && i < EVENTS_PER_PACKET; i++) {
        const CoopEvent *e = &p->e[i];
        if (e->id != w->in_last + 1 || e->len > COOP_EVENT_DATA) continue;  // (old resend, or a gap)
        if (in_count == EVENT_QUEUE) break;                                 // (full: not acknowledged, comes again)
        w->in_last = e->id;
        uint16_t type = e->type & 0xff;
        int target = host_mode ? e->type >> 8 : 0;  // (60) a guest's event for another player only: passed on
        const uint8_t *payload = e->data;
        uint8_t stamped[COOP_EVENT_DATA];  // (DISHINV) a dish offer passed on, the receiver's session filled in
        if (dish_type(type)) {
            if (target) {
                memcpy(stamped, e->data, COOP_EVENT_DATA);
                if (!dish_relay_ok(L, target, type, stamped, e->len)) continue;
                payload = stamped;
            } else if (!dish_recv_ok(host_mode ? L : e->type >> 8, type, e->data, e->len)) continue;
        }
        if (type == COOP_EV_LIGHTNING && (e->type >> 8 || !lightning_payload_ok(e->data, e->len)))  // (GUESTBOLT: host takes a guest's)
            continue;
        if (shrine_type(type) && !shrine_payload_ok(type, e->data, e->len)) continue;
        if (target) {
            if (in_count == EVENT_QUEUE) break;  // (keeps the order with the events below: comes again)
            w->in_last = e->id;
            if (target < COOP_MAX_PLAYERS && target != L && link_kept(target) && !link_push(target, type, payload, e->len, L) &&
                !(relay_dropped++ % 64))
                LOG("[coop] player %d's event queue is full: an event of player %d for it not passed on (%u so far)\n",
                    target, L, relay_dropped);
            continue;
        }
        int origin = host_mode ? L : e->type >> 8;  // (a guest: the host names the player it relays)
        if (origin >= COOP_MAX_PLAYERS || (!host_mode && origin == my_id && my_id > 0)) continue;
        if (host_mode && L != partner_pid && type == EV_NUM_OBJ && !multiworld_on()) continue;  // (objects: the partner's only)
        in_events[in_count] = *e;
        in_events[in_count++].type = (uint16_t)(type | (origin << 8));
        if (host_mode && !ev_pairwise(type, e->data, e->len))
            for (int g = 1; g < COOP_MAX_PLAYERS; g++)
                if (g != L && link_kept(g) && !link_push(g, type, e->data, e->len, L) && !(relay_dropped++ % 64))
                    LOG("[coop] player %d's event queue is full: an event of player %d not passed on (%u so far)\n", g, L,
                        relay_dropped);
    }
    if (p->count) w->ack_until_ns = plat_now_ns() + 2000000000ull;  // (answer with our ack for a while)
}

void coop_net_set_spawn_names(const CoopSpawnName *n, int count) {
    pthread_mutex_lock(&lock);
    memset(local_names, 0, sizeof local_names);
    for (int i = 0; i < count && i < COOP_SPAWN_NAMES; i++) local_names[i] = n[i];
    pthread_mutex_unlock(&lock);
}

// Actor names: "Enemy_" (or, protocol 55, "Animal_": SPAWNANIMALS) and the actor-name alphabet, terminated within
// the field. (Probe 2026-11-16: animal names were dropped here, so no run-time animal copy was ever made.)
// (2026-12-04, ROADNPC) also "Npc_Road_": the host's run-time road travellers (coop/roadnpc.inc; no layout change).
static bool spawn_name_ok(const char *s) {
    if (strncmp(s, "Enemy_", 6) && strncmp(s, "Animal_", 7) && strncmp(s, "Npc_Road_", 9)) return false;
    for (int i = 0; i < COOP_SPAWN_NAME_LEN; i++) {
        char ch = s[i];
        if (!ch) return i > 6;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return false;
}

bool coop_net_remote_spawn_name(uint32_t id, char *out, size_t cap) {
    bool ok = false;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < REMOTE_NAMES && !ok; i++)
        if (remote_names[i].id == id) snprintf(out, cap, "%s", remote_names[i].name), ok = true;
    pthread_mutex_unlock(&lock);
    return ok;
}

// (lock held)
static void take_remote_names(const CoopEnemyPacket *p) {
    for (int i = 0; i < COOP_SPAWN_NAMES; i++) {
        const CoopSpawnName *n = &p->names[i];
        if (!(n->id & 0x80000000u) || !spawn_name_ok(n->name)) continue;
        int k = 0;
        while (k < REMOTE_NAMES && remote_names[k].id != n->id) k++;
        if (k < REMOTE_NAMES) continue;
        remote_names[remote_name_next] = *n;
        remote_name_next = (remote_name_next + 1) % REMOTE_NAMES;
    }
}

void coop_net_set_hour(float hour) {
    pthread_mutex_lock(&lock);
    local_hour = hour;
    pthread_mutex_unlock(&lock);
}

bool coop_net_remote_hour(float *hour, double *age_s) {
    pthread_mutex_lock(&lock);
    bool ok = remote_hour >= 0 && remote_hour_ns;
    if (ok) *hour = remote_hour, *age_s = (plat_now_ns() - remote_hour_ns) / 1e9;
    pthread_mutex_unlock(&lock);
    return ok;
}

void coop_net_set_enemies(const CoopEnemyDamage *e, int n) {
    if (n < 0) n = 0;
    if (n > COOP_ENEMY_LOCAL_MAX) n = COOP_ENEMY_LOCAL_MAX;
    pthread_mutex_lock(&lock);
    if (!host_mode && n > COOP_ENEMY_MAX) n = COOP_ENEMY_MAX;  // (a guest's list is its packet)
    if (n > 0) memcpy(local_enemies, e, sizeof *e * (size_t)n);
    local_enemy_count = n;
    pthread_mutex_unlock(&lock);
}

bool coop_net_is_host(void) {
    pthread_mutex_lock(&lock);
    bool h = running && host_mode;
    pthread_mutex_unlock(&lock);
    return h;
}

// ---- shared physics objects
// (59) One table per link: a guest: [0] = what the host sends (its own objects and every other player's, merged: one
// entry per object, the winning claim, `pid` = its owner); the host: [g] = guest g's own objects (pid = g). Before 59
// there was one table, the partner's.
static CoopObject local_objects[COOP_OBJ_MAX];
static int local_object_count;
typedef struct {
    CoopObject o[REMOTE_OBJECTS];
    uint32_t seq[REMOTE_OBJECTS];
    uint64_t at[REMOTE_OBJECTS];  // when it arrived (0: never)
    int n;
} ObjLink;
static ObjLink ol[COOP_MAX_PLAYERS];
static void ol_reset(int L) {
    if (L >= 0 && L < COOP_MAX_PLAYERS) ol[L].n = 0;
}
#define OBJ_FRESH_NS 1500000000ull  // an entry this old still counts as the owner's (runtime/coop objects OBJ_STALE_S)
#define OBJ_RELAY_NS 1000000000ull  // (host) another guest's entry is passed on while it is this fresh
void coop_net_set_objects(const CoopObject *o, int n) {
    if (n < 0) n = 0;
    if (n > COOP_OBJ_MAX) n = COOP_OBJ_MAX;
    pthread_mutex_lock(&lock);
    memcpy(local_objects, o, sizeof *o * (size_t)n);
    for (int i = 0; i < n; i++) local_objects[i].pid = (uint8_t)(my_id > 0 ? my_id : 0);
    local_object_count = n;
    pthread_mutex_unlock(&lock);
}
bool coop_object_ok(const CoopObject *o) {
    for (int k = 0; k < 3; k++)
        if (!isfinite(o->pos[k]) || fabsf(o->pos[k]) > 100000 || !isfinite(o->vel[k]) || fabsf(o->vel[k]) > 1000) return false;
    if (o->flags & COOP_OBJ_RAIL) {  // (94) a rail lift: rot = {start, dest, dir 0/1, wait or -1}, not a quaternion
        for (int k = 0; k < 4; k++)
            if (!isfinite(o->rot[k]) || fabsf(o->rot[k]) > 100000) return false;
        return o->rot[2] >= 0 && o->rot[2] <= 1 && o->hash != 0 && o->pid < COOP_MAX_PLAYERS;
    }
    float norm2 = 0;
    for (int k = 0; k < 4; k++) {
        if (!isfinite(o->rot[k]) || fabsf(o->rot[k]) > 1.01f) return false;
        norm2 += o->rot[k] * o->rot[k];
    }
    return norm2 >= 0.5f && norm2 <= 1.5f && o->hash != 0 && o->pid < COOP_MAX_PLAYERS;
}
// (lock held) Link L's object datagram. Host: the entries are guest L's own (pid = L, whatever it says). Guest: the
// host's merged view; an entry naming us as its owner is dropped (ours is ours).
static void take_remote_objects(int L, const CoopObjPacket *p) {
    ObjLink *t = &ol[L];
    for (int i = 0; i < p->count && i < COOP_OBJ_MAX; i++) {
        CoopObject o = p->o[i];
        if (host_mode) o.pid = (uint8_t)L;
        if (!coop_object_ok(&o) || (!host_mode && my_id > 0 && o.pid == my_id)) continue;
        if (!(o.flags & COOP_OBJ_RAIL)) {
            float norm2 = 0;
            for (int k = 0; k < 4; k++) norm2 += o.rot[k] * o.rot[k];
            float inv_norm = 1 / sqrtf(norm2);
            for (int k = 0; k < 4; k++) o.rot[k] *= inv_norm;
        }
        int k = 0;
        while (k < t->n && t->o[k].hash != o.hash) k++;
        if (k == t->n) {
            if (t->n == REMOTE_OBJECTS) {  // full: replace the one not heard of for the longest
                k = 0;
                for (int j = 1; j < t->n; j++)
                    if (t->at[j] < t->at[k]) k = j;
            } else {
                t->n++;
            }
            t->at[k] = 0;
        }
        if (t->at[k] && (int32_t)(p->seq - t->seq[k]) <= 0) continue;  // (an older packet)
        t->o[k] = o;
        t->o[k].flags &= COOP_OBJ_OWNED | COOP_OBJ_CARRIED | COOP_OBJ_STASIS | COOP_OBJ_RAIL;
        t->seq[k] = p->seq, t->at[k] = plat_now_ns();
    }
}
// Does claim a beat claim b? A newer generation wins; a tie: the lower player id (the host, 0, first).
static bool obj_claim_beats(const CoopObject *a, const CoopObject *b) {
    int16_t d = (int16_t)(a->gen - b->gen);
    return d > 0 || (d == 0 && a->pid < b->pid);
}
// (lock held) The winning entry for an object among the links that hold world data (a guest: the host's; the host:
// every world guest's), with our own objects too when `with_local`. Entries younger than `fresh_ns` compete; with
// none, `stale_ok` gives the newest older one. at: when it arrived (local: now). False: nobody sent it.
static bool obj_pick(uint32_t hash, bool with_local, uint64_t fresh_ns, bool stale_ok, uint64_t now, CoopObject *out,
                     uint64_t *at) {
    bool have = false, have_stale = false;
    CoopObject best, stale;
    uint64_t best_at = 0, stale_at = 0;
    if (with_local)
        for (int i = 0; i < local_object_count; i++)
            if (local_objects[i].hash == hash) best = local_objects[i], best.pid = (uint8_t)(my_id > 0 ? my_id : 0), best_at = now, have = true;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L)) continue;
        const ObjLink *t = &ol[L];
        for (int k = 0; k < t->n; k++) {
            if (t->o[k].hash != hash || !t->at[k]) continue;
            if (now - t->at[k] <= fresh_ns) {
                if (!have || obj_claim_beats(&t->o[k], &best)) best = t->o[k], best_at = t->at[k], have = true;
            } else if (!have_stale || t->at[k] > stale_at) {
                stale = t->o[k], stale_at = t->at[k], have_stale = true;
            }
            break;
        }
    }
    if (have) { *out = best, *at = best_at; return true; }
    if (stale_ok && have_stale) { *out = stale, *at = stale_at; return true; }
    return false;
}
bool coop_net_remote_object(uint32_t hash, CoopObject *out, double *age_s) {
    pthread_mutex_lock(&lock);
    uint64_t now = plat_now_ns(), at = 0;
    bool ok = obj_pick(hash, false, OBJ_FRESH_NS, true, now, out, &at);
    if (ok) *age_s = (double)(now - at) / 1e9;
    pthread_mutex_unlock(&lock);
    return ok;
}
int coop_net_remote_objects(CoopObject *out, int max, double max_age_s) {
    int n = 0;
    pthread_mutex_lock(&lock);
    uint64_t now = plat_now_ns(), win = (uint64_t)(max_age_s * 1e9), at;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L)) continue;
        for (int k = 0; k < ol[L].n && n < max; k++) {
            if (!ol[L].at[k] || now - ol[L].at[k] > win) continue;
            int j = 0;
            while (j < n && out[j].hash != ol[L].o[k].hash) j++;
            if (j < n) continue;
            if (obj_pick(ol[L].o[k].hash, false, win, false, now, &out[n], &at)) n++;
        }
    }
    pthread_mutex_unlock(&lock);
    return n;
}
// (59, host, lock held) The objects guest G gets: ours and every other world guest's fresh entries, one per object:
// the winning claim (obj_claim_beats). An object whose winning claim is G's own is left out (G owns it). Returns the
// count (at most max; ours first, then the others' from a turning start, so more than fit all come in turns).
static int build_objects_for(int G, CoopObject *out, int max, uint64_t now) {
    int n = 0;
    uint64_t at;
    for (int i = 0; i < local_object_count && n < max; i++) {
        CoopObject w;
        if (!obj_pick(local_objects[i].hash, true, OBJ_RELAY_NS, false, now, &w, &at) || w.pid == G) continue;
        out[n++] = w;
    }
    static unsigned turn;
    turn++;
    for (int L = 1; L < COOP_MAX_PLAYERS && n < max; L++) {
        if (L == G || !link_world(L) || !ol[L].n) continue;
        const ObjLink *t = &ol[L];
        for (int c = 0; c < t->n && n < max; c++) {
            int k = (int)((c + turn) % (unsigned)t->n);
            if (!t->at[k] || now - t->at[k] > OBJ_RELAY_NS || !(t->o[k].flags & COOP_OBJ_OWNED)) continue;
            int j = 0;
            while (j < n && out[j].hash != t->o[k].hash) j++;
            if (j < n) continue;
            CoopObject w;
            if (!obj_pick(t->o[k].hash, true, OBJ_RELAY_NS, false, now, &w, &at) || w.pid == G) continue;
            out[n++] = w;
        }
    }
    return n;
}

// ---- (protocol 29) tree mode
static CoopAsTree local_astree;  // (the other players': PlayerView.astree)
static bool local_astree_set;
// (ASFLUSH, 2026-12-14, user video: a sheathe from the fighting stance looked way off on the partner; probe_stance trace:
// the player's sheathe starts in 2.0 while 1.1 (the stance's upper body) stops a frame or two later, and the avatar got
// the two a 50 ms packet apart, showing the stance arms over the sheathe meanwhile.) A change of a layer's AS or restart
// counter sends the state at once (at most once per ~15 ms), not at the next 20 Hz tick. Same datagrams: no protocol
// change. SAVAGEWIND_COOP_ASFLUSH=0: off.
static _Atomic bool astree_urgent;
static bool send_light;  // (net thread) an ASFLUSH send: only the state, the tree and the pose
void coop_net_set_astree(const CoopAsTree *t) {
    static _Atomic int flush_on = -1;
    if (flush_on < 0) flush_on = sw_on(ASFLUSH);
    pthread_mutex_lock(&lock);
    if (flush_on && local_astree_set && (memcmp(local_astree.as, t->as, sizeof t->as) || memcmp(local_astree.seq, t->seq, sizeof t->seq)))
        astree_urgent = true;
    local_astree = *t;
    local_astree_set = true;
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_astree(CoopAsTree *out, double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->astree_ns != 0;
    if (ok) *out = v->astree, *age_s = age_of(v->astree_ns);
    pthread_mutex_unlock(&lock);
    return ok;
}
// ---- (protocol 80) fauna snapshot: host -> each world guest (its own set: the animals near it), each set sent once
static CoopFauna local_fauna[COOP_MAX_PLAYERS], remote_fauna;
static bool local_fauna_pending[COOP_MAX_PLAYERS];
static uint32_t local_fauna_seq[COOP_MAX_PLAYERS], remote_fauna_seq;
static uint64_t remote_fauna_ns, remote_fauna_session;
void coop_net_set_fauna_for(int pid, const CoopFauna *f) {
    if (pid < 1 || pid >= COOP_MAX_PLAYERS) return;
    pthread_mutex_lock(&lock);
    local_fauna[pid] = *f;
    local_fauna_pending[pid] = true;
    pthread_mutex_unlock(&lock);
}
void coop_net_set_fauna(const CoopFauna *f) {
    pthread_mutex_lock(&lock);
    int pid = partner_pid;
    pthread_mutex_unlock(&lock);
    coop_net_set_fauna_for(pid, f);
}
bool coop_net_remote_fauna(CoopFauna *out, double *age_s, uint32_t *seq) {
    pthread_mutex_lock(&lock);
    bool ok = !host_mode && remote_fauna_ns && remote_fauna_session == peer_session && peer_session;
    if (ok) *out = remote_fauna, *age_s = age_of(remote_fauna_ns), *seq = remote_fauna_seq;
    pthread_mutex_unlock(&lock);
    return ok;
}
// ---- (protocol 48) ragdoll pose
static CoopPose local_pose;  // (the other players': PlayerView.pose)
static bool local_pose_set;
void coop_net_set_pose(const CoopPose *p) {
    pthread_mutex_lock(&lock);
    if (p) local_pose = *p;
    local_pose_set = p != NULL;
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_pose(CoopPose *out, double *age_s) {
    pthread_mutex_lock(&lock);
    PlayerView *v = view_cur();
    bool ok = v && v->pose_ns != 0;
    if (ok) *out = v->pose, *age_s = age_of(v->pose_ns);
    pthread_mutex_unlock(&lock);
    return ok;
}
bool coop_pose_ok(const CoopPose *p) {
    if ((p->flags & ~COOP_POSE_ACTIVE) || p->count != COOP_POSE_BONES || p->pad || p->pad2 || (p->mask >> COOP_POSE_BONES)) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(p->root[i]) || fabsf(p->root[i]) > 20) return false;
    for (int b = 0; b < COOP_POSE_BONES; b++) {
        float l = 0;
        for (int k = 0; k < 4; k++) l += ((float)p->q[b][k] / 32767.0f) * ((float)p->q[b][k] / 32767.0f);
        if (p->mask >> b & 1 ? l < 0.8f * 0.8f || l > 1.2f * 1.2f : l != 0) return false;
    }
    return true;
}
// ---- (protocol 124, ENEMYRAG) dying enemies' ragdoll poses
static CoopEnemyPose local_eposes[COOP_EPOSE_MAX];
static int local_epose_n;
#define EPOSE_TABLE 8
static struct { uint32_t hash; CoopEnemyPose p; uint64_t ns; } remote_eposes[EPOSE_TABLE];  // (any world link)
static uint32_t epose_seq_in[COOP_MAX_PLAYERS];
static uint64_t epose_rx_ns[COOP_MAX_PLAYERS];  // (a new session restarts seq: taken again after 1 s of silence)
void coop_net_set_enemy_poses(const CoopEnemyPose *p, int n) {
    pthread_mutex_lock(&lock);
    local_epose_n = 0;
    for (int i = 0; i < n && i < COOP_EPOSE_MAX; i++)
        if (coop_enemy_pose_ok(&p[i])) local_eposes[local_epose_n++] = p[i];
    pthread_mutex_unlock(&lock);
}
bool coop_net_remote_enemy_pose(uint32_t hash, CoopEnemyPose *out, double *age_s) {
    bool ok = false;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < EPOSE_TABLE && !ok; i++)
        if (remote_eposes[i].ns && remote_eposes[i].hash == hash) *out = remote_eposes[i].p, *age_s = age_of(remote_eposes[i].ns), ok = true;
    pthread_mutex_unlock(&lock);
    return ok;
}
static void take_remote_epose(const CoopEnemyPose *p, uint64_t now) {  // (lock held)
    int slot = -1, oldest = 0;
    for (int i = 0; i < EPOSE_TABLE; i++) {
        if (remote_eposes[i].ns && remote_eposes[i].hash == p->hash) { slot = i; break; }
        if (!remote_eposes[i].ns || remote_eposes[i].ns < remote_eposes[oldest].ns) oldest = i;
    }
    if (slot < 0) slot = oldest;
    remote_eposes[slot].hash = p->hash, remote_eposes[slot].p = *p, remote_eposes[slot].ns = now;
}
bool coop_enemy_pose_ok(const CoopEnemyPose *p) {
    if (!p->hash || (p->flags & ~(COOP_POSE_ACTIVE | COOP_EPOSE_DOWN)) || p->count != COOP_POSE_BONES || p->pad || (p->mask >> COOP_POSE_BONES))
        return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(p->root[i]) || fabsf(p->root[i]) > 100000) return false;
    for (int b = 0; b < COOP_POSE_BONES; b++) {
        float l = 0;
        for (int k = 0; k < 4; k++) l += ((float)p->q[b][k] / 32767.0f) * ((float)p->q[b][k] / 32767.0f);
        if (p->mask >> b & 1 ? l < 0.8f * 0.8f || l > 1.2f * 1.2f : l != 0) return false;
    }
    return true;
}
bool coop_beast_rot_ok(const CoopBeastRot *e) {
    return e->hash && e->area && isfinite(e->angle) && fabsf(e->angle) <= 6.3f;
}
bool coop_gyro_ok(const CoopGyro *e) {
    if (!e->hash || !e->area || (e->flags & ~COOP_GYRO_DRIVING) || e->pad) return false;
    for (int r = 0; r < 3; r++) {
        float l = 0;
        for (int k = 0; k < 3; k++) {
            float v = e->rot[3 * r + k];
            if (!isfinite(v) || fabsf(v) > 1.01f) return false;
            l += v * v;
        }
        if (l < 0.9f || l > 1.1f) return false;
    }
    return true;
}
bool coop_tree_ok(const CoopTree *e) {
    if (!e->hash || !e->area || e->instant > 1 || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->dir[k]) || fabsf(e->dir[k]) > 1.01f) return false;
    return true;
}
_Static_assert(sizeof(CoopTreeLive) == 112 && sizeof(CoopTreeLive) <= COOP_EVENT_DATA, "co-op tree live layout (124)");
bool coop_tree_live_ok(const CoopTreeLive *e) {
    if (!e->area || !e->n || e->n > COOP_TREE_LIVE_N || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    for (int i = 0; i < COOP_TREE_LIVE_N; i++) {
        if (i >= e->n) {
            if (e->e[i].hash || e->e[i].life) return false;
        } else if (!e->e[i].hash || e->e[i].life < 0 || e->e[i].life > COOP_TREE_LIFE_MAX) {
            return false;
        }
    }
    return true;
}
_Static_assert(sizeof(CoopFruit) == 64 && sizeof(CoopFruit) <= COOP_EVENT_DATA, "co-op fruit layout (124)");
bool coop_fruit_ok(const CoopFruit *e) {
    if (!e->hash || !e->area || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(e->vel[k]) || !isfinite(e->ang[k])) return false;
        if (e->kind != COOP_FRUIT_MOVE ? e->vel[k] || e->ang[k] : fabsf(e->vel[k]) > 60.0f || fabsf(e->ang[k]) > 200.0f)
            return false;
    }
    if (e->kind == COOP_FRUIT_TAKEN) {
        for (int k = 0; k < 4; k++)
            if (e->rot[k] || (k < 3 && e->pos[k])) return false;
        return true;
    }
    if (e->kind != COOP_FRUIT_REST && e->kind != COOP_FRUIT_MOVE && e->kind != COOP_FRUIT_LIVE) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    float n = 0;
    for (int k = 0; k < 4; k++) {
        if (!isfinite(e->rot[k])) return false;
        n += e->rot[k] * e->rot[k];
    }
    return n >= 0.9f && n <= 1.1f;
}
bool coop_tree_hit_ok(const CoopTreeHit *e) {
    return e->hash && e->area && e->life > 0 && e->life <= COOP_TREE_LIFE_MAX &&
           isfinite(e->from[0]) && fabsf(e->from[0]) <= 100000.0f &&
           isfinite(e->from[1]) && fabsf(e->from[1]) <= 100000.0f;
}
_Static_assert(sizeof(CoopArrowFly) == 40 && sizeof(CoopArrowFly) <= COOP_EVENT_DATA, "co-op arrow fly layout (74)");
bool coop_arrow_fly_ok(const CoopArrowFly *e) {
    if (!e->id || !e->area || e->kind >= COOP_ARROW_TYPES || e->pad[0] || e->pad[1]) return false;
    if (e->flags != COOP_ARROW_FLY_SHOT && e->flags != COOP_ARROW_FLY_STOP && e->flags != COOP_ARROW_FLY_GONE) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    if (e->flags != COOP_ARROW_FLY_SHOT) {
        for (int k = 0; k < 3; k++)
            if (e->vel[k] != 0.0f) return false;
        return e->gravity == 0.0f;
    }
    float v2 = 0;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(e->vel[k]) || fabsf(e->vel[k]) > 300.0f) return false;
        v2 += e->vel[k] * e->vel[k];
    }
    return v2 > 1.0f && isfinite(e->gravity) && e->gravity >= -50.0f && e->gravity <= 0.0f;
}
bool coop_trunk_ok(const CoopTrunk *e) {
    if (!e->hash || !e->area || !e->gen || (e->flags & ~(COOP_TRUNK_REST | COOP_TRUNK_GONE)) || e->pad) return false;
    if (e->flags & COOP_TRUNK_GONE) return true;  // (gone: no pose needed)
    float qn = 0;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f || !isfinite(e->vel[k]) || fabsf(e->vel[k]) > 50.0f)
            return false;
    for (int k = 0; k < 4; k++) {
        if (!isfinite(e->rot[k])) return false;
        qn += e->rot[k] * e->rot[k];
    }
    return qn > 0.9f && qn < 1.1f;
}
_Static_assert(sizeof(CoopWildRoster) == 116 && sizeof(CoopWildRoster) <= COOP_EVENT_DATA, "wildlife roster wire size");
_Static_assert(sizeof(CoopWildPoll) == 28, "wildlife poll wire size");
_Static_assert(sizeof(CoopWildReady) == offsetof(CoopWildRoster, center), "wildlife acknowledgement prefix");
const char *coop_wild_name(uint32_t species) {
    static const char *const names[] = {NULL,
        "Animal_Insect_A", "Animal_Insect_AA", "Animal_Insect_AB", "Animal_Insect_B",
        "Animal_Insect_C", "Animal_Insect_E", "Animal_Insect_EP", "Animal_Insect_F",
        "Animal_Insect_G", "Animal_Insect_H", "Animal_Insect_I", "Animal_Insect_K",
        "Animal_Insect_KimoP", "Animal_Insect_M", "Animal_Insect_N", "Animal_Insect_O",
        "Animal_Insect_P", "Animal_Insect_Q", "Animal_Insect_R", "Animal_Insect_S",
        "Animal_Insect_T", "Animal_Insect_X", "Animal_Insect_Z"};
    return species < sizeof names / sizeof *names ? names[species] : NULL;
}
bool coop_wild_poll_ok(const CoopWildPoll *p) {
    if (!p->area || !p->token) return false;
    for (int i = 0; i < COOP_WILD_MAX; i++) {
        if (!p->caught[i]) continue;
        if (!p->previous) return false;
        for (int j = 0; j < i; j++) if (p->caught[i] == p->caught[j]) return false;
    }
    return true;
}
bool coop_wild_roster_ok(const CoopWildRoster *r) {
    if (!r->area || !r->token) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(r->center[k]) || fabsf(r->center[k]) > 100000) return false;
    float last = 0;
    for (int i = 0; i < COOP_WILD_MAX; i++) {
        const CoopWildAnimal *a = &r->animals[i];
        if (!a->id) {
            static const CoopWildAnimal zero;
            if (memcmp(a, &zero, sizeof zero)) return false;
            continue;
        }
        if (!coop_wild_name(a->species) || !isfinite(a->yaw) || fabsf(a->yaw) > 3.142f ||
            (i && !r->animals[i-1].id)) return false;
        for (int j = 0; j < i; j++) if (r->animals[j].id == a->id) return false;
        float d = 0;
        for (int k = 0; k < 3; k++) {
            float delta = a->pos[k] - r->center[k];
            if (!isfinite(delta) || fabsf(a->pos[k]) > 100000) return false;
            d += delta * delta;
        }
        if (d > 24.0f * 24.0f || d < last) return false;
        last = d;
    }
    return true;
}
// (80) Species shared by the fauna snapshot: the 1.9.0 AreaData Bird, Fish and Insect lists (Ecosystem/AreaData.sbyml)
// plus Animal_Insect_Z. Wire indices: append only.
static const char *const fauna_names[] = {NULL,
    "Animal_Crow_A", "Animal_Gull_A", "Animal_Hawk_A", "Animal_Heron_A", "Animal_Heron_B",
    "Animal_LittleBird_A", "Animal_LittleBird_B", "Animal_LittleBird_C", "Animal_LittleBird_D",
    "Animal_LittleBird_E", "Animal_LittleBird_F", "Animal_Pigeon_A", "Animal_Pigeon_B",
    "Animal_Ptarmigan_A", "Animal_Ptarmigan_B", "Animal_WildDuck_A",
    "Animal_Fish_A", "Animal_Fish_B", "Animal_Fish_C", "Animal_Fish_D", "Animal_Fish_E", "Animal_Fish_F",
    "Animal_Fish_G", "Animal_Fish_H", "Animal_Fish_I", "Animal_Fish_J", "Animal_Fish_K", "Animal_Fish_L",
    "Animal_Fish_M", "Animal_Fish_X",
    "Animal_Insect_A", "Animal_Insect_AA", "Animal_Insect_AB", "Animal_Insect_B", "Animal_Insect_C",
    "Animal_Insect_E", "Animal_Insect_EP", "Animal_Insect_F", "Animal_Insect_G", "Animal_Insect_H",
    "Animal_Insect_I", "Animal_Insect_K", "Animal_Insect_KimoP", "Animal_Insect_M", "Animal_Insect_N",
    "Animal_Insect_O", "Animal_Insect_P", "Animal_Insect_Q", "Animal_Insect_R", "Animal_Insect_S",
    "Animal_Insect_T", "Animal_Insect_X", "Animal_Insect_Z"};
#define FAUNA_SPECIES (int)(sizeof fauna_names / sizeof *fauna_names)
const char *coop_fauna_name(uint32_t species) {
    return species < (uint32_t)FAUNA_SPECIES ? fauna_names[species] : NULL;
}
int coop_fauna_species(const char *name) {
    if (!name || strncmp(name, "Animal_", 7)) return 0;
    for (int i = 1; i < FAUNA_SPECIES; i++)
        if (!strcmp(name, fauna_names[i])) return i;
    return 0;
}
bool coop_fauna_ok(const CoopFauna *f) {
    if (!f->area || f->count > COOP_FAUNA_MAX) return false;
    for (int k = 0; k < (int)sizeof f->pad; k++)
        if (f->pad[k]) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(f->center[k]) || fabsf(f->center[k]) > 100000) return false;
    for (int i = 0; i < COOP_FAUNA_MAX; i++) {
        const CoopFaunaAnimal *a = &f->a[i];
        if (i >= f->count) {
            static const CoopFaunaAnimal zero;
            if (memcmp(a, &zero, sizeof zero)) return false;
            continue;
        }
        if (!a->id || !coop_fauna_name(a->species) || (a->flags & ~(COOP_FAUNA_PLACED | COOP_FAUNA_FLED))) return false;
        float d = 0;
        for (int k = 0; k < 3; k++) {
            float delta = a->pos[k] - f->center[k];
            if (!isfinite(a->pos[k]) || fabsf(a->pos[k]) > 100000) return false;
            d += delta * delta;
        }
        if (d > COOP_FAUNA_R * COOP_FAUNA_R) return false;
        for (int j = 0; j < i; j++)
            if (f->a[j].id == a->id && f->a[j].flags == a->flags) return false;
    }
    return true;
}
bool coop_fauna_gone_ok(const CoopFaunaGone *e) {
    if (!e->area || !e->id || !coop_fauna_name(e->species) || (e->flags & ~COOP_FAUNA_PLACED) || e->pad ||
        (e->why != COOP_FAUNA_CAUGHT && e->why != COOP_FAUNA_KILLED)) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000) return false;
    return true;
}
bool coop_fire_ok(const CoopFire *e) {
    if (!e->area || e->on > 1 || (e->flags & ~COOP_FIRE_BLUE) || e->pad[0] || e->pad[1]) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    return true;
}
bool coop_grassfire_ok(const CoopGrassFire *e) {
    if (!e->area) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    return true;
}
_Static_assert(sizeof(CoopLightning) == 24 && sizeof(CoopLightning) <= COOP_EVENT_DATA, "co-op lightning layout (88)");
bool coop_lightning_ok(const CoopLightning *e) {
    if (!e->area || !e->at_ns) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    return true;
}
_Static_assert(sizeof(CoopWaterPuz) == 52 && sizeof(CoopWaterPuz) <= COOP_EVENT_DATA, "co-op waterpuz layout (86)");
bool coop_waterpuz_ok(const CoopWaterPuz *e) {
    if (!e->hash || !e->area || e->kind < COOP_WP_WHEEL || e->kind > COOP_WP_KIND_MAX || (e->flags & ~COOP_WP_FLAGS))
        return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f || !isfinite(e->val[k])) return false;
    for (int k = 0; k < 4; k++)
        if (!isfinite(e->rot[k]) || fabsf(e->rot[k]) > 1.01f) return false;
    if (e->kind == COOP_WP_WHEEL) {
        float qn = 0;
        for (int k = 0; k < 4; k++) qn += e->rot[k] * e->rot[k];
        if (qn < 0.9f || qn > 1.1f) return false;
        for (int k = 0; k < 3; k++)
            if (fabsf(e->val[k]) > 50.0f) return false;
        return true;
    }
    if (e->rot[0] != 0.0f || e->rot[1] != 0.0f || e->rot[2] != 0.0f || e->rot[3] != 1.0f) return false;
    if (e->kind == COOP_WP_WATER) {
        return e->pos[0] == 0.0f && e->pos[2] == 0.0f && fabsf(e->val[0]) <= 100000.0f &&
               e->val[1] >= 0.0f && e->val[1] <= 100.0f && e->val[2] == 0.0f;
    }
    // Timers: COOP_WP_TIMER, COOP_WP_LIMITED, COOP_WP_TIMELAG
    return e->pos[0] == 0.0f && e->pos[1] == 0.0f && e->pos[2] == 0.0f &&
           e->val[0] >= 0.0f && e->val[0] <= 10000.0f &&
           e->val[1] > 0.0f && e->val[1] <= 10000.0f && e->val[2] == 0.0f;
}
_Static_assert(sizeof(CoopBeam) == 40 && sizeof(CoopBeam) <= COOP_EVENT_DATA, "co-op beam layout (90)");
bool coop_beam_ok(const CoopBeam *e) {
    if (!e->area || e->what < COOP_BEAM_SHOT || e->what > COOP_BEAM_AIM_END || e->kind >= COOP_BEAM_KINDS || e->pad ||
        e->target < -1 || e->target >= COOP_MAX_PLAYERS) return false;
    for (int k = 0; k < 3; k++) {
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f || !isfinite(e->aim[k])) return false;
        if (fabsf(e->aim[k]) > (e->target >= 0 ? 20.0f : 100000.0f)) return false;
    }
    if (!isfinite(e->speed)) return false;
    return e->what == COOP_BEAM_SHOT ? e->speed >= 1.0f && e->speed <= 1000.0f : e->speed == 0.0f;
}
_Static_assert(sizeof(CoopMapMark) == 16 && sizeof(CoopMapMark) <= COOP_EVENT_DATA, "co-op map marker layout (95)");
bool coop_mapmark_ok(const CoopMapMark *e) {
    if ((e->what != COOP_MAPMARK_ADD && e->what != COOP_MAPMARK_DEL) || e->pad[0] || e->pad[1]) return false;
    if (!((e->no >= 27 && e->no <= 35) || (e->no >= 37 && e->no <= 41))) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}
_Static_assert(sizeof(CoopRevive) == 16 && sizeof(CoopRevive) <= COOP_EVENT_DATA, "co-op revive layout (103)");
bool coop_revive_ok(const CoopRevive *e) {
    if (e->what < COOP_REVIVE_EV_DOWNED || e->what > COOP_REVIVE_EV_DIE || e->pad) return false;
    if (e->what == COOP_REVIVE_EV_REVIVE ? e->target >= COOP_MAX_PLAYERS : e->target != 0) return false;
    if (e->what == COOP_REVIVE_EV_DOWNED ? e->seconds < 1 || e->seconds > 60 : e->seconds != 0) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}
_Static_assert(sizeof(CoopSharedInv) == 60 && sizeof(CoopSharedInv) <= COOP_EVENT_DATA, "co-op sharedinv layout (107)");
bool coop_sharedinv_ok(const CoopSharedInv *e) {
    if (e->pad[0] || e->pad[1]) return false;
    if (e->kind == COOP_SINV_ITEM || e->kind == COOP_SINV_ITEM_FLOOR) {
        if (e->orb_delta != 0 || e->val2 != 0) return false;
        if (e->kind == COOP_SINV_ITEM) {
            if (e->delta == 0 || e->delta < -999 || e->delta > 999) return false;
        } else {
            if (e->delta < 1 || e->delta > 999) return false;
        }
        for (int i = 0; i < (int)sizeof e->name; i++) {
            char ch = e->name[i];
            if (!ch) return i > 0;
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_'))
                return false;
        }
        return false;
    }
    if (e->kind == COOP_SINV_PROG) {
        if (e->orb_delta < -4 || e->orb_delta > 0) return false;
        if (e->delta < 12 || e->delta > 120 || (e->delta % 4) != 0) return false;
        if (e->val2 < 1000 || e->val2 > 3000 || (e->val2 % 200) != 0) return false;
        if (e->name[0] != 0) return false;
        return true;
    }
    if (e->kind == COOP_SINV_SYNC_REQ) {
        if (e->orb_delta != 0 || e->val2 != 0 || e->name[0] != 0) return false;
        return e->delta >= 1 && e->delta <= 7;
    }
    if (e->kind == COOP_SINV_KOROK_COUNT) {
        if (e->orb_delta != 0 || e->val2 != 0 || e->name[0] != 0) return false;
        return e->delta >= 0 && e->delta <= 900;
    }
    if (e->kind == COOP_SINV_RUPEE_DELTA) {
        if (e->orb_delta != 0 || e->val2 != 0 || e->name[0] != 0) return false;
        return e->delta >= -999 && e->delta <= 999 && e->delta != 0;
    }
    if (e->kind == COOP_SINV_RUPEE_FLOOR) {
        if (e->orb_delta != 0 || e->val2 != 0 || e->name[0] != 0) return false;
        return e->delta >= 0 && e->delta <= 999999;
    }
    if (e->kind == COOP_SINV_POUCH) {  // (POUCHSHARE, #97)
        if (e->orb_delta < -127 || e->orb_delta > 0 || e->name[0] != 0) return false;
        int32_t bow = e->val2 & 0xff, shield = (e->val2 >> 8) & 0xff;
        return e->delta >= 8 && e->delta <= 20 && bow >= 5 && bow <= 14 && shield >= 4 && shield <= 20 &&
               (e->val2 >> 16) == 0;
    }
    return false;
}
_Static_assert(sizeof(CoopSharedDish) == 68 && sizeof(CoopSharedDish) <= COOP_EVENT_DATA, "co-op shared dish layout (108)");
bool coop_shared_dish_ok(const CoopSharedDish *e) {
    if (e->kind < COOP_SDISH_ADD || e->kind > COOP_SDISH_FLOOR || e->pad[0] || e->pad[1]) return false;
    // ADD/REMOVE: 1..9 copies; FLOOR (the owner's initial list): 1..9 copies too (0 read as 1 by old receivers)
    if (e->count > 9) return false;
    if (e->kind != COOP_SDISH_FLOOR && e->count < 1) return false;
    const CoopDish *dish = &e->dish;
    const char *end = memchr(dish->name, 0, sizeof dish->name);
    if (!end || end == dish->name + 10 || strncmp(dish->name, "Item_Cook_", 10)) return false;
    for (const char *p = dish->name + 10; p < end; p++) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
              (*p >= '0' && *p <= '9') || *p == '_')) return false;
    }
    return dish->hearts >= 0 && dish->hearts <= 120 &&
           dish->seconds >= 0 && dish->seconds <= 1800 &&
           dish->price >= 0 && dish->price <= 99999 &&
           dish->effect >= -1 && dish->effect <= 32 &&
           isfinite(dish->level) && dish->level >= 0 && dish->level <= 120 && dish->level == truncf(dish->level);
}
_Static_assert(sizeof(CoopRest) == 4 && sizeof(CoopRest) <= COOP_EVENT_DATA, "co-op rest layout (107)");
bool coop_rest_ok(const CoopRest *e) {
    if (e->what < COOP_REST_EV_PROPOSE || e->what > COOP_REST_EV_CANCEL) return false;
    if (e->proposer >= COOP_MAX_PLAYERS || e->vote_id == 0) return false;
    if (e->target_hour != 5 && e->target_hour != 12 && e->target_hour != 21) return false;
    return true;
}
_Static_assert(sizeof(CoopKorok) == 24 && sizeof(CoopKorok) <= COOP_EVENT_DATA, "co-op korok layout (110)");
bool coop_korok_ok(const CoopKorok *e) {
    if (!e->hashid || !e->area || e->kind != COOP_KOROK_APPEAR || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}
_Static_assert(sizeof(CoopGone) == 96 && sizeof(CoopGone) <= COOP_EVENT_DATA, "co-op gone layout (116)");
bool coop_gone_ok(const CoopGone *e) {
    if (strncmp(e->flag, "MainField_", 10)) return false;
    size_t n = strnlen(e->flag, sizeof e->flag);
    if (n <= 10 || n >= sizeof e->flag) return false;
    for (size_t i = 10; i < n; i++) {
        char ch = e->flag[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    for (size_t i = n; i < sizeof e->flag; i++)
        if (e->flag[i] && !(i > n && i == sizeof e->flag - 1 && e->flag[i] == '?')) return false;  // ('?': GONESESSION query)
    return true;
}
_Static_assert(sizeof(CoopEnemyWeapon) == 44 && sizeof(CoopEnemyWeapon) <= COOP_EVENT_DATA, "co-op enemy weapon (116)");
bool coop_enemy_weapon_ok(const CoopEnemyWeapon *e) {
    if (!e->hash || e->slot >= 2 || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    size_t n = strnlen(e->name, sizeof e->name);
    if (n >= sizeof e->name) return false;
    if (n && (n <= 7 || strncmp(e->name, "Weapon_", 7))) return false;
    if (!n && e->taken) return false;
    for (size_t i = 7; i < n; i++) {
        char ch = e->name[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    for (size_t i = n; i < sizeof e->name; i++)
        if (e->name[i]) return false;
    return true;
}
_Static_assert(sizeof(CoopEnemyWeaponRest) == 68 && sizeof(CoopEnemyWeaponRest) <= COOP_EVENT_DATA,
               "co-op enemy weapon rest (126)");
bool coop_beast_wp_ok(const CoopBeastWp *e) {
    return e->hash && !(e->active & ~COOP_BEAST_WP_MASK) && !(e->alive & ~COOP_BEAST_WP_MASK) && e->eye <= 1 &&
           !e->pad[0] && !e->pad[1] && !e->pad[2];
}
bool coop_enemy_weapon_rest_ok(const CoopEnemyWeaponRest *e) {
    if (!e->hash || e->slot != 0 || e->held > 1 || e->pad[0] || e->pad[1]) return false;
    size_t n = strnlen(e->name, sizeof e->name);
    if (n >= sizeof e->name || n <= 7 || strncmp(e->name, "Weapon_", 7)) return false;
    for (size_t i = 7; i < n; i++) {
        char ch = e->name[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    for (size_t i = n; i < sizeof e->name; i++)
        if (e->name[i]) return false;
    float q2 = 0;
    for (int i = 0; i < 3; i++)
        if (!isfinite(e->pos[i]) || fabsf(e->pos[i]) >= 100000.0f || (e->held && e->pos[i] != 0)) return false;
    for (int i = 0; i < 4; i++) {
        if (!isfinite(e->rot[i]) || (e->held && e->rot[i] != 0)) return false;
        q2 += e->rot[i] * e->rot[i];
    }
    return e->held || (q2 >= 0.81f && q2 <= 1.21f);
}
_Static_assert(sizeof(CoopHostSave) == 8 && sizeof(CoopHostSave) <= COOP_EVENT_DATA, "co-op host save (118)");
bool coop_hostsave_ok(const CoopHostSave *e) {
    if (e->kind < COOP_HOSTSAVE_MANUAL || e->kind > COOP_HOSTSAVE_LOAD || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    return e->kind == COOP_HOSTSAVE_LOAD || e->id != 0;  // (a load may name no save: id 0, "your newest")
}
_Static_assert(sizeof(CoopDropBolt) == 16 && sizeof(CoopDropBolt) <= COOP_EVENT_DATA, "co-op drop bolt (119)");
bool coop_dropbolt_ok(const CoopDropBolt *e) {
    if (!(e->id & COOP_DROP_ID) || !e->area || e->pad[0] || e->pad[1] || e->pad[2] || !isfinite(e->warn)) return false;
    if (e->what == COOP_DROPBOLT_WARN) return e->warn >= 0.0f && e->warn <= 64.0f;
    return e->what == COOP_DROPBOLT_STRIKE && e->warn == 0.0f;
}
_Static_assert(sizeof(CoopStoryReq) == 96 && sizeof(CoopStoryReq) <= COOP_EVENT_DATA, "co-op story request (121)");
bool coop_storyreq_ok(const CoopStoryReq *e) {
    if (!memchr(e->flow, 0, sizeof e->flow) || !e->flow[0]) return false;
    for (int i = 0; i < 12; i++)
        if (!isfinite(e->m[i]) || fabsf(e->m[i]) > 100000.0f) return false;
    for (int r = 0; r < 3; r++) {  // (each rotation row about unit length)
        const float *w = e->m + r * 4;
        float l = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
        if (l < 0.9f || l > 1.1f) return false;
    }
    return true;
}
_Static_assert(sizeof(CoopPing) == 24 && sizeof(CoopPing) <= COOP_EVENT_DATA, "co-op ping (120)");
bool coop_ping_ok(const CoopPing *e) {
    if (e->owner >= COOP_MAX_PLAYERS || !e->id || !e->area || e->pad[0] || e->pad[1]) return false;
    if (e->what == COOP_PING_DEL) return e->secs == 0 && e->pos[0] == 0.0f && e->pos[1] == 0.0f && e->pos[2] == 0.0f;
    if (e->what != COOP_PING_ADD || e->secs < 1 || e->secs > 600) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}
bool coop_bullet_ok(const CoopBullet *e) {
    if (!e->area || e->pad[0] || e->pad[1] || e->pad[2] || !isfinite(e->speed) || e->speed < 0.02f || e->speed > 1.0f)
        return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 10000.0f) return false;
    return true;
}
bool coop_vitals_ok(const CoopVitals *e) {
    if (e->pad[0] || e->pad[1] || e->pad[2]) return false;
    if (e->life < 0 || e->life > 200 || e->life_max < 1 || e->life_max > 200) return false;
    return e->stamina <= 6000 && e->stamina_max >= 1 && e->stamina_max <= 6000;
}
bool coop_critter_ok(const CoopCritter *e) {
    if (!e->hash || !e->area) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    return true;
}
bool coop_chest_shut_ok(const CoopChestShut *e) {
    if (!e->hash || !e->area || e->flags) return false;
    for (int k = 0; k < 3; k++)
        if (!isfinite(e->pos[k]) || fabsf(e->pos[k]) > 100000.0f) return false;
    return true;
}
bool coop_ice_ok(const CoopIce *e) {
    if (!(e->id & COOP_ICE_ID) || !e->area || e->pad[0] || e->pad[1] || e->pad[2]) return false;
    if (e->kind == COOP_ICE_GONE) return true;  // (the matrix is not used)
    if (e->kind != COOP_ICE_CREATE) return false;
    for (int r = 0; r < 3; r++) {
        float l = 0;
        for (int k = 0; k < 3; k++) {
            float v = e->m[4 * r + k];
            if (!isfinite(v) || fabsf(v) > 1.01f) return false;
            l += v * v;
        }
        if (l < 0.9f || l > 1.1f) return false;
        if (!isfinite(e->m[4 * r + 3]) || fabsf(e->m[4 * r + 3]) > 100000) return false;
    }
    return true;
}
bool coop_areafx_ok(const CoopAreaFx *e) {
    if (e->kind != COOP_AREAFX_ARROW && e->kind != COOP_AREAFX_BOMB && e->kind != COOP_AREAFX_THROW &&
        e->kind != COOP_AREAFX_FOE_ARROW && e->kind != COOP_AREAFX_FOE_SHOT)
        return false;
    bool arrow = e->kind == COOP_AREAFX_ARROW || e->kind == COOP_AREAFX_FOE_ARROW;
    bool shot_bad = (e->flags & COOP_SHOT_CLASS) >= COOP_SHOT_TYPES || (e->flags & ~(COOP_SHOT_CLASS | COOP_SHOT_KNOCK));
    if ((arrow ? e->flags >= COOP_ARROW_TYPES : e->kind == COOP_AREAFX_FOE_SHOT ? shot_bad : e->flags != 0) ||
        e->damage < 0 || e->damage > 400)
        return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(e->pos[i]) || fabsf(e->pos[i]) > 100000 || !isfinite(e->dir[i]) || fabsf(e->dir[i]) > 1.5f) return false;
    return isfinite(e->radius) && e->radius >= 0 && e->radius <= 20;
}
bool coop_drop_ok(const CoopDrop *d) {
    if (!(d->id & COOP_DROP_ID) || d->life < -1 || d->life > 10000000 || d->pad2) return false;
    if ((d->flags & ~(COOP_DROP_F_MOVING | COOP_DROP_F_UPDATE | COOP_DROP_F_TREE | COOP_DROP_F_LIVE)) || d->pad[0] ||
        d->pad[1] || d->pad[2])
        return false;  // (34; 124: TREE, LIVE)
    if ((d->flags & COOP_DROP_F_LIVE) && (!(d->flags & COOP_DROP_F_TREE) || (d->flags & COOP_DROP_F_MOVING))) return false;
    // (108, THROWPOSE) rot: all 0 (unknown) or a unit quaternion
    float qlen = 0;
    for (int i = 0; i < 4; i++) {
        if (!isfinite(d->rot[i]) || fabsf(d->rot[i]) > 1.01f) return false;
        qlen += d->rot[i] * d->rot[i];
    }
    if (qlen > 1e-6f && (qlen < 0.9f || qlen > 1.1f)) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(d->pos[i]) || fabsf(d->pos[i]) > 100000 || !isfinite(d->vel[i]) || fabsf(d->vel[i]) > 60 ||
            d->angvel[i] < -32512 || d->angvel[i] > 32512)
            return false;
    // ((33) also insects / frogs / lizards and Courser Bee Honey: materials without the Item_ prefix)
    if (strncmp(d->name, "Weapon_", 7) && strncmp(d->name, "Item_", 5) && strncmp(d->name, "Obj_", 4) &&
        strncmp(d->name, "Animal_Insect_", 14) && strcmp(d->name, "BeeHome"))
        return false;
    for (int i = 0; i < COOP_DROP_NAME; i++) {
        char ch = d->name[i];
        if (!ch) return i > 0;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return false;  // (not terminated)
}
bool coop_drop_gone_ok(const CoopDropGone *g) {
    return (g->id & COOP_DROP_ID) && (g->reason == COOP_DROP_PICKED || g->reason == COOP_DROP_VANISHED) && !g->pad[0] &&
           !g->pad[1] && !g->pad[2];
}
// (89) the Champion bits: the shield count only with COOP_CHAMP_COUNT (1..3), nothing without a valid tree.
bool coop_champ_ok(uint16_t c, uint8_t tree_flags) {
    unsigned n = (c & COOP_CHAMP_COUNT_MASK) >> COOP_CHAMP_COUNT_SHIFT;
    if (!(tree_flags & COOP_ASTREE_VALID)) return !c;
    return (c & COOP_CHAMP_COUNT) ? n >= 1 : !n;
}
bool coop_astree_ok(const CoopAsTree *t) {
    if (t->flags & ~(COOP_ASTREE_VALID | COOP_ASTREE_FX) || t->charge_lv > 2) return false;
    if (!coop_champ_ok(t->champ, t->flags) || t->eat > COOP_EAT_MAX || (t->fx_mask >> COOP_FX_PROPS) || (!(t->flags & COOP_ASTREE_FX) && t->fx_mask)) return false;
    for (int i = 0; i < COOP_FX_PROPS; i++) {
        float f;
        memcpy(&f, &t->fx[i], 4);
        int32_t v = (int32_t)t->fx[i];
        if (!((isfinite(f) && fabsf(f) <= 1000000.0f) || (v >= -100000 && v <= 100000))) return false;
        if (!(t->fx_mask >> i & 1) && t->fx[i]) return false;
    }
    for (int i = 0; i < COOP_ASIN_FLOATS; i++)
        if (!isfinite(t->f[i]) || fabsf(t->f[i]) > 100000) return false;
    for (int i = 0; i < 3; i++)
        if (!isfinite(t->normal[i]) || fabsf(t->normal[i]) > 2 || !isfinite(t->vel[i]) || fabsf(t->vel[i]) > 20) return false;
    if (t->charge < -1000 || t->charge > 1000 || t->combo < -1000 || t->combo > 1000) return false;
    for (int i = 0; i < COOP_ASIN_STRS; i++)
        if (t->str[i] >= COOP_AS_STRING_COUNT) return false;
    for (int i = 0; i < COOP_AS_SLOTS * COOP_AS_LAYERS; i++)
        if (t->as[i] >= COOP_AS_NAME_COUNT) return false;
    return true;
}

// ---- (58) enemies of every link. The game's calls (coop_net_remote_*) see one merged "other side": damage summed over
// the links, the position / flags of the link that runs the enemy (the owner the host's game set in its own entry,
// else the freshest). The _of calls read one player's link.
static int link_find(const WorldLink *w, uint32_t hash) {
    for (int i = 0; i < w->n; i++)
        if (w->en[i].hash == hash) return i;
    return -1;
}
static int local_owner(uint32_t hash) {  // (lock held) the owner the host's game wrote in its entry (-1: none)
    for (int i = 0; i < local_enemy_count; i++)
        if (local_enemies[i].hash == hash) {
            uint32_t f = local_enemies[i].flags;
            int own = (int)((f & COOP_ENEMY_OWNER_MASK) >> COOP_ENEMY_OWNER_SHIFT);
            return own ? own : (f & COOP_ENEMY_GUEST_RUNS) && !(f & COOP_ENEMY_COPY) ? partner_pid : 0;
        }
    return -1;
}
static int pid_link(int pid) {  // (lock held) the link holding player pid's world data (-1: none)
    if (host_mode) return pid > 0 && link_on(pid) ? pid : -1;
    return pid == 0 && link_on(0) ? 0 : -1;
}
// (lock held) which link answers for this enemy: pos: by its newest position, else by its newest entry
static int link_for(uint32_t hash, bool pos) {
    int own = host_mode ? local_owner(hash) : -1;
    if (own > 0 && link_on(own)) {
        int k = link_find(&wl[own], hash);
        if (k >= 0 && (pos ? wl[own].pos_at[k] : wl[own].heard[k])) return own;
    }
    int best = -1;
    uint64_t t = 0;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L)) continue;
        int k = link_find(&wl[L], hash);
        uint64_t at = k < 0 ? 0 : pos ? wl[L].pos_at[k] : wl[L].heard[k];
        // (flags: a link that has it loaded comes first, as the partner's did)
        if (!pos && k >= 0 && at && (wl[L].en[k].flags & COOP_ENEMY_LOADED)) at += 1ull << 62;
        if (at > t) t = at, best = L;
    }
    return best;
}
static bool enemy_pos_in(int L, uint32_t hash, float pos[3], float rot[4], double *age_s, char *as, size_t cap) {
    int k = L >= 0 ? link_find(&wl[L], hash) : -1;
    if (k < 0 || !wl[L].pos_at[k]) return false;
    const CoopEnemyDamage *e = &wl[L].en[k];
    memcpy(pos, e->pos, sizeof e->pos);
    memcpy(rot, e->rot, sizeof e->rot);
    *age_s = (plat_now_ns() - wl[L].pos_at[k]) / 1e9;
    if (as && cap) snprintf(as, cap, "%s", e->as);
    return true;
}
static bool enemy_flags_in(int L, uint32_t hash, uint32_t *flags, double *age_s) {
    int k = L >= 0 ? link_find(&wl[L], hash) : -1;
    if (k < 0 || !wl[L].heard[k]) return false;
    *flags = wl[L].en[k].flags;
    *age_s = (plat_now_ns() - wl[L].heard[k]) / 1e9;
    return true;
}
bool coop_net_remote_enemy_pos(uint32_t hash, float pos[3], float rot[4], double *age_s, char *as, size_t cap) {
    pthread_mutex_lock(&lock);
    bool ok = enemy_pos_in(link_for(hash, true), hash, pos, rot, age_s, as, cap);
    pthread_mutex_unlock(&lock);
    return ok;
}
bool coop_net_remote_enemy_flags(uint32_t hash, uint32_t *flags, double *age_s) {
    pthread_mutex_lock(&lock);
    bool ok = enemy_flags_in(link_for(hash, false), hash, flags, age_s);
    pthread_mutex_unlock(&lock);
    return ok;
}
int coop_net_remote_enemy_bar(uint32_t hash, double *age_s) {  // (BOSSBAR)
    pthread_mutex_lock(&lock);
    int L = link_for(hash, true), k = L >= 0 ? link_find(&wl[L], hash) : -1, v = 0;
    if (k >= 0 && wl[L].pos_at[k]) {
        const CoopEnemyDamage *e = &wl[L].en[k];
        *age_s = (plat_now_ns() - wl[L].pos_at[k]) / 1e9;
        if (memchr(e->as, 0, COOP_ENEMY_AS_BAR)) v = (uint8_t)e->as[COOP_ENEMY_AS_BAR];
    }
    pthread_mutex_unlock(&lock);
    return v;
}
// (lock held) Fresh native statuses from every other world link.
static uint32_t enemy_elem(uint32_t hash, int except, uint64_t now) {
    uint32_t elem = 0;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (L == except || !link_on(L)) continue;
        int k = link_find(&wl[L], hash);
        if (k >= 0 && wl[L].heard[k] && now - wl[L].heard[k] < COOP_ENEMY_ELEM_FRESH_NS)
            elem |= wl[L].en[k].flags & COOP_ENEMY_ELEM_MASK;
    }
    return elem;
}
uint32_t coop_net_remote_enemy_elem(uint32_t hash) {
    pthread_mutex_lock(&lock);
    uint32_t elem = enemy_elem(hash, -1, plat_now_ns());
    pthread_mutex_unlock(&lock);
    return elem;
}
bool coop_net_enemy_pos_of(int pid, uint32_t hash, float pos[3], float rot[4], double *age_s) {
    pthread_mutex_lock(&lock);
    bool ok = enemy_pos_in(pid_link(pid), hash, pos, rot, age_s, NULL, 0);
    pthread_mutex_unlock(&lock);
    return ok;
}
bool coop_net_enemy_flags_of(int pid, uint32_t hash, uint32_t *flags, double *age_s) {
    pthread_mutex_lock(&lock);
    bool ok = enemy_flags_in(pid_link(pid), hash, flags, age_s);
    pthread_mutex_unlock(&lock);
    return ok;
}
uint32_t coop_net_enemy_damage_of(int pid, uint32_t hash) {
    pthread_mutex_lock(&lock);
    int L = pid_link(pid), k = L >= 0 ? link_find(&wl[L], hash) : -1;
    uint32_t d = k >= 0 ? wl[L].en[k].damage : 0;
    pthread_mutex_unlock(&lock);
    return d;
}

int coop_net_remote_spawned(CoopEnemyDamage *out, double *heard_age_s, int max) {
    int n = 0;
    pthread_mutex_lock(&lock);
    uint64_t now = plat_now_ns();
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L)) continue;
        const WorldLink *w = &wl[L];
        for (int i = 0; i < w->n && n < max; i++)
            // (108) only entries the sender still includes: an old unloaded actor kept its SPAWNED flag forever and
            // filled the caller's list (no new run-time enemies were copied after that)
            if ((w->en[i].flags & COOP_ENEMY_SPAWNED) && w->heard[i] && now - w->heard[i] < 3000000000ull) {
                out[n] = w->en[i];
                heard_age_s[n++] = (now - w->heard[i]) / 1e9;
            }
    }
    pthread_mutex_unlock(&lock);
    return n;
}

// (lock held) the sum of the links' totals, but not link `except`
static uint32_t damage_sum(uint32_t hash, int except) {
    uint64_t d = 0;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (L == except || !link_on(L)) continue;
        int k = link_find(&wl[L], hash);
        if (k >= 0) d += wl[L].en[k].damage;
    }
    return d > 1000000 ? 1000000 : (uint32_t)d;
}
// (#80 SAVELOADHP) The total seen here: past the floor set when we last loaded a save (a load rewinds our world; the
// other players' totals are still sent and relayed whole, damage_sum).
uint32_t coop_net_remote_damage(uint32_t hash) {
    pthread_mutex_lock(&lock);
    uint64_t d = 0;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L)) continue;
        int k = link_find(&wl[L], hash);
        if (k >= 0 && wl[L].en[k].damage > wl[L].dmg_floor[k]) d += wl[L].en[k].damage - wl[L].dmg_floor[k];
    }
    pthread_mutex_unlock(&lock);
    return d > 1000000 ? 1000000 : (uint32_t)d;
}
// (#80 SAVELOADHP) we loaded a save: the damage the other players dealt until now no longer counts here
int coop_net_damage_forget(void) {
    pthread_mutex_lock(&lock);
    int n = 0;
    for (int L = 0; L < COOP_MAX_PLAYERS; L++)
        for (int k = 0; k < wl[L].n; k++)
            if (wl[L].dmg_floor[k] != wl[L].en[k].damage) wl[L].dmg_floor[k] = wl[L].en[k].damage, n++;
    pthread_mutex_unlock(&lock);
    return n;
}

static bool finite_pos(const CoopEnemyDamage *e) {
    for (int i = 0; i < 3; i++)
        if (!(e->pos[i] > -100000.0f && e->pos[i] < 100000.0f)) return false;
    for (int i = 0; i < 4; i++)
        if (!(e->rot[i] >= -1.01f && e->rot[i] <= 1.01f)) return false;
    return true;
}

// (lock held) Link L's totals: keep the largest seen per enemy (totals only grow within a session). Positions: keep
// the newest by packet seq (a reordered older packet must not move the enemy back).
static void take_remote_enemies(int L, const CoopEnemyPacket *p) {
    WorldLink *w = &wl[L];
    for (int i = 0; i < p->count && i < COOP_ENEMY_MAX; i++) {
        uint32_t h = p->e[i].hash, d = p->e[i].damage;
        if (!h || d > 1000000) continue;
        int k = link_find(w, h);
        if (k < 0) {
            if (w->n == REMOTE_ENEMIES) {  // full: replace the one not heard of for the longest
                k = 0;
                for (int j = 1; j < w->n; j++)
                    if (w->heard[j] < w->heard[k]) k = j;
            } else {
                k = w->n++;
            }
            w->en[k] = (CoopEnemyDamage){.hash = h};
            w->pos_seq[k] = 0, w->pos_at[k] = 0, w->heard[k] = 0, w->dmg_floor[k] = 0;
        }
        if (!w->heard[k] || (int32_t)(p->seq - w->flags_seq[k]) >= 0) {  // (newest flags win)
            w->en[k].flags = p->e[i].flags & (COOP_ENEMY_POS | COOP_ENEMY_LOADED | COOP_ENEMY_GUEST_RUNS | COOP_ENEMY_SPAWNED |
                                              COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_PARTNER | COOP_ENEMY_LOOK_BATTLE |
                                              COOP_ENEMY_MTXPOS | COOP_ENEMY_LOOK_PID | COOP_ENEMY_LOOK_PID_MASK |
                                              COOP_ENEMY_STALRESET | COOP_ENEMY_NOTICED | COOP_ENEMY_HITKIND | COOP_ENEMY_HIT_KIND_MASK |
                                              COOP_ENEMY_HIT_POW_MASK);
            if (!(w->en[k].flags & COOP_ENEMY_LOOK)) w->en[k].flags &= ~(COOP_ENEMY_LOOK_PID | COOP_ENEMY_LOOK_PID_MASK);
            if (!(w->en[k].flags & COOP_ENEMY_HITKIND))  // (HITKIND: kind / power only with their flag)
                w->en[k].flags &= ~(COOP_ENEMY_HIT_KIND_MASK | COOP_ENEMY_HIT_POW_MASK);
            // The host can relay another guest's status even when the enemy is unloaded on the host.
            if (!host_mode || (w->en[k].flags & COOP_ENEMY_LOADED)) w->en[k].flags |= p->e[i].flags & COOP_ENEMY_ELEM_MASK;
            if (host_mode) w->en[k].flags |= p->e[i].flags & COOP_ENEMY_BUSY;  // (ENEMYEVENT: only a guest says it)
            w->flags_seq[k] = p->seq;
            w->heard[k] = plat_now_ns();
        }
        if (d > w->en[k].damage) w->en[k].damage = d;
        if ((p->e[i].flags & COOP_ENEMY_POS) && finite_pos(&p->e[i]) &&
            (!w->pos_at[k] || (int32_t)(p->seq - w->pos_seq[k]) > 0)) {
            memcpy(w->en[k].pos, p->e[i].pos, sizeof p->e[i].pos);
            memcpy(w->en[k].rot, p->e[i].rot, sizeof p->e[i].rot);
            memcpy(w->en[k].as, p->e[i].as, sizeof w->en[k].as);
            w->en[k].as[sizeof w->en[k].as - 1] = 0;  // (always terminated)
            w->pos_seq[k] = p->seq, w->pos_at[k] = plat_now_ns();
        }
    }
}

// ---- (58, host) the enemy packet for guest g: our entries, the other guests' damage added, and where another guest
// runs an enemy, that guest's position (g's copy follows it). Then enemies we do not have but other guests do (two
// guests fighting far from us): their owner is the nearest of those guests (RELAY_MARGIN m nearer to take it over,
// at most every RELAY_HOLD_NS), and g's copy follows the owner.
#define RELAY_MARGIN 6.0f
#define RELAY_HOLD_NS 3000000000ull
#define RELAY_FRESH_NS 3000000000ull  // an entry heard this recently counts (the guest has it loaded now)
#define RELAY_POS_NS 1000000000ull    // a position this recent is passed on
static struct { uint32_t hash; int8_t pid; uint64_t since_ns, used_ns; } relay_own[256];
bool coop_net_set_enemy_generation(uint16_t generation) {
    pthread_mutex_lock(&lock);
    bool changed = enemy_generation != generation;
    if (changed) {
        enemy_generation = generation;
        local_enemy_count = 0;
        for (int i = 0; i < COOP_MAX_PLAYERS; i++) wl[i].n = 0;
        memset(relay_own, 0, sizeof relay_own);
    }
    pthread_mutex_unlock(&lock);
    return changed;
}
static float dist2_pos(const float a[3], const float b[3]) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}
static bool link_loaded(int L, uint32_t hash, uint64_t now) {
    int k = link_find(&wl[L], hash);
    return k >= 0 && wl[L].heard[k] && now - wl[L].heard[k] < RELAY_FRESH_NS && (wl[L].en[k].flags & COOP_ENEMY_LOADED);
}
// (lock held) give entry o the position of the enemy as link L runs it (false: none fresh)
static bool relay_pos(CoopEnemyDamage *o, int L, uint64_t now) {
    int k = L >= 0 ? link_find(&wl[L], o->hash) : -1;
    o->flags &= ~(COOP_ENEMY_POS | COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_PARTNER | COOP_ENEMY_LOOK_BATTLE | COOP_ENEMY_MTXPOS |
                  COOP_ENEMY_LOOK_PID | COOP_ENEMY_LOOK_PID_MASK);
    if (k < 0 || !wl[L].pos_at[k] || now - wl[L].pos_at[k] > RELAY_POS_NS) return false;
    const CoopEnemyDamage *s = &wl[L].en[k];
    memcpy(o->pos, s->pos, sizeof o->pos);
    memcpy(o->rot, s->rot, sizeof o->rot);
    memcpy(o->as, s->as, sizeof o->as);
    o->flags |= COOP_ENEMY_POS | (s->flags & COOP_ENEMY_MTXPOS);
    // (whom it looks at: only by player id (61), the same for every receiver; the relative LOOK_PARTNER is not passed)
    if ((s->flags & COOP_ENEMY_LOOK) && (s->flags & COOP_ENEMY_LOOK_PID))
        o->flags |= s->flags & (COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_BATTLE | COOP_ENEMY_LOOK_PID | COOP_ENEMY_LOOK_PID_MASK);
    return true;
}
// (lock held) the guest that runs an enemy we do not have (-1: no guest has it loaded)
static int relay_owner(uint32_t hash, uint64_t now) {
    int slot = -1, old = 0;
    for (int i = 0; i < 256; i++) {
        if (relay_own[i].hash == hash && relay_own[i].used_ns) { slot = i; break; }
        if (relay_own[i].used_ns < relay_own[old].used_ns) old = i;
    }
    if (slot < 0) slot = old, relay_own[slot].hash = hash, relay_own[slot].pid = -1, relay_own[slot].since_ns = now;
    relay_own[slot].used_ns = now;
    int cur = relay_own[slot].pid;
    // where it is: the current owner's position, else any guest's
    float at[3];
    bool have_at = false;
    for (int t = -1; t < COOP_MAX_PLAYERS && !have_at; t++) {
        int p = t < 0 ? cur : t;  // (the current owner first)
        int k = p > 0 && link_on(p) ? link_find(&wl[p], hash) : -1;
        if (k >= 0 && wl[p].pos_at[k] && now - wl[p].pos_at[k] < RELAY_FRESH_NS) memcpy(at, wl[p].en[k].pos, 12), have_at = true;
    }
    int best = -1;
    float bd = 1e30f, cd = 1e30f;
    for (int L = 1; L < COOP_MAX_PLAYERS; L++) {
        if (!link_on(L) || !link_loaded(L, hash, now)) continue;
        float d = have_at && views[L].at_ns ? dist2_pos(at, views[L].st.pos) : 1e20f;
        if (d < bd) bd = d, best = L;
        if (L == cur) cd = d;
    }
    bool cur_ok = cur > 0 && link_on(cur) && link_loaded(cur, hash, now);
    int want = cur;
    if (!cur_ok) want = best;
    else if (best != cur && best > 0 && now - relay_own[slot].since_ns > RELAY_HOLD_NS && sqrtf(bd) + RELAY_MARGIN < sqrtf(cd))
        want = best;
    if (want != cur) relay_own[slot].pid = (int8_t)want, relay_own[slot].since_ns = now;
    return want;
}
static int spawn_origin(uint32_t id);
static bool in_packet(const CoopEnemyPacket *q, uint32_t hash) {
    for (int i = 0; i < q->count; i++)
        if (q->e[i].hash == hash) return true;
    return false;
}
// (n6, ENEMYPICK) Two players: our list's first COOP_ENEMY_MAX entries, as before. With more world guests, the entries
// guest g has loaded (or runs) come first, then the rest: seen in a 3-player test (host with ~25 enemies loaded), an
// Octorok player 1 ran fell out of the host's 16 entries; player 2 then heard nothing of it, took it as "the host does
// not have it" and ran it too (two runners). SAVAGEWIND_COOP_ENEMYPICK=0: the old order.
static bool enemypick_on(void) {
    static _Atomic int on = -1;
    if (on < 0) on = sw_on(ENEMYPICK);
    return on;
}
static bool other_world_guest(int g) {  // (lock held) another world guest than g (and the partner when g is not it)
    for (int L = 1; L < COOP_MAX_PLAYERS; L++)
        if (L != g && link_world(L)) return true;
    return false;
}
// (FARSHARE, issue #145) Two guests at one camp, the host elsewhere: the enemies g shares with another guest go before
// the host's entries g does not have. Before, the host's own surroundings (townspeople, animals) filled the packet:
// neither guest heard who runs the camp, so both ran it. And an enemy the host only remembers (it hit it, then left) was
// sent as damage alone, with no owner: the same two runners. SAVAGEWIND_COOP_FARSHARE=0: as before.
static bool farshare_on(void) {
    static _Atomic int on = -1;
    if (on < 0) on = sw_on(FARSHARE);
    return on;
}
static bool shared_by_guests(int g, uint32_t hash, uint64_t now) {  // (lock held) g and another guest have it loaded
    if (!link_loaded(g, hash, now)) return false;
    for (int L = 1; L < COOP_MAX_PLAYERS; L++)
        if (L != g && link_on(L) && link_loaded(L, hash, now)) return true;
    return false;
}
// our own list (pass 0: what g has loaded or runs; pass 1: the rest, or everything without `pick`)
static void pack_local(int g, CoopEnemyPacket *q, uint64_t now, bool pick, int pass) {
    int n_local = pick ? local_enemy_count : (local_enemy_count < COOP_ENEMY_MAX ? local_enemy_count : COOP_ENEMY_MAX);
    for (int i = 0; i < n_local && q->count < COOP_ENEMY_MAX; i++) {
        CoopEnemyDamage o = local_enemies[i];
        if (pick) {
            int ow = (int)((o.flags & COOP_ENEMY_OWNER_MASK) >> COOP_ENEMY_OWNER_SHIFT);
            bool g_has = ow == g || link_loaded(g, o.hash, now);
            if ((pass == 0) != g_has) continue;
        }
        int owner = (int)((o.flags & COOP_ENEMY_OWNER_MASK) >> COOP_ENEMY_OWNER_SHIFT);
        bool copy = (o.flags & COOP_ENEMY_COPY) != 0;
        if (!owner && !copy && (o.flags & COOP_ENEMY_GUEST_RUNS)) owner = partner_pid;  // (no owner named: the partner)
        o.flags &= ~(COOP_ENEMY_OWNER_MASK | COOP_ENEMY_COPY | COOP_ENEMY_GUEST_RUNS);
        uint64_t sum = (uint64_t)o.damage + damage_sum(o.hash, g);
        o.damage = sum > 1000000 ? 1000000 : (uint32_t)sum;
        if (copy) {
            // our copy of a guest's run-time enemy: to that guest as before; to the others as that guest's spawn
            if (owner != g && owner > 0) {
                int k = link_find(&wl[owner], o.hash);
                o.flags |= COOP_ENEMY_SPAWNED;
                if (k < 0 || !(wl[owner].en[k].flags & COOP_ENEMY_LOADED)) o.flags &= ~COOP_ENEMY_LOADED;
                relay_pos(&o, owner, now);
            }
        } else if (owner == g) {
            o.flags |= COOP_ENEMY_GUEST_RUNS;
        } else if (owner > 0) {
            relay_pos(&o, owner, now);  // (another guest runs it: g's copy follows that one)
        } else if (g != partner_pid && (o.flags & COOP_ENEMY_LOOK_PARTNER)) {
            if (o.flags & COOP_ENEMY_LOOK_PID) o.flags &= ~COOP_ENEMY_LOOK_PARTNER;  // (61: the id says who)
            else o.flags &= ~(COOP_ENEMY_LOOK | COOP_ENEMY_LOOK_PARTNER | COOP_ENEMY_LOOK_BATTLE);  // (it looks at our partner)
        } else if (pick && farshare_on() && !(o.flags & (COOP_ENEMY_LOADED | COOP_ENEMY_SPAWNED)) &&
                   shared_by_guests(g, o.hash, now)) {  // (FARSHARE: only remembered here, the guests have it)
            int own = relay_owner(o.hash, now);
            if (own == g) o.flags |= COOP_ENEMY_LOADED | COOP_ENEMY_GUEST_RUNS;
            else if (own > 0) o.flags |= COOP_ENEMY_LOADED, relay_pos(&o, own, now);
        }
        o.flags |= enemy_elem(o.hash, g, now);
        q->e[q->count++] = o;
    }
}
// Enemies only other guests report: those g has loaded first (pass 0: whom to follow), then run-time enemies of another
// guest (pass 1: g makes a copy), then damage totals (pass 2).
static void pack_relayed(int g, CoopEnemyPacket *q, uint64_t now, int pass) {
    for (int L = 1; L < COOP_MAX_PLAYERS && q->count < COOP_ENEMY_MAX; L++) {
        if (L == g || !link_on(L)) continue;
        const WorldLink *w = &wl[L];
        for (int i = 0; i < w->n && q->count < COOP_ENEMY_MAX; i++) {
            const CoopEnemyDamage *s = &w->en[i];
            if (!w->heard[i] || now - w->heard[i] > RELAY_FRESH_NS || in_packet(q, s->hash)) continue;
            bool spawned = (s->flags & COOP_ENEMY_SPAWNED) != 0;
            bool here = link_loaded(g, s->hash, now) && (s->flags & COOP_ENEMY_LOADED);
            if (pass == 0 ? !(here && !spawned) : pass == 1 ? !spawned : !s->damage) continue;
            bool ours = false;  // (in our own list: sent above)
            for (int j = 0; j < local_enemy_count && !ours; j++) ours = local_enemies[j].hash == s->hash;
            if (ours) continue;
            CoopEnemyDamage o = {.hash = s->hash, .damage = damage_sum(s->hash, g)};
            if (spawned) {
                o.flags = COOP_ENEMY_SPAWNED | (s->flags & COOP_ENEMY_LOADED);
                relay_pos(&o, L, now);
            } else {
                int own = relay_owner(s->hash, now);
                if (own == g) o.flags = COOP_ENEMY_LOADED | COOP_ENEMY_GUEST_RUNS;
                else if (own > 0) o.flags = COOP_ENEMY_LOADED, relay_pos(&o, own, now);
            }
            if (s->flags & COOP_ENEMY_STALRESET) o.flags |= COOP_ENEMY_STALRESET;  // (STALRESET reaches 3+ players too)
            o.flags |= enemy_elem(o.hash, g, now);
            q->e[q->count++] = o;
        }
    }
}
// (lock held) host: the enemy entries for guest g (q->count, q->e)
static void build_enemies_for(int g, CoopEnemyPacket *q, uint64_t now) {
    q->count = 0;
    bool pick = enemypick_on() && other_world_guest(g);
    if (pick) pack_local(g, q, now, pick, 0);
    if (pick && farshare_on()) pack_relayed(g, q, now, 0);
    pack_local(g, q, now, pick, 1);
    for (int pass = 0; pass < 3; pass++) pack_relayed(g, q, now, pass);  // (what is in already is skipped)
    // run-time enemies' names: every other packet, names of other guests' ones (from the ring) when there are any
    static int name_turn[COOP_MAX_PLAYERS];
    if (q->seq & 1) {
        CoopSpawnName pick[COOP_SPAWN_NAMES];
        int np = 0;
        for (int t = 0; t < REMOTE_NAMES && np < COOP_SPAWN_NAMES; t++) {
            const CoopSpawnName *s = &remote_names[(name_turn[g] + t) % REMOTE_NAMES];
            if (!s->id || spawn_origin(s->id) == g || spawn_origin(s->id) <= 0) continue;
            pick[np++] = *s;
            if (np == COOP_SPAWN_NAMES) name_turn[g] = (name_turn[g] + t + 1) % REMOTE_NAMES;
        }
        if (np) {
            memset(q->names, 0, sizeof q->names);
            memcpy(q->names, pick, sizeof *pick * (size_t)np);
        }
    }
}

// (58) Ids of things made at run time (enemies, drops, ice blocks): bit 31 set by the caller, bit 30 = the host's,
// else bits 26..28 = the guest's player id (two guests' ids never collide); the counter below bit 26.
static int spawn_origin(uint32_t id) {
    if (id & 0x40000000u) return 0;
    int p = (int)((id >> 26) & 7);
    return p ? p : -1;
}
uint32_t coop_net_id_tag(void) {
    pthread_mutex_lock(&lock);
    uint32_t t = host_mode ? 0x40000000u : my_id > 0 ? (uint32_t)my_id << 26 : 0;
    pthread_mutex_unlock(&lock);
    return t;
}
int coop_net_id_origin(uint32_t id) { return spawn_origin(id); }

// (58) The other players whose world is shared with ours, heard of within max_age_s (bit per id).
uint32_t coop_net_world_players(double max_age_s) {
    uint32_t m = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < COOP_MAX_PLAYERS; i++) {
        if (i == my_id || !views[i].at_ns || age_of(views[i].at_ns) > max_age_s) continue;
        bool world = host_mode ? link_world(i) : guest_partner && (i == 0 || guest_world_all);
        if (world) m |= 1u << i;
    }
    pthread_mutex_unlock(&lock);
    return m;
}

// ---- simulated bad network (SAVAGEWIND_COOP_SIM, tests only): received datagrams wait in a small pool until
// their release time; the pool is unordered, so jitter reorders them like a real path does.
static struct { int delay_ms, jitter_ms, loss_pct; bool on; } sim;
#define SIM_SLOTS 256
static struct SimSlot {
    uint64_t release_ns;  // 0: free
    int n;
    struct sockaddr_in from;
    unsigned char wire[MAX_DATAGRAM + 1];  // (the largest datagram kind)
} sim_slot[SIM_SLOTS];
static uint64_t sim_rng = 0x9e3779b97f4a7c15ull;
static uint32_t sim_rand(void) {  // xorshift64*: test traffic only
    sim_rng ^= sim_rng >> 12, sim_rng ^= sim_rng << 25, sim_rng ^= sim_rng >> 27;
    return (uint32_t)((sim_rng * 0x2545f4914f6cdd1dull) >> 32);
}
static uint32_t sim_lost, sim_held;

static void sim_init(void) {
    const char *e = sw_text(SIM);
    if (!e || !*e) return;
    int v[3] = {0, 0, 0};
    sscanf(e, "%d,%d,%d", &v[0], &v[1], &v[2]);
    sim.delay_ms = v[0] < 0 ? 0 : v[0] > 5000 ? 5000 : v[0];
    sim.jitter_ms = v[1] < 0 ? 0 : v[1] > sim.delay_ms ? sim.delay_ms : v[1];
    sim.loss_pct = v[2] < 0 ? 0 : v[2] > 100 ? 100 : v[2];
    sim.on = sim.delay_ms || sim.loss_pct;
    sim_rng ^= local_session;
    if (sim.on)
        LOG("[coop] simulated network: delay %d +- %d ms, loss %d%% (SAVAGEWIND_COOP_SIM)\n", sim.delay_ms,
            sim.jitter_ms, sim.loss_pct);
}

// Hold a received datagram (or lose it). False when it is to be handled now (simulation off).
static bool sim_hold(const unsigned char *wire, int n, const struct sockaddr_in *from) {
    if (!sim.on) return false;
    if ((int)(sim_rand() % 100) < sim.loss_pct) { sim_lost++; return true; }
    int ms = sim.delay_ms + (sim.jitter_ms ? (int)(sim_rand() % (2u * sim.jitter_ms + 1)) - sim.jitter_ms : 0);
    for (int i = 0; i < SIM_SLOTS; i++) {
        struct SimSlot *s = &sim_slot[i];
        if (s->release_ns) continue;
        s->release_ns = plat_now_ns() + (uint64_t)(ms > 0 ? ms : 0) * 1000000ull + 1;
        s->n = n > (int)sizeof s->wire ? (int)sizeof s->wire : n;
        memcpy(s->wire, wire, (size_t)s->n);
        s->from = *from;
        sim_held++;
        return true;
    }
    sim_lost++;  // pool full: a congested path drops it
    return true;
}

// The earliest release time of a held datagram (0: none).
static uint64_t sim_next(void) {
    uint64_t t = 0;
    for (int i = 0; i < SIM_SLOTS; i++)
        if (sim_slot[i].release_ns && (!t || sim_slot[i].release_ns < t)) t = sim_slot[i].release_ns;
    return t;
}

static void handle_datagram(const unsigned char *wire, int n, struct sockaddr_in from);
static void send_local(uint32_t *seq);
static void send_names(uint64_t now);
static void room_step(uint64_t now);
static void log_status(uint64_t now);
static bool conn_recent(int g, uint64_t now);
static bool stop_req;  // coop_net_stop: the thread ends at its next turn (atomic access)
static pthread_t net_tid;
// Held through a whole start and a whole stop (its join too): the game thread (co-op menu, Apply look) and the window
// thread (split screen) both do that. Without it a start during a stop lost its new socket to that stop and stayed "on"
// without a room (test_coop_net startstop). Taken before `lock` and voice_tx_lock; the network thread never takes it.
static pthread_mutex_t session_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t voice_tx_lock = PTHREAD_MUTEX_INITIALIZER;

static void sim_release(void) {
    if (!sim.on) return;
    uint64_t now = plat_now_ns();
    static uint64_t report_ns;
    if (now > report_ns) {
        if (report_ns) LOG("[coop] simulated network: %u delivered late, %u lost so far\n", sim_held, sim_lost);
        report_ns = now + 10000000000ull;
    }
    for (int i = 0; i < SIM_SLOTS; i++) {
        struct SimSlot *s = &sim_slot[i];
        if (!s->release_ns || s->release_ns > now) continue;
        s->release_ns = 0;
        handle_datagram(s->wire, s->n, s->from);
    }
}

// One received datagram (UDP or Steam), n bytes with its tag: checked, then handled (or held by the simulation)
static void take_wire(unsigned char *wire, int n, struct sockaddr_in from) {
    int m = n > 0 ? tag_check(wire, n) : -1;
    if (n > 0 && m < 0) {
        // (protocol 53) not our join code: dropped. An older build (no tag) is still told apart by its
        // protocol number (handle_datagram only logs that and returns); anything else gets one line per 10 s.
        code_rejected++;
        uint32_t magic;
        if (n >= 8 && (memcpy(&magic, wire, 4), magic == COOP_MAGIC || magic == COOP_ENEMY_MAGIC ||
                       magic == COOP_EVENT_MAGIC || magic == COOP_OBJ_MAGIC || magic == COOP_ASTREE_MAGIC ||
                       magic == COOP_POSE_MAGIC) && wire[4] != COOP_VERSION && wire[4] < 53)
            handle_datagram(wire, n, from);
        else {
            static uint64_t said_ns;
            uint64_t t = plat_now_ns();
            if (!said_ns || t - said_ns > 10000000000ull) {
                said_ns = t;
                char ip[INET_ADDRSTRLEN];
                ip_masked(&from.sin_addr, ip);
                LOG("[coop] ignored messages from %s:%u: not the same join code (both players must type the "
                    "same code, or both none) (%u so far)\n", ip, (unsigned)ntohs(from.sin_port), code_rejected);
            }
        }
    } else if (n > 0 && !sim_hold(wire, m, &from)) handle_datagram(wire, m, from);
}

static void *net_thread(void *arg) {
    (void)arg;
    uint32_t seq = 0;
    uint64_t next_send = 0;
    while (!__atomic_load_n(&stop_req, __ATOMIC_ACQUIRE)) {
        // wait for a packet, at most until the next send (or the next held packet's release)
        uint64_t now = plat_now_ns(), until = next_send, held = sim_next();
        if (held && held < until) until = held;
        long wait_ms = until > now ? (long)((until - now + 999999) / 1000000) : 0;
        if (steam_on && wait_ms > 2) wait_ms = 2;
        if (wait_ms > 4) wait_ms = 4;  // (ASFLUSH: notice an urgent tree change within a few ms)  // (coop-steam) Steam's messages are polled: wait at most ~2 ms
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(sock, &fds);
        struct timeval tv = {wait_ms / 1000, (wait_ms % 1000) * 1000};
        // An extra byte distinguishes an oversized UDP datagram on POSIX too.
        unsigned char wire[MAX_DATAGRAM + COOP_TAG + 1];  // (the largest kind + its tag; +1 spots an oversized one)
        if (select((int)sock + 1, &fds, NULL, NULL, &tv) > 0) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int n = (int)recvfrom(sock, (char *)wire, sizeof wire, 0, (struct sockaddr *)&from, &fl);
            take_wire(wire, n, from);
        }
        if (steam_on) {
            coop_steam_poll();
            uint32_t ip;
            int n;
            for (int k = 0; k < 256 && (n = coop_steam_recv(wire, (int)sizeof wire, &ip)) >= 0; k++) {
                struct sockaddr_in from = {0};
                from.sin_family = AF_INET;
                from.sin_addr.s_addr = htonl(ip);
                from.sin_port = htons(COOP_STEAM_FAKE_PORT);
                take_wire(wire, n > (int)sizeof wire ? (int)sizeof wire : n, from);
            }
        }
        sim_release();
        now = plat_now_ns();
        room_step(now);
        static uint64_t last_send;
        bool urgent = astree_urgent && now - last_send > 15000000ull;
        if (now < next_send && !urgent) continue;
        astree_urgent = false;  // (before send_local copies the state: a change after this sets it again)
        last_send = now;
        send_light = urgent && now < next_send;
        if (!send_light) next_send = now + SEND_INTERVAL_MS * 1000000ull;
        send_local(&seq);
        send_light = false;
        send_names(now);
        log_status(now);
    }
    return NULL;
}

// (net thread) Once a minute, for bug reports: who is connected (by player id), their ping and when we last heard
// from them, the shared choices in force, and the packet counters. No names or addresses.
static void log_status(uint64_t now) {
    static uint64_t next_ns;
    if (!next_ns) next_ns = now + 20000000000ull;  // (first one 20 s in, then every minute)
    if (now < next_ns) return;
    next_ns = now + 60000000000ull;
    char who[256] = "";
    size_t w = 0;
    int count = 0;
    pthread_mutex_lock(&lock);
    for (int i = 0; i < COOP_MAX_PLAYERS && w < sizeof who - 64; i++) {
        if (i == my_id) continue;
        bool on = host_mode ? conn_recent(i, now) : (i == 0 ? have_peer && views[0].at_ns : ((players_mask >> i) & 1));
        if (!on) continue;
        count++;
        double heard = views[i].at_ns ? (now - views[i].at_ns) / 1e9 : -1;
        w += (size_t)snprintf(who + w, sizeof who - w, "; player %d%s ping %d ms, heard %.1f s ago", i,
                              i == partner_pid ? " (world partner)" : "", pings[i], heard);
    }
    int revive = host_mode || host_revive < 0 ? local_revive : host_revive;
    int ehp = host_mode || host_enemy_hp < 0 ? local_enemy_hp : host_enemy_hp;
    uint32_t s = sent, r = received, rej = code_rejected, rd = relay_dropped;
    int me = my_id;
    pthread_mutex_unlock(&lock);
    LOG("[coop] status: we are player %d (%s), %d other player%s%s; when a player dies %d, enemy life +%d%%; "
        "state packets sent %u, received %u, wrong room code %u, relay drops %u\n", me, host_mode ? "host" : "guest", count,
        count == 1 ? "" : "s", who, revive, ehp, s, r, rej, rd);
}

// ---- (protocol 56) more than two players (lock held for all of these)
static bool same_addr(const struct sockaddr_in *a, const struct sockaddr_in *b) {
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}
#define CONN_LIVE_NS 5000000000ull    // a guest heard of within this is connected (the partner: not replaced)
#define CONN_FORGET_NS 30000000000ull // stop sends after 30 s; a silent slot can be reclaimed if the room fills
#define CHALLENGE_BUCKET_NS 4000000000ull

static bool conn_recent(int g, uint64_t now) {
    return g > 0 && conn[g].used && conn[g].session && now - conn[g].last_ns <= CONN_FORGET_NS;
}

// Stateless challenge, keyed separately from the room code. The address, UDP port and client session
// must match the original request. Accept two time buckets so a reply can cross a bucket boundary.
static uint64_t challenge_cookie(const struct sockaddr_in *from, uint64_t session, uint64_t bucket) {
    uint64_t data[] = {session, bucket, (uint64_t)from->sin_addr.s_addr << 16 | from->sin_port};
    return siphash24(challenge_key[0], challenge_key[1], (const unsigned char *)data, sizeof data);
}
static bool host_confirm(const struct sockaddr_in *from, const CoopPacket *p, uint64_t now) {
    for (int g = 1; g < COOP_MAX_PLAYERS; g++)
        if (conn_recent(g, now) && conn[g].session == p->session && same_addr(&conn[g].addr, from))
            return p->echo == local_session;

    uint64_t bucket = now / CHALLENGE_BUCKET_NS;
    uint64_t cookie = challenge_cookie(from, p->session, bucket);
    if (p->challenge && (p->challenge == cookie ||
        (bucket && p->challenge == challenge_cookie(from, p->session, bucket - 1)))) return true;
    if (cookie) {
        CoopChallenge reply = {.magic = COOP_CHALLENGE_MAGIC, .version = COOP_VERSION,
                               .session = p->session, .cookie = cookie};
        coop_sendto(sock, &reply, sizeof reply, from);
    }
    return false;
}
// (58) The run-time enemy names a player made (-1: all).
static void names_forget(int pid) {
    for (int i = 0; i < REMOTE_NAMES; i++)
        if (remote_names[i].id && (pid < 0 || spawn_origin(remote_names[i].id) == pid)) memset(&remote_names[i], 0, sizeof remote_names[i]);
}
// All world data (enemies, objects, run-time names, events): a guest's new host session or role; the host's new
// partner without MULTIWORLD (as with two players).
static void world_reset(void) {
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) link_reset(L);  // (a restarted peer starts its totals from 0)
    for (int L = 0; L < COOP_MAX_PLAYERS; L++) ol[L].n = 0;
    names_forget(-1);
    in_count = 0;  // (event ids start again at 1 for each pair of sessions)
}
// host: guest pid is new or restarted: its world data starts again (two players: everything, as before)
static void link_new_session(int pid) {
    bool others = false;
    for (int g = 1; g < COOP_MAX_PLAYERS; g++) others |= g != pid && link_world(g);
    if (!others) { world_reset(); return; }
    link_reset(pid);
    names_forget(pid);
    ol[pid].n = 0;  // (59: every world guest's objects, its own table)
}
static void retire(uint64_t session) {
    if (!session || session_retired(session)) return;
    Retired *r = malloc(sizeof *r);
    if (r) *r = (Retired){session, retired}, retired = r;
}
// host: the ids connected now (bit 0: the host)
static uint8_t players_now(uint64_t now) {
    uint8_t m = 1;
    for (int g = 1; g < COOP_MAX_PLAYERS; g++)
        if (conn[g].used && conn[g].session && now - conn[g].last_ns <= CONN_LIVE_NS) m |= (uint8_t)(1u << g);
    return m;
}
// host: send relayed datagrams of player `origin` to guest g?
static bool relay_target(int g, int origin) {
    return g != origin && conn_recent(g, plat_now_ns());
}
// (60, host, lock held) Relay rate by distance: is this datagram of `origin` (kind 0 state, 1 AS tree, 2 pose) to
// guest g due? A guest far from that player (another area, or farther than COOP_RELAY_FAR_M; both positions known)
// gets the state at most every RELAY_FAR_STATE_NS and the tree / pose every RELAY_FAR_ANIM_NS: it does not draw
// that player's figure up close. SAVAGEWIND_COOP_RELAYRATE=0: everything relayed (as before 60).
#define RELAY_FAR_STATE_NS 95000000ull
#define RELAY_FAR_ANIM_NS 240000000ull
static uint64_t relay_last_ns[3][COOP_MAX_PLAYERS][COOP_MAX_PLAYERS];
static unsigned relay_skipped;  // (tests / log)
static _Atomic int relayrate_c = -1;
static bool relay_far(int g, int origin) {
    const PlayerView *a = &views[origin], *b = &views[g];
    if (!a->at_ns || !b->at_ns) return false;
    if (a->st.area != b->st.area) return true;
    float d2 = 0;
    for (int k = 0; k < 3; k++) d2 += (a->st.pos[k] - b->st.pos[k]) * (a->st.pos[k] - b->st.pos[k]);
    return d2 > COOP_RELAY_FAR_M * COOP_RELAY_FAR_M;
}
static bool relay_due(int kind, int g, int origin, uint64_t now) {
    if (relayrate_c < 0) relayrate_c = sw_on(RELAYRATE);
    if (!relayrate_c || kind < 0 || kind > 2 || g < 0 || g >= COOP_MAX_PLAYERS || origin < 0 || origin >= COOP_MAX_PLAYERS)
        return true;
    uint64_t *last = &relay_last_ns[kind][origin][g];
    if (relay_far(g, origin) && *last && now - *last < (kind ? RELAY_FAR_ANIM_NS : RELAY_FAR_STATE_NS)) {
        relay_skipped++;
        return false;
    }
    *last = now;
    return true;
}
// The player a tree / pose datagram describes (-1: not taken). Host: the guest it came from (its connection and
// session). Guest: from the host, its session, echoing ours: the origin it names (0 = the host itself).
static int sender_of(const struct sockaddr_in *from, uint64_t session, uint64_t echo, int origin) {
    if (echo != local_session) return -1;
    if (host_mode) {
        for (int g = 1; g < COOP_MAX_PLAYERS; g++)
            if (conn_recent(g, plat_now_ns()) && conn[g].session == session && same_addr(&conn[g].addr, from)) return g;
        return -1;
    }
    if (!have_peer || !same_addr(from, &peer) || session != peer_session) return -1;
    return origin >= 0 && origin < COOP_MAX_PLAYERS && origin != my_id ? origin : -1;
}
// (58) The link a world datagram (enemies, events) belongs to (-1: not taken). Host: the guest it came from, if that
// guest shares the world. Guest: the host, its session, echoing ours.
static int world_link_from(const struct sockaddr_in *from, uint64_t session, uint64_t echo) {
    if (echo != local_session) return -1;
    if (host_mode) {
        for (int g = 1; g < COOP_MAX_PLAYERS; g++)
            if (conn_recent(g, plat_now_ns()) && link_world(g) && conn[g].session == session &&
                same_addr(&conn[g].addr, from)) return g;
        return -1;
    }
    return have_peer && same_addr(from, &peer) && session == peer_session ? 0 : -1;
}
// host: a valid state packet from `from`: the guest's id (a new guest gets the lowest free one; -1: no room or a
// retired session). The first guest is the partner; another becomes the partner only after the partner was silent
// for 5 s (the old partner keeps its id: back, it is an extra guest).
static int host_admit(const struct sockaddr_in *from, const CoopPacket *p, uint64_t now) {
    uint64_t session = p->session;
    int pid = -1;
    for (int g = 1; g < COOP_MAX_PLAYERS && pid < 0; g++)
        if (conn[g].used && same_addr(&conn[g].addr, from)) pid = g;
    for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
        if (!conn[g].used || conn[g].session != session || g == pid) continue;
        if (pid >= 0) return -1;  // never let two slots represent the same session
        struct sockaddr_in old_addr = conn[g].addr;
        pid = g, conn[g].addr = *from, conn[g].last_ns = now;  // the guest's router changed its mapping
        mtu_note_rebind(&old_addr, from);
        break;
    }
    if (pid < 0) {
        for (int g = 1; g < COOP_MAX_PLAYERS && pid < 0; g++)
            if (!conn[g].used) pid = g;
        if (pid < 0) {
            // Room full: reclaim the longest-silent expired slot (> CONN_FORGET_NS), preferring non-partner slots.
            int evict = -1;
            for (int pass = 0; pass < 2 && evict < 0; pass++)
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!conn[g].used || conn_recent(g, now)) continue;
                    if (pass == 0 && g == partner_pid) continue;
                    if (evict < 0 || conn[g].last_ns < conn[evict].last_ns) evict = g;
                }
            if (evict >= 0) {
                LOG("[coop] player %d left (silent for 30 s)\n", evict);
                retire(conn[evict].session);
                conn[evict].used = false;
                view_reset(evict);
                link_reset(evict), names_forget(evict);  // (58)
                if (evict == partner_pid) partner_pid = -1, have_peer = false, peer_session = 0;
                pid = evict;
            }
        }
        if (pid < 0) {
            static uint64_t said_ns;
            if (!said_ns || now - said_ns > 10000000000ull)
                said_ns = now, LOG("[coop] %s:%d wants to join: already %d players, no room\n", ip_masked(&from->sin_addr, (char[INET_ADDRSTRLEN]){0}),
                                   ntohs(from->sin_port), COOP_MAX_PLAYERS);
            return -1;
        }
        conn[pid].used = true, conn[pid].addr = *from, conn[pid].session = session, conn[pid].last_ns = now;
        conn[pid].restarted_ns = 0;
        view_reset(pid);
        link_reset(pid), names_forget(pid);  // (58: a new guest's world data starts empty)
        LOG("[coop] player %d joined from %s:%d\n", pid, ip_masked(&from->sin_addr, (char[INET_ADDRSTRLEN]){0}), ntohs(from->sin_port));
    } else if (conn[pid].session != session) {  // (the guest restarted: same address, new session)
        if (conn[pid].restarted_ns && now - conn[pid].restarted_ns < 2000000000ull) return -1;
        retire(conn[pid].session);
        conn[pid].session = session, conn[pid].last_ns = conn[pid].restarted_ns = now;
        view_reset(pid);
        if (pid == partner_pid) peer_session = session;
        if (link_world(pid)) link_new_session(pid);  // (58: two players: world_reset, as before)
        LOG("[coop] peer %s:%d new session (player %d)\n", ip_masked(&from->sin_addr, (char[INET_ADDRSTRLEN]){0}), ntohs(from->sin_port), pid);
    }
    if (!conn_recent(pid, now) || !views[pid].at_ns || (int32_t)(p->seq - views[pid].seq) > 0)
        conn[pid].last_ns = now;
    bool partner_live = partner_pid > 0 && conn[partner_pid].used && now - conn[partner_pid].last_ns <= CONN_LIVE_NS;
    if (pid != partner_pid && !partner_live) {
        if (partner_pid > 0) LOG("[coop] player %d is silent: player %d is the world partner now\n", partner_pid, pid);
        else LOG("[coop] player %d is the world partner\n", pid);
        bool was_world = link_world(pid);
        partner_pid = pid;
        peer_session = session;
        // (58) with MULTIWORLD the new partner already shared the world: its data stays (59: its objects too, they
        // are kept per guest now); without it, everything starts again as before
        if (!(multiworld_on() && was_world)) world_reset();
    }
    if (pid == partner_pid) peer = *from, have_peer = true;
    return pid;
}
// guest: what the host says in its own state packet: our id, whether we are its world partner, who is connected.
static void guest_take_host_info(const CoopPacket *p) {
    if (p->your_id && p->your_id != my_id) {
        LOG("[coop] we are player %d\n", p->your_id);
        my_id = p->your_id;
        view_reset(my_id);
    }
    // (58) COOP_ROLE_WORLD: every guest shares the host's world (unless our own SAVAGEWIND_COOP_MULTIWORLD=0); the
    // host is then our world partner, as for its first guest
    bool all = (p->role & COOP_ROLE_WORLD) && multiworld_on();
    bool part = (p->role & COOP_ROLE_PARTNER) || all;
    guest_world_all = all;
    if (part != guest_partner) {
        guest_partner = part;
        partner_pid = part ? 0 : -1;
        world_reset();
        LOG("[coop] %s\n", !part ? "joined as an extra player: everyone's figure is shown, the world is our own"
                           : (p->role & COOP_ROLE_PARTNER) ? "the host's world partner now: enemies, items and the rest are shared with the host"
                                                           : "joined as another player: enemies, items and the rest are shared with everyone");
    }
    players_mask = p->players;
}

// ---- (protocol 62) names and ping
// (DISHINV) UTF-8 names (coop_net.h coop_name_ok)
int coop_utf8_char(const char *str, int avail, uint32_t *cp) {
    const unsigned char *s = (const unsigned char *)str;
    if (avail < 1) return 0;
    uint32_t c = s[0];
    int n;
    if (c < 0x80) n = 1;
    else if (c >= 0xc2 && c <= 0xdf) n = 2, c &= 0x1f;  // (0xc0 / 0xc1: always overlong)
    else if (c >= 0xe0 && c <= 0xef) n = 3, c &= 0x0f;
    else if (c >= 0xf0 && c <= 0xf4) n = 4, c &= 0x07;
    else return 0;
    if (n > avail) return 0;
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xc0) != 0x80) return 0;
        c = c << 6 | (s[i] & 0x3fu);
    }
    if ((n == 3 && c < 0x800) || (n == 4 && (c < 0x10000 || c > 0x10ffff)) || (c >= 0xd800 && c <= 0xdfff)) return 0;
    if (c < 0x20 || (c >= 0x7f && c < 0xa0)) return 0;  // (C0, DEL, C1)
    if (cp) *cp = c;
    return n;
}
bool coop_name_ok(const char *s) {
    int i = 0;
    while (i < COOP_NAME_LEN && s[i]) {
        int n = coop_utf8_char(s + i, COOP_NAME_LEN - 1 - i, NULL);  // (the NUL still fits after it)
        if (!n) return false;
        i += n;
    }
    return i < COOP_NAME_LEN;  // (terminated inside the field)
}
void coop_name_clean(const char *name, char out[COOP_NAME_LEN]) {
    memset(out, 0, COOP_NAME_LEN);
    int k = 0;
    while (name && (*name == ' ' || *name == '\t')) name++;
    while (name && *name) {
        int avail = (int)strnlen(name, 4);
        int n = coop_utf8_char(name, avail, NULL);
        const char *ch = name;
        if (n) name += n;
        else {  // (one '?' for a control character or a broken sequence and its stray continuation bytes)
            ch = "?", n = 1, name++;
            while ((*name & 0xc0) == 0x80) name++;
        }
        if (k + n > COOP_NAME_LEN - 1) break;  // (cut at a character boundary)
        memcpy(out + k, ch, (size_t)n), k += n;
    }
    while (k && out[k - 1] == ' ') out[--k] = 0;
}
static bool name_text_ok(const char *s) { return coop_name_ok(s); }
static bool coop_name_packet_ok(const CoopNamePacket *p) {
    if (p->magic != COOP_NAME_MAGIC || p->version != COOP_VERSION || p->count > COOP_MAX_PLAYERS || !p->session ||
        p->respawn > COOP_RESPAWN_MODES || (p->share_opts & ~COOP_SHARE_OPT_MASK) || (p->revive & 0xff) > COOP_REVIVE_MODES ||
        p->enemy_hp > COOP_ENEMY_HP_MAX + 1)
        return false;
    // (111) the high byte: host options 2 (known bits only) and an arena level 0..4
    unsigned o2 = (unsigned)(p->revive >> 8);
    if ((o2 & ~COOP_HOST_OPT2_MASK) || ((o2 & COOP_HOST_OPT2_ARENA_MASK) >> COOP_HOST_OPT2_ARENA_SHIFT) > COOP_ARENA_LEVELS)
        return false;
    for (int i = 0; i < p->count; i++) {
        const CoopNameEntry *e = &p->e[i];
        if ((e->pid >= COOP_MAX_PLAYERS && e->pid != 0xff) || (e->tint & 0x07) >= COOP_TINT_COUNT ||
            !name_text_ok(e->name))
            return false;
    }
    return true;
}
static int rtt_ms(const CoopNamePacket *p, uint64_t now) {
    if (!p->echo_t_ns || p->echo_t_ns > now) return -1;
    uint64_t d = now - p->echo_t_ns, hold = (uint64_t)p->echo_hold_us * 1000ull;
    if (hold > d || d - hold > 10000000000ull) return -1;
    return (int)((d - hold) / 1000000ull);
}
// (lock held) Host: a guest's own name (its first entry; the id is the one we gave its connection, never what it
// claims). Guest: from the host, every player's name and the pings the host measured.
static void update_peer_name(int pid, const char *name, uint64_t now) {
    if (!strcmp(names[pid], name) || (name_changed_ns[pid] && now - name_changed_ns[pid] < 500000000ull)) return;
    memcpy(names[pid], name, COOP_NAME_LEN);
    name_changed_ns[pid] = now;
    if (coop_log_detail()) LOG("[coop] player %d is called \"%s\"\n", pid, names[pid]);
    else LOG("[coop] player %d set a name (%d letters)\n", pid, (int)strlen(names[pid]));
}

static void update_peer_tint(int pid, uint8_t tint) {
    uint8_t look = tint >> COOP_LOOK_SHIFT;
    if (readies[pid] != ((tint & 0x08u) != 0)) {
        readies[pid] = (tint & 0x08u) != 0;
        LOG("[coop] player %d: %s\n", pid, readies[pid] ? "ready" : "not ready");
    }
    tint &= 0x07u;  // (2026-12-02 TINTRX) was `&= ~0x0f` since 109: it kept the look and dropped the colour, so every
                    // partner showed the default tunic (online and split screen) and a look 2 player read as "colour 32"
    if (looks[pid] != look) {
        looks[pid] = look;
        LOG("[coop] player %d's look: %s%d\n", pid, look ? "look " : "Link ", look);
    }
    if (tints[pid] == tint) return;
    tints[pid] = tint;
    LOG("[coop] player %d's tunic colour: %d\n", pid, (int)tint);
}
static uint8_t tint_byte(uint8_t tint, uint8_t look, bool ready) {
    return (uint8_t)((tint & 0x07u) | (ready ? 0x08u : 0u) | ((uint8_t)(look & 0x0fu) << COOP_LOOK_SHIFT));
}

static void take_names(const CoopNamePacket *p, const struct sockaddr_in *from) {
    uint64_t now = plat_now_ns();
    if (p->echo != local_session) return;
    if (host_mode) {
        int g = -1;
        for (int i = 1; i < COOP_MAX_PLAYERS && g < 0; i++)
            if (conn_recent(i, now) && conn[i].session == p->session && same_addr(&conn[i].addr, from)) g = i;
        if (g < 0) return;
        if (p->count >= 1) update_peer_name(g, p->e[0].name, now), update_peer_tint(g, p->e[0].tint);
        int r = rtt_ms(p, now);
        if (r >= 0) pings[g] = r;
        name_t[g] = p->t_ns, name_t_at[g] = now;
        return;
    }
    if (!have_peer || !same_addr(from, &peer) || p->session != peer_session) return;
    int r = rtt_ms(p, now);
    if (r >= 0) pings[0] = r;
    name_t[0] = p->t_ns, name_t_at[0] = now;
    if (p->enemy_hp && host_enemy_hp != p->enemy_hp - 1) {
        host_enemy_hp = p->enemy_hp - 1;
        LOG("[coop] the host's enemy life: +%d%% per extra player\n", host_enemy_hp);
    }
    if (p->revive >> 8 & COOP_HOST_OPT2_KNOWN) {  // (111)
        unsigned o2 = (unsigned)(p->revive >> 8);
        int st = (o2 & COOP_HOST_OPT2_STORY_OFF) ? 0 : 1, pv = (o2 & COOP_HOST_OPT2_PVP_OFF) ? 0 : 1;
        int ar = (int)((o2 & COOP_HOST_OPT2_ARENA_MASK) >> COOP_HOST_OPT2_ARENA_SHIFT);
        if (host_story != st) {
            host_story = st;
            LOG("[coop] the host's shared cutscenes: %s\n", st ? "on" : "off");
        }
        if (host_pvp != pv) {
            host_pvp = pv;
            LOG("[coop] the host's player damage: %s\n", pv ? "on" : "off");
        }
        int lw = (o2 & COOP_HOST_OPT2_LIVEWORLD) ? 1 : 0;
        host_lwhits = (o2 & COOP_HOST_OPT2_LWHITS_OFF) ? 0 : 1;
        if (host_liveworld != lw) {
            host_liveworld = lw;
            LOG("[coop] the host's live world in menus: %s\n", lw ? "on" : "off");
        }
        if (host_arena != ar) {
            host_arena = ar;
            LOG("[coop] the host's Coliseum Lynel level: %d\n", ar);
        }
    }
    if ((p->revive & 0xff) && host_revive != (p->revive & 0xff) - 1) {
        host_revive = (p->revive & 0xff) - 1;
        LOG("[coop] the host's choice when a player dies: %d (0 off, 1 revive window all die, 2 shared fate, 3 revive window solo)\n", host_revive);
    }
    if (p->respawn && host_respawn != p->respawn - 1) {
        host_respawn = p->respawn - 1;
        LOG("[coop] the host's respawn after Game Over: %d (0 partner, 1 death location, 2 last save)\n", host_respawn);
    }
    if (p->share_opts & COOP_SHARE_OPT_KNOWN) {
        int sp = (p->share_opts & COOP_SHARE_OPT_PROG) ? 1 : 0;
        int si = (p->share_opts & COOP_SHARE_OPT_INV) ? 1 : 0;
        int sr = (p->share_opts & COOP_SHARE_OPT_RUPEES) ? 1 : 0;
        int vr = (int)((p->share_opts & COOP_SHARE_OPT_VRANGE_MASK) >> COOP_SHARE_OPT_VRANGE_SHIFT);
        int rm = (p->share_opts & COOP_SHARE_OPT_REST_HOST) ? COOP_REST_HOST_ONLY : COOP_REST_VOTE;
        int hs = (p->share_opts & COOP_SHARE_OPT_HOSTSAVE) ? 1 : 0;
        if (host_hostsave != hs) {
            host_hostsave = hs;
            LOG("[coop] the host's host saves for everyone: %s\n", hs ?"on" : "off");
        }
        if (host_share_prog != sp) {
            host_share_prog = sp;
            LOG("[coop] the host's shared progression: %s\n", sp ? "on" : "off");
        }
        if (host_share_inv != si) {
            host_share_inv = si;
            LOG("[coop] the host's shared inventory: %s\n", si ? "on" : "off");
        }
        if (host_share_rupees != sr) {
            host_share_rupees = sr;
            LOG("[coop] the host's shared rupees: %s\n", sr ? "on" : "off");
        }
        if (host_voice_range != vr) {
            host_voice_range = vr;
            LOG("[coop] the host's voice range: %d (0=15m, 1=30m, 2=60m, 3=Everywhere)\n", vr);
        }
        if (host_rest_mode != rm) {
            host_rest_mode = rm;
            LOG("[coop] the host's rest mode: %d (0=Vote, 1=Host only)\n", rm);
        }
    }
    for (int i = 0; i < p->count; i++) {
        const CoopNameEntry *e = &p->e[i];
        if (e->pid >= COOP_MAX_PLAYERS || e->pid == my_id) continue;
        update_peer_name(e->pid, e->name, now);
        update_peer_tint(e->pid, e->tint);
        if (e->pid) pings[e->pid] = e->ping_ms == 0xffff ? -1 : e->ping_ms;
    }
}
// (net thread) Twice a second: a guest sends its name to the host; the host sends each guest the list.
static void send_names(uint64_t now) {
    static uint64_t next_ns;
    if (now < next_ns) return;
    next_ns = now + 500000000ull;
    CoopNamePacket q[COOP_MAX_PLAYERS];
    struct sockaddr_in to[COOP_MAX_PLAYERS];
    int n = 0;
    pthread_mutex_lock(&lock);
    CoopNamePacket b = {0};
    b.magic = COOP_NAME_MAGIC, b.version = COOP_VERSION, b.session = local_session, b.t_ns = now;
    if (host_mode) {
        b.enemy_hp = (uint16_t)(local_enemy_hp + 1);
        b.revive = (uint16_t)((local_revive + 1) |
                              ((COOP_HOST_OPT2_KNOWN | (local_story ? 0 : COOP_HOST_OPT2_STORY_OFF) |
                                (local_pvp ? 0 : COOP_HOST_OPT2_PVP_OFF) | (local_liveworld ? COOP_HOST_OPT2_LIVEWORLD : 0) | (local_lwhits ? 0 : COOP_HOST_OPT2_LWHITS_OFF) |
                                ((unsigned)(local_arena & 7) << COOP_HOST_OPT2_ARENA_SHIFT)) << 8));
        b.respawn = (uint8_t)(local_respawn + 1);
        b.share_opts = (uint8_t)(COOP_SHARE_OPT_KNOWN | (local_share_prog ? COOP_SHARE_OPT_PROG : 0) |
                                 (local_share_inv ? COOP_SHARE_OPT_INV : 0) |
                                 (local_share_rupees ? COOP_SHARE_OPT_RUPEES : 0) |
                                 (((uint8_t)(local_voice_range & 3)) << COOP_SHARE_OPT_VRANGE_SHIFT) |
                                 (local_rest_mode ? COOP_SHARE_OPT_REST_HOST : 0) |
                                 (local_hostsave ? COOP_SHARE_OPT_HOSTSAVE : 0));
        b.e[b.count].pid = 0, b.e[b.count].ping_ms = 0, b.e[b.count].tint = tint_byte(local_tint, local_look, local_ready);
        memcpy(b.e[b.count].name, local_name, COOP_NAME_LEN), b.count++;
        for (int g = 1; g < COOP_MAX_PLAYERS; g++)
            if (conn_recent(g, now)) {
                CoopNameEntry *e = &b.e[b.count++];
                e->pid = (uint8_t)g, e->ping_ms = pings[g] < 0 ? 0xffff : (uint16_t)(pings[g] > 0xfffe ? 0xfffe : pings[g]);
                memcpy(e->name, names[g], COOP_NAME_LEN);
                e->tint = tint_byte(tints[g], looks[g], readies[g]);
            }
        for (int g = 1; g < COOP_MAX_PLAYERS; g++)
            if (relay_target(g, -1)) {
                q[n] = b, q[n].echo = conn[g].session;
                q[n].echo_t_ns = name_t[g];
                q[n].echo_hold_us = name_t[g] ? (uint32_t)((now - name_t_at[g]) / 1000ull) : 0;
                to[n++] = conn[g].addr;
            }
    } else if (have_peer && peer_session) {
        b.e[0].pid = (uint8_t)(my_id >= 0 && my_id < COOP_MAX_PLAYERS ? my_id : 0xff);
        b.e[0].ping_ms = 0xffff, b.e[0].tint = tint_byte(local_tint, local_look, local_ready);
        memcpy(b.e[0].name, local_name, COOP_NAME_LEN);
        b.count = 1;
        q[0] = b, q[0].echo = peer_session;
        q[0].echo_t_ns = name_t[0];
        q[0].echo_hold_us = name_t[0] ? (uint32_t)((now - name_t_at[0]) / 1000ull) : 0;
        to[0] = peer, n = 1;
    }
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) coop_sendto(sock, &q[i], (int)sizeof q[i], &to[i]);
}

void coop_net_set_name(const char *name) {
    char c[COOP_NAME_LEN];
    coop_name_clean(name, c);
    pthread_mutex_lock(&lock);
    memcpy(local_name, c, sizeof c);
    pthread_mutex_unlock(&lock);
}

void coop_net_set_tint(int tint) {
    pthread_mutex_lock(&lock);
    local_tint = (uint8_t)(tint > 0 && tint < COOP_TINT_COUNT ? tint : 0);
    pthread_mutex_unlock(&lock);
}
void coop_net_set_enemy_hp(int per) {
    pthread_mutex_lock(&lock);
    local_enemy_hp = per < 0 ? 0 : per > COOP_ENEMY_HP_MAX ? COOP_ENEMY_HP_MAX : per;
    pthread_mutex_unlock(&lock);
}
int coop_net_enemy_hp(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_enemy_hp : local_enemy_hp;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_revive(int mode) {
    pthread_mutex_lock(&lock);
    local_revive = mode >= 0 && mode < COOP_REVIVE_MODES ? mode : COOP_REVIVE_OFF;
    pthread_mutex_unlock(&lock);
}
int coop_net_revive(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_revive : local_revive;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_shared_story(bool on) {
    pthread_mutex_lock(&lock);
    local_story = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_shared_story(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_story : local_story;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_liveworld(bool on) {
    pthread_mutex_lock(&lock);
    local_liveworld = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_liveworld(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_liveworld : local_liveworld;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_hostsave(bool on) {
    pthread_mutex_lock(&lock);
    local_hostsave = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_hostsave(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_hostsave : local_hostsave;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_lwhits(bool on) {
    pthread_mutex_lock(&lock);
    local_lwhits = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_lwhits(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_lwhits : local_lwhits;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_player_damage(bool on) {
    pthread_mutex_lock(&lock);
    local_pvp = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_player_damage(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_pvp : local_pvp;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_arena(int level) {
    pthread_mutex_lock(&lock);
    local_arena = level >= 0 && level <= COOP_ARENA_LEVELS ? level : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_arena(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_arena : local_arena;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_respawn(int mode) {
    pthread_mutex_lock(&lock);
    local_respawn = mode >= 0 && mode < COOP_RESPAWN_MODES ? mode : COOP_RESPAWN_PARTNER;
    pthread_mutex_unlock(&lock);
}
int coop_net_respawn(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_respawn : local_respawn;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_share_prog(bool on) {
    pthread_mutex_lock(&lock);
    local_share_prog = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_share_prog(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_share_prog : local_share_prog;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_share_inv(bool on) {
    pthread_mutex_lock(&lock);
    local_share_inv = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_share_inv(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_share_inv : local_share_inv;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_share_rupees(bool on) {
    pthread_mutex_lock(&lock);
    local_share_rupees = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_share_rupees(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_share_rupees : local_share_rupees;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_share_buffs(bool on) {
    pthread_mutex_lock(&lock);
    local_share_buffs = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
void coop_net_set_host_share_buffs(int on) {
    pthread_mutex_lock(&lock);
    int v = on < 0 ? -1 : (on ? 1 : 0);
    if (host_share_buffs != v) {
        host_share_buffs = v;
        if (v >= 0) LOG("[coop] the host's shared food effects: %s\n", v ? "on" : "off");
    }
    pthread_mutex_unlock(&lock);
}
int coop_net_share_buffs(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_share_buffs : local_share_buffs;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_share_upgrades(bool on) {
    pthread_mutex_lock(&lock);
    local_share_upgrades = on ? 1 : 0;
    pthread_mutex_unlock(&lock);
}
void coop_net_set_host_share_upgrades(int on) {
    pthread_mutex_lock(&lock);
    int v = on < 0 ? -1 : (on ? 1 : 0);
    if (host_share_upgrades != v) {
        host_share_upgrades = v;
        if (v >= 0) LOG("[coop] the host's shared heart & stamina upgrades: %s\n", v ? "on" : "off");
    }
    pthread_mutex_unlock(&lock);
}
int coop_net_share_upgrades(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_share_upgrades : local_share_upgrades;
    pthread_mutex_unlock(&lock);
    return v;
}
// (108) Player pid's session as we know it (same link rules as a dish transfer). Our own id for ourselves, 0 when that
// player has no world link with us.
uint64_t coop_net_player_session(int pid) {
    pthread_mutex_lock(&lock);
    uint64_t s = 0;
    if (pid == my_id && local_session) s = local_session;
    else if (dish_link(pid)) s = dish_session_of(pid);
    pthread_mutex_unlock(&lock);
    return s;
}
void coop_net_set_voice_range(int range) {
    pthread_mutex_lock(&lock);
    local_voice_range = range >= 0 && range <= 3 ? range : 1;
    pthread_mutex_unlock(&lock);
}
int coop_net_voice_range(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_voice_range : local_voice_range;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_rest_mode(int mode) {
    pthread_mutex_lock(&lock);
    local_rest_mode = mode == COOP_REST_HOST_ONLY ? COOP_REST_HOST_ONLY : COOP_REST_VOTE;
    pthread_mutex_unlock(&lock);
}
int coop_net_rest_mode(void) {
    pthread_mutex_lock(&lock);
    int v = running && !host_mode ? host_rest_mode : local_rest_mode;
    pthread_mutex_unlock(&lock);
    return v;
}
void coop_net_set_look(int look) {
    pthread_mutex_lock(&lock);
    local_look = look > 0 && look <= 15 ? (uint8_t)look : 0;
    pthread_mutex_unlock(&lock);
}
int coop_net_player_look(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return 0;
    pthread_mutex_lock(&lock);
    int l = pid == my_id || (host_mode && !pid) ? local_look : looks[pid];
    pthread_mutex_unlock(&lock);
    return l;
}
int coop_net_player_tint(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return 0;
    pthread_mutex_lock(&lock);
    int t = pid == my_id || (host_mode && !pid) ? local_tint : tints[pid];
    pthread_mutex_unlock(&lock);
    return t;
}
bool coop_net_player_name(int pid, char *out, size_t cap) {
    if (!cap) return false;
    out[0] = 0;
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return false;
    pthread_mutex_lock(&lock);
    snprintf(out, cap, "%s", pid == my_id || (host_mode && !pid) ? local_name : names[pid]);
    pthread_mutex_unlock(&lock);
    return out[0] != 0;
}

int coop_net_lobby(CoopLobbyEntry *out, int max) {
    int n = 0;
    uint64_t now = plat_now_ns();
    pthread_mutex_lock(&lock);
    if (n < max) {
        CoopLobbyEntry *e = &out[n++];
        memset(e, 0, sizeof *e);
        e->pid = running ? (my_id >= 0 ? my_id : -1) : 0;
        memcpy(e->name, local_name, COOP_NAME_LEN);
        e->ping_ms = host_mode ? 0 : -1, e->age_s = 0, e->me = true, e->host = running && host_mode, e->ready = local_ready;
        e->in_world = (local.flags & COOP_FLAG_IN_WORLD) != 0, memcpy(e->pos, local.pos, sizeof e->pos);
    }
    for (int g = 0; running && g < COOP_MAX_PLAYERS && n < max; g++) {
        if (g == my_id) continue;
        bool known = host_mode ? (g > 0 && conn_recent(g, now))
                               : (g == 0 ? have_peer : ((players_mask >> g) & 1) || (views[g].at_ns && age_of(views[g].at_ns) <= 30.0));
        if (!known) continue;
        CoopLobbyEntry *e = &out[n++];
        memset(e, 0, sizeof *e);
        e->pid = g;
        memcpy(e->name, names[g], COOP_NAME_LEN);
        e->ping_ms = pings[g];
        e->age_s = views[g].at_ns ? age_of(views[g].at_ns) : -1;
        e->host = g == 0, e->partner = g == partner_pid, e->ready = readies[g];
        if (views[g].at_ns) e->in_world = (views[g].st.flags & COOP_FLAG_IN_WORLD) != 0, memcpy(e->pos, views[g].st.pos, sizeof e->pos);
    }
    pthread_mutex_unlock(&lock);
    return n;
}


// ------------------------------------------------------------------ (130, ROOM) rooms: runtime/coop_room.c
#define ROOM_CHUNK 1024u
#define ROOM_ASK_MAX 24
enum { ROOM_INFO = 1, ROOM_ASK, ROOM_DATA };
typedef struct {
    uint32_t magic;
    uint8_t version, kind;
    uint16_t len;  // of data
    uint64_t session, echo;
    uint32_t crc, off;
    uint8_t data[ROOM_CHUNK];
} CoopRoomPacket;
#define ROOM_HEAD ((int)offsetof(CoopRoomPacket, data))
_Static_assert(offsetof(CoopRoomPacket, data) == 32 && sizeof(CoopRoomPacket) <= COOP_MTU_PAYLOAD, "co-op room packet fits one datagram");
_Static_assert(sizeof(CoopRoomInfo) == 40, "co-op room info layout");
static struct RoomLink {
    uint64_t session;            // the other game's, for all below
    CoopRoomInfo out, in;
    bool have_out, have_in;
    uint64_t in_ns, sent_ns;
    uint8_t *file;               // offered by us (out.crc, .n, .raw)
    uint8_t *rx, *got;           // being fetched
    uint64_t *asked;
    uint32_t rx_crc, rx_n, rx_have, rx_first;
    uint64_t rx_ask_ns;
    bool rx_slow;
} rooms[COOP_MAX_PLAYERS];
static void room_rx_free(struct RoomLink *l) {
    free(l->rx), free(l->got), free(l->asked);
    l->rx = l->got = NULL, l->asked = NULL, l->rx_n = l->rx_have = l->rx_first = 0;
}
static void room_link_reset(struct RoomLink *l) {
    room_rx_free(l);
    free(l->file);
    memset(l, 0, sizeof *l);
}
static uint32_t room_parts(uint32_t n) { return (n + ROOM_CHUNK - 1) / ROOM_CHUNK; }
static bool room_to(int pid, struct sockaddr_in *to, uint64_t *echo) {
    if (host_mode) {
        if (pid < 1 || pid >= COOP_MAX_PLAYERS || !conn[pid].used || !conn[pid].session) return false;
        *to = conn[pid].addr, *echo = conn[pid].session;
        return true;
    }
    if (pid != 0 || !have_peer || !peer_session) return false;
    *to = peer, *echo = peer_session;
    return true;
}
static void room_head(CoopRoomPacket *p, int kind, uint64_t echo, uint32_t crc, uint32_t off, int len) {
    p->magic = COOP_ROOM_MAGIC, p->version = COOP_VERSION, p->kind = (uint8_t)kind, p->len = (uint16_t)len;
    p->session = local_session, p->echo = echo, p->crc = crc, p->off = off;
}
static bool room_text_ok(const char s[9]) {
    if (!s[0]) return !memcmp(s, "\0\0\0\0\0\0\0\0", 9);
    for (int i = 0; i < 8; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return !s[8];
}
static bool room_info_ok(const CoopRoomInfo *i) {
    return i->answer < COOP_ROOM_A_COUNT && !(i->flags & ~15u) && !i->pad[0] && !i->pad[1] && room_text_ok(i->world) &&
           room_text_ok(i->key) && i->n <= COOP_ROOM_FILE_MAX;
}
static void take_room(const unsigned char *wire, int n, const struct sockaddr_in *from) {
    CoopRoomPacket p;
    if (n < ROOM_HEAD || n > (int)sizeof p) return;
    memset(&p, 0, sizeof p);
    memcpy(&p, wire, (size_t)n);
    if (p.len != n - ROOM_HEAD || !p.session) return;
    static CoopRoomPacket reply[ROOM_ASK_MAX];
    int nreply = 0;
    uint64_t now = plat_now_ns();
    pthread_mutex_lock(&lock);
    int pid = -1;
    if (p.echo != local_session) pid = -1;
    else if (host_mode) {
        for (int g = 1; g < COOP_MAX_PLAYERS && pid < 0; g++)
            if (conn[g].used && conn[g].session == p.session && same_addr(&conn[g].addr, from)) pid = g;
    } else if (have_peer && same_addr(from, &peer) && p.session == peer_session) pid = 0;
    if (pid < 0) { pthread_mutex_unlock(&lock); return; }
    struct RoomLink *l = &rooms[pid];
    if (l->session != p.session) {
        room_link_reset(l);
        l->session = p.session;
    }
    if (p.kind == ROOM_INFO && p.len == sizeof(CoopRoomInfo)) {
        CoopRoomInfo i;
        memcpy(&i, p.data, sizeof i);
        if (room_info_ok(&i)) l->in = i, l->have_in = true, l->in_ns = now;
    } else if (p.kind == ROOM_ASK && l->file && p.crc == l->out.crc && p.len % 4 == 0) {
        for (int k = 0; k < p.len / 4 && nreply < ROOM_ASK_MAX; k++) {
            uint32_t part;
            memcpy(&part, p.data + 4 * k, 4);
            if (part >= room_parts(l->out.n)) continue;
            uint32_t off = part * ROOM_CHUNK, len = l->out.n - off < ROOM_CHUNK ? l->out.n - off : ROOM_CHUNK;
            room_head(&reply[nreply], ROOM_DATA, p.session, p.crc, off, (int)len);
            memcpy(reply[nreply++].data, l->file + off, len);
        }
    } else if (p.kind == ROOM_DATA && l->rx && p.crc == l->rx_crc && p.off % ROOM_CHUNK == 0 && p.off < l->rx_n) {
        uint32_t part = p.off / ROOM_CHUNK, len = l->rx_n - p.off < ROOM_CHUNK ? l->rx_n - p.off : ROOM_CHUNK;
        if (p.len == len && !l->got[part]) memcpy(l->rx + p.off, p.data, len), l->got[part] = 1, l->rx_have++;
    }
    pthread_mutex_unlock(&lock);
    for (int k = 0; k < nreply; k++) coop_sendto(sock, &reply[k], ROOM_HEAD + reply[k].len, from);
}
static void room_step(uint64_t now) {
    static CoopRoomPacket q[2 * COOP_MAX_PLAYERS];
    struct sockaddr_in to[2 * COOP_MAX_PLAYERS];
    int n = 0;
    pthread_mutex_lock(&lock);
    for (int pid = 0; pid < COOP_MAX_PLAYERS; pid++) {
        struct RoomLink *l = &rooms[pid];
        uint64_t echo;
        struct sockaddr_in a;
        if ((!l->have_out && !l->rx) || !room_to(pid, &a, &echo)) continue;
        if (l->have_out && now - l->sent_ns >= 250000000ull) {
            l->sent_ns = now;
            room_head(&q[n], ROOM_INFO, echo, 0, 0, sizeof l->out);
            memcpy(q[n].data, &l->out, sizeof l->out);
            to[n++] = a;
        }
        if (!l->rx || l->rx_have >= room_parts(l->rx_n) || now - l->rx_ask_ns < (l->rx_slow ? 25000000ull : 15000000ull)) continue;
        l->rx_ask_ns = now;
        uint32_t want[ROOM_ASK_MAX], parts = room_parts(l->rx_n);
        int nw = 0, most = l->rx_slow ? 4 : 16;
        uint64_t again = 250000000ull;
        if (pings[pid] > 0) again += (uint64_t)pings[pid] * 2000000ull;
        while (l->rx_first < parts && l->got[l->rx_first]) l->rx_first++;
        for (uint32_t k = l->rx_first; k < parts && nw < most && k < l->rx_first + 2048; k++)
            if (!l->got[k] && now - l->asked[k] > again) want[nw++] = k, l->asked[k] = now;
        if (!nw) continue;
        room_head(&q[n], ROOM_ASK, echo, l->rx_crc, 0, 4 * nw);
        memcpy(q[n].data, want, 4 * (size_t)nw);
        to[n++] = a;
    }
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) coop_sendto(sock, &q[i], ROOM_HEAD + q[i].len, &to[i]);
}
void coop_net_room_set(int pid, const CoopRoomInfo *info, uint8_t *data, bool offer) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) { free(data); return; }
    pthread_mutex_lock(&lock);
    struct RoomLink *l = &rooms[pid];
    CoopRoomInfo was = l->out;
    l->out = *info;
    if (offer) {
        free(l->file);
        l->file = data;
        if (!data) l->out.crc = l->out.n = l->out.raw = 0;
    } else l->out.crc = was.crc, l->out.n = was.n, l->out.raw = was.raw;
    if (!l->have_out || memcmp(&was, &l->out, sizeof was)) l->sent_ns = 0;
    l->have_out = true;
    pthread_mutex_unlock(&lock);
}
bool coop_net_room_get(int pid, CoopRoomInfo *out, double *age_s) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return false;
    pthread_mutex_lock(&lock);
    bool ok = rooms[pid].have_in;
    if (ok) *out = rooms[pid].in, *age_s = age_of(rooms[pid].in_ns);
    pthread_mutex_unlock(&lock);
    return ok;
}
bool coop_net_room_fetch(int pid, const CoopRoomInfo *info, bool slow) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS || !info->n || info->n > COOP_ROOM_FILE_MAX) return false;
    uint32_t parts = room_parts(info->n);
    uint8_t *rx = malloc(info->n), *got = calloc(parts, 1);
    uint64_t *asked = calloc(parts, sizeof *asked);
    if (!rx || !got || !asked) { free(rx), free(got), free(asked); return false; }
    pthread_mutex_lock(&lock);
    struct RoomLink *l = &rooms[pid];
    room_rx_free(l);
    l->rx = rx, l->got = got, l->asked = asked, l->rx_crc = info->crc, l->rx_n = info->n, l->rx_slow = slow, l->rx_ask_ns = 0;
    pthread_mutex_unlock(&lock);
    return true;
}
int coop_net_room_fetched(int pid, uint8_t **data) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return -1;
    int pc = -1;
    pthread_mutex_lock(&lock);
    struct RoomLink *l = &rooms[pid];
    if (l->rx) {
        uint32_t parts = room_parts(l->rx_n);
        pc = (int)((uint64_t)l->rx_have * 100 / parts);
        if (l->rx_have >= parts) pc = 100, *data = l->rx, l->rx = NULL, room_rx_free(l);
        else if (pc > 99) pc = 99;
    }
    pthread_mutex_unlock(&lock);
    return pc;
}
void coop_net_room_fetch_end(int pid) {
    if (pid < 0 || pid >= COOP_MAX_PLAYERS) return;
    pthread_mutex_lock(&lock);
    room_rx_free(&rooms[pid]);
    pthread_mutex_unlock(&lock);
}
void coop_net_room_bye(void) {
    if (!running || !host_mode) return;
    for (int t = 0; t < 3; t++) {
        for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
            CoopRoomPacket p;
            struct sockaddr_in to;
            uint64_t echo;
            pthread_mutex_lock(&lock);
            bool ok = rooms[g].have_out && room_to(g, &to, &echo);
            if (ok) {
                rooms[g].out.flags |= COOP_ROOM_BYE;
                room_head(&p, ROOM_INFO, echo, 0, 0, sizeof rooms[g].out);
                memcpy(p.data, &rooms[g].out, sizeof rooms[g].out);
            }
            pthread_mutex_unlock(&lock);
            if (ok) coop_sendto(sock, &p, ROOM_HEAD + p.len, &to);
        }
        plat_sleep_until_ns(plat_now_ns() + 30000000ull);
    }
}
bool coop_net_host_silent(double *age_s) {
    pthread_mutex_lock(&lock);
    bool ok = running && !host_mode && (views[0].at_ns || name_t_at[0]);
    if (ok) *age_s = age_of(views[0].at_ns > name_t_at[0] ? views[0].at_ns : name_t_at[0]);
    pthread_mutex_unlock(&lock);
    return ok;
}
void coop_net_set_ready(bool on) {
    pthread_mutex_lock(&lock);
    local_ready = on;
    pthread_mutex_unlock(&lock);
}


static struct {
    uint32_t ip, msg_id;
    uint16_t port, total_len, p0_len, p1_len;
    uint8_t mask;
    uint64_t at_ns;
    unsigned char buf[MAX_DATAGRAM];
} frag_rx[COOP_FRAG_SLOTS];

static void handle_datagram(const unsigned char *wire, int n, struct sockaddr_in from);
static bool handle_frag_chunk(const unsigned char *wire, int n, struct sockaddr_in from) {
    if (n < (int)sizeof(CoopFragHdr)) return false;
    CoopFragHdr h;
    memcpy(&h, wire, sizeof h);
    if (h.magic != COOP_FRAG_MAGIC || h.version != COOP_VERSION) return false;
    if (h.pad || h.part_cnt != 2 || h.part_idx >= 2 ||
        !h.total_len || h.total_len > MAX_DATAGRAM || h.chunk_len != (uint16_t)(n - (int)sizeof h))
        return true;
    int half = ((int)h.total_len + 1) / 2;
    int expect = h.part_idx == 0 ? half : (int)h.total_len - half;
    if ((int)h.chunk_len != expect) return true;
    mtu_note_rx(&from, n, true);
    uint64_t now = plat_now_ns();
    int k = -1, free_i = -1, oldest = 0;
    for (int i = 0; i < COOP_FRAG_SLOTS; i++) {
        if (frag_rx[i].mask && frag_rx[i].ip == from.sin_addr.s_addr && frag_rx[i].port == from.sin_port &&
            frag_rx[i].msg_id == h.msg_id && frag_rx[i].total_len == h.total_len) { k = i; break; }
        if (!frag_rx[i].mask && free_i < 0) free_i = i;
        if (frag_rx[i].at_ns < frag_rx[oldest].at_ns) oldest = i;
    }
    if (k < 0) {
        k = free_i >= 0 ? free_i : oldest;
        memset(&frag_rx[k], 0, sizeof frag_rx[k]);
        frag_rx[k].ip = from.sin_addr.s_addr, frag_rx[k].port = from.sin_port;
        frag_rx[k].msg_id = h.msg_id, frag_rx[k].total_len = h.total_len;
    }
    frag_rx[k].at_ns = now;
    int off = h.part_idx == 0 ? 0 : half;
    memcpy(frag_rx[k].buf + off, wire + sizeof h, (size_t)h.chunk_len);
    frag_rx[k].mask |= (uint8_t)(1u << h.part_idx);
    if (frag_rx[k].mask == 3u) {
        unsigned char full[MAX_DATAGRAM];
        int total = (int)frag_rx[k].total_len;
        memcpy(full, frag_rx[k].buf, (size_t)total);
        frag_rx[k].mask = 0;
        frag_rx[k].at_ns = 0;
        uint32_t inner = 0;
        if (total >= 4) memcpy(&inner, full, 4);
        if (inner != COOP_FRAG_MAGIC) handle_datagram(full, total, from);
    }
    return true;
}

static void handle_datagram(const unsigned char *wire, int n, struct sockaddr_in from) {
    if (handle_frag_chunk(wire, n, from)) return;
    if (n > COOP_MTU_PAYLOAD) mtu_note_rx(&from, n, false);
    // A co-op packet of another protocol version (the other PC runs an older or newer build): say so in the log,
    // every 10 s at most - otherwise nothing at all happens and the players cannot tell why.
    uint32_t magic;
    if (n >= 8 && (memcpy(&magic, wire, 4), magic == COOP_MAGIC || magic == COOP_ENEMY_MAGIC || magic == COOP_EVENT_MAGIC || magic == COOP_OBJ_MAGIC || magic == COOP_ASTREE_MAGIC || magic == COOP_POSE_MAGIC || magic == COOP_NAME_MAGIC || magic == COOP_FAUNA_MAGIC || magic == COOP_VOICE_MAGIC || magic == COOP_FX_MAGIC || magic == COOP_FRAG_MAGIC || magic == COOP_EPOSE_MAGIC || magic == COOP_ROOM_MAGIC) && wire[4] != COOP_VERSION) {
        static uint64_t said_ns;
        uint64_t now = plat_now_ns();
        if (!said_ns || now - said_ns > 10000000000ull) {
            said_ns = now;
            char ip[INET_ADDRSTRLEN];
            ip_masked(&from.sin_addr, ip);
            LOG("[coop] %s:%u runs co-op protocol %u, this build has %u: both PCs need the same co-op build "
                "(send the new SavageWind-Coop.zip and run Co-op Setup.bat again)\n",
                ip, (unsigned)ntohs(from.sin_port), (unsigned)wire[4], (unsigned)COOP_VERSION);
        }
        return;
    }
    if (n >= 8 && magic == COOP_ROOM_MAGIC) {  // (130, ROOM; variable size)
        take_room(wire, n, &from);
        return;
    }
    if (n == (int)sizeof(CoopFxPacket)) {  // (130, BOSSFX) dedicated boss attack effects datagram
        CoopFxPacket fp;
        memcpy(&fp, wire, sizeof fp);
        if (!coop_fx_packet_ok(&fp)) return;
        struct sockaddr_in relay_to[COOP_MAX_PLAYERS];
        uint64_t relay_echo[COOP_MAX_PLAYERS];
        int relay_n = 0;
        CoopSocket s = COOP_BAD_SOCKET;
        uint64_t ls = 0;
        int pid = -1;
        pthread_mutex_lock(&lock);
        pid = sender_of(&from, fp.session, fp.echo, fp.origin);
        if (pid >= 0 && pid < COOP_MAX_PLAYERS) {
            if (fx_rx_w - fx_rx_r >= 32) fx_rx_r++;
            uint32_t k = fx_rx_w++ & 31;
            fx_rx[k].origin = pid, fx_rx[k].len = fp.len;
            memcpy(fx_rx[k].data, fp.data, fp.len);
            if (host_mode) {
                s = sock;
                ls = local_session;
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!relay_target(g, pid)) continue;
                    relay_to[relay_n] = conn[g].addr;
                    relay_echo[relay_n] = conn[g].session;
                    relay_n++;
                }
            }
        }
        pthread_mutex_unlock(&lock);
        if (relay_n > 0 && s != COOP_BAD_SOCKET) {
            for (int i = 0; i < relay_n; i++) {
                CoopFxPacket q = fp;
                q.origin = (uint8_t)pid;
                q.session = ls;
                q.echo = relay_echo[i];
                coop_sendto(s, &q, (int)sizeof q, &relay_to[i]);
            }
        }
        return;
    }
    if (n == (int)sizeof(CoopVoicePacket)) {  // (protocol 105) proximity voice frame
        CoopVoicePacket vp;
        memcpy(&vp, wire, sizeof vp);
        if (!coop_voice_packet_ok(&vp)) return;
        struct sockaddr_in relay_to[COOP_MAX_PLAYERS];
        uint64_t relay_echo[COOP_MAX_PLAYERS];
        int relay_n = 0;
        CoopSocket s = COOP_BAD_SOCKET;
        uint64_t ls = 0;
        int pid = -1;
        pthread_mutex_lock(&lock);
        pid = sender_of(&from, vp.session, vp.echo, vp.origin);
        if (pid >= 0 && pid < COOP_MAX_PLAYERS) {
            if (voice_rx_w - voice_rx_r >= VOICE_RX_RING) voice_rx_r++;  // drop oldest if consumer fell behind
            uint32_t slot = voice_rx_w++ & (VOICE_RX_RING - 1);
            voice_rx[slot].origin = pid;
            voice_rx[slot].seq = vp.seq;
            voice_rx[slot].flags = vp.flags;
            voice_rx[slot].len = vp.len;
            if (vp.len) memcpy(voice_rx[slot].data, vp.data, vp.len);
            if (host_mode) {
                s = sock;
                ls = local_session;
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!relay_target(g, pid)) continue;
                    relay_to[relay_n] = conn[g].addr;
                    relay_echo[relay_n] = conn[g].session;
                    relay_n++;
                }
            }
        }
        pthread_mutex_unlock(&lock);
        if (relay_n > 0 && s != COOP_BAD_SOCKET) {
            for (int i = 0; i < relay_n; i++) {
                CoopVoicePacket q = vp;
                q.origin = (uint8_t)pid;
                q.session = ls;
                q.echo = relay_echo[i];
                coop_sendto(s, &q, (int)sizeof q, &relay_to[i]);
            }
        }
        return;
    }
    if (n == (int)sizeof(CoopChallenge)) {
        CoopChallenge c;
        memcpy(&c, wire, sizeof c);
        if (!host_mode && have_peer && same_addr(&from, &peer) && c.magic == COOP_CHALLENGE_MAGIC &&
            c.version == COOP_VERSION && !c.pad[0] && !c.pad[1] && !c.pad[2] && c.session == local_session)
            guest_challenge = c.cookie;
        return;
    }
    if (n == (int)sizeof(CoopEnemyPacket)) {  // shared enemies: only from the current peer and session
        CoopEnemyPacket ep;
        memcpy(&ep, wire, sizeof ep);
        if (ep.magic != COOP_ENEMY_MAGIC || ep.version != COOP_VERSION || ep.count > COOP_ENEMY_MAX) return;
        pthread_mutex_lock(&lock);
        int L = world_link_from(&from, ep.session, ep.echo);  // (58: the host: from every guest sharing the world)
        if (L >= 0 && link_on(L) && ep.generation == enemy_generation) {
            take_remote_enemies(L, &ep);
            take_remote_names(&ep);
        }
        // (the hour: a guest's comes from the host, also as an extra player; the host keeps its partner's, as before)
        if (L >= 0 && L == (host_mode ? partner_pid : 0) && isfinite(ep.hour) && ep.hour >= 0 && ep.hour <= 24)
            remote_hour = ep.hour, remote_hour_ns = plat_now_ns();
        pthread_mutex_unlock(&lock);
        return;
    }
    if (n == (int)sizeof(CoopObjPacket)) {  // shared objects: (59) from every world link, its current session
        CoopObjPacket op;
        memcpy(&op, wire, sizeof op);
        if (op.magic != COOP_OBJ_MAGIC || op.version != COOP_VERSION || op.count > COOP_OBJ_MAX) return;
        pthread_mutex_lock(&lock);
        int L = world_link_from(&from, op.session, op.echo);
        if (L >= 0 && link_on(L)) take_remote_objects(L, &op);
        pthread_mutex_unlock(&lock);
        return;
    }
    if (n == (int)sizeof(CoopAsTreePacket)) {  // (protocol 29) tree mode: only from the current peer and session
        CoopAsTreePacket ap;
        memcpy(&ap, wire, sizeof ap);
        if (ap.magic != COOP_ASTREE_MAGIC || ap.version != COOP_VERSION || !coop_astree_ok(&ap.t)) return;
        pthread_mutex_lock(&lock);
        int pid = sender_of(&from, ap.session, ap.echo, ap.origin);  // (56: a host relays other guests' trees)
        PlayerView *v = pid >= 0 ? &views[pid] : NULL;
        uint64_t now = plat_now_ns();
        int relay_n = 0;
        CoopAsTreePacket relay_q[COOP_MAX_PLAYERS];
        struct sockaddr_in relay_to[COOP_MAX_PLAYERS];
        if (v && (!v->astree_ns || (int32_t)(ap.seq - v->astree_seq) > 0 || now - v->astree_ns > 1000000000ull)) {
            v->astree = ap.t;
            v->astree_seq = ap.seq, v->astree_ns = now;
            if (host_mode) {  // (56) on to the other guests (sent after releasing lock)
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!relay_target(g, pid) || !relay_due(1, g, pid, now)) continue;
                    relay_q[relay_n] = ap;
                    relay_q[relay_n].origin = (uint8_t)pid;
                    relay_q[relay_n].session = local_session;
                    relay_q[relay_n].echo = conn[g].session;
                    relay_to[relay_n] = conn[g].addr;
                    relay_n++;
                }
            }
        }
        pthread_mutex_unlock(&lock);
        for (int i = 0; i < relay_n; i++) coop_sendto(sock, &relay_q[i], (int)sizeof relay_q[i], &relay_to[i]);
        return;
    }
    if (n == (int)sizeof(CoopEnemyPosePacket)) {  // (protocol 124, ENEMYRAG) dying enemies' poses: from a world link
        CoopEnemyPosePacket ep;
        memcpy(&ep, wire, sizeof ep);
        if (ep.magic != COOP_EPOSE_MAGIC || ep.version != COOP_VERSION || ep.count > COOP_EPOSE_MAX || ep.pad8 || ep.pad8b ||
            ep.pad)
            return;
        for (int i = 0; i < ep.count; i++)
            if (!coop_enemy_pose_ok(&ep.p[i])) return;
        pthread_mutex_lock(&lock);
        int L = world_link_from(&from, ep.session, ep.echo);
        uint64_t now = plat_now_ns();
        if (L >= 0 && L < COOP_MAX_PLAYERS && link_on(L) &&
            (!epose_rx_ns[L] || (int32_t)(ep.seq - epose_seq_in[L]) > 0 || now - epose_rx_ns[L] > 1000000000ull)) {
            epose_seq_in[L] = ep.seq, epose_rx_ns[L] = now;
            for (int i = 0; i < ep.count; i++) take_remote_epose(&ep.p[i], now);
        }
        pthread_mutex_unlock(&lock);
        return;
    }
    if (n == (int)sizeof(CoopPosePacket)) {  // (protocol 48) ragdoll pose: only from the current peer and session
        CoopPosePacket rp;
        memcpy(&rp, wire, sizeof rp);
        if (rp.magic != COOP_POSE_MAGIC || rp.version != COOP_VERSION || !coop_pose_ok(&rp.pose)) return;
        pthread_mutex_lock(&lock);
        int pid = sender_of(&from, rp.session, rp.echo, rp.origin);
        PlayerView *v = pid >= 0 ? &views[pid] : NULL;
        uint64_t now = plat_now_ns();
        int relay_n = 0;
        CoopPosePacket relay_q[COOP_MAX_PLAYERS];
        struct sockaddr_in relay_to[COOP_MAX_PLAYERS];
        if (v && (!v->pose_ns || (int32_t)(rp.seq - v->pose_seq) > 0 || now - v->pose_ns > 1000000000ull)) {
            v->pose = rp.pose;
            v->pose_seq = rp.seq, v->pose_ns = now;
            if (host_mode) {
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!relay_target(g, pid) || !relay_due(2, g, pid, now)) continue;
                    relay_q[relay_n] = rp;
                    relay_q[relay_n].origin = (uint8_t)pid;
                    relay_q[relay_n].session = local_session;
                    relay_q[relay_n].echo = conn[g].session;
                    relay_to[relay_n] = conn[g].addr;
                    relay_n++;
                }
            }
        }
        pthread_mutex_unlock(&lock);
        for (int i = 0; i < relay_n; i++) coop_sendto(sock, &relay_q[i], (int)sizeof relay_q[i], &relay_to[i]);
        return;
    }
    if (n == (int)sizeof(CoopFaunaPacket)) {  // (protocol 80) the host's small animals: guest only, its host's session
        CoopFaunaPacket fp;
        memcpy(&fp, wire, sizeof fp);
        if (fp.magic != COOP_FAUNA_MAGIC || fp.version != COOP_VERSION || !coop_fauna_ok(&fp.f)) return;
        pthread_mutex_lock(&lock);
        uint64_t now = plat_now_ns();
        if (!host_mode && guest_partner && have_peer && same_addr(&from, &peer) && peer_session &&
            fp.session == peer_session && fp.echo == local_session &&
            (!remote_fauna_ns || remote_fauna_session != peer_session || (int32_t)(fp.seq - remote_fauna_seq) > 0 ||
             now - remote_fauna_ns > 1000000000ull)) {
            remote_fauna = fp.f;
            remote_fauna_seq = fp.seq, remote_fauna_ns = now, remote_fauna_session = peer_session;
        }
        pthread_mutex_unlock(&lock);
        return;
    }
    if (n == (int)sizeof(CoopEventPacket)) {  // reliable events: only from the current peer and session
        CoopEventPacket vp;
        memcpy(&vp, wire, sizeof vp);
        if (vp.magic != COOP_EVENT_MAGIC || vp.version != COOP_VERSION || vp.count > EVENTS_PER_PACKET) return;
        pthread_mutex_lock(&lock);
        int L = world_link_from(&from, vp.session, vp.echo);  // (58: per link)
        if (L >= 0 && link_on(L)) take_events(L, &vp);
        pthread_mutex_unlock(&lock);
        return;
    }
    if (n == (int)sizeof(CoopNamePacket)) {  // (protocol 62) names and ping
        CoopNamePacket np;
        memcpy(&np, wire, sizeof np);
        if (coop_name_packet_ok(&np)) {
            pthread_mutex_lock(&lock);
            take_names(&np, &from);
            pthread_mutex_unlock(&lock);
        }
        return;
    }
    CoopPacket p;
    if (n == (int)sizeof p) memcpy(&p, wire, sizeof p);
    if (n == (int)sizeof p && packet_valid(&p) &&
        (!host_mode || !(p.weather || p.moon_day || p.bloodmoon))) {
        pthread_mutex_lock(&lock);
        uint64_t now = plat_now_ns();
        int pid = -1;
        if (host_mode) {
            if (!session_retired(p.session) && host_confirm(&from, &p, now))
                pid = host_admit(&from, &p, now);
        } else if (have_peer && same_addr(&from, &peer) && p.echo == local_session) {
            // Guest: only the host. A new host session (the host restarted) starts everything again.
            uint64_t old_session = peer_session;
            if (!session_retired(p.session) && adopt_session(p.session) && old_session != peer_session) {
                for (int i = 0; i < COOP_MAX_PLAYERS; i++) view_reset(i);
                world_reset();
                my_id = -1, players_mask = 0;
                LOG("[coop] peer %s:%d new session\n", ip_masked(&from.sin_addr, (char[INET_ADDRSTRLEN]){0}), ntohs(from.sin_port));
            }
            if (p.session == peer_session) {
                if (p.origin == 0) {
                    guest_challenge = 0;
                    guest_take_host_info(&p);
                }
                pid = p.origin != my_id ? p.origin : -1;
            }
        }
        PlayerView *v = pid >= 0 && pid < COOP_MAX_PLAYERS ? &views[pid] : NULL;
        if (v && p.session == (host_mode ? conn[pid].session : peer_session) && p.echo == local_session &&
            (v->at_ns == 0 || (int32_t)(p.seq - v->seq) > 0 || (!host_mode && now - v->at_ns > 1000000000ull))) {
            CoopState *st = &v->st;
            v->seq = p.seq;
            memcpy(st->pos, p.pos, sizeof st->pos);
            st->yaw = p.yaw, st->speed = p.speed, st->anim = p.anim, st->flags = p.flags;
            st->anim_seq = p.anim_seq;
            st->anim_upper = p.anim_upper;
            st->anim_upper_seq = p.anim_upper_seq;
            st->face = p.face;
            st->aim_pitch = p.aim_pitch, st->aim_yaw = p.aim_yaw, st->aim_flags = p.aim_flags;
            st->area = p.area;
            memcpy(st->weapon, p.weapon, sizeof st->weapon);
            memcpy(st->gear, p.gear, sizeof st->gear);
            memcpy(st->held, p.held, sizeof st->held);
            memcpy(st->magbeam_tip, p.magbeam_tip, sizeof st->magbeam_tip);
            st->stasisfx = p.stasisfx;
            st->weather = p.weather, st->moon_day = p.moon_day;
            st->bloodmoon = p.bloodmoon;
            memcpy(st->armor, p.armor, sizeof st->armor);
            memcpy(v->bombs, p.bombs, sizeof v->bombs);
            memcpy(v->shots, p.shots, sizeof v->shots);
            v->horse = p.horse;
            v->at_ns = now;
            received++;
            if (host_mode) {  // (56) on to the other guests, as from us, with the sender's id
                for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                    if (!relay_target(g, pid) || !relay_due(0, g, pid, now)) continue;
                    CoopPacket q = p;
                    q.origin = (uint8_t)pid, q.your_id = (uint8_t)g, q.role = 0, q.players = players_now(now);
                    q.session = local_session, q.echo = conn[g].session, q.challenge = 0;
                    q.weather = q.moon_day = 0;
                    q.bloodmoon = 0;
                    coop_sendto(sock, &q, (int)sizeof q, &conn[g].addr);
                }
            }
        }
        pthread_mutex_unlock(&lock);
    }
}

static void send_local(uint32_t *seq) {
    pthread_mutex_lock(&lock);
    CoopPacket p = {0};
    p.magic = COOP_MAGIC; p.version = COOP_VERSION; p.flags = local.flags; p.anim = local.anim; p.anim_seq = local.anim_seq;
    p.anim_upper = local.anim_upper; p.anim_upper_seq = local.anim_upper_seq; p.face = local.face; p.seq = ++*seq;
    p.aim_pitch = local.aim_pitch; p.aim_yaw = local.aim_yaw; p.aim_flags = local.aim_flags;
    memcpy(p.pos, local.pos, sizeof p.pos);
    p.yaw = local.yaw; p.speed = local.speed; p.area = local.area;
    memcpy(p.magbeam_tip, local.magbeam_tip, sizeof p.magbeam_tip);
    if (!magbeam_ok(&p)) {
        p.flags &= ~COOP_FLAG_MAGBEAM;
        memset(p.magbeam_tip, 0, sizeof p.magbeam_tip);
    }
    p.stasisfx = local.stasisfx;
    if (host_mode) p.weather = local.weather, p.moon_day = local.moon_day, p.bloodmoon = local.bloodmoon;
    if (!stasisfx_ok(&p)) p.stasisfx = (CoopStasisFx){0};
    memcpy(p.weapon, local.weapon, sizeof p.weapon);
    p.weapon[sizeof p.weapon - 1] = 0;
    memcpy(p.gear, local.gear, sizeof p.gear);
    memcpy(p.armor, local.armor, sizeof p.armor);
    for (int i = 0; i < COOP_GEAR_COUNT; i++) {  // (a bad piece is dropped, not the whole state)
        p.gear[i].name[sizeof p.gear[i].name - 1] = 0;
        if (!gear_ok(&p.gear[i])) memset(&p.gear[i], 0, sizeof p.gear[i]);
    }
    for (int i = 0; i < COOP_ARMOR_SLOTS; i++) {
        p.armor[i][31] = 0;
        if (!weapon_name_ok(p.armor[i])) p.armor[i][0] = 0;
        // (104) the real dye byte: only after a shorter name, 1-16
        if (strnlen(p.armor[i], COOP_ARMOR_STAIN + 1) >= COOP_ARMOR_STAIN || (uint8_t)p.armor[i][COOP_ARMOR_STAIN] > 16)
            p.armor[i][COOP_ARMOR_STAIN] = 0;
    }
    memcpy(p.held, local.held, sizeof p.held);
    for (int i = 0; i < COOP_HELD_ITEMS; i++) {
        p.held[i].name[sizeof p.held[i].name - 1] = 0;
        if (!held_ok(&p.held[i])) memset(&p.held[i], 0, sizeof p.held[i]);
    }
    memcpy(p.bombs, local_bombs, sizeof p.bombs);
    memcpy(p.shots, local_shots, sizeof p.shots);
    p.horse = local_horse;
    p.session = local_session; p.echo = peer_session;
    if (!host_mode) p.challenge = guest_challenge;
    // (56) who we are: a guest names its id (0 until the host told it); the host tells its partner its id and role
    p.origin = (uint8_t)(!host_mode && my_id > 0 ? my_id : 0);
    if (host_mode && partner_pid > 0) {
        p.your_id = (uint8_t)partner_pid, p.role = COOP_ROLE_PARTNER | (multiworld_on() ? COOP_ROLE_WORLD : 0), p.players = players_now(plat_now_ns());
    }
    if (!packet_valid(&p)) { // publish an unavailable state while the local game is transitioning
        memset(p.bombs, 0, sizeof p.bombs);
        memset(p.shots, 0, sizeof p.shots);
        memset(&p.horse, 0, sizeof p.horse);
        p.flags = 0; p.anim = 0; memset(p.pos, 0, sizeof p.pos); p.yaw = p.speed = 0; p.area = 0;
        memset(p.weapon, 0, sizeof p.weapon);
        memset(p.gear, 0, sizeof p.gear);
        memset(p.armor, 0, sizeof p.armor);
        memset(p.held, 0, sizeof p.held);
        memset(p.magbeam_tip, 0, sizeof p.magbeam_tip);
        p.stasisfx = (CoopStasisFx){0};
        p.weather = p.moon_day = 0;
    }
    uint64_t now_ns = plat_now_ns();
    bool send = have_peer && (!host_mode || conn_recent(partner_pid, now_ns));
    bool world = host_mode || guest_partner;  // (56) an extra guest sends no world data (the host ignores it)
    struct sockaddr_in to = peer;
    int self_link = host_mode ? partner_pid : 0;  // (58) the world link of `to` (host: the partner's)
    CoopEnemyPacket ep = {0};
    ep.magic = COOP_ENEMY_MAGIC; ep.version = COOP_VERSION; ep.seq = *seq;
    ep.generation = enemy_generation;
    ep.session = local_session; ep.echo = peer_session;
    ep.count = (uint8_t)(local_enemy_count < COOP_ENEMY_MAX ? local_enemy_count : COOP_ENEMY_MAX);
    ep.hour = local_hour;
    memcpy(ep.e, local_enemies, sizeof ep.e);
    memcpy(ep.names, local_names, sizeof ep.names);
    if (host_mode && partner_pid > 0) build_enemies_for(partner_pid, &ep, now_ns);  // (58: the others' damage added...)
    else for (int i = 0; i < ep.count; i++) ep.e[i].flags &= ~((COOP_ENEMY_OWNER_MASK & ~COOP_ENEMY_BUSY) | COOP_ENEMY_COPY);
    CoopEventPacket vp = {0};
    bool send_events = false;
    if (self_link >= 0) {
        WorldLink *w = &wl[self_link];
        vp.magic = COOP_EVENT_MAGIC; vp.version = COOP_VERSION; vp.ack = w->in_last;
        vp.session = local_session; vp.echo = peer_session;
        vp.count = (uint8_t)(w->out_count < EVENTS_PER_PACKET ? w->out_count : EVENTS_PER_PACKET);
        memcpy(vp.e, w->out, sizeof *vp.e * vp.count);
        send_events = peer_session && (vp.count || now_ns < w->ack_until_ns);
    }
    // (59) objects: a guest sends its own; the host sends each world guest its merged view (build_objects_for), in
    // up to two datagrams
    CoopObjPacket op[2] = {{0}};
    for (int k = 0; k < 2; k++) {
        op[k].magic = COOP_OBJ_MAGIC; op[k].version = COOP_VERSION; op[k].seq = *seq;
        op[k].session = local_session; op[k].echo = peer_session;
    }
    if (host_mode && partner_pid > 0) {
        CoopObject all[2 * COOP_OBJ_MAX];
        int n = build_objects_for(partner_pid, all, 2 * COOP_OBJ_MAX, now_ns);
        op[0].count = (uint8_t)(n < COOP_OBJ_MAX ? n : COOP_OBJ_MAX), op[1].count = (uint8_t)(n - op[0].count);
        memcpy(op[0].o, all, sizeof *all * op[0].count);
        memcpy(op[1].o, all + op[0].count, sizeof *all * op[1].count);
    } else {
        op[0].count = (uint8_t)local_object_count;
        memcpy(op[0].o, local_objects, sizeof *op[0].o * op[0].count);
    }
    CoopAsTreePacket ap = {0};
    ap.magic = COOP_ASTREE_MAGIC; ap.version = COOP_VERSION; ap.seq = *seq;
    ap.session = local_session; ap.echo = peer_session;
    ap.t = local_astree;
    bool send_astree = local_astree_set && peer_session && coop_astree_ok(&ap.t);
    CoopPosePacket rp = {0};
    rp.magic = COOP_POSE_MAGIC; rp.version = COOP_VERSION; rp.seq = *seq;
    rp.session = local_session; rp.echo = peer_session;
    rp.pose = local_pose;
    bool send_pose = local_pose_set && peer_session && coop_pose_ok(&rp.pose);
    CoopEnemyPosePacket eq = {0};  // (124, ENEMYRAG) dying enemies we run: world data, to the partner and world guests
    eq.magic = COOP_EPOSE_MAGIC; eq.version = COOP_VERSION; eq.seq = *seq;
    eq.session = local_session; eq.echo = peer_session;
    eq.count = (uint8_t)local_epose_n;
    memcpy(eq.p, local_eposes, sizeof *eq.p * eq.count);
    ap.origin = rp.origin = p.origin;
    bool tree_ok = local_astree_set && coop_astree_ok(&ap.t), pose_ok = local_pose_set && coop_pose_ok(&rp.pose);
    CoopFaunaPacket fp = {0};  // (80) the host's small animals: to the partner, once per new set
    int fpid = host_mode ? partner_pid : -1;
    bool send_fauna = fpid > 0 && local_fauna_pending[fpid] && peer_session && coop_fauna_ok(&local_fauna[fpid]);
    if (send_fauna) {
        fp.magic = COOP_FAUNA_MAGIC; fp.version = COOP_VERSION; fp.seq = ++local_fauna_seq[fpid];
        fp.session = local_session; fp.echo = peer_session;
        fp.f = local_fauna[fpid];
        local_fauna_pending[fpid] = false;
    }
    // (56) host: the other guests (not the partner) get our state, tree, pose and the hour (an empty enemy packet);
    // (58) with MULTIWORLD each also gets its own enemy packet and its events
    static struct { struct sockaddr_in to; uint64_t echo; uint8_t pid; bool world, events, fauna; CoopEnemyPacket e; CoopEventPacket v; CoopObjPacket o[2]; CoopFaunaPacket f; } extra[COOP_MAX_PLAYERS];
    int extras = 0;
    uint8_t players = 0;
    if (host_mode) {
        players = players_now(now_ns);
        for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
            if (g == partner_pid || !conn_recent(g, now_ns)) continue;
            typeof(extra[0]) *x = &extra[extras++];
            x->to = conn[g].addr, x->echo = conn[g].session, x->pid = (uint8_t)g, x->world = link_world(g);
            memset(&x->e, 0, sizeof x->e);
            x->e.magic = COOP_ENEMY_MAGIC; x->e.version = COOP_VERSION; x->e.seq = *seq;
            x->e.session = local_session; x->e.echo = x->echo; x->e.hour = ep.hour;
            x->e.generation = ep.generation;
            x->events = x->fauna = false;
            if (!x->world) continue;
            if (local_fauna_pending[g] && coop_fauna_ok(&local_fauna[g])) {  // (80) its own small-animal set
                memset(&x->f, 0, sizeof x->f);
                x->f.magic = COOP_FAUNA_MAGIC; x->f.version = COOP_VERSION; x->f.seq = ++local_fauna_seq[g];
                x->f.session = local_session; x->f.echo = x->echo;
                x->f.f = local_fauna[g];
                local_fauna_pending[g] = false, x->fauna = true;
            }
            memcpy(x->e.names, local_names, sizeof x->e.names);
            build_enemies_for(g, &x->e, now_ns);
            WorldLink *w = &wl[g];
            memset(&x->v, 0, sizeof x->v);
            x->v.magic = COOP_EVENT_MAGIC; x->v.version = COOP_VERSION; x->v.ack = w->in_last;
            x->v.session = local_session; x->v.echo = x->echo;
            x->v.count = (uint8_t)(w->out_count < EVENTS_PER_PACKET ? w->out_count : EVENTS_PER_PACKET);
            memcpy(x->v.e, w->out, sizeof *x->v.e * x->v.count);
            x->events = x->v.count || now_ns < w->ack_until_ns;
            CoopObject all[2 * COOP_OBJ_MAX];  // (59) its objects: ours and the other guests', merged
            int n = build_objects_for(g, all, 2 * COOP_OBJ_MAX, now_ns);
            for (int k = 0; k < 2; k++) {
                x->o[k] = op[k];
                x->o[k].echo = x->echo;
                x->o[k].count = (uint8_t)(k == 0 ? (n < COOP_OBJ_MAX ? n : COOP_OBJ_MAX) : n - x->o[0].count);
                memset(x->o[k].o, 0, sizeof x->o[k].o);
                memcpy(x->o[k].o, all + (k ? x->o[0].count : 0), sizeof *all * x->o[k].count);
            }
        }
    }
    pthread_mutex_unlock(&lock);
    bool state_sent = false;
    for (int i = 0; i < extras; i++) {
        CoopPacket q = p;
        q.echo = extra[i].echo, q.your_id = extra[i].pid, q.role = extra[i].world ? COOP_ROLE_WORLD : 0, q.players = players;
        if (coop_sendto(sock, &q, (int)sizeof q, &extra[i].to) == (int)sizeof q) state_sent = true;
        if (send_light) goto extra_light;
        if (extra[i].e.count || ep.hour >= 0) coop_sendto(sock, &extra[i].e, (int)sizeof extra[i].e, &extra[i].to);
        if (extra[i].events) coop_sendto(sock, &extra[i].v, (int)sizeof extra[i].v, &extra[i].to);
        if (extra[i].fauna) coop_sendto(sock, &extra[i].f, (int)sizeof extra[i].f, &extra[i].to);
        for (int k = 0; k < 2 && extra[i].world; k++)
            if (extra[i].o[k].count) coop_sendto(sock, &extra[i].o[k], (int)sizeof extra[i].o[k], &extra[i].to);
    extra_light:
        if (tree_ok) {
            CoopAsTreePacket qa = ap;
            qa.echo = extra[i].echo;
            coop_sendto(sock, &qa, (int)sizeof qa, &extra[i].to);
        }
        if (pose_ok) {
            CoopPosePacket qr = rp;
            qr.echo = extra[i].echo;
            coop_sendto(sock, &qr, (int)sizeof qr, &extra[i].to);
        }
        if (eq.count && extra[i].world && !send_light) {
            CoopEnemyPosePacket qe = eq;
            qe.echo = extra[i].echo;
            coop_sendto(sock, &qe, (int)sizeof qe, &extra[i].to);
        }
    }
    if (send && coop_sendto(sock, &p, (int)sizeof p, &to) == (int)sizeof p) {
        state_sent = true;
        pthread_mutex_lock(&lock);
        sent++;
        pthread_mutex_unlock(&lock);
    }
    if (host_mode && state_sent) {
        if (p.weather && p.weather != sent_weather)
            LOG("[coop] weather: host sent type %u\n", p.weather - 1);
        if (p.moon_day && p.moon_day != sent_moon_day)
            LOG("[coop] blood moon: host sent bloody day %s\n", p.moon_day == COOP_MOON_DAY_ON ? "on" : "off");
        sent_weather = p.weather, sent_moon_day = p.moon_day;
    }
    if (send && world && (ep.count || ep.hour >= 0) && !send_light) coop_sendto(sock, &ep, (int)sizeof ep, &to);
    if (send && world && send_events && !send_light) coop_sendto(sock, &vp, (int)sizeof vp, &to);
    for (int k = 0; k < 2; k++)
        if (send && world && op[k].count && !send_light) coop_sendto(sock, &op[k], (int)sizeof op[k], &to);
    if (send && send_astree) coop_sendto(sock, &ap, (int)sizeof ap, &to);
    if (send && send_pose) coop_sendto(sock, &rp, (int)sizeof rp, &to);
    if (send && world && eq.count && peer_session && !send_light) coop_sendto(sock, &eq, (int)sizeof eq, &to);
    if (send && world && send_fauna && !send_light) coop_sendto(sock, &fp, (int)sizeof fp, &to);
}

// The environment's config (the launchers and test scripts): SAVAGEWIND_COOP_PORT / _PEER / _CODE / _NAME.
bool coop_net_env_config(CoopNetConfig *c) {
    const char *port_s = sw_text(PORT), *peer_s = sw_text(PEER);
    memset(c, 0, sizeof *c);
    if ((!port_s || !*port_s) && (!peer_s || !*peer_s)) return false;
    bool join = peer_s && *peer_s;
    c->mode = join ? COOP_MODE_JOIN : COOP_MODE_HOST;
    c->port = port_s && *port_s ? atoi(port_s) : (join ? 0 : 47000);
    if (join) snprintf(c->peer, sizeof c->peer, "%s", peer_s);
    // (coop-steam) SAVAGEWIND_COOP_STEAM=1, or a "steam:<id>" peer: over Steam (=0 forces it off: coop_net_start)
    c->steam = coop_steam_env() == 1 || (join && !strncmp(peer_s, "steam:", 6));
    const char *code = sw_text(CODE), *name = sw_text(NAME);
    if (code) snprintf(c->code, sizeof c->code, "%s", code);
    if (name) snprintf(c->name, sizeof c->name, "%s", name);
    return true;
}

static bool env_driven;
static CoopNetConfig last_cfg;  // (2026-12-01, LOOKAPPLY) the running session as started: bound port, room code
static char room_code[sizeof ((CoopNetConfig *)0)->code];
static int local_join_port;
static bool split_room;
const char *coop_net_room_code(void) {
    static _Thread_local char buf[sizeof room_code];
    buf[0] = 0;
    pthread_mutex_lock(&lock);
    if (running) {
        bool ok = host_mode;
        if (!ok) {
            const char *v = sw_text(GUESTCODE);
            ok = !(v && !strcmp(v, "0"));
        }
        if (ok) snprintf(buf, sizeof buf, "%s", room_code);
    }
    pthread_mutex_unlock(&lock);
    return buf;
}
int coop_net_local_join_port(void) {
    pthread_mutex_lock(&lock);
    int p = running && host_mode ? local_join_port : 0;
    pthread_mutex_unlock(&lock);
    return p;
}
bool coop_net_split_room(void) {
    pthread_mutex_lock(&lock);
    bool s = running && split_room;
    pthread_mutex_unlock(&lock);
    return s;
}
// (SPLITJOIN, GitHub #170 by DrHammer79) Two PCs, two players each: a PC that joined a room adds players that join it too.
// Not over Steam: both games would be the same Steam account.
bool coop_net_split_peer(char *peer_out, size_t peer_cap, char *code_out, size_t code_cap) {
    if (peer_cap) peer_out[0] = 0;
    if (code_cap) code_out[0] = 0;
    const char *v = sw_text(SPLITJOIN);
    bool join_ok = !(v && !strcmp(v, "0")), ok = false;
    char ip[INET_ADDRSTRLEN];
    pthread_mutex_lock(&lock);  // (the window thread asks; a stop on the game thread clears these under it)
    if (running && host_mode && local_join_port) {
        snprintf(peer_out, peer_cap, "127.0.0.1:%d", local_join_port);
        ok = true;
    } else if (running && !host_mode && join_ok && !steam_on && have_peer && inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip)) {
        snprintf(peer_out, peer_cap, "%s:%u", ip, (unsigned)ntohs(peer.sin_port));
        ok = true;
    }
    if (ok) snprintf(code_out, code_cap, "%s", room_code);
    pthread_mutex_unlock(&lock);
    return ok;
}
void coop_net_split_name(int player, char out[COOP_NAME_LEN]) {
    char name[COOP_NAME_LEN];
    pthread_mutex_lock(&lock);
    memcpy(name, local_name, sizeof name);
    bool guest = running && !host_mode;
    pthread_mutex_unlock(&lock);
    int n = (int)strlen(name);
    if (!guest || !n) {
        snprintf(out, COOP_NAME_LEN, "Player %d", player);
        return;
    }
    if (n > COOP_NAME_LEN - 4) n = COOP_NAME_LEN - 4;  // (room for the number; never through a UTF-8 character)
    while (n && ((unsigned char)name[n] & 0xc0) == 0x80) n--;
    snprintf(out, COOP_NAME_LEN, "%.*s %d", n, name, player);
}

static bool random_bytes(void *out, size_t n) {
#include <stdarg.h>
#ifdef _WIN32
    unsigned char *p = out;
    while (n) {
        unsigned int value;
        if (rand_s(&value)) return false;
        size_t take = n < sizeof value ? n : sizeof value;
        memcpy(p, &value, take);
        p += take;
        n -= take;
    }
    return true;
#else
    FILE *rng = fopen("/dev/urandom", "rb");
    if (!rng) return false;
    bool ok = fread(out, 1, n, rng) == n;
    fclose(rng);
    return ok;
#endif
}
static char start_error[160];
static pthread_mutex_t start_error_lock = PTHREAD_MUTEX_INITIALIZER;
static void set_start_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&start_error_lock);
    vsnprintf(start_error, sizeof start_error, fmt, ap);
    pthread_mutex_unlock(&start_error_lock);
    va_end(ap);
}
bool coop_net_env_driven(void) {
    pthread_mutex_lock(&lock);
    bool e = running && env_driven;
    pthread_mutex_unlock(&lock);
    return e;
}
const char *coop_net_error(void) {
    static _Thread_local char buf[sizeof start_error];
    pthread_mutex_lock(&start_error_lock);
    snprintf(buf, sizeof buf, "%s", start_error);
    pthread_mutex_unlock(&start_error_lock);
    return buf;
}
bool coop_menu_on(void) {
    static _Atomic int on = -1;
    if (on < 0) on = sw_on(MENU);
    return on;
}

void coop_net_init(void) {
    CoopNetConfig c;
    if (!coop_net_env_config(&c)) return;
    if (coop_net_start(&c)) env_driven = true;
}

static bool parse_port_str(const char *s, bool allow_zero, int *out) {
    if (!s || !*s) return false;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (!end || *end != 0) return false;
    if (v < (allow_zero ? 0 : 1) || v > 65535) return false;
    *out = (int)v;
    return true;
}

typedef struct {
    char host[128];
    struct in_addr addr;
    bool done, ok, abandoned;
    pthread_mutex_t mu;
    pthread_cond_t cv;
} ResolveReq;

static void *resolve_v4_worker(void *arg) {
    ResolveReq *r = (ResolveReq *)arg;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    bool ok = !getaddrinfo(r->host, NULL, &hints, &res) && res;
    struct in_addr a = {0};
    if (ok) a = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    if (res) freeaddrinfo(res);
    pthread_mutex_lock(&r->mu);
    r->addr = a;
    r->ok = ok;
    r->done = true;
    bool free_here = r->abandoned;
    pthread_cond_signal(&r->cv);
    pthread_mutex_unlock(&r->mu);
    if (free_here) {
        pthread_cond_destroy(&r->cv);
        pthread_mutex_destroy(&r->mu);
        free(r);
    }
    return NULL;
}

// An IPv4 address, or a host name that resolves to one (a guest's peer).
// Hostname lookup runs on a helper thread bounded to 2 s so a dead DNS server cannot freeze the UI/game thread.
static bool resolve_v4(const char *host, struct in_addr *out) {
    if (inet_pton(AF_INET, host, out) == 1) return true;
    ResolveReq *r = (ResolveReq *)calloc(1, sizeof *r);
    if (!r) return false;
    snprintf(r->host, sizeof r->host, "%s", host);
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->cv, NULL);
    pthread_t tid;
    if (pthread_create(&tid, NULL, resolve_v4_worker, r)) {
        pthread_cond_destroy(&r->cv);
        pthread_mutex_destroy(&r->mu);
        free(r);
        return false;
    }
    pthread_detach(tid);
    uint64_t deadline = plat_now_ns() + 2000000000ull;
    bool ok = false;
    pthread_mutex_lock(&r->mu);
    while (!r->done && plat_now_ns() < deadline) {
        pthread_mutex_unlock(&r->mu);
#ifdef _WIN32
        Sleep(10);
#else
        usleep(10000);
#endif
        pthread_mutex_lock(&r->mu);
    }
    if (r->done) {
        ok = r->ok;
        if (ok) *out = r->addr;
        pthread_mutex_unlock(&r->mu);
        pthread_cond_destroy(&r->cv);
        pthread_mutex_destroy(&r->mu);
        free(r);
    } else {
        r->abandoned = true;  // worker frees r when getaddrinfo returns
        pthread_mutex_unlock(&r->mu);
    }
    return ok;
}

static bool net_start(const CoopNetConfig *cfg) {
    set_start_error("");
    if (running) { set_start_error("already started"); return false; }
    if (!cfg || (cfg->mode != COOP_MODE_HOST && cfg->mode != COOP_MODE_JOIN)) {
        set_start_error("solo: nothing to start");
        return false;
    }
    const char *peer_s = cfg->mode == COOP_MODE_JOIN ? cfg->peer : "";
    if (cfg->mode == COOP_MODE_JOIN && !*peer_s) { set_start_error("no host address"); return false; }
    // Unique boot identity, not an authentication secret. Use only a trusted LAN/VPN.
#include <stdarg.h>
#ifdef _WIN32
    local_session = plat_now_ns() ^ ((uint64_t)GetCurrentProcessId() << 32);
#else
    local_session = plat_now_ns() ^ ((uint64_t)getpid() << 32);
#endif
    if (!local_session) local_session = 1;
#include <stdarg.h>
#ifdef _WIN32
    static bool wsa_up;
    WSADATA wsa;
    if (!wsa_up && WSAStartup(MAKEWORD(2, 2), &wsa)) {
        LOG("[coop] Winsock initialization failed\n");
        set_start_error("network unavailable");
        return false;
    }
    wsa_up = true;
#endif
    int port = cfg->port;
    if (port < 0 || port > 65535) {
        set_start_error("invalid UDP port (%d)", port);
        return false;
    }
    have_peer = false;
    // (coop-steam) Steam: started once per process (the library from a Steam game the player has, coop_steam.h)
    bool use_steam = cfg->steam || !strncmp(peer_s, "steam:", 6);
    if (use_steam && coop_steam_env() == 0) {
        set_start_error("Steam connection is off (SAVAGEWIND_COOP_STEAM=0)");
        return false;
    }
    if (use_steam) {
        char why[120];
        if (!coop_steam_init(why, sizeof why)) {
            set_start_error("Steam unavailable: %s", why);
            return false;
        }
        coop_steam_session_begin();
    }
    uint64_t steam_host = 0;
    if (use_steam && *peer_s) {
        if (!coop_steam_parse_peer(peer_s, &steam_host)) {
            LOG("[coop] the Steam host is not a valid steam:<SteamID64>\n");
            set_start_error("not a Steam host (steam:<id>)");
            return false;
        }
        memset(&peer, 0, sizeof peer);
        peer.sin_family = AF_INET;
        peer.sin_addr.s_addr = htonl(coop_steam_addr_of(steam_host));
        peer.sin_port = htons(COOP_STEAM_FAKE_PORT);
        have_peer = true;
    } else if (*peer_s) {
        char host[128];
        snprintf(host, sizeof host, "%s", peer_s);
        char *colon = strrchr(host, ':');
        int pport = 47000;
        if (colon) {
            if (!parse_port_str(colon + 1, false, &pport)) {
                LOG("[coop] invalid peer port in SAVAGEWIND_COOP_PEER\n");
                set_start_error("invalid port (must be 1..65535)");
                return false;
            }
            *colon = 0;
        }
        memset(&peer, 0, sizeof peer);
        peer.sin_family = AF_INET;
        peer.sin_port = htons((uint16_t)pport);
        if (!resolve_v4(host, &peer.sin_addr)) {
            LOG("[coop] SAVAGEWIND_COOP_PEER is not an IPv4 address\n");
            set_start_error("\"%.100s\" is not an address", host);
            return false;
        }
        have_peer = true;
    }
    host_mode = !have_peer;
    enemy_generation = host_mode ? local.bloodmoon : 0;
    guest_challenge = 0;
    if (host_mode && !random_bytes(challenge_key, sizeof challenge_key)) {
        set_start_error("network challenge generation failed");
        return false;
    }
    my_id = -1, partner_pid = -1;
    if (host_mode) my_id = 0;     // (56) the host is player 0; its world partner is its first guest
    else partner_pid = 0;         // a guest's partner is the host (until the host says we are an extra guest)
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);
    const char *bind_ip = cfg->loopback ? "127.0.0.1" : sw_text(BIND);
    if (host_mode && bind_ip && *bind_ip && inet_pton(AF_INET, bind_ip, &a.sin_addr) != 1) {
        set_start_error("invalid IPv4 bind address");
        return false;
    }
    const char *open_room = sw_text(OPEN);
    const char *code = cfg->code + strspn(cfg->code, " \t");
    size_t code_len = strlen(code);
    while (code_len && strchr(" \t\r\n", code[code_len - 1])) code_len--;
    char new_code[sizeof room_code];
    snprintf(new_code, sizeof new_code, "%.*s", (int)code_len, code);
    if (host_mode && !new_code[0] && (ntohl(a.sin_addr.s_addr) >> 24) != 127 && (!open_room || strcmp(open_room, "1"))) {
        static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
        unsigned char bytes[8];
        if (!random_bytes(bytes, sizeof bytes)) {
            set_start_error("room code generation failed");
            return false;
        }
        for (size_t i = 0; i < sizeof bytes; i++) new_code[i] = alphabet[bytes[i] & 31];
        new_code[sizeof bytes] = 0;
    }
    pthread_mutex_lock(&lock);
    snprintf(room_code, sizeof room_code, "%s", new_code);
    pthread_mutex_unlock(&lock);
    code_key_init(new_code);
    sim_init();
    coop_net_set_name(cfg->name);
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == COOP_BAD_SOCKET) { LOG("[coop] no UDP socket\n"); set_start_error("no UDP socket"); return false; }
    bool bound = !bind(sock, (struct sockaddr *)&a, sizeof a);
    if (!bound && use_steam && port) {  // (Steam: the UDP side is only for LAN / split screen; any port does)
        LOG("[coop] UDP port %d is in use: Steam goes on, the UDP side takes any free port\n", port);
        a.sin_port = 0;
        bound = !bind(sock, (struct sockaddr *)&a, sizeof a);
    }
    if (!bound) {
        LOG("[coop] cannot listen on UDP port %d\n", port);
        set_start_error("UDP port %d is in use", port);
        coop_close(sock);
        sock = COOP_BAD_SOCKET;
        return false;
    }
    socklen_t addr_len = sizeof a;
    if (!getsockname(sock, (struct sockaddr *)&a, &addr_len)) port = ntohs(a.sin_port);
    int new_join_port = host_mode && (a.sin_addr.s_addr == htonl(INADDR_ANY) ||
                      a.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) ? port : 0;
    bool new_split = cfg->loopback;
    __atomic_store_n(&stop_req, false, __ATOMIC_RELEASE);
    sent_weather = sent_moon_day = 0;
    pthread_mutex_lock(&voice_tx_lock);
    steam_on = use_steam;
    pthread_mutex_unlock(&voice_tx_lock);
    if (pthread_create(&net_tid, NULL, net_thread, NULL)) {
        LOG("[coop] no network thread\n");
        set_start_error("no network thread");
        pthread_mutex_lock(&voice_tx_lock);
        coop_close(sock);
        sock = COOP_BAD_SOCKET;
        steam_on = false;
        pthread_mutex_unlock(&voice_tx_lock);
        return false;
    }
    pthread_mutex_lock(&lock);
    local_join_port = new_join_port;
    split_room = new_split;
    running = true;
    pthread_mutex_unlock(&lock);
    last_cfg = *cfg;
    last_cfg.port = port;  // (the one bound: a guest that comes back on it is "the same player, restarted")
    last_cfg.steam = use_steam;
    snprintf(last_cfg.code, sizeof last_cfg.code, "%s", room_code);  // (a host's made-up code stays the same)
    // (coop-upnp) a host others reach from the internet: the router is asked to forward the port (background).
    // Not with Steam: its relay network needs no open port.
    if (host_mode && !split_room && !use_steam && (ntohl(a.sin_addr.s_addr) >> 24) != 127) coop_upnp_start(port);
    if (host_mode && use_steam) coop_steam_set_hosting(true);  // (friends see it in their co-op menu)
    char peer_log[INET_ADDRSTRLEN + 8] = "(waiting for one)", peer_ip[INET_ADDRSTRLEN];
    if (have_peer && use_steam)
        snprintf(peer_log, sizeof peer_log, "steam peer #%u", (unsigned)(ntohl(peer.sin_addr.s_addr) & 0xFFu));
    else if (have_peer)
        snprintf(peer_log, sizeof peer_log, "%s:%u", ip_masked(&peer.sin_addr, peer_ip), (unsigned)ntohs(peer.sin_port));
    LOG("[coop] UDP port %d, peer %s, %s\n", port, peer_log, room_code[0] ? "join code set" : "no join code");
    if (use_steam) LOG("[coop] connection: Steam (relay network, app 480); the UDP port stays open for LAN\n");
    if (local_name[0] && coop_log_detail()) LOG("[coop] our name: \"%s\"\n", local_name);
    else if (local_name[0]) LOG("[coop] our name is set (%d letters)\n", (int)strlen(local_name));
    // (for bug reports) what kind of session this is; nothing about who or where
    LOG("[coop] session: protocol %d, %s, %s, world shared with %s\n", COOP_VERSION, host_mode ? "host" : "guest",
        split_room ? "split screen (one PC)" : "online", multiworld_on() ? "every player" : "the partner only");
    return true;
}

bool coop_net_start(const CoopNetConfig *cfg) {
    pthread_mutex_lock(&session_lock);
    bool was = running, ok = net_start(cfg);
    if (!ok && !was) coop_steam_session_end();  // (Steam started, then e.g. the port was taken: not left running)
    pthread_mutex_unlock(&session_lock);
    return ok;
}

// The thread ends, the socket closes, and every player is forgotten; a later coop_net_start begins a new session
// (the others see a restarted player). The game side keeps its avatars until the reboot that follows (co-op menu).
void coop_net_stop(void) {
    pthread_mutex_lock(&session_lock);
    pthread_mutex_lock(&lock);
    bool was_running = running;
    running = false, env_driven = false;
    pthread_mutex_unlock(&lock);
    if (!was_running) {
        pthread_mutex_unlock(&session_lock);
        return;
    }
    coop_upnp_stop();
    __atomic_store_n(&stop_req, true, __ATOMIC_RELEASE);
    pthread_join(net_tid, NULL);
    pthread_mutex_lock(&voice_tx_lock);
    if (steam_on) coop_steam_session_end();  // (sessions closed, the host's rich presence cleared)
    steam_on = false;
    CoopSocket old_sock = sock;
    sock = COOP_BAD_SOCKET;
    if (old_sock != COOP_BAD_SOCKET) coop_close(old_sock);
    pthread_mutex_unlock(&voice_tx_lock);
    pthread_mutex_lock(&lock);
    // (2026-12-02, REJOIN, GitHub #22 "after Leave co-op the guest cannot join again until the game is closed") The
    // sessions we knew used to be retired here, and a retired session is ignored for the rest of the process: the
    // host, still in the same session, could never be joined again from this game. Not needed: our next start gets a
    // new local_session, and the other side's delayed packets echo the old one, so they still fail. The players are
    // only forgotten. SAVAGEWIND_COOP_REJOIN=0: retired as before.
    const char *rejoin = sw_text(REJOIN);
    bool keep = !(rejoin && !strcmp(rejoin, "0"));
    if (!keep) retire(peer_session);
    for (int g = 0; g < COOP_MAX_PLAYERS; g++) {
        if (!keep) retire(conn[g].session);
        view_reset(g);
    }
    memset(conn, 0, sizeof conn);
    pthread_mutex_lock(&mtu_lock);
    memset(mtu_peers, 0, sizeof mtu_peers);
    pthread_mutex_unlock(&mtu_lock);
    memset(frag_rx, 0, sizeof frag_rx);
    world_reset();
    have_peer = false, host_mode = false, peer_session = 0;
    enemy_generation = 0;
    my_id = -1, partner_pid = -1, guest_partner = true, guest_world_all = false, players_mask = 0;
    sent = received = 0;
    remote_hour = -1, remote_hour_ns = 0;
    host_enemy_hp = -1;
    host_revive = -1;
    host_respawn = -1;
    host_share_prog = -1;
    host_share_inv = -1;
    host_share_rupees = -1;
    host_share_buffs = -1;
    host_share_upgrades = -1;
    host_voice_range = -1;
    host_rest_mode = -1;
    host_story = host_pvp = host_arena = host_liveworld = host_lwhits = -1;  // (111)
    host_hostsave = -1;  // (118)
    memset(relay_last_ns, 0, sizeof relay_last_ns);
    voice_rx_r = voice_rx_w = 0;
    fx_rx_r = fx_rx_w = 0;
    room_code[0] = 0;
    local_ready = false;
    for (int g = 0; g < COOP_MAX_PLAYERS; g++) room_link_reset(&rooms[g]);
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&session_lock);
    LOG("[coop] network stopped (left the co-op session)\n");
}

// (2026-12-01, LOOKAPPLY) Options > Co-op "Apply look" restarts the game in this process (rt_request_reboot): the
// network is stopped first (the others see this player leave) and started again by itself after the restart with the
// same mode, address, port, room code and name, so the others see the player come back (a guest on the same port is
// "the same player, restarted"; a host on the same port is "a new host session", which guests follow).
static CoopNetConfig resume_cfg;
static _Atomic bool resume_armed;
static bool resume_env;
static int resume_tries;
static uint64_t resume_next_ns;
// coop_net_stop retires the sessions it knew (the host's, or the guests'), and a retired session is ignored for the
// rest of the process. The players we come back to are those same sessions (the host or guests that did not restart):
// they are let in again (delayed packets of the old pair still fail, they echo our old session).
static uint64_t resume_keep[COOP_MAX_PLAYERS];
static void unretire(uint64_t session) {
    for (Retired **r = &retired; *r;)
        if ((*r)->session == session) { Retired *d = *r; *r = d->next; free(d); }
        else r = &(*r)->next;
}
bool coop_net_resume_arm(void) {
    if (!running) return false;
    resume_cfg = last_cfg;
    pthread_mutex_lock(&lock);
    snprintf(resume_cfg.name, sizeof resume_cfg.name, "%s", local_name);
    memset(resume_keep, 0, sizeof resume_keep);
    if (host_mode) for (int g = 1; g < COOP_MAX_PLAYERS; g++) resume_keep[g] = conn[g].used ? conn[g].session : 0;
    else resume_keep[0] = peer_session;
    pthread_mutex_unlock(&lock);
    resume_env = env_driven;
    resume_armed = true;
    resume_tries = 0;
    resume_next_ns = 0;
    LOG("[coop] look apply: co-op starts again after the restart (%s, port %d)\n",
        resume_cfg.mode == COOP_MODE_HOST ? "host" : "guest", resume_cfg.port);
    return true;
}
bool coop_net_resume_pending(void) { return resume_armed; }
void coop_net_resume_with(const CoopNetConfig *cfg) {
    resume_cfg = *cfg;
    memset(resume_keep, 0, sizeof resume_keep);
    resume_env = false, resume_tries = 0, resume_next_ns = 0;
    resume_armed = true;
}
void coop_net_resume_cancel(void) { resume_armed = false; }
void coop_net_resume_poll(void) {  // (game thread, every frame) start the armed session again once the net is off
    if (!resume_armed || running) return;
    uint64_t now = plat_now_ns();
    if (now < resume_next_ns) return;
    for (int g = 0; g < COOP_MAX_PLAYERS; g++)  // (the network thread is not running: the list is ours)
        if (resume_keep[g]) unretire(resume_keep[g]), resume_keep[g] = 0;
    if (coop_net_start(&resume_cfg)) {
        env_driven = resume_env;
        resume_armed = false;
        LOG("[coop] look apply: co-op started again as %s\n", resume_cfg.mode == COOP_MODE_HOST ? "host" : "guest");
        return;
    }
    if (++resume_tries >= 10) {  // (the port stays taken: give up, the co-op menu can start it)
        resume_armed = false;
        LOG("[coop] look apply: could not start co-op again: %s\n", coop_net_error());
        return;
    }
    if (resume_cfg.mode == COOP_MODE_JOIN && resume_tries >= 3) resume_cfg.port = 0;  // (a guest: any port then)
    resume_next_ns = now + 1000000000ull;
}

bool coop_net_send_voice(const uint8_t *opus, int len, uint32_t seq, uint8_t flags) {
    if (len < 0 || len > COOP_VOICE_MAX_BYTES || (flags & ~COOP_VOICE_F_END)) return false;
    if (!len && !(flags & COOP_VOICE_F_END)) return false;
    if (len && !opus) return false;
    struct sockaddr_in dst[COOP_MAX_PLAYERS];
    uint64_t echo[COOP_MAX_PLAYERS];
    int ndst = 0;
    CoopSocket s = COOP_BAD_SOCKET;
    uint64_t ls = 0;
    uint8_t origin = 0;
    pthread_mutex_lock(&voice_tx_lock);
    pthread_mutex_lock(&lock);
    if (running && sock != COOP_BAD_SOCKET && local_session) {
        s = sock;
        ls = local_session;
        if (host_mode) {
            uint64_t now = plat_now_ns();
            origin = 0;
            for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                if (!conn_recent(g, now) || !conn[g].session) continue;
                dst[ndst] = conn[g].addr;
                echo[ndst] = conn[g].session;
                ndst++;
            }
        } else if (have_peer && peer_session && my_id >= 0 && my_id < COOP_MAX_PLAYERS) {
            origin = (uint8_t)my_id;
            dst[0] = peer;
            echo[0] = peer_session;
            ndst = 1;
        }
    }
    pthread_mutex_unlock(&lock);
    if (!ndst || s == COOP_BAD_SOCKET) {
        pthread_mutex_unlock(&voice_tx_lock);
        return false;
    }
    CoopVoicePacket vp;
    memset(&vp, 0, sizeof vp);
    vp.magic = COOP_VOICE_MAGIC;
    vp.version = COOP_VERSION;
    vp.origin = origin;
    vp.flags = flags;
    vp.len = (uint8_t)len;
    vp.seq = seq;
    vp.session = ls;
    if (len) memcpy(vp.data, opus, (size_t)len);
    bool any = false;
    for (int i = 0; i < ndst; i++) {
        vp.echo = echo[i];
        if (coop_sendto(s, &vp, (int)sizeof vp, &dst[i]) == (int)sizeof vp) any = true;
    }
    pthread_mutex_unlock(&voice_tx_lock);
    return any;
}

bool coop_net_pop_voice(int *origin, uint32_t *seq, uint8_t *flags, uint8_t out[COOP_VOICE_MAX_BYTES], int *len) {
    pthread_mutex_lock(&lock);
    if (voice_rx_r == voice_rx_w) {
        pthread_mutex_unlock(&lock);
        return false;
    }
    uint32_t slot = voice_rx_r++ & (VOICE_RX_RING - 1);
    if (origin) *origin = voice_rx[slot].origin;
    if (seq) *seq = voice_rx[slot].seq;
    if (flags) *flags = voice_rx[slot].flags;
    if (len) *len = voice_rx[slot].len;
    if (out && voice_rx[slot].len) memcpy(out, voice_rx[slot].data, voice_rx[slot].len);
    pthread_mutex_unlock(&lock);
    return true;
}

bool coop_net_send_fx(const uint8_t *data, int len) {
    if (!data || len <= 0 || len > COOP_FX_MAX_BYTES) return false;
    struct sockaddr_in dst[COOP_MAX_PLAYERS];
    uint64_t echo[COOP_MAX_PLAYERS];
    int n = 0;
    CoopSocket s = COOP_BAD_SOCKET;
    uint64_t ls = 0;
    int origin = 0;
    uint32_t seq = 0;
    pthread_mutex_lock(&lock);
    if (running && sock != COOP_BAD_SOCKET) {
        s = sock;
        ls = local_session;
        seq = ++local_fx_seq;
        if (host_mode) {
            origin = 0;
            for (int g = 1; g < COOP_MAX_PLAYERS; g++) {
                if (!relay_target(g, -1)) continue;
                dst[n] = conn[g].addr;
                echo[n] = conn[g].session;
                n++;
            }
        } else if (have_peer && peer_session) {
            origin = my_id >= 0 && my_id < COOP_MAX_PLAYERS ? my_id : 0;
            dst[0] = peer;
            echo[0] = peer_session;
            n = 1;
        }
    }
    pthread_mutex_unlock(&lock);
    if (!n || s == COOP_BAD_SOCKET) return false;
    CoopFxPacket fp;
    memset(&fp, 0, sizeof fp);
    fp.magic = COOP_FX_MAGIC;
    fp.version = COOP_VERSION;
    fp.origin = (uint8_t)origin;
    fp.flags = 0;
    fp.len = (uint8_t)len;
    fp.seq = seq;
    fp.session = ls;
    memcpy(fp.data, data, (size_t)len);
    bool any = false;
    for (int i = 0; i < n; i++) {
        fp.echo = echo[i];
        if (coop_sendto(s, &fp, (int)sizeof fp, &dst[i]) == (int)sizeof fp) any = true;
    }
    return any;
}

bool coop_net_pop_fx(int *origin, uint8_t out[COOP_FX_MAX_BYTES], int *len) {
    pthread_mutex_lock(&lock);
    bool any = fx_rx_r != fx_rx_w;
    if (any) {
        uint32_t k = fx_rx_r++ & 31;
        if (origin) *origin = fx_rx[k].origin;
        if (len) *len = fx_rx[k].len;
        if (out) memcpy(out, fx_rx[k].data, (size_t)fx_rx[k].len);
    }
    pthread_mutex_unlock(&lock);
    return any;
}
