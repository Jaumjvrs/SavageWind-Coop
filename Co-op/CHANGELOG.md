# Savage Wind Co-op - changelog

## Unreleased

Changes on top of 0.4.1. **Co-op protocol 116** (everyone in a room needs the same version; it does not connect to
0.4.1): new events 46 (`GONE`) and 47 (`ENEMY_WEAPON`), and a new `NOTICED` bit in the enemy packet.

#### Fixed (enemies)
- Enemies now notice the guest: an enemy the host's game runs, whose copy in the guest's game spots the guest's Link,
  is handed to the guest's game and attacks (`SAVAGEWIND_COOP_NOTICE=0` turns it off).
- An enemy alerted by one player no longer ignores the other one: when the first player hides, it turns to the
  player who hits it, or who is nearer once it has stayed on alert for 10 s. An enemy only on alert is not turned
  toward a player, and a "?" handed over no longer becomes a fight by itself (`SAVAGEWIND_COOP_ALERTSWAP=0`).
- Calm enemies of one group (a camp's Bokoblins talking to each other) are run by one player's game, so their talk no
  longer breaks off into a "?" again and again while players hide near the camp; a group changes hands as a whole
  (nearer player, hits, fights), a lone enemy also when it notices the other player (`SAVAGEWIND_COOP_CAMPMATES=0`).
  An enemy the host's game has not set up (dead in its save, far away) is no longer pulled back to the host by its
  group, which made it change hands many times a second (enemies shaking).
- A camp lookout blowing its horn counts as fighting, so it no longer changes hands mid-alarm.
- Enemies that changed hands after standing calm for a while (a camp talking or dancing) no longer stay deaf to both
  players until hit: their AI gets back the alert it had started (`SAVAGEWIND_COOP_STALEWAKE=0`).
- An enemy running to a weapon stand is no longer turned toward the other player on the way, so it reaches the weapon
  (`SAVAGEWIND_COOP_FETCHAIM=0`).
- An enemy that picks up a weapon (a bow off a log, a sword off the ground) holds it in the partner's game too, so
  it keeps fighting with it when it turns to the other player. Only the weapon in hand and the shield
  (`SAVAGEWIND_COOP_WEAPONSYNC=0`).
- An enemy that picked up a weapon while the partner was far away keeps it when the partner's game takes it over, and
  the weapon it took is gone from the stand in the partner's world too, so no second enemy picks up the same one;
  that removal is not sent back as a pick-up, which took the weapon out of the enemy's hand in both games
  (`SAVAGEWIND_COOP_WEAPONTAKE=0`).
- A shared enemy no longer "gets up again" with full life after a hit read in the wrong frame: only an enemy the game
  showed at life 0 can get up again.
- Enemies no longer lose life or die out of nowhere when they stand or run close together (since 0.3.0): in the game
  that does not run them, two of them pushed into each other counted as a hit. Only that bump is ignored; a boulder, a
  crate or a player still hurts them (`SAVAGEWIND_COOP_COPYBUMP=0`).
- An enemy no longer drops out of a fight and walks back to its camp: aimed at the other player, its AI could not
  see them, searched and gave up. An enemy that starts searching right after a fight now moves to the game of the
  other player when they are clearly nearer, and fights them there (`SAVAGEWIND_COOP_LOSTSWAP=0`).
- A camp lookout's bell wakes its camp again: the camp now takes up its weapons and runs at the player, as in the
  plain game, instead of looking up and going back to its fire. While a lookout is in alarm, the calm enemies of its
  camp are run by the same game as the lookout (`SAVAGEWIND_COOP_LOOKOUT=0`).
- Enemies no longer lock on to the other player's clothes: the game's enemies could pick a piece of the other
  player's outfit as their target and then stood there (a lookout kept its stance and never rang its bell). Such a
  target is replaced by the player of that game (`SAVAGEWIND_COOP_ARMORAIM=0`).

#### Fixed (world)
- A barrel or box nobody touched is no longer sent as broken when the map around a player reloads, or when one player
  walks away from a camp while the other stays there: a vanish counts as a break only if its life went down first
  (`SAVAGEWIND_COOP_FARBREAK_HIT=0`).
- Materials a far partner dropped no longer vanish at once: they appear once you come within 25 m
  (`SAVAGEWIND_COOP_FARDROP=0`).
- Loading a save no longer changes the partner's world: the boxes, dropped items, map flags and enemy weapons that
  vanish or change while the save loads are not sent as broken, picked up or destroyed
  (`SAVAGEWIND_COOP_RELOADGUARD=0`).

#### Experimental: one world (`SAVAGEWIND_COOP_ONEWORLD=1`, off by default, every player needs the same setting)
Nothing is doubled between the players: whoever takes a thing first has it, and the other world loses its copy.
- **Enemy loot:** the game that runs the enemy drops its loot (horns, fangs, jelly, arrow bundles, the weapons it
  held, also one it took off a stand) and shares it as dropped items; the other game deletes the loot of its own copy. A ghost second death of the
  same enemy drops nothing.
- **Broken objects** (pots, barrels, crates): the player who broke it shares its loot; the other game's own loot of
  it is deleted.
- **Chests:** the player who opens a chest gets its contents; for the partner the chest opens empty, near or far
  (far: `SAVAGEWIND_COOP_CHESTFAR=0` leaves it closed). Spirit orbs, Korok seeds and key items are still given to
  both, as is what a quest gives.
- **Placed items** (a camp's bow or club leaning on a log): taken by one player, they are gone in the other world, also
  when the partner is far away.
- **Gone for good** (`SAVAGEWIND_COOP_GONE=0` turns this part off): placed enemies killed and barrels / boxes broken
  are not there when the partner arrives (a kill the partner hears of is not sent back to them); a cleared camp's
  chest is unlocked for a late partner without its scene playing again, and a partner at the same camp sees the
  scene once.
- Not one world yet (each player still gets their own): rupees and elemental arrows an enemy drops, arrows in a chest,
  slots 2-5 of an enemy's equipment, two players opening the same chest at the same moment, and a chest opened while
  the partner is in another area (a shrine, a loading screen).

## 0.4.1 (2026-12-05)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.4.1** (co-op protocol 115; it does not connect to
0.4.0 or older). The first launch rebuilds the co-op files once (about a minute longer than before).

#### New
- **Party panel** (GitHub #42): a small panel at the left shows each partner's name in their colour and their hearts
  like the game's own (quarters, yellow extra hearts, blinking when low), a small stamina wheel while it isn't full,
  and "Down" while they are downed. Turn it off in Options > Co-op > Partner markers > Party panel.
- **Your co-op colour on every armour**: the outfits the Kochi Dye Shop can't dye (Champion's Tunic, amiibo and DLC
  sets, several masks and hats, and the character looks' copies of them) now take your colour on the cloth only.
  A piece with no clear cloth (e.g. Fierce Deity's face) keeps the old light tint. Off switch (when building the co-op
  files): `SAVAGEWIND_COOP_ALLDYE=0`.

#### Fixed
- **Crash with some character-mod armour** (GitHub #53, e.g. Linkle 3.0.1 in the Fierce Deity set): the co-op files
  now get the same model repair SWMM does when it installs a mod.
- **A modded partner repeated one grunt** while pushing things (GitHub #62): their voice now picks one of the
  character's clips at random, like the game does.
- **Players who connect but can't see each other** (often over a VPN, GitHub #28): big game packets are sent in two
  halves when they don't get through (PR 55 by ryanharbaoui24-svg). Not tested over a real VPN yet.
- **Stalnox died early on the partner's screen** (GitHub #35), so the Hylian Shield chest appeared without a fight.
- **Guardian turrets** hold still on the partner's screen while aiming (GitHub #34); **the killing blow shows hit
  sparks** for the partner (#36); **a Korok your partner found** appears for you even when your puzzle loaded late
  (#38); **items picked up right before a pop-up** are no longer missed (#40). From ryanharbaoui24-svg's PRs 57/59/60/61.
- **Weapons picked up from the ground** reach your partner right away (GitHub #40; before, up to 40 seconds).
- **Korok seeds** found by your partner count for you within 120 m (was 40 m) (GitHub #38).
- **Tutorial pop-ups** no longer freeze your game while waiting for your partner.
- **Your partner's arrows** stay stuck where they land for 6 seconds instead of vanishing (GitHub #36).

## 0.4.0 (2026-12-05)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.4.0** (co-op protocol 113; it does not connect to
0.3.5 or older). The first launch rebuilds the co-op files once.

#### New
- **Shared slow motion** (GitHub #43): aiming your bow in mid-air or a Flurry Rush slows the game for partners within
  50 m too, and they speed up with you. Off switch: `SAVAGEWIND_COOP_BULLETTIME=0`.
- **Optional Steam connection, EXPERIMENTAL** (GitHub #29): connect through Steam instead of an IP address and port
  (see the guide's Steam section). **Not working yet:** in the first real test between two PCs the guest saw the host
  and pressed join, but the connection never opened. Please try it and send your logs (lines starting with
  `steam:`), but use Direct (IP and port) to play.
- **Hateno's lanterns** (GitHub #37): lighting or putting out a blue-flame lantern shows for your partner, and the
  flame stays blue.
- **You hear your partner's grunts** (swings, jumps, hurt cries) between two plain-Link players.
- **Twilight set in your co-op colour** with the game's real dye (hood, tunic; the trousers keep their colour).
  Other outfits the game can't dye get a colour tint; the inventory figure wears your colour.
  Works with the character looks too (Linkle, Zelda), on your own figure and on how your partner sees you.

#### Fixed
- **Spirit Orbs counted twice** with Shared inventory when both players cleared the same shrine (GitHub #39/#31).
- **SWMM+ mods missing in co-op** (GitHub #44): `.7z` and `.zip` mod packages are now unpacked (install 7-Zip for
  `.7z`; the setup log names any mod it still can't unpack).
- **Crash with some character-mod armour** (GitHub #45, e.g. Linkle with the Climbing Headgear).
- **Road travellers** are the same people for both players: player 2 can talk to them (before, the talk ended at once),
  a traveller stops for both players while one of them talks to it, and a traveller only player 2's game made now
  shows for player 1 too. Close to a player (about 10-15 m) a traveller walks on its own on that player's screen, so
  the two screens can differ a little there. Travellers on horseback are not shared yet.
- **Donkeys** near travellers no longer flicker or jump for player 2.
- Pausing near NPCs no longer freezes them for your partner; rain starts at the same time for both.
- Split screen: player 2's sound setting applies at once; removing player 2 no longer leaves player 1's window
  hidden; character voices play at the game's volume.
- Community fixes, thank you: Stalnox guards (PR #46), torches that wouldn't light for the partner (PR #47), reviving
  in a shrine no longer drops you through the floor (PR #48), a look mod's own voice file (PR #50), a mod-loading tip
  in the guide (PR #52).

- Steam: setup now finds Steam's network library in more games (Unreal Engine games keep it deeper in their folders).

#### What we know works, and what doesn't
- **Tested with two games on one PC and in split screen:** joining by IP, shared world, enemies, items and chests,
  shrines, slow motion, lanterns, travellers and donkeys, the Twilight dye, character looks.
- **Steam connection:** not working yet between two real PCs (see above). Use Direct.
- **Linux:** the package builds and starts its tools, but has not been played on a real Linux PC by us yet.
- **Known open problems** (GitHub issues): enemy positions and targeting can drift (#33), Lynels and Guardians (#34),
  bosses for the guest (#35), weapon effects and the partner's arrows (#36), Koroks (#38), item pickups lag or fail
  (#40), players invisible to each other on some setups (#28), Linux split screen black screen (#14).

## 0.3.5 (2026-12-03)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.5** (co-op protocol 111; it does not connect to
0.3.4). The first launch rebuilds the co-op files once (about 9 minutes).

#### Fixed
- **Split screen: one controller moved two players.** Apps like DSX or DS4Windows show a PlayStation controller a
  second time as an Xbox controller; that copy is now ignored while the real one is connected. Each player needs their
  own controller.
- **Partners' tunic colour** shows again (online and split screen).
- **Zelda's hair** sits on her head on other players' screens.
- **Caps** (Hero's Cap, Cap of the Sky and other long caps) hang down on other players' screens instead of sticking up.
- **3-player map:** names of players standing together no longer overlap.
- **Lynels (GitHub #23):** the Ploymus Mountain and Coliseum Ruins Lynels are the same Lynel for everyone (at the
  Coliseum, the host's Lynel is used).
- **Two players opening the same chest at once** no longer freezes one of them.
- **Leave co-op, then join again** works without restarting the game.
- **Goddess Statue:** your partner's heart/stamina choice no longer picks one for you.
- **Meeting Sidon and the Test of Strength intro** are each player's own, so nobody gets stuck waiting.
- **Skeletons (Stalkoblins):** hitting one knocks it apart on both screens, its skull comes off and goes back on for
  both players, either player can break a skull lying on the ground with a melee weapon, and a broken skull takes its
  body with it everywhere. A partner's skeleton no longer stays stuck underground with only its skull showing.
- **Chests:** opening a chest your partner already opened no longer gets you stuck in the chest scene.
- **Sleeping with the rest vote:** when everyone agrees, the other players are teleported next to the one who slept;
  when the vote fails, an inn stay's rupees are given back.
- **Enemies missing after a partner restarted their game** (night skeletons, random spawns): fixed.

#### New
- **Options > Co-op "Shared cutscenes"** (host): On or Off.
- **Options > Co-op "Player damage"** (host): turn friendly damage off.
- **HUD size in the Co-op menu (GitHub #10):** Options > Co-op > Your player now has "HUD size" and a size for
  each HUD part (hearts, stamina, minimap, d-pad & abilities, sensors & weather, action prompts). Each split-screen
  player sets their own. The same settings are also under Options > Gameplay.

#### Known problems
- **Skeletons** are better but not perfect: in fast fights a hit or a skull can still be a moment out of step between
  the two screens, and arrows or bombs on a skull lying on the ground only count for one of the players.

## 0.3.4 (2026-12-02)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.4** (co-op protocol 110; it does not connect to
0.3.3). The first launch rebuilds the co-op files once (about 9 minutes).

#### Fixed
- **Rupees running away to 999,999** with "Share rupees" on: each partner's change was counted again and sent back.
- **A Korok found under a rock now appears for a partner who is close**, not only for the finder.
- **Rest vote when the guest rests** (bed or campfire): the guest's clock is no longer pulled back during the rest.
  Not tested yet with real players: if no vote shows, please send the guest's log.
- **Partner hair:** a partner's hair now looks the same on your screen as on theirs (Link's looked dark blue-grey).
- **Partner arrow:** a partner you can see gets the arrow over their head (with the distance when far); the edge arrow
  is only for partners off screen.
- **Minimap:** the partner's arrow sits next to yours instead of on top, and far partners stay inside the circle
  without flickering.
- **Small animals and birds** are left to each game (syncing them made them pop in and out). Bigger animals are still
  shared, for hunting.
- **Each character's hair and clothes** no longer swap between characters, and Zelda's paraglider shows on her figure.

#### New
- **Partner hit feedback:** when your partner hits an enemy you see the hit sparks and hear it.
- **Idle animations:** your partner's figure plays the same idle movements they do.
- **Options > Co-op "Apply look":** restarts the game in place with the new look; co-op partners reconnect by themselves.
- **3+ players:** enemies changing hands between players no longer twitch.

## 0.3.3 (2026-12-01)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.3** (co-op protocol 109; it does not connect to 0.3.2b).

#### New
- **Each player can be their own character.** With character mods installed (e.g. Linkle and Zelda's Ballad), Options >
  Co-op > "Your look" picks one per player: one can be Linkle while the other is Zelda, online or in split screen. Each
  look keeps its own model, palette, animations and voice, and the other players hear and see the right character.
- **Teleport to your partner (#21):** a menu button and holding both stick clicks (L3+R3) for 1.5 s take you next to a
  co-op partner. It refuses when you are already next to each other and during a short cooldown.
- **Player outline (#19):** Options > Co-op > "Player outline" draws a coloured outline around the other players (off,
  only when hidden, or always) with a thickness setting.
- **More arrow and name options (#19):** partner arrow outline colour, how far the arrow sits from the screen centre, a
  small arrow over a visible partner's head, and sizes for the nameplate and the arrow.

#### Fixed
- **Zelda crashing the game when wearing armor:** the character's armor model needs more room than the game reserved for
  it; the co-op setup now grows those entries.
- **Skeletons (Stalkoblins and night Stals):** a partner's hit on a loose head now lands, a head one player kills is
  removed on the other's screen, and a dismantled skeleton's body reassembles correctly.
- **Guardian near the plateau:** it no longer switches its aim between the two players while charging, so its beam can
  fire.
- **King Rhoam's quest talks are personal:** one player talking to him no longer starts the same conversation for the
  other player at a different routine step. His appearance/paraglider moment stays shared.
- **A chest raised with Cryonis no longer flies away** on the other player's screen (it is followed gently instead).


## 0.3.2b (2026-11-30)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.2b** (co-op protocol 108; it does not connect to 0.3.2).

#### Fixed
- **Downed Link no longer floats:** when a partner is downed, their body now stays on the ground instead of freezing in the
  air. Knockback deaths keep their physics ("ragdoll") pose, which follows slopes; other deaths are laid flat. The
  partner's figure also drops down with the body pose (a clean flat pose on the partner's screen is still being polished).
- **Revive countdown no longer covers the FPS counter:** the top-right downed timer moves below the performance overlay.
- **Live pause inventory:** items, cooked dishes and rupees a partner sends now appear immediately in your open pause
  inventory (grids, category tabs, page dots and item description), not only after you close it.
- **Cooked dishes are shared** with Shared inventory: a meal you cook or eat now also appears/disappears in your partner's
  pouch (and the "Give a dish" button still hands one over exactly once).
- **New "Share rupees" option** (Options > Co-op, requires Shared inventory): rupees you pick up or spend are applied to
  everyone; the rupee counter animates. The host decides.
- **Thrown weapons and items tumble on both screens:** a thrown object's rotation and spin are now sent, so it no longer
  glides stiffly for the partner. A weapon that shatters in flight disappears there much sooner.
- **Shared inventory stability:** pausing for a while, loading a save or joining no longer re-sends the whole inventory and
  no longer brings back items that were already used.
- **Night skeletons (Stalkoblins):** the partner's night packs no longer double up between 60 and 100 m; a guest's still
  buried Stal is removed before it rises and throws rocks; a detached skull is always run by whoever moves its body, so it
  no longer freezes; dismantled followers come back in under a second (looking dismantled, not rising out of the ground
  headless); and a hit no longer replays while a skeleton reassembles its arm.
- **Chuchus:** a buried Chuchu killed for good no longer pops up again from its old spot.
- **Shrine pit and reload while downed:** falling into a shrine's bottomless pit is no longer a revivable downed state;
  loading a save while downed revives you properly; and a manual load no longer re-shares the save's old quest flags.

## 0.3.2 (2026-11-30)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.2** (co-op protocol 107; it does not connect to 0.3.1).

#### New
- **Normalize quiet mics (on by default):** new **Normalize quiet mics** toggle under Options > Co-op > Voice chat applies
  automatic gain control (AGC) and gentle compression to boost quiet microphones without amplifying background room noise.
- **Host-controlled universal Voice range:** **Voice range** (15 m / 30 m / 60 m / Everywhere) is now set by the host and
  synced to everyone in the room (guests see the host's setting read-only).
- **Campfire / bed rest vote:** new host option under Options > Co-op > **Campfire / bed rest**:
  - **Vote (all players)** (default): when a player sits at a campfire or rests at an inn, partners get a 15-second
    **Hold D-Pad Down** prompt to agree before the clock advances together.
  - **Host only**: only the host can advance time at campfires or beds.
- **Shared inventory & Shared progression improvements:**
  - **Initial reconciliation:** joining a room or turning Shared inventory / Shared progression on now merges existing
    items, Korok Seeds, Spirit Orbs, Heart Containers, Stamina Vessels, shrines and towers to the higher count across
    players (never lowering anyone's pouch or progress).
  - **Live stackable updates while paused:** stackable items shared by a partner now update live even while your pause
    menu is open, and new pickups no longer bounce back to 0.
  - **Pickup popup:** items received through Shared inventory now show the game's right-side pickup toast notification
    (without spamming during initial bulk sync).

- **Click-to-copy Room code (GitHub #12):** both host and guest can now click (or press A on) **Room code** or the
  lobby status row in Options > Co-op and Settings > Co-op to copy the room code to the clipboard.
- **SWMM+ seamless mod integration (GitHub #15):** co-op automatically detects mods deployed by **SWMM+**
  (`Revivedx/SWMMPlus`) alongside Savage Wind's own Mods tab, lists them under **Settings > Mods > From SWMM+**
  with a **Load SWMM+'s mods** toggle, hides the raw `SAVAGEWIND_ROMFS_OVERLAY Active` banner for the co-op overlay,
  and accepts direct launches from SWMM+ on both Windows and Linux.
- **Linux full feature parity (UPnP, LAN address, split-screen shader cache & resources):**
  - Automatic router port forwarding (**UPnP**), public IP copy, CGNAT warning, and **Same Wi-Fi address** copy now
    work on Linux as well as Windows (`SAVAGEWIND_COOP_LINUX_UPNP=0` off switch).
  - Split-screen Players 2–4 now seed their Vulkan shader cache from Player 1's `cache/` on first boot on both Windows
    and Linux (`SAVAGEWIND_COOP_SPLITCACHE=0` off switch).
  - Linux resource lookup and `play_coop.sh` now find fonts, colour LUTs, `vk_pipelines.seed` and UI art across
    source, `.tar.gz`, and AppImage layouts.

#### Fixed
- **Non-AVX2 CPU startup check (`gamelib-compat.id`):** Windows launchers now accept Savage Wind 0.7.0's compatibility
  game library (`a93ac3586d17e1bf`, built on CPUs without AVX2/FMA/BMI2) in addition to the standard AVX2 library.
- **Setup crash on `oead.U32` (`astree_tables.py`):** fixed `TypeError: unhashable type: 'oead.U32'` during first-time
  co-op overlay setup on some game dumps / mods.
- **Linux & SteamOS split-screen black screen (GitHub #14):** split-screen guests on Linux now show the boot splash
  immediately in a properly sized pane instead of a black screen while loading, and forward `STEAM_GAME` /
  `_STEAM_GAME` onto the split container window for Gamescope.
- **Cooking pot ingredient duplication (GitHub #13):** holding and dropping ingredients into a cooking pot no longer
  duplicates them on your partner's screen.
- **Mixed `Mod look` + `Link` skin, animation, hair cloth & unarmed draw (GitHub #16):** isolated per-look textures,
  `Player_Animation` resources, and hair cloth so one player using a character mod (e.g. Linkle) and another using
  vanilla Link no longer cross-contaminate skin/hair/animations, and fixed unarmed weapon-draw arm pose.
- **Night skeletons & Stalnox parts:** fixed Stalnox and Stal skeleton head/part pairing and cleanup so detached heads
  and parts stay in step on both screens.
- **Yiga ambush sync & teleport snap:** Yiga ambushes no longer spawn duplicates across players, and teleporting Yiga
  enemies snap cleanly to their arrival spot instead of sliding across the ground.
- **Partner enemy hit feedback:** hits landed by your partner on enemies now play hit sparks and impact sound on your
  screen too.
- **Thrown weapons:** smoother thrown-weapon flight on the partner's screen, and normal melee swings no longer trigger
  false dropped-weapon copies.
- **Bombable rocks, cracked walls & wooden crates:** bombable rock walls and smashable wooden crates now break reliably
  in sync on both screens.
- **Shrine moving hazards & rolling Korok rocks:** shrine moving hazards (spikes, pendulums, platforms) no longer
  ping-pong between host and guest, and rolling Korok boulders stay calm and synced.
- **Shrine exit cutscene:** leaving a shrine no longer replays the shrine entrance/exit cutscene unnecessarily.
- **Enemy camp chests:** extended enemy camp skull/camp chest (`TBox_Field_Enemy`) sharing range to 120 m, and far camp
  chests no longer stay locked for a partner after the camp is cleared.
- **Downed & revive animations:** downed players now lie in a proper collapsed pose and stand up smoothly when revived.
- **Safe partner respawn:** respawning at a partner's location now uses physics raycasts to pick clear ground so you no
  longer spawn clipped inside rocks or walls.
- **Undyeable armor tunic tint:** co-op tunic colour on undyeable outfits (such as the Tunic of the Wild / Hero sets)
  now applies a subtle cloth-only tint without tinting skin or faces.
- **Butterfly & insect flight:** synced butterflies and insects now glide smoothly instead of jittering.

#### Added but not tested much (feedback welcome)
- **Normalize quiet mics:** tested with synthetic quiet/loud audio in two-instance runs on one PC; real-world
  microphones and noisy rooms over the internet have not been play-tested yet.
- **Campfire / bed rest vote:** tested with campfires on one PC; inns, 3+ player votes, and cancelling mid-fade have not
  been heavily play-tested.
- **Shared inventory reconciliation & live pause updates:** tested in two-player runs on one PC; long multi-hour sessions
  with full weapon pouches or 3+ players have not been play-tested yet.
- **Linux:** verified in Linux containers (full build, unit tests, UPnP/LAN mock router test, split-screen boot splash);
  real Linux desktop / Steam Deck hardware / Gamescope remain untested.

## 0.3.1 (2026-11-29)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.3.1** (co-op protocol 106; it does not connect to 0.3.0).

#### New
- **Revive window (solo) & revive HUD polish:**
  - Fourth host choice under Options > Co-op > **When a player dies**: **Revive window (solo)** — 30 s revive window, and
    if time runs out or the death can't be revived, **only that player gets Game Over** while everyone else keeps playing.
  - Overhead **`[A] Revive`** badge with a green circular progress ring while holding A to revive a downed partner.
  - Optional corner countdown HUD (**Revive countdown**: Top right [default] / Top left / Off) showing remaining revive time.
  - Optional off-screen directional indicator (**Partner arrow**: Off [default] / When downed / Always) pointing toward
    your partner when they are off screen.
- **Respawn after Game Over (GitHub #8):** new host choice under Options > Co-op > **Respawn after Game Over**
  (**Partner's location** [default] / **Death location** / **Last save point**).
- **Optional Shared progression & Shared inventory (GitHub #9, both Off by default):**
  - **Shared progression** (host's choice): shares Heart Container and Stamina Vessel upgrades (including Spirit Orb use)
    and lets shrine, tower and Divine Beast progress sync across the whole map, not only when nearby.
  - **Shared inventory** (host's choice): when one player picks up or uses materials, roasted/frozen food, arrows, Spirit
    Orbs, Korok Seeds, weapons, shields, bows or armor, everyone gets the same change. Cooked meals still use **Give a
    dish**; weapon durability and items already in your pouch before joining are not merged.
- **HUD Size up to 200% & per-element HUD scaling (GitHub #10):** overall **HUD Size** in Options > Graphics now goes up
  to **200%**, and you can scale **Hearts**, **Stamina**, **Minimap**, **D-pad**, **Sensors** and **Prompts**
  individually from **50% to 200%** (per-player in split screen).

#### Fixed
- **DLSS, Frame Generation, XeSS, FSR 3.1 & OptiScaler (GitHub #11):** Co-op now automatically finds NVIDIA DLSS Super
  Resolution & Frame Generation (`nvngx_dlss.dll`, `nvngx_dlssg.dll`), AMD FSR 3.1/4, Intel XeSS (`libxess.dll`), and
  OptiScaler from your main `Savage Wind` folder (instead of greying them out because Co-op runs from `Co-op\`).
- **Sheikah Tower activation crash:** fixed the host crash during long Sheikah Tower scenes (`Demo025_*`) when a partner
  was nearby, and fixed a thread-safety lock around voice microphone settings.
- **Chuchus synced:** all 12 Chuchu types now stay in step between players — buried ambush Chuchus rise together on both
  screens, guest-triggered ambushes hand over cleanly, and duplicate ambient Chuchus no longer spawn near the host.
- **Night skeletons (Stalkoblins/Stalmoblins/Stalizalfos):** runtime night skeleton packs now spawn properly on the
  guest, keep their heads paired with their bodies, sync head damage both ways, and clean up cleanly when defeated.
- **Putting away a Remote Bomb (GitHub #3):** cancelling/putting away a bomb (`L` then `B`) no longer triggers a fake
  explosion on your partner's screen.
- **Items & Koroks shared while in a menu (GitHub #2):** items or Korok Seeds picked up by a nearby partner while your
  inventory or pause menu is open are now queued and granted as soon as you close the menu.
- **Thrown weapons:** thrown weapons now fly much closer to where they really land on the other screen (about 1 m typical
  offset before settling to the exact spot).
- **Game Over Continue reload & past-save desync:** clicking Continue after a Game Over now waits until Link is alive
  before reuniting you with your partner (so you no longer get stuck or miss a second revive), and if reloading an older
  save rolls back shrines, towers or Koroks earned in the current session, co-op automatically restores them.

#### Added but not tested much (feedback welcome)
- **Shared progression & Shared inventory:** tested in two-player runs on one PC; long real sessions with full pouches or
  3+ players have not been play-tested yet.
- **Revive window (solo) & Respawn after Game Over:** tested with enemy deaths and Continue reloads on one PC; drowning,
  lava and abyss deaths in solo mode were code-reviewed rather than played live.
- **Voice chat, Mods & Linux:** same notes as 0.3.0 (Linux package not yet rebuilt for 0.3.1).

## 0.3.0 (2026-11-29)

**Needs Savage Wind 0.7.0-beta.1.** Update Savage Wind first: this version does not start on 0.6.0, and 0.2.0 does
not start on Savage Wind 0.7.0 (the launcher says so and changes nothing). **Everyone in a room needs 0.3.0** (co-op
protocol 105; it doesn't connect to 0.2.0). After updating Savage Wind, 0.2.0's launcher offers this update by itself.

#### New
- **Savage Wind 0.7.0-beta.1 support**, including its new settings screen: the co-op options are now the **Co-op**
  entry there (the title screen's Co-op button opens it too). The settings screen also fits split-screen windows.
- **Proximity voice chat (optional, off by default):** turn it on in Options > Co-op > Voice chat. A voice gets
  quieter with distance in the game and is silent beyond the range you pick (15 / 30 / 60 m or Everywhere; another
  area is silent unless Everywhere). Push to talk (default): hold **V** on the keyboard, or a controller's Capture /
  Share / Mute button, or L3 + Minus. Or Open mic (sends only while you make sound). Volume and microphone choice in
  the same section. A speaker icon shows next to the name of whoever is talking, and "Talking" bottom-left while you
  talk. Nothing is recorded. With it off, no microphone is opened. In split screen only player 1's microphone is used.
- **Mods work in co-op:** mods from Savage Wind's own **Mods tab** and from **SWMM**. Start with
  `Savage Wind Co-op.exe`, not SWMM's Play. Mods no longer break the other players' rendering (GitHub issue #6).
  When you change your mods, the next start runs the short setup again.
- **Your look:** each player picks **Link** or the look their mods give (e.g. Linkle) under Co-op > "Your look".
  Others see your mod look only if they have the same mod; without it they see Link. Works in split screen too.
- **When a player dies** (host's choice, Co-op menu): **Game Over** (default, as before), **Revive window** (you lie
  down for 30 s; a partner holds A next to you to revive you with 3 hearts; if nobody does, everyone dies) or
  **Shared fate** (one dies, everyone dies). Deaths from enemies and falls can be revived; drowning, lava and the
  abyss can't.
- **Held and thrown items:** items in the hands (apples, mushrooms...) look right on the other players; thrown
  weapons fly on for the others instead of dropping straight down.
- **Linux package updated** for Savage Wind 0.7.0-beta.1, its Mods tab and voice chat.

#### Fixed
- **Stalkoblins (GitHub issue #5):** heads stay paired with their bodies; a Stalkoblin that digs into the ground no
  longer climbs straight back out on the other screen; a defeated one no longer stands up again and again; night
  Stalkoblins no longer spawn twice when players are close.
- Linkle-style mods without trousers: the other players see her legs and shorts (the legs used to vanish), and the
  shorts keep their own colour (they took the tunic colour).
- Parts of the other players' figures (clothes, hair, gear) no longer fail to appear for a while.
- Privacy: logs and the Options > Problem report zip never contain player names, your Windows user name, the room
  code or full IP addresses. Logs also got a short status line every minute that helps with bug reports.

#### Known problems (not working yet)
- **Chuchus** (the slime monsters that pop out of the ground) are not synced: each player sees their own.
- A crash was seen once on the host during a **Sheikah Tower activation scene** while a partner was nearby. Not
  fixed yet; if it happens to you, please send the log (Options > Problem report).
- A thrown weapon's copy on the other screen can land a few metres from where the real one landed (it then moves
  to the right spot).

#### Added but not tested much (feedback welcome)
- **Voice chat:** tested only on one PC with a test tone, not yet with real microphones, over the internet, by
  holding the talk buttons for real, with 3+ people talking, or in split screen.
- **Revive window:** tested with enemy hits and falls; drowning, lava and abyss deaths (which should skip it) were
  not tried in a real game.
- **Night Stalkoblins:** improved, but not yet tested by a player in a real night fight.
- **Thrown materials** (throwing something you hold, not a weapon) were not tried.
- **Mods:** tested with a Linkle mod and a small test mod; other mods may still do odd things, especially mods that
  change the world or items (those should be the same on every PC).
- Problem report zips: the name/address scrubbing is tested on its own, not yet on a real report from a player.
- **Linux:** still only tested in software-rendered containers on Windows, never on a real Linux PC or Steam Deck.

## 0.2.0 (2026-11-27)

Co-op protocol 101: everyone needs this version (it doesn't connect to 0.1.0).

- **Optional tougher enemies:** the host can give enemies more life for each extra player under Options > Co-op >
  "Enemy life" (Normal, +25% ... +200% per extra player), also while playing; everyone uses the host's choice.
  The default is Normal: the game's own life.
- **Split screen for up to 4 players** on one PC: Options > Co-op > Add player 3 / Add player 4. Three or four players
  get a quarter of the window each; each player uses their own controller (a controller already in use is skipped).
  Players 3 and 4 have no sound. "Remove a player" ends the last one added. Needs a strong PC.

- **Split-screen map:** with three players the empty quarter shows a map of everyone, with the game's own pins and
  your shared markers. Regions whose Sheikah Tower nobody has activated yet look unrevealed, as in the game.
- **Tidier Co-op menu:** Online, Split screen and Co-op options (and Give a dish in the lobby) are now sub-menus.
- **Updates:** the launcher checks for a new version when it starts and asks before updating (see COOP-HOWTO).
  From this version on you don't need to download new versions by hand.
- **Linux (experimental, help wanted):** a ready-made x86-64 package (or build from source) for online co-op and
  split screen (split screen uses X11; on Wayland desktops and the Steam Deck it runs through XWayland). I don't have
  a Linux system, so this was only tested in software-rendered Linux containers on Windows, never on a real Linux PC
  or a Steam Deck.
  Expect rough edges, and any feedback is appreciated: please open an issue on GitHub with what worked and what
  didn't (your distro, desktop and GPU help a lot).
- Fixes: Stalkoblin heads stay in step between players; no flickering mouse cursor in other players' panes.
- Privacy: the co-op log now hides the second half of IP addresses (`203.0.x.x`).

## 0.1.0 - first public release (2026-11-26)


Co-op protocol 100. Needs Savage Wind 0.6.0-alpha.6. Everyone in a room needs the same version. It does not connect to
the earlier private test builds, whose room codes were easier to guess.

- **Online co-op** for up to 8 players. One player hosts, the others join with the host's address and a private
  room code. The game opens the co-op port on the host's router by itself (UPnP) and closes it again afterwards.
- **Split screen** on one PC, in one window (side by side or top and bottom), each player with their own
  controller. Player 2 can hear their game on another sound output, such as headphones.
- **See each other:** the other Link appears in your world with their gear, animations, bow, paraglider and horse,
  a name above their head, and an arrow on your map.
- **Shared world:** enemies placed on the map, time of day and weather, chests and items picked up near each other,
  map pins, story, shrine and Divine Beast progress.
- **Puzzles together:** physics objects, switches, doors and elevators stay in step in shrines, Divine Beasts and
  the open world. A shrine opened by one player opens for a partner nearby.
- **Hand things over:** give a cooked dish to a friend next to you, light your torch from theirs.
- **Your save is safe:** co-op plays on its own copy of your save; your normal save is never changed.
- **One program to start:** `Savage Wind Co-op.exe` builds the co-op files from your own game files the first time
  (about a minute) and then starts the game. No game files are included in the download.

Also new since the testers' build:

- **Same Wi-Fi address:** the host's Options > Co-op shows a "Same Wi-Fi address" row; friends on the same home
  network join with it (the internet address often does not work from inside the same network). A copies it.
- **Shrine door scene for both:** when you open a shrine with a partner nearby, their game plays the door-opening
  scene too, at the same time as yours (when they are free; otherwise the door just opens, as before).
- **Shrine monk for both:** when one player talks to the monk at the end of a shrine, the other player anywhere in
  the shrine gets the monk's scene too: both get their spirit orb and leave the shrine together. If the partner
  missed it, they are put on the exit platform instead of being sent back to the entrance elevator.
- **Enemies pick the nearer player:** in a fight, an enemy turns to the other player when that player is clearly the
  nearer one (within about 5 m), not only when hit. After the switch it keeps fighting the nearer player instead
  of running off toward the one who hit it earlier.
- **Fixed:** Stalkoblins (night skeletons) could be dead on one screen and alive on the other. Now they die
  together when their head is destroyed, as in the normal game.
- **Enemy fire, ice and shock reach the other player properly:** a Lizalfos's fireball or ice ball, a Wizzrobe's
  shot or an enemy's fire / ice / shock arrow aimed at your partner now also sets them on fire, freezes or shocks
  them, as in the normal game (before: only plain damage). Off: `SAVAGEWIND_COOP_FOE_ELEM=0`.
- **Grass moves around the other Link** when they walk or run through it.
- **Stop hosting / Stop joining without a restart:** while nobody has connected yet, the lobby's last row is "Stop":
  it goes back to the setup page (fix a wrong address, switch Host / Join). Once someone has connected, Leave still
  restarts the game.
- **Split screen remembers its layout** (left/right or top/bottom) and Player 2's controller choice.
- **Fixed:** after a cutscene, pieces of the other Link (clothes, hair, gear) could stay floating in the air.
