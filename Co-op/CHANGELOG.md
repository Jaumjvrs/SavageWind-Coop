# Savage Wind Co-op - changelog

## 0.8.0 (2026-12-28)

**For Savage Wind 0.7.3-beta.1. Protocol 130: everyone in the room needs 0.8.0** (cannot connect to 0.7.9 or older).
No rebuild of the co-op overlay files is required.

Massive community update integrating the Zelda-style Co-op screen, Multiplayer Rooms (optional/beta), Party HUD upgrade,
and ~25 gameplay & boss sync fixes contributed by **Takeo (`takeo_5`)**! Your classic **F1 Co-op menu** and all
existing defaults stay 100% intact.

#### Added
- **Optional Zelda-style Co-op screen & Multiplayer Rooms (beta)** (by Takeo / `takeo_5`):
  - Full-screen Co-op lobby in Breath of the Wild's own visual style (using the game's own fonts, icons, frames,
    cursor, and live Link/HUD previews).
  - Multiplayer Rooms with room codes, ready check, separate multiplayer saves (with sharp save thumbnails), and host
    world sync.
  - **Opt-in:** your classic **F1 Co-op page** stays the default and always stays available. Turn on
    **Zelda-style Co-op menu** (or click **Open Zelda-style Co-op screen**) in `F1 > Co-op > Play` to try it out!
- **Upgraded Party HUD & optional D-pad corner layout** (by Takeo / `takeo_5`):
  - When **Party panel** is enabled, partners' hearts and your own hearts use the game's own heart textures and fonts
    with adaptive row spacing.
  - New optional **D-pad & abilities above minimap** toggle (`Co-op > Player > HUD`, off by default) to leave room
    under the hearts for the Party panel.
- **Boss attacks visible to partner (`BOSSFX`)**: Calamity Ganon and Blight thrown/beam attacks (ice cubes, fireballs,
  lightning, iron piles, tornadoes, spears, lasers) now appear on the partner's screen too (over a dedicated network
  channel separate from voice chat).

#### Fixed
- **Bosses & combat** (by Takeo / `takeo_5`):
  - Synced boss health bar on the partner's screen (`BOSSBAR`) and host world-level enemy/weapon scaling (`WORLDLEVEL`).
  - Joining Calamity Ganon / Dark Beast Ganon mid-fight (`CASTLEJOIN`), keeping enemy/boss damage after your own Game
    Over reload (`DEATHKEEP`), and Blight beaten while partner was loading or downed.
  - DLC Monk Maz Koshia (`PRIESTBOSS`), Vah Medoh outside cannons (`BEASTGUN`), Divine Beast control-unit
    re-activation (`BEASTAGAIN`), leaving a boss fight no longer pulls your partner out (`LEAVEFIGHT`), and returning
    to a boss fight wakes it cleanly (`BEASTBACK`).
  - Kilton's masks (`MASKSWAP`), downed life/death desync (`DOWNDEAD`), and Cucco revenge cutscene kept solo (`Demo013_`).
- **Loot, items & world** (by Takeo / `takeo_5`):
  - Session-wide gone loot tracking (`GONESESSION`), big-boss loot radius + Hinox necklace weapons (`LOOT_NEAR_BIG_M`),
    Divine Beast boss Heart Container shared once when upgrades are shared (`BEASTHEART`), camp weapon & ground-roasted
    meat dedup (`GIVENTWICE`, `COOKEDDROP`), dragon parts shared once (`DRAGONPART`), Malice eyes (`EYESHARE`),
    snowballs/boulders/quest orbs (`OWBALLS`), immediate pickup sync when the new-item panel opens (`PANELPICK`),
    Master Sword with a full weapon pouch (`SWORDOWN`), and long-range arrow flight sync (`FARSHOT`).
- **Avatar, HUD & session** (by Takeo / `takeo_5`):
  - Partner quiver shows their real equipped arrow type (`QUIVERARROWS`), no 1 s naked T-pose flash on arrival
    (`DRESSED`), clean despawn on >80 m warp (`WARPLEFT`), climb let-go before teleport (`LETGO`), swimmer-to-dry-land
    and Eventide/final-boss/DLC-shrine teleport guards, reviving inside partner's shrine/Beast (`REVIVESTAGE`), Blood
    Moon menu-open freeze fix, 21:9 scaled minimap scissor fix, and auto-loading `Co-op/local/overlay` if
    `savagewind.exe` is launched directly.

#### Credits
- Big thank you to **Takeo (`takeo_5`)** for the Zelda-style Co-op screen, Multiplayer Rooms, Party HUD upgrades, and
  all ~25 sync fixes integrated in this release!

#### Known
- Verified on Windows (`build/savagewind.exe`) and Linux x86_64 (`build/savagewind`), all unit tests PASS, live
  two-player `test_all.sh fast` PASS, and both F1 Co-op and Zelda-style Co-op screens visually verified.
- Multiplayer Rooms save transfer over the internet and live Ganon/Blight `BOSSFX` fights are not yet tested across
  two online PCs — please report any issues!

## 0.7.9 (2026-12-27)

**For Savage Wind 0.7.3-beta.1.** Update your normal Savage Wind to **0.7.3-beta.1** and let it finish updating its game
files once before starting Co-op (the game library id changed with 0.7.3-beta.1). The co-op protocol stays 129:
0.7.9 plays with 0.7.1 to 0.7.8.7.1. No rebuild of the co-op overlay files.

#### Added
- **Savage Wind 0.7.3-beta.1 support** (#201, requested by Levitate1248): merged upstream Savage Wind `v0.7.3-beta.1`
  (screen filters, volumetric fog, debanding, Arabic language, interactive map pins/strip, armor look, and all upstream
  fixes) with full co-op compatibility.

#### Fixed
- **Hateno Village blue-flame lanterns not syncing across distance** (#203, reported by Levitate1248): lighting a
  Hateno blue-flame lantern (`TwnObj_AncientCandlePoleRoofOff_A_01`) now also sets its permanent world flag on partners
  immediately, so lanterns stay lit when your partner travels to Hateno later (`SAVAGEWIND_COOP_FIRELANTERN=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (`probe_073_203.sh`: `0.7.3-beta.1` boot + avatar + Hateno lantern `1975601821`
  synced `0 -> 1` from 4.4 km away, screenshot checked, 0 FATAL). Not yet tested online across two PCs.

## 0.7.8.7.1 (2026-12-27)

For Savage Wind 0.7.2-beta.1. Small hotfix closing the save-reload infinite Spirit Orb upgrade loophole.
The co-op protocol stays 129: 0.7.8.7.1 plays with 0.7.1 to 0.7.8.7. No rebuild of the co-op files.

#### Fixed
- **Infinite heart/stamina upgrades by reloading an older save before spending Spirit Orbs** (#198, reported by Hatic733): when
  reloading an older save causes Shared progression to restore higher hearts or stamina from the partner, 4 Spirit Orbs per restored
  upgrade are now deducted locally from the reloading player's pouch (and HUD counter) so those same orbs cannot be spent a second time
  (`SAVAGEWIND_COOP_LOADORBS=0` to turn off).

#### Known
- Verified with `test-launch-flags` and `test_coop_share_idempotency` on Windows (not live-tested in a manual save-reload game session).

## 0.7.8.7 (2026-12-27)

For Savage Wind 0.7.2-beta.1. Three fixes from player reports: Stone Talus weak points on P2, proximity-based weather sync, and quest/Paraglider
reconciliation after save reloads. The co-op protocol stays 129: 0.7.8.7 plays with 0.7.1 to 0.7.8.6. No rebuild of the co-op files.

#### Fixed
- **Stone Talus weak point invisible on Player 2** (#199, reported by mrmraz24): excluded boss weak points (`Enemy_Golem_WeakPoint*`,
  `Enemy_Giant_WeakPoint`, `Enemy_GanonBeast_WeakPoint`) and Talus arms (`Enemy_Golem_*_Upper/Lower_Arm_*`) from independent enemy sync so
  each game keeps its own attached weak point and arms visible while damage and HP continue to sync on the parent boss
  (`SAVAGEWIND_COOP_BOSSPART=0` to turn off).
- **Host rain/snow copied globally onto Death Mountain and distant regions** (#200, reported by rvsting): weather sync is now
  proximity-gated to 300 m in the same overworld area (releasing at 360 m), so players in different regions keep their own native climate
  and forecast (`SAVAGEWIND_COOP_WEATHERNEAR=0` for global weather, `SAVAGEWIND_COOP_WEATHERNEAR_M=<m>` to change the radius).
- **Main quests and Paraglider missing on Player 2 after reloading an older save** (#198, reported by Hatic733): reloading a save now
  requests the partner's progression snapshot right away (`LOADSNAP`), and progression reconciliation now includes core main-story quest
  flags (*Destroy Ganon*, *Seek Out Impa*, *The Isolated Plateau*, *Free the Divine Beasts*, etc.; `SAVAGEWIND_COOP_QUESTSNAP=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (`probe_199_talus.sh` verified both Host and Guest keeping native `Enemy_Golem_WeakPoint`
  alive at the Great Plateau Stone Talus with 0 subpart sync lines and 0 crashes; `probe_198_200.sh` verified `WEATHERNEAR` releasing host
  weather at 503 m and `QUESTSNAP` syncing `GanonQuest_Activated` + `Find_Impa_Activated` at 504 m with 0 crashes; plus `test-launch-flags`,
  `test_coop_enemy_event`, and `test_coop_share_idempotency`).
- Not live-tested in this release: visual framing of the Talus weak point from above (verified via live actor query) and a live manual
  save reload for the `LOADSNAP` peer-request path (verified by code and unit tests).

## 0.7.8.6 (2026-12-27)

For Savage Wind 0.7.2-beta.1. Follow-up fixes for Spirit Orb HUD display and quest progression during shared cutscenes.
The co-op protocol stays 129: 0.7.8.6 plays with 0.7.1 to 0.7.8.5. No rebuild of the co-op files.

#### Fixed
- **Goddess Statue Spirit Orb counter stuck at 4 after partner spends orbs** (#198, reported by Hatic733): synced the HUD counter
  (`DungeonClearSealNum`) with the actual `Obj_DungeonClearSeal` pouch count after partner-driven orb changes (`SAVAGEWIND_COOP_SEALNUM=0`
  to turn off).
- **Quest progression missed by player 2 when player 1 initiates a shared cutscene** (#198, reported by Hatic733): when global
  progression/quest flags (such as `FindDungeon_Finish`, `Find_Impa_Activated`, `GanonQuest_Activated`, or `IsGet_PlayerStole2`) arrive
  while a partner is still finishing a shared cutscene or movie (`!local_in_world()`), they are now queued and applied as soon as the
  partner returns to the world instead of being dropped (`SAVAGEWIND_COOP_PROGQUEUE=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (`probe_198_sealnum.sh` verified `SEALNUM` correcting `DungeonClearSealNum 4 -> 0` after
  pouch orb removal with 0 crashes, plus `test-launch-flags` and `test_coop_share_idempotency`).
- Not live-tested in this release: a full shared King Rhoam `Demo154_1` cutscene with movie playback for `PROGQUEUE` (diagnosed from
  player log and verified via unit tests).

## 0.7.8.5 (2026-12-27)

For Savage Wind 0.7.2-beta.1. Raft sync fixes and Paraglider / Spirit Orb fixes from player reports. The co-op protocol stays 129:
0.7.8.5 plays with 0.7.1 to 0.7.8.4. No rebuild of the co-op files.

#### Fixed
- **Raft launching P1 into the air, Korok Leaf blowing P2 off, and P2 not moving with the raft** (#197, reported by mrmraz24):
  - Stopped syncing raft sails (`Obj_RaftWoodSail*`) separately from the raft hull so split ownership can no longer stretch the sail-hull
    constraint and catapult the raft (`SAVAGEWIND_COOP_RAFTSAIL=0` to turn off).
  - Widened the shared-raft Korok Leaf protection (`RAFTCALM`) so fanning a raft's sail no longer knocks a partner off when standing on or
    near the raft.
  - Follower rafts are now steered smoothly by velocity instead of teleported each frame so partners standing on the raft ride along with
    it (`SAVAGEWIND_COOP_RAFTDRIVE=0` to turn off).
- **Player 2 still missing the Paraglider when far from King Rhoam, and Spirit Orbs doubling after loading a save** (#198, reported by
  Hatic733):
  - `IsGet_PlayerStole2` now syncs globally whenever Shared progression is on (both live and on reconnect/load), so player 2 gets the
    Paraglider even if they were away from the Temple of Time roof.
  - Shared inventory now pauses delta polling while a save is loading (`Demo025_2`) and re-takes local baselines afterward so loading an
    older save no longer duplicates Spirit Orbs (`4 -> 8`) or sends old stamina values (`SAVAGEWIND_COOP_LOADBASE=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (`test_raft.sh` 6/6 PASS with `0.00 m` raft drift and screenshot verified; `probe_198_para.sh`
  verified player 2 receiving `PlayerStole2` 325 m away with 0 crashes; plus `test-launch-flags`, `test_coop_objects`, and
  `test_coop_share_idempotency`).
- Not live-tested in this release: a long open-water raft crossing (`#197`) and a live manual `Demo025_2` save reload (`#198`, diagnosed
  from player log and unit-tested).

## 0.7.8.4 (2026-12-27)

For Savage Wind 0.7.2-beta.1. Three bug fixes from player reports. The co-op protocol stays 129: 0.7.8.4 plays with 0.7.1 to 0.7.8.3.
No rebuild of the co-op files.

#### Fixed
- **Boss stands still while a player is downed** (#194, reported by CarlosEvCode): when the player whose game is running a boss is downed
  in the revive window, the boss now hands over to the standing player so it keeps attacking them instead of idling (`SAVAGEWIND_COOP_DOWNEDHAND=0` to turn off).
- **Player 2 missing the Paraglider after the King Rhoam cutscene, or missing a stamina upgrade after loading a save** (#195, reported by
  Hatic733): if the Paraglider flag (`IsGet_PlayerStole2`) is set without the Paraglider item in the pouch, the item is now granted
  automatically (`SAVAGEWIND_COOP_PARASHARE=0`); after loading a save with Shared progression on, heart/stamina upgrades now reconcile again
  automatically (`SAVAGEWIND_COOP_LOADSNAP=0`).
- **Hearing your friend's item pickup sound** (#196, reported by Levitate1248): the partner item pickup chime is now off by default
  (`SAVAGEWIND_COOP_GETSND=1` to turn it back on), and partner action sounds only play when nearby.

#### Known
- Tested on Windows with two games on one PC (live two-player probe verifying `PARASHARE` granting `PlayerStole2` on both Host and Guest
  with 0 pickup sounds and 0 crashes, plus all 14 co-op unit tests including new `test_downedhand` for `#194`, `test-launch-flags`,
  `test-output-scale`, and `test-split-join`).
- Not live-tested in this release: a real Waterblight Ganon revive-window fight (`#194`, unit-tested only) and a full `hostsave` manual
  load cycle with mismatched stamina (`#195`, log-diagnosed only).

## 0.7.8.3 (2026-12-26)

For Savage Wind 0.7.2-beta.1. Separates heart container and stamina vessel upgrades into their own toggle under Shared progression.
The co-op protocol stays 129: 0.7.8.3 plays with 0.7.1 to 0.7.8.2 (all players need 0.7.8.3 to turn heart/stamina sharing off). No rebuild
of the co-op files.

#### Added
- **Share heart & stamina upgrades** (#193, requested by Levitate1248; **on by default** in Options > Co-op, requires Shared progression):
  turn it off to keep shrines, towers, quests, and Spirit Orbs shared while letting each player choose their own heart containers and
  stamina upgrades independently (`SAVAGEWIND_COOP_SHAREUPGRADES=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (live two-player probe verifying Guest stays at 6 hearts when Host has 12 hearts while
  shrine clears and Spirit Orbs still sync, plus all unit tests).
- Not live-tested in this release: spending Spirit Orbs at an in-game Goddess Statue with the toggle off.

## 0.7.8.2 (2026-12-26)

For Savage Wind 0.7.2-beta.1. Adds an optional host setting to share timed food and elixir status effects when Shared inventory is on.
The co-op protocol stays 129: 0.7.8.2 plays with 0.7.1 to 0.7.8.1 (all players need 0.7.8.2 for shared food effects to work). No rebuild
of the co-op files.

#### Added
- **Share food effects** (#192, requested by Hatic733; **off by default** in Options > Co-op, requires Shared inventory): when turned on
  by the host, eating a meal or elixir with a timed status effect (cold/heat/fireproof/shock resistance, attack, defense, speed, stealth)
  applies that same buff and timer to everyone. Extra yellow hearts and stamina remain per-player (`SAVAGEWIND_COOP_FOODBUFF=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (live two-player probe verifying default-off, Host→Guest Cold Resistance, and Guest→Host
  Attack Up lvl 3 on both HUDs via screenshots, plus all unit tests).
- Not live-tested in this release: eating a real cooked dish from the pause menu (the probe applied buffs through BOTW's own
  `applyPendingCookEffects` via the dev command).

## 0.7.8.1 (2026-12-26)

For Savage Wind 0.7.2-beta.1. Follow-up patch fixing sky dragon sync when players arrive at different times, plus three split-screen fixes
and improvements from player reports. The co-op protocol stays 129: 0.7.8.1 plays with 0.7.1 to 0.7.8 (all players should update to 0.7.8.1
for the dragon and gear Stasis fixes to work together). No rebuild of the co-op files.

#### Added
- **Bottom / top and Right / left split-screen layouts** (#192, requested by Hatic733): Options > Co-op > Split-screen layout now lets you
  put player 1 on the bottom half or right half (on Windows and Linux).

#### Fixed
- **Sky dragons out of sync when players arrive at different times** (#182, reported by mrmraz24): when one player has Dinraal, Naydra, or
  Farosh active in Hyrule, a partner entering the area whose dragons are still parked wakes that same dragon at its current position so
  both players see it flying together (`SAVAGEWIND_COOP_DRAGONSYNC=0` to turn off).
- **Player 2 cutscenes stretched in split screen** (#192, reported by Hatic733): 16:9 cutscenes, movies, scope, and camera views on player
  2's window are now letterboxed the same way as player 1.
- **Stasis on rotating shrine gears (Owa Daim)** (#192, reported by Hatic733): freezing a rotating gear (`SwitchGear*` / `SpurGear*`) with
  Stasis now freezes it for your partner too (`SAVAGEWIND_COOP_GEARSTASIS=0` to turn off).

#### Known
- Tested on Windows with two games on one PC (live Dinraal wake sync probe with screenshots, live Owa Daim gear Stasis probe, and all
  co-op/split/output-scale unit tests).
- Not live-tested in this release: natural post-Impa dragon spawns without the dev wake trigger, Naydra/Farosh individually, P2 Spirit Orb
  cutscene by eye, and swapped split-screen layouts by eye on Windows/Linux.

## 0.7.8 (2026-12-26)

For Savage Wind 0.7.2-beta.1. Nine pull requests by mickaelfree (fruit crash fix, start-screen HUD fix, Linux and handheld split-screen
improvements, and Join with a controller), plus the Fire Dragon fix and networking/split-screen stability fixes. The co-op protocol stays
129: 0.7.8 plays with 0.7.1 to 0.7.7. No rebuild of the co-op files.

#### Added
- **Join with a controller** (#191, by mickaelfree; **off by default** in Options > Co-op > Split screen): hold **L + R** for a second on
  an unused controller to add the next split-screen player without opening the menu.

#### Fixed
- **Crash when reading fallen fruit after a load** (#183, by mickaelfree).
- **Start-screen logo, menu and text stretched after resizing the window** (such as entering split screen) (#188, by mickaelfree; off
  switch: `SAVAGEWIND_NO_HUD_FIX=1`).
- **Fire dragon (Dinraal) missing for player 2** (#182, reported by mrmraz24): the three sky dragons are no longer handed over or frozen by
  combat enemy sync, so each game runs them naturally on the shared clock (`SAVAGEWIND_COOP_DRAGONSKIP=0` to turn off).
- **Linux & handheld split-screen improvements** (#184-#187, #189, #190, by mickaelfree): shared settings keeping each player's own
  controls/audio, full shader cache copy, Steam Input virtual controller ordering, AMD GPU heap sharing on 16 GB handhelds, Steam Gaming
  Mode window sizing and container startup fix (`SAVAGEWIND_COOP_SPLITSHOWN=0`), and handheld gyro routing to the player holding it.
- **Networking & split-screen hardening:** fixed cross-thread lock/atomic reads when starting/stopping co-op, rejected invalid port numbers
  (`0`, negative, text, `>65535`), prevented slow/bad hostnames from freezing the menu for more than 2 seconds, and fixed a typo in the
  Windows split-screen HUD shared-memory name.

#### Known
- Tested on Windows with two games on one PC (`test_all.sh fast`, `test_split.sh`, and all unit tests).
- Not live-tested in this release: Linux/handheld Gaming Mode hardware (#184-#187, #189, #190), live L+R controller join (#191, unit-tested
  only), start-screen HUD reshape by eye (#188), and live Dinraal visibility on a post-Impa save (#182, unit-tested + log-diagnosed only).

## 0.7.7 (2026-12-26)

For Savage Wind 0.7.2-beta.1. Seven fixes, all from player reports. The co-op protocol stays 129: 0.7.7 plays with 0.7.1 to 0.7.6.1,
but these fixes need 0.7.7 on every player's side to work fully.

#### Fixed
- **The Master Sword with a friend** (#181, reported by rvsting). When one player pulled the sword, the friend's pedestal went empty and
  the friend could end up with only an extra weapon slot and no sword. Now each player gets their own sword.
- **Hestu offered the same slot again** (#181, reported by rvsting, also seen by Buzzina-dev). With Shared inventory and Shared
  progression, a slot one player bought was offered to the friend again for the old low price. Hestu now counts shared slots, also in
  saves where this already happened. Extra slots you already got this way stay.
- **Great Fairy Fountains are shared** (#180, reported by rvsting). Opening one now opens it for the friend too (nearby, or anywhere with
  Shared progression), and the next price is right. Before, only one of them was shared.
- **A Divine Beast boss stayed invisible for a friend** (#179, reported by CarlosEvCode) after everybody died to it and reloaded.
- **Shared weapons keep their durability** (#176, reported by rvsting): a worn weapon arrives as worn as it is. After that, each copy
  wears on its own.
- **Rocks, pots, crates and barrels a friend breaks now burst into pieces** on your screen too, instead of just vanishing (#31, reported by
  Buzzina-dev).
- **Travellers on the road no longer jump to another place in front of you** (#31, reported by Buzzina-dev). When yours stands somewhere else than
  your friend's, it moves there only while you are not looking.

#### Known
- Travellers that run too fast at 60 fps, or that vanish 80-100 m away and come back, are in Savage Wind without co-op as well.
- Fountains opened while your friend was not connected are not caught up.
- Tested with two games on one PC. Not tested: online, three or more players, a real purchase from Hestu, a real death to the boss (only
  the boss in Vah Ruta was tested), and the sword pulled by player 2.
- Each fix can be turned off: `SWORDOWN`, `HESTUPRICE`, `FAIRYSHARE`, `BEASTASLEEP`, `WEAPONLIFE`, `BREAKFX`, `ROADSEAM` (all with
  the `SAVAGEWIND_COOP_` prefix) `=0`.

## 0.7.6.1 (2026-12-25)

For Savage Wind 0.7.2-beta.1. A small release with two fixes. The co-op protocol stays 129: 0.7.6.1 plays with 0.7.1 to 0.7.6.

#### Fixed
- **Upgrading armor made a copy when a friend was wearing the same piece** (#178, reported by rvsting). With Shared inventory, the
  friend kept the old piece on and got the upgraded one as well. Now the friend's worn piece is upgraded too: same dye, still worn.
  A worn piece that you sell is now gone for your friend too, as with any other shared item. Copies you already have stay.

#### Changed
- **Clearer message when the Savage Wind version doesn't match** (#177, reported by Pxlmode): it names the version you need, and
  says that a nightly build doesn't work.

#### Known
- The player who is wearing the armor needs 0.7.6.1 for the fix. `SAVAGEWIND_COOP_ARMORSWAP=0` turns it off.
- Tested with two games on one PC and imitated upgrades; not tested at a real Great Fairy, online, or with three or more players.

## 0.7.6 (2026-12-25)

**Merry Christmas, everyone! Thank you for playing, reporting and helping.** 🎄

For Savage Wind 0.7.2-beta.1. The co-op protocol stays 129: 0.7.6 plays with 0.7.1 to 0.7.5.1. Two fixes, a clearer
launcher message, and the second part of the cleanup inside the code.

#### Fixed
- **Shared weapons lost their bonus** (#176, reported by rvsting). A weapon, bow or shield with a bonus (attack up, durability up,
  long throw...) arrived plain at the other players. Now the bonus goes along: from chests and rewards, with Shared inventory, and
  when you drop one for a friend. Both players need 0.7.6; with an older version it arrives plain, as before.
- **The other players lost their armor and hair in the Divine Beast boss fights** (#175, reported by CarlosEvCode). The mod hid them
  on purpose, because of a crash in November. That crash no longer happened in our tests, so they stay dressed now.

#### Changed
- **The launcher says why it cannot find your game files** (discussion #174, Viktorfire): Savage Wind is not set up yet, the `Co-op`
  folder is one folder too deep, or it is somewhere else.
- Inside the code only: what the mod knows about each other player is kept in one place per player, instead of being copied in and
  out every frame. Nothing should look or play differently.

#### Known
- If the game crashes in a Divine Beast boss fight, start it with `SAVAGEWIND_COOP_ARMORBOSS=1` (hides armor and hair there again) and
  please send the log.
- Tested with two and three games on one PC, with the boss's life lowered; not tested online.
- A weapon you already got plain stays plain. `SAVAGEWIND_COOP_WEAPONBONUS=0` turns the new bonus sharing off.
- PRs #153 and #166 are not included.

## 0.7.5.1 (2026-12-24)

For Savage Wind 0.7.2-beta.1. The co-op protocol stays 129: 0.7.5.1 plays with 0.7.1 to 0.7.5. A small release: two fixes found in
a code review of 0.7.5, and a cleanup inside the code.

#### Fixed
- **A room that did not work when opened while another was closing**: if co-op started (for example by split screen) at the
  moment the old session was still stopping, the new room was left without a connection. Now the start waits for the stop.
- **Old memory used again after "Leave co-op" or "Apply look"**: both restart the game inside the same window, and some co-op
  parts went on using memory that then belonged to the game. Now all of it is forgotten at the restart.

#### Changed
- Inside the code only: every `SAVAGEWIND_COOP_` switch is in one list, shared helpers are in one place, and the network tests also
  run under a thread checker and a memory checker on GitHub. Nothing should look or play differently.

#### Known
- Both problems were found by reading the code. No player reported them, and no crash was traced to them.
- Tested with two and three games on one PC; not tested online.
- PRs #153 and #166 are not included.

## 0.7.5 (2026-12-24)

For Savage Wind 0.7.2-beta.1. The co-op protocol stays 129: 0.7.5 plays with 0.7.1 to 0.7.4, but each fix works in the game of
the player who has it, so it is best when everyone updates.

#### Fixed (all three reported by Buzzina-dev, #31)
- **One Korok seed too many at a block puzzle**: when both players' games solved the same Magnesis block puzzle and one
  player stood more than 8 m from the Korok, that player got a second seed. Now it is one each.
- **Ore broken by a partner far away was lost for you**: past about 28 m the rock disappeared in your game without dropping
  anything. Now it waits and breaks, with its drops, when you come near.
- **Villagers who appear and disappear**: after a load or some scenes a villager can stand far from where the partner's game has
  them. They then jumped across the village in plain view, or flickered between two places. Now they carry on by themselves and
  change place only while you are not looking.

#### Known
- Tested with two games on one PC, with the Korok and the villagers' distance set up by test commands.
- The report also says some ore rocks do not break at all. That was not found in the logs and may still happen.
- PRs #153 and #166 are not included.

## 0.7.4 (2026-12-24)

For Savage Wind 0.7.2-beta.1. The co-op protocol stays 129: 0.7.4 plays with 0.7.3, 0.7.2 and 0.7.1. Only a PC with
split-screen players needs it.

#### New
- **Names for split-screen players (#172, requested by DrHammer79)**: the **Split screen** tab has a name for each of the
  players 2-4. It is remembered; empty means the automatic name, as before. A change applies the next time the player is added.
- **Sound for every split-screen player (#173, requested by DrHammer79)**: players 3 and 4 can now play with sound on their
  **own device** (before, they were always silent). Shared speakers stay player 2's choice only, so the same sounds do not
  play twice.
- **Music on or off for each of them (#173)**: **Auto** is as before (on with an own device, off on shared speakers).
- Sound and music changes apply at once to a player who is playing.

#### Known
- Music switched back on while playing can stay silent for tracks the game has already loaded, until it loads them again.
- PRs #153 and #166 are not included.

## 0.7.3 (2026-12-23)

For Savage Wind 0.7.2-beta.1. The co-op protocol stays 129: 0.7.3 plays with 0.7.2 and 0.7.1.

#### New
- **Split screen on a PC that joins a room (#170, suggested by DrHammer79, whose plan it follows)**: two PCs with two players
  each can now share one world. Join the room first, then add players in the **Split screen** tab. Only the PC that adds the
  players needs 0.7.3. Rooms joined by address and room code only, not over Steam: both games would be the same Steam account.
- Players added that way are named after player 1 ("Anna 2"), so a room never shows two "Player 2".
- With shared speakers, player 2's sound goes quiet near player 1 of the same PC there, not near the host.

#### Known
- Tried with three games on one PC, not on two PCs yet.
- PRs #153 and #166 are not included.

## 0.7.2 (2026-12-22)

For Savage Wind 0.7.2-beta.1 (the co-op's own number is the same by chance). The co-op protocol stays 129: 0.7.2 plays with
0.7.1, but these fixes work best when everyone updates.

#### Fixed
- **Saves that stop working (#126, reported by hj496126528-code; PR #168 by Jesswjj, with follow-ups)**: when the game's saving gets stuck, the co-op
  notices after about 25 seconds and frees it, so saving works again. Shared progress that arrives while the game is
  saving now waits for the save to end and is then written, instead of going in halfway through. Tested with a stuck save
  made by hand: what causes it for players is not known yet, so please keep reporting it.
- **Ball sockets on moving platforms in shrines (PR #169 by Jesswjj, with follow-ups)**: a ball lying in its socket stays
  still on the other player's screen instead of shaking up and down.
- **Shrine objects (PR #169)**: the host decides more clearly who moves a shared object, burning covers are passed on
  (this part was not tried in a game yet), and seesaws now move by themselves in each player's game.
- **Your partner's old picture stayed behind** when they teleported far away while standing in your view.
- **Mac split screen (#132, reported by emiyl)**: no strip of wallpaper beside the camera notch, and no shadow between the
  two halves. Tested on a Mac without a notch, not on one with it yet.

#### Known
- PRs #153 and #166 are not included.

## 0.7.1 (2026-12-22)

For Savage Wind 0.7.2-beta.1. **The co-op protocol is now 129: everyone in the room needs 0.7.1** (it does not connect to
0.7.0 or older). The co-op files are rebuilt once at the next start.

#### New
- **Hyrule Castle and Ganon (#159, reported by t8-bst)**: Ganon no longer stands still for up to 40 s while the game hands
  him from player to player; Dark Beast Ganon's glowing weak points open for both players, and he no longer turns flat
  and red on the other screen; a player who is dead or loading when the partner wins gets the ending scene once back.
- **With Shared progression on**, a castle Blight is skipped when your partner already freed its Divine Beast. With it
  off, each player's own progress counts, as before.
- **Metal mine carts are shared** (castle, Death Mountain): one player can ride while the other pulls with Magnesis.
- **Your partner is seen carrying the real orb, ice block, snowball or skeleton head** (PR #164 by Jesswjj).
- **Unstable connections (PR #165 by 6576576, with follow-ups)**: when a VPN or route starts dropping large packets
  mid-game, the partner comes back within seconds instead of staying gone, and what happened meanwhile still arrives.
- **Mac split screen covers the whole screen** (#132, reported by emiyl and slrgt). Not tried on a real Mac yet.

#### Fixed
- **The partner's arrow on the map and minimap was gone in 0.7.0, and Teleport to partner placed a stamp** (#167,
  reported by mrmraz24): both work again.
- **No minimap with Fill wide screens + HUD at edges in side-by-side split screen** (#167): it is back. The partner's
  minimap arrow now also follows HUD size, Minimap size and HUD at edges.
- **Iron boards, lamps and spike balls on chains in shrines** no longer jump around for the other player (reported by
  Jesswjj in PR #158, fixed another way).
- **Magnesis** takes a metal object over from the other player at once.
- **Live world in menus (PR #161 by Jesswjj, with follow-ups)**: food held from the pouch stays in Link's hands, and a hit
  while opening a chest no longer presses B several times.
- A jump attack onto a cart with your partner in it no longer throws everybody metres away.
- Safer leaving while voice chat is sending (PR #162) and safer spawning (PR #163), both by Jesswjj.

#### Known
- When your partner teleports far away while standing in your view, their old picture can stay there until you are near
  each other again (older than this version).
- PRs #153 and #166 are not included.

## 0.7.0 (2026-12-21)

For Savage Wind 0.7.2-beta.1. Everyone in the room needs co-op 0.7.0 and Savage Wind 0.7.2-beta.1: update normal
Savage Wind first and start it once; the co-op files are rebuilt once at the next start. Older co-op versions do
not start on Savage Wind 0.7.2, and 0.7.0 does not start on Savage Wind 0.7.1 (the game code library changed);
the co-op protocol stays 128.

#### New
- **Savage Wind 0.7.2-beta.1 support**, with its new settings and fixes: settings search, Save History, code mods
  and patches, Mirrored world, Finer ambient occlusion, Tilink Beats, inventory durability and Equip Set, and more.
  The co-op menus follow 0.7.2's new page list (Co-op settings is 18: Save History is 16, Search 17).
- **Enemies and animals in cutscenes and pause menus (PR #152 by kdsirius, with follow-ups)**: a local cutscene or
  true pause releases the AI of enemies and animals that side does not run, and the host runs a guest's enemies while
  the guest is in a menu and gives them back afterwards. A guest pausing no longer loses its enemies for 120 s
  (HANDFAIL).
- **Shrine boulders, hazards and breakables (PR #154 by kdsirius, with a follow-up)**: breakables are removed the
  game's own way and wait out map LOD swaps (no collisionless ghost meshes); rolling-boulder shrines stay in step
  between the players, and creeping barrels stay claimable from afar.
- **Game Over and save-load guard (PR #155 by 6576576)**: RELOADGUARD also covers Game Over Continue and
  save-manager loads, without arming falsely in revive-window mode.
- **Duplicate Korok seed fix (PR #156 by 6576576)**: a Korok already collected before a partner finds it no longer
  plays the find again or gives a second seed; newly found partner Koroks still appear.
- **Stal body reset flag** is now kept and passed to other players.

#### Fixed
- **Split screen + Fill wide screens (issue #157)**: the stamina wheel and names of items on the ground no longer
  flicker; fixed by the Savage Wind 0.7.2 base.

#### Notes
- PR #153 (boss/enemy combat stall recovery) is not included; it needs a rework and live testing.
- Not verified here: real online sessions, and the duplicate Korok fix on a save with uncollected Koroks.

## 0.6.9.6 (2026-12-21)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9 to 0.6.9.5. The co-op files are
rebuilt once at the next start. Follow-up to #146 (mods that change armor outfits as a look).

#### Fixed
- **A character mod that changes only armor models, used as a look**: its armor models did not get their loader room
  grown (the mod has no Pack folder), so equipping that armor crashed the game (`c0000005`). They are grown now.

#### Changed
- **Armor-only looks on the partner's screen**: the other player's game now uses the look's armor models for a partner
  whose look changes only armor models, instead of the plain Link armor. Not yet seen rendering in a real session:
  the game refused to create that armor piece in the minimal test overlay.

#### Checked
- With Zelda's Ballad as a look, a player who picks Link keeps the game's vanilla armor (two games on one PC). Not
  reproduced: a Link player seeing the mod's armor on their own character (report #146); see the issue for what to send.

## 0.6.9.5 (2026-12-20)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9 to 0.6.9.4. Both fixes are for rooms
with three or more players. The co-op files are not rebuilt. Found thanks to Jesswjj's report (#145).

#### Fixed
- **Two players far from the host fought different copies of the same enemy**: this happened when the host was in a busy
  place, such as a village, or had hit that enemy earlier and left. Now one of the two games controls the enemy and the
  other follows it. The host needs the new version.
- **No partner arrow for a far teammate**: past about 250 to 300 m, the arrow only pointed at the host (and, for the host,
  at one player). It now points at every teammate in the same area, at any distance. Each player who wants to see it needs
  the new version.

## 0.6.9.4 (2026-12-19)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9 to 0.6.9.3, but everyone should
update: a chest's item can be missed by a partner when the player opening the chest has an older version. The co-op files
are not rebuilt.

#### Fixed
- **Story rewards given twice**: both players got two of a reward from a shared story scene, such as two Zora Armors from
  King Dorephan. Each player now gets one. Pull request #144 by kdsirius.
- **Missing spirit orbs with "Shared progression"**: shrines that a partner finished before you joined, or before the
  option was turned on, counted as done for you without their spirit orbs. You now get one orb for each of them, less the
  orbs already spent on the hearts and stamina that are shared with them. Orbs already missing in an older save do not
  come back by themselves. Found thanks to Edo758.
- **A chest opened right after a story scene**: its item always goes to the partner with the chest.

## 0.6.9.3 (2026-12-19)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9, 0.6.9.1 and 0.6.9.2, but the
fixes work best when everyone updates. The co-op files are not rebuilt. The fixes come from 6576576's pull requests.

#### Fixed
- **Crash with three or more players (#125)**: since 0.6.3 the game lost a little memory on every frame when two or more
  partners were on screen, and closed when it ran out (about 10 minutes at 120 fps). Pull request #141.
- **Joining a partner in a Divine Beast (#114)**: the beast now shows on your map and you can travel there as soon as a
  partner is inside, also with "Shared progression" off. Pull request #142.
- **Boss of a Divine Beast missing for a partner (#124)**: more cases covered (a third player, shared cutscenes off, a
  refused start is tried again). Pull request #142.
- **Yiga traveller crash (#135, #136)**: more checks before a revealed Yiga is used. Pull request #140.
- **Saving (#126)**: the co-op waits with its own changes to your progress while the game is saving. Pull request #140.
- **Shrine count (#72)**: the count of finished shrines is repaired right after you leave a shrine, also in a co-op save
  played alone, and the DLC shrines are no longer counted. Pull request #139.
- **An extra spirit orb (#31)**: one more case of two orbs for one shrine. Pull request #139.

## 0.6.9.2 (2026-12-18)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9 and 0.6.9.1, but the fixes
work best when everyone updates. The co-op files are not rebuilt.

#### Fixed
- **Guardians follow only one player (#31)**: a Guardian stayed locked on the player whose game runs it, even when the
  partner was much closer. Now a Guardian Stalker or a rooted Guardian aims at the nearer player between its shots,
  and its laser hits the partner in their own game. Reported by Buzzina-dev.
- **An extra spirit orb after a shrine (#31)**: finishing a shrine together could give you two spirit orbs. Reported
  by Buzzina-dev.
- **Travelling merchants vanished and came back (#31)**: the partner's road travellers were copied too far away, where
  the game removes them, and copied again at once. Riders also showed up without their horse. Reported by Buzzina-dev.
- **A second horse followed you (#31)**: before a ride, a traveller's horse nearby could be sent instead of yours.
  Reported by Buzzina-dev.
- **Foxes and goats only on one screen (#31)**: the partner's animals are now copied close enough for the game to
  keep them. Reported by Buzzina-dev.

## 0.6.9.1 (2026-12-18)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.9 (128): it plays with 0.6.9. The co-op files are not
rebuilt.

#### Fixed
- **Rupees from your partner were lost after a save and load (#131)**: rupees the co-op added to your wallet (from
  a partner's chest, a quest's pay, or Shared rupees) showed in the game but were gone after saving and loading.
  Now they are saved like any other rupees. Reported by ForciHunter.

## 0.6.9 (2026-12-17)

For Savage Wind 0.7.1-beta.1. **New co-op protocol (128): every player must update**; 0.6.9 doesn't connect to
0.6.8 or older. The co-op files are not rebuilt.

#### New
- **Shrine keys are shared (#31)**: a small key from a chest in a shrine or a Divine Beast now also goes to a partner
  in the same shrine, so both can open the locked door. Reported by Buzzina-dev.
- **Your partner splashes in shallow water (#31)**: when they jump and land while standing in a lake or stream, their
  figure now makes the same splash and ring on the water as your own Link. Reported by Buzzina-dev.

#### Fixed
- **Guest crash when a disguised Yiga traveller reveals itself (#135, #136)**: if co-op removed the Yiga (or a death
  reload cleared the area) right as the traveller turned into it, the game crashed. Now the traveller just stays a
  traveller in that case. Reported by kdsirius.
- **Downed and revive (#134, #137)**: a downed player no longer slides away, the downed figure can't be walked through,
  reviving reaches a bit farther and retries, and with "Shared fate" a death sent right away is no longer ignored.
  Fixes sent by kdsirius.
- **An item from a cutscene each player plays on their own could be lost**: when your partner finished such a scene
  first (like the old man's talk on the Great Plateau that gives the trousers), the item it gave them didn't reach
  you. Now a close partner gets it.
- **Every Guardian in big Guardian areas is synced (#138)**: Akkala Citadel, Hyrule Castle and the Forgotten Temple
  have more than 6 Guardians shooting at once; the co-op now follows up to 32 lasers. Fix sent by kdsirius.

## 0.6.8 (2026-12-17)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.7 (127): it connects to 0.6.7, but both players should
update. The co-op files are not rebuilt.

#### New
- **macOS version (experimental, #132)**: `SavageWind-Coop-macos-arm64.zip` holds the **Savage Wind Co-op** app for
  Apple Silicon Macs (macOS 15 or newer), with online co-op, voice chat and split screen (two players, each in their
  own window, side by side). It needs normal Savage Wind 0.7.1-beta.1 for macOS set up first. **Not played on a real
  Mac yet** (it builds and starts on GitHub's Mac machines): Mac players, please report how it goes. Guide:
  docs/coop-macos.md.

#### Fixed
- **A Guardian or a Stal skeleton no longer changes hands in the middle of a fight (#133)**: when the player whose
  game doesn't run it hit it, it could still pass to that player's game while it was locked (a Guardian aiming its
  laser, a Stal body that fell apart), so the laser or the skeleton could reset or jump. Guardians also get a short
  grace while aiming, and a Guardian turret left by a partner is released properly. Fix sent by kdsirius.

## 0.6.7 (2026-12-16)

For Savage Wind 0.7.1-beta.1. **New co-op protocol (127): every player must update**; 0.6.7 doesn't connect to
0.6.6.1 or older. The first start rebuilds the co-op files once (a few minutes).

#### Fixed
- **Rupees from chests reach your partner (#131)**: a chest with rupees in it was shared as empty, so the partner got
  nothing and couldn't open their own copy either. Now a partner who was close gets the same rupees, like any other
  chest item. Rupees a quest pays when you hand it in (Wild Horses, Flown the Coop and the other paying side quests)
  are shared the same way. Not needed with "Share rupees" on (one wallet already).
- **Your partner's remote bomb blows up with the blue rune-bomb blast (#3)**: on your screen it went off like a red
  explosive barrel, with an orange fire blast that set the grass burning. Now it's the rune bomb's own blast and
  sound, and no fire.

## 0.6.6.1 (2026-12-16)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.6 (126): it still connects to 0.6.3.x up to 0.6.6, but
both players should update. The first start rebuilds the co-op files once (a few minutes).

#### Fixed
- **Second Wind's world was missing next to Zelda's Ballad or Linkle (discussion #15)**: the game ran, but Second
  Wind's anvils, its other map additions and its two new shrines were not there. The co-op setup skipped Second Wind's
  add-on content packs when a character mod was on. Tested with Second Wind + Zelda's Ballad + Linkle: the anvils are
  there for a player in Zelda's look and for a player as Link.
- **Linux: the launcher starts on atomic distros (Bazzite, Silverblue, Kinoite) (#130)**: it refused to start
  ("Linked data paths are not supported: /home"). Fix sent by Gatreh. Not tested on an atomic distro here.
- **Linux: the co-op files are no longer rebuilt at every start** (for the last few versions the launcher compared
  them against an old version mark).

## 0.6.6 (2026-12-16)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.5 (126): it still connects to 0.6.3.x, 0.6.4 and 0.6.5, but
both players should update. The first start rebuilds the co-op files once (a few minutes).

#### New
- **Second Wind in co-op, also with Linkle or Zelda's Ballad (discussion #15)**: Second Wind alone crashed a few
  seconds after start, and next to a character mod it stayed on the loading screen. Tested with the real mods: Second
  Wind alone, Second Wind + Zelda's Ballad, Second Wind + Linkle, and three players at once (Link, Linkle and Zelda),
  each seen in their own look.
- **Quests from your mods are shared**: with Shared progression on, the quests a mod adds (Second Wind's Save Ordon
  and its side quests, for example) reach your partner like the game's own quests, however far apart you are. Enemies,
  animals, chests and items a mod adds were already shared.
- **The partner wears Link's two belt pouches** (they were missing with every outfit).

#### Fixed
- **Host crash on a loading change, e.g. in a shrine elevator (#129)**: after the partner had drawn and put away
  weapons a number of times, the game could crash when the partner's figure was removed. Fixed.
- **The partner drawing or putting away a weapon without a shield (#122)**: the arm trailed by about 0.2 s, and in the
  fighting stance it was 27-39 cm off; it now follows within a few cm, as with a shield.
- **The co-op setup no longer changes SWMM+'s own files** while it builds the co-op files.

## 0.6.5 (2026-12-15)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.4 (126): it still connects to 0.6.3.x and 0.6.4, but both
players should update. The first start rebuilds the co-op files once (a few minutes).

#### New
- **The partner's feet on slopes (#122)**: on a slope or a rock the partner's feet now stand on the ground (the
  uphill leg bends, the downhill one stretches, the feet tilt with the ground) instead of one foot floating in the
  air or sinking in. Measured against your own Link on the same ground.
- **The partner in shallow water (#31)**: when your partner walks through a lake or a stream, you now see the water
  around their legs (the ripples and splashes), also at the shallow edge; before, it only showed while they swam.

#### Fixed
- **The partner drawing and sheathing weapons, more (#122)**: the partner's arm no longer slides from the hip to the
  back over several frames when they put a weapon away; a draw pressed during a sheathe now plays the same way on
  your screen (also in the fighting stance and while walking); a partner without a shield no longer makes the shield
  motion in the fighting stance.
- **The partner's weapon, shield and bow stay in their hands (#122)**: they used to trail the hand by one frame, which
  showed as the weapon jumping (up to about a metre) at the start of a draw or a sheathe. The game itself now holds
  them on the hand.
- **The partner's Sheikah Slate stays on the hip**: when the partner put a weapon away in the fighting stance, their
  Slate swung around with the chest; it now stays where it hangs on the hip, and swings with the hips as yours does.
- **The partner's chest strap**: a partner without a shirt now wears Link's chest strap (the one that holds the
  weapons on his back), as in single player.
- **Big world mods packed by SWMM+ (like Second Wind) load in co-op**: the setup left out the parts of the mod that
  SWMM+ puts inside the game's pack files, and the game crashed while loading (discussion #15). With no character mod
  on, the mod now comes exactly as SWMM+ built it for single player.

#### Improved
- **Chinese menus (Simplified and Traditional)**: clearer words for creating and joining a room and for the host and
  guest, the Direct and Steam connection hints are back, and the newer split-screen, HUD and connection texts are
  translated. Thanks to h4ji (PR #127).

## 0.6.4 (2026-12-14)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.3 (126): it still connects to 0.6.3.x, but both players
should update. The first start rebuilds the co-op files once (a few minutes).

#### New
- **Split screen in two windows (#121, #123)**: Options > Co-op > Split screen > **Split-screen windows**: One window
  (as before), **Two windows** (each player's game in its own window, side by side) or **Two screens** (player 2 on a
  second monitor). If one window stutters while it is focused (seen on an AMD laptop), try Two windows. Two real
  monitors were not tested (only one here).
- **Choose player 1's controller (#120)**: Split screen > **Player 1 controller**: Auto or controller 1-4.

#### Fixed
- **Freeze on the road to Zora's Domain (#22)**: when a Zora called you over, both players could get stuck for good
  (camera and jump still worked). The co-op took over that Zora's movement for a moment in the middle of its own
  scene, and the scene waited for it forever. Now nobody near you is taken over while any scene or talk runs in
  your game.
- **Waterblight Ganon missing for player 2 (#124)**: a player who came into Vah Ruta after the terminals were done
  (split screen's player 2 with an older save, or after rejoining) still had terminals left in their own game, so the
  boss never appeared for them and the screen went black after its intro. Players in the same Divine Beast now catch
  each other up on the terminals, and a player who joins during the boss fight gets the boss's intro and the boss.
  Tested in Vah Ruta; the other three beasts use the same code but were not tested.
- **Linkle's Umbrella Glider (#119)**: the look option's umbrella and its one-handed glide show again.
- **The partner drawing and sheathing weapons (#122)**: the partner's arm now follows the same path as yours when a
  sword, two-handed sword or spear is drawn or put away (also from the fighting stance and while walking), without
  the old blend, and their moves show sooner on your screen. The Korok Leaf sits in the partner's hand, and weapons
  go to their back while they look at the Sheikah Slate.

## 0.6.3.2 (2026-12-13)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.3 (126): it still connects to 0.6.3 and 0.6.3.1, but both
players should update.

#### Fixed
- **Guest crash near cut trees (#117, "read at 0x694")**: when a tree is cut the game makes a stump and a trunk and
  then takes them; if one of them was not usable it carried on with an empty pointer and crashed. The co-op makes and
  removes stumps and trunks for shared trees, so this could happen in co-op. A stump or trunk that isn't usable is now
  skipped (at worst a tree without a stump) instead of crashing. Tested by breaking a stump on purpose: without the
  fix the game crashed exactly like the report, with it the game kept running. What breaks a stump in normal play
  is not known yet.

## 0.6.3.1 (2026-12-13)

For Savage Wind 0.7.1-beta.1. Same co-op protocol as 0.6.3 (126): it still connects to 0.6.3, but both players
should update to get every fix.

#### Fixed
- **Crash when a disguised Yiga reveals itself (#118)**: the reveal scene was shared, so the other player was pulled
  to it and crashed. Each player now sees their own reveal. We could not make a Yiga reveal itself in a test, so this
  is checked from the logs only.
- **Guest crash near Yiga (#117)**: the guest no longer deletes its own Yiga when the host has one nearby; that
  deletion is the most likely cause of the crash. Not reproduced.
- **The partner's paraglider was extremely loud (#118)**: its wind loop is off; the open and close sounds stay.
- **A stamina vessel from your partner was lost after saving and loading (#118)**: it is now saved like hearts.
- **Towers could be activated again (#118)**: a tower your partner activated far away now counts as used for you
  too; its scene doesn't play again. This also repairs saves from 0.6.2 and 0.6.3 (the next time you play).
- **Hestu's Maracas stayed in your bag (#118)**: when your partner gives them back to Hestu, yours go too.
- **A quest timer stuck on screen (#118, "Wild Horses" at Dueling Peaks Stable)**: when your partner finishes the
  challenge while yours runs, your timer now ends by itself first, then the quest completes.
- **Map pins moved or disappeared (#118)**: the game has one pin per colour, so your partner's pin moved yours;
  your own pin now stays, and the partner's star on the map no longer hides your stamps.
- **Enemy health bars with extra enemy life (#118)**: the bar now shows from the first hit.
- **Cuccos you carry (#118)**: a Cucco the other game ran pulled you back while you carried it (slow, and you could
  vanish while gliding with it). A Cucco you pick up is now yours while you hold it.
- **An extra Korok seed when both players stood at the Korok (#118)**: the partner's seed now waits for your own
  "You found me!" scene, which gives yours. Not reproduced in a test.

## 0.6.3 (2026-12-13)

For Savage Wind 0.7.1-beta.1. **Everyone in the room needs 0.6.3**: co-op protocol 126, so it doesn't connect to 0.6.2
or older. Everyone's co-op files are rebuilt once at the next start (new partner sounds).

#### Added
- **You hear more of your partner (#112)**: their bow (drawing, shooting), shield blocks and parries, paraglider (open,
  close, the wind while gliding), climbing grabs, item pickups, remote bombs (appearing, the hum while held), Magnesis
  (grab, moving, release) and eating. On split screen with "shared speakers" most of these were silent while you were
  close together. Checked through the game's sound log in tests; not listened to in a real game yet.
- **Your partner's sword swings show their white blade trail (#112)**: before, only charged attacks did. Spear
  thrusts show their thrust streak too, and trails fade out instead of vanishing.
- **Divine Beasts with Shared progression (#114)**: a beast one of you boards shows on the other's map, and its
  travel point works for them.
- **Chests in Live World (#113)**: with "Live world in menus", opening a chest no longer freezes the enemies; a hit
  during the opening follows "Hits in menus".

#### Fixed
- **Crash with the Fierce Deity mask in a tunic colour (#99, #115)**: the game crashed while showing the partner in
  the Fierce Deity mask or set with a dyed tunic. Both reports were this bug.
- **The partner's strong hits now knock enemies down on your screen too (#111)**: a spin or jump attack on an enemy
  the other game runs only played a small flinch there. And on the hitter's own screen, a knock-down no longer stands
  the enemy up for a moment before it falls.
- **Enemies getting up after the partner knocked them down (#111)**: less shaking ("jiggle") on the other screen. It
  looks right in our tests, but it is not 100% gone.
- **The partner's hair when she is tired (#104, #111)**: with a long-hair look (Zelda), the hair stays on her head and
  neck during the exhausted animation and hangs down when she bends over. It looks right in our tests, but may still
  be slightly off in some poses.
- **An enemy's dropped club or weapon lies in the same place for both players (#111)**: before, each game threw it
  somewhere else, or the partner's copy of the enemy kept holding nothing.
- **The partner's quiver sits right on their back (#111)**: it tilted and stuck out.
- **The partner's no-weapon draw (#111)**: pressing the bow button with no bow now shows the reach for the bow on the
  partner, not the sword-button motion, and quick repeated presses all show.
- **The partner's water splash (#112)**: it now shows, and at the right size for the jump.
- **The Plateau tutorial with Zelda's voice (#111)**: a player who was in the pause menu while the partner saw it now
  still gets it.
- **The partner's voice no longer plays while your pause menu, map or weapon wheel is open (#116).**

## 0.6.2 (2026-12-11)

For Savage Wind 0.7.1-beta.1. Same co-op protocol (125), so it can play with 0.6.0 and 0.6.1, but the fixes only work on
the side that has 0.6.2: update everyone.

#### Changed
- **Sheikah Towers no longer need both players with Shared progression on (#110)**: one of you can start a tower while the
  other is far away; the far player gets the map region and the tower without the scene. Close together (about 20 m) you
  still see it together. The first tower, on the Great Plateau, still waits for everyone, and so do all towers with Shared
  progression off.

#### Fixed
- **Extra Spirit Orb after a shrine (#110)**: finishing a shrine together could give one player a second orb.
- **Stamina and heart upgrades lost after dying (#110)**: with Shared progression on, a death loads an older save; upgrades
  got since that save now come back, and the orbs paid for them stay paid.
- **Enemies with half their life after a reload (#110)**: with extra enemy life on, an enemy that loaded again (after a
  death or a trip away) could have about half its life on one screen, and the partner's hits did nothing there.
- **Enemies stuck in one move (#110)**: an enemy that stays frozen after it changes hands between the two games is now
  freed. Not confirmed: we saw the freeze in a player's log but could not make it happen here.

## 0.6.1 (2026-12-11)

For Savage Wind 0.7.1-beta.1, like 0.6.0. Same co-op protocol (125), so it can play with 0.6.0, but the fixes only work on
the side that has 0.6.1: update everyone.

#### Fixed
- **Koroks come out for your partner more reliably**: after one of you solves a Korok puzzle, the others close by now see
  the Korok for race goals, flower trails, targets, sparkles and rocks too. Before, it often stayed hidden (the
  seed was shared all the same). Everyone still gets exactly one seed.
- **Hide-and-seek Koroks show up for your partner too (#31)**: when one of you catches an invisible running Korok, the
  others see a Korok pop up at that spot for a few seconds, also when they get there later.

## 0.6.0 (2026-12-10)

**Needs Savage Wind 0.7.1-beta.1, and everyone in the room needs 0.6.0** (co-op protocol 125; it doesn't connect to
0.5.8.2 or older). Update normal Savage Wind first and start it once; then start the co-op, which offers this update by
itself. Older co-op versions don't start on Savage Wind 0.7.1. Everyone's co-op files are rebuilt once at the next start.

#### New
- **Savage Wind 0.7.1-beta.1 support (#108)**, with its new settings and fixes.
- **Cut trees are shared** (PR #106 by Witredd): a tree one player cut stays cut for the others, also when they get there
  later, and grows back for everyone. Its logs, fruit and drops are shared too.
- **Killed enemies fall the same way on both screens (#104)**: the body follows the other game's, bone by bone, instead of
  dropping on the spot, flipping or sitting up. Knock-downs are copied the same way.
- **Shared progression reaches further**:
  - quest steps and Captured Memories count for everyone at any distance (#103). Steps done while you are not connected
    are not caught up;
  - a shrine or lab one player opened can be traveled to by the others, at any distance (#103);
  - Remote Bomb+, Stasis+ and Sheikah Sensor+ bought by one player reach the others, also those bought before you
    connected. Only the buyer pays (#109).
- **A Korok your partner found while you were far away appears when you get there (#31)**. Hide-and-seek Koroks are still
  not shown to the partner.

#### Fixed
- **You can split up for the four Great Plateau shrines (#107, #82)**: with Shared progression on, the old man now appears
  for everyone, not only for the player who did the shrine in person.
- **Shared inventory: a Game Over no longer deletes items for both players**, and the same armor no longer doubles when
  both games give it at about the same time (a possible cause of #102).
- **The partner's weapons (#105)**: draws no longer play twice or show the wrong animation; a sword without a shield is
  drawn properly; spears and two-handed weapons show on the back; weapons and bows are held right when standing still;
  the quiver and the arrow in the hand show.
- **The partner froze in a hanging pose at the top of a climb (#104)**: the pull-up now plays every time.
- **A chest floating in a river spun and jumped around (#31)**. It should help other floating things too; rafts are
  unchanged.
- **A second horse followed a merchant on horseback (#31)**.
- **A game could close after the host loaded a save (#31)**: likely fixed. We found a probable cause in a player's log but
  could not make the crash happen here. If it still happens, please send the log.
- **Character mods**: Zelda's hair no longer sticks out stiffly (#104); Zelda speaks with her own voice when she is not the
  top mod in SWMM; a character mod no longer brings its own cutscenes and voices into the game (#104); Linkle no longer
  hangs the loading screen when Zelda's Ballad & More is installed too, nor shows her stretched paraglider while sprinting.
- **The scraping sound next to walls and slopes (#104)**, made by the partner's invisible body.
- The settings menu's sidebar scrolls to the open page in a low window (Co-op was cut off at 720p).

## 0.5.8.2 (2026-12-09)

Same co-op protocol as 0.5.6 to 0.5.8.1 (123), so they play together. Everyone's co-op files are rebuilt once at the
next start.

#### Fixed
- **The game closed on the title screen for the player playing as plain Link (#98)**, with a character mod (Zelda's
  Ballad & More) and a small world mod that SWMM+ keeps packed (Better Link House), since 0.5.7.2. The co-op took
  SWMM's packed copy of the world mod, could not find its files, and fell back to SWMM's whole merged mod folder,
  which also carries the character mod's title screen and boot files. Now it uses the readable copy SWMM+ keeps (as
  0.5.7.1 did), and that fallback never brings boot, title or player files when there is a character mod.
- **SWMM+ mods were silently left out on every start for players whose Windows user name has non-ASCII characters
  (#101)**, e.g. a Chinese name: the launcher could not open SWMM+'s folders through `%APPDATA%`, decided SWMM+ was not
  installed and rebuilt the co-op files without the mods. It now falls back to the folder Windows reports and to
  SWMM+'s storage folder, and the setup log says so (or warns) instead of failing silently.
- **The partner's bow draw looked like a sword draw (#95)**: the game picks the bow / spear / two-hander version of
  the draw on its first frame, and the partner's weapon sometimes arrived a moment later. The draw now starts again
  with the right weapon.
- **The in-game Problem report now includes the co-op setup log** (`Co-op\local\overlay-setup.log`: which files the
  co-op took from each mod), and every way of starting the co-op writes it there.

#### New
- **Split screen: one set of settings for all players (#100)**. New row on the Split screen page, *Same settings for
  all players* (on): each time split screen starts, the other players get player 1's settings (graphics, display,
  HUD, game rules), so you change them once. Each player keeps their own name, look, controls and sound.

## 0.5.8.1 (2026-12-09)

Same co-op protocol as 0.5.6 to 0.5.8 (123), so they play together; the pouch sharing below needs 0.5.8.1 on every
player's PC (older versions ignore it).

#### Fixed
- **Hestu's pouch upgrades did not reach the other players, but the Korok Seeds were shared (#97)**: with Shared
  progression on, a weapon, bow or shield slot bought by one player is now added for everyone, like hearts and
  stamina, and a new partner gets the larger pouch. With Shared inventory off, the other players pay the seeds too
  (as at a Goddess Statue), so nobody gets a free slot.

## 0.5.8 (2026-12-09)

Same co-op protocol as 0.5.6 and 0.5.7.x (123), so they play together, but the enemy fixes work best when both
players have 0.5.8. Players with a character mod get their co-op files rebuilt once at the next start.

#### Fixed
- **An enemy was dead on one screen and still alive, dark and standing on the other (#95)**: after a knock-down the
  two games could disagree on its life by one, so the killing hit did not kill it in the other game, and the enemy
  could even be handed to the dead copy and woken out of its death. Both games now agree, and a kill is a kill on
  both screens.
- **The other player's enemy stood still under your hits, then teleported when it got up (#95)**: it now flinches on
  every hit, stays down until it is up in both games, and slides into place instead of jumping.
- **The partner's "no weapon" face and voice played again every time a menu closed (#95)**: it plays once now.
- **The partner's sheathe sometimes restarted on the upper body (#95)**.
- **With several character mods in one SWMM+ profile, every look got the top mod's voice and animations** (e.g. both
  Zelda's Ballad looks spoke and moved like Linkle): each look now keeps its own; the top mod's are used only for it.

#### New
- **Character mod item icons (#96)**: a character mod's icons of the armor and clothes you wear (Zelda's Ballad has
  784, showing her wearing them) are now shown to that look's player, while other players keep the normal ones. Icons
  that come with a mod option's weapons (Linkle's Royal Weapons) are shown to everyone, like the weapons.

## 0.5.7.2 (2026-12-08)

Same co-op protocol as 0.5.6, 0.5.7 and 0.5.7.1 (123), so they play together. **Recommended for everyone who uses a
character mod**, above all Linkle; the co-op files are rebuilt once at the next start.

#### Fixed
- **With Linkle installed, a player who plays as Link crashed on the title screen at every start (#31)**: the co-op
  files gave the game's title pack the size of Linkle's, which is smaller, so the game's own pack no longer fit. The
  Linkle player was fine, which is why it worked on one PC and not the other.
- **Zelda's Ballad (Unofficial Standalone Port) 1.2 with the Shield Fix and Replacement Animations options stayed on
  the loading screen, or crashed at boot (discussion #15)**: the options' new models and her hair's cloth now get
  their files and the room they need. Her partner figure now plays her own walk and idle, and her hair shows at once.
- **Epona Equipment Unlock and other SWMM+ mods that change only a few event files (#89)**: their files are now taken
  from SWMM+ by themselves, instead of falling back to the whole merged mod folder.
- **Linkle with Zelda's Ballad in one SWMM+ profile**: Linkle's partner figure kept Link's animations; it now plays
  hers.

## 0.5.7.1 (2026-12-08)

Same co-op protocol as 0.5.6 and 0.5.7 (123), so they play together. Recommended for everyone who uses a character
mod from SWMM+ with ticked options; the co-op files are rebuilt once at the next start.

#### Fixed
- **A character mod's ticked SWMM+ options did nothing when SWMM+ keeps the mod packed (discussion #15)**, e.g. the
  Shield Fix and Replacement Animations options of Zelda's Ballad (Unofficial Standalone Port). Only the options'
  models were used. Their other files (Shield Fix's 33 shields, an option's animation files) now come from SWMM+'s
  converted copy, with SWMM+'s own sizes.

## 0.5.7 (2026-12-08)

Same co-op protocol as 0.5.6 (123), so 0.5.7 plays with 0.5.6. Updating is recommended for everyone who uses a
character mod from SWMM+; the co-op files are rebuilt once at the next start.

#### Fixed
- **0.5.6 crashed while loading the world with a character mod that SWMM+ keeps packed (discussion #15)**, e.g.
  Zelda's Ballad (Unofficial Standalone Port): 0.5.6 takes her armor files from SWMM+'s converted copy, but not
  SWMM+'s sizes for them, so a file the game doesn't know got no room and the game crashed. Those files now get
  SWMM+'s own sizes.

## 0.5.6 (2026-12-08)

**Both players must update**: co-op protocol 123, so 0.5.6 does not play with 0.5.5 or older. With 0.5.1 or newer
installed, the launcher offers this update by itself. The co-op files are rebuilt once at the next start, and mods
from SWMM+ are unpacked once more.

#### Fixed
- **Shared cutscenes showed a different camera to the player who did not start them (#91)**: the other player's Link
  is now put on the first player's spot and the scene starts from the same place, so both see the same shot.
- **The partner's weapon draw / sheathe moved only their shoulder (#91)**: the whole upper body plays it now.
- **An enemy knocked flat by one player stayed standing on the other screen (#91)**: it now falls and gets up on both.
- **The partner's landings, jumps and wall bumps sounded like scraping metal (#91)**: their body is no longer metal.
- **Two chests side by side, opened by both players at once (#91)**: each player's chest now counts for the other.
- **The weapon wheel opened right after a hit (#91)**: any hit now holds the wheel and +/- back for 1.5 s (Live world).
- **Host saves for everyone (#90)**: the guest's Load screen can no longer load a save by a fast click, and the host's
  death no longer reloads every player.
- **A partner's name tag showed twice or flickered (#31)**: the tag now follows the camera you actually see.
- **Big enemies slid along without walking on the other player's screen (#92)**: Lynels and Hinoxes now walk, gallop
  and turn on both screens (their walk was never sent, and a Lynel's legs kept their last pose).
- **Kam Urog shrine (#92)**: the always-turning floor is now in step for both players (it drifted apart, and the
  things on it disagreed).
- **Zelda's Ballad from SWMM+ moved and sounded like Link (discussion #15)**: a character mod that SWMM+ keeps
  packed now keeps its animations and voice when it is the top character mod in the SWMM+ list. This is
  likely also why Linkle sounded like Link (#93).
- **A character mod's ticked SWMM+ options that change the world now work (discussion #15)**, e.g. the Shield Fix
  option of Zelda's Ballad (Unofficial Standalone Port), which fixes how 33 shields sit on her. Before, only the
  options' look files were used. Your co-op files rebuild once.

#### New
- **Elemental weapons (#92)**: the fire, ice and lightning on your partner's Flameblade, Frostblade and Thunderblade
  (and the elemental claymores and spears) now show on your screen while they hold it, and go out when they put it away.
- **Ping a spot (#87)**: look through the Sheikah Slate scope and press ZL (right click): the other players in the
  same area see a marker there for 30 s, with your name and the distance, an arrow when it is off screen, and a
  stamp on the map. ZL again near it removes it. Never saved.

## 0.5.5 (2026-12-08)

Same co-op protocol as 0.5.4 (119), so 0.5.5 plays with 0.5.4. Updating is still recommended for everyone. With
0.5.1 or newer installed, the launcher offers this update by itself. With mods installed, the co-op files are rebuilt
once at the next start.

#### Fixed
- **A big texture pack was treated as a character mod (#88)**: a mod with hundreds of models, only a few of them Link
  or armor (like an HD texture pack), made the setup build a character look from it: a long build, a lot of memory
  and disk, and its world textures left out. Such mods now count as world mods; character mods are still recognised.
- **A crash at start with a small SWMM world mod beside a character mod (#89)**: a world mod that SWMM keeps packed
  (for example Horse's Ancient Gear Revisited or Epona Equipment Unlock) brought in SWMM's whole merged mod folder,
  including the character mods' text, icons and boot files. Now only that mod's own files are taken from it, and the
  setup log lists them.
- **After loading the host's save, an enemy killed since that save died again at once (#85)**: with Host saves for
  everyone on, loading a save now brings back every enemy that save has alive, in both games.
- **After the host's load, an enemy you had provoked did not go back to its place (#85)**: right after the load the host
  handed it to a guest whose game had not loaded yet. The host now keeps every enemy until all players have loaded.
- **The electric shock sound kept playing on the partner's Link (#31)**: the buzz now stops with the sparks.
- **Goddess Statue trades (#54, with Shared progression on)**: buying a heart or stamina gave the upgrade to both players
  but took the 4 orbs from the buyer only. Now both players pay.
- **Options > Co-op > Rules > Extra enemies** now reads Off / x2 / x3 / x4 (it said "1/2/3 more", which read like a total).

## 0.5.4 (2026-12-07)

**Both players must update**: co-op protocol 119, so 0.5.4 does not play with 0.5.3 or older. With 0.5.1 or newer
installed, the launcher offers this update by itself. The co-op files are not rebuilt this time.

#### New
- **Host saves for everyone (#85, idea by FairoxSama)**: a host option (Options > Co-op > Rules, Off by default).
  When the host saves, every guest saves at the same moment; when the host loads a save, every guest loads the one
  made at that moment. Guests can't save or load on their own while it is on. Each player keeps their own save files.
- **New-item pop-up keeps the world running (#84, idea by FairoxSama)**: with Live world in menus on, the picture and
  text after picking up a new kind of item no longer freeze the world; it still waits for A, and a hit closes it.
- **Shrines and towers found are shared (#82, with Shared progression on)**: a shrine or tower one player finds now shows
  on the other player's map too.
- **Co-op button on the title screen with the DLC installed**: it sits under Options (the title's Achievements button
  is left out then; Achievements stays in Options).

#### Fixed
- **The weapon wheel reopened right after a hit (#86)**: holding the D-pad when a hit closed the wheel opened it again
  at once. After a hit, + / - / the D-pad now do nothing until you let go (and a moment has passed).
- **Lightning on a sword lying on the ground was seen by one player only (#31)**: the sparks and the strike now show
  for both players.
- **Lightning striking a player's own sword or shield was seen only by that player (#31)**: the partner now sees the
  bolt hit you too.
- **Split screen side by side: item names floated out of their box for player 2**.
- **A rare crash near Bokoblin camps**: the co-op could give an enemy its weapon while the game was still creating it.

## 0.5.3 (2026-12-07)

Plays with 0.5.2, 0.5.1, 0.5.0 and 0.4.3 (same co-op protocol 117). With 0.5.1 or newer installed, the launcher offers
this update by itself. The first launch rebuilds the co-op files once (a few minutes).

#### Fixed
- **Enemies kept their lost health after loading a save (#80)**: the enemies went back to where they started, but
  with the damage dealt before the load. A save load now forgets that damage, yours and your partner's. If only one
  of you loads, the other still sees the enemy as it was in their own game.
- **A hit with a page of the pause menu open (#80)**: with Live world and "hits close menus", a hit while Load game,
  Options or another page was open only went back to the pause menu, and the hit landed only after you closed it.
  The whole menu now closes and the hit lands right away.
- **Crash when equipping some armour with a character look (#77)**: e.g. Linkle with the Phantom Ganon Skull. Linkle's
  version of the skull uses the Climbing Headgear's cloth, a bit bigger than the game's own, and the co-op files kept
  the game's smaller memory budget for it. Such files now get a big enough budget.

## 0.5.2 (2026-12-06)

Plays with 0.5.1, 0.5.0 and 0.4.3 (same co-op protocol 117). With 0.5.1 installed, the launcher offers this update by
itself.

#### Fixed
- **Character mods installed only through SWMM were not offered as looks (#78)**: when SWMM keeps only its own packed
  copy of a mod (no original package left in `SWMM/tmp`), the setup now reads that copy (with the dictionary from your
  own SWMM install, nothing to download) and registers the character. Tested with Linkle and both Zelda's Ballad
  versions, two players, Fierce Deity and the Lobster set worn and swapped. The first setup with such mods takes a few
  minutes longer.
- **SWMM picked a mod's temporary archive over the installed one (#79)**: the package whose name matches the mod best
  now wins, and only then the bigger one.
- **SWMM world mods on their own (e.g. only the HD Texture Pack) were dropped (#69)**: they are applied again.
- **Shock sparks stayed on the other player's character (#31)**: after one electric shock the partner kept sparking
  on your screen. The sparks now stop when the shock ends.
- **Split screen: the picture behind the weapon wheel looked stretched** (a shifted, enlarged second copy of the
  screen, two rows of hearts). The wheel's soft copy of the world is laid out for a 16:9 screen; in a split-screen
  half it is now hidden while the world shows live behind the wheel.
- **Split screen: light strips above and below the weapon wheel**: the dark shade behind the wheel is a square
  made for 16:9 and covered only the middle of a split-screen half. It now reaches the top and bottom.
- **A short black flicker when the weapon wheel opens (#74)**, and a stale picture fading over the world when it
  closes: the wheel now hands over from the game's own still picture to the live world without black frames, and
  the still picture no longer reappears while the wheel fades out.
- **SWMM slim mods such as the HD Texture Pack (#69)**: their files are packed in a form only SWMM reads; the setup
  copied them in as they were, so the HD textures never showed (and save loading crashed beside Linkle). Such a mod
  now comes from SWMM's own merged copy, where SWMM converted the files. Note: the free HD pack on Nexus is outdated
  and crashes Savage Wind even without co-op; v1.1 works.

## 0.5.1 (2026-12-06)

**Update by hand this once:** download the zip and extract its `Co-op` folder over your old one (your saves and
settings stay). The auto-update in 0.4.x and 0.5.0 can't download from GitHub any more; 0.5.1 fixes that for the next
updates. Plays with 0.5.0 and 0.4.3 (same co-op protocol 117).

#### Fixed
- **Auto-update failed with "Could not download the update verification hash" (#69)**: GitHub's download links got
  longer than the updater accepted. Tested: updating from the real GitHub release works again.
- **Setup failed with "Invalid SARC magic" with some SWMM mods (#69, the HD Texture Pack)**: SWMM's new slim packages
  can contain tiny compressed placeholder files named like game packs (`Pack/TitleBG.pack`). The setup now skips such a
  file with a warning naming it (the game's own pack is used) instead of stopping. Thanks to @IhasPeanut for finding
  the exact files.

## 0.5.0 (2026-12-06)

**Needs Savage Wind 0.7.0-beta.1.** Plays with 0.4.3 (same co-op protocol 117), but everyone should update: Steam
joining and some fixes below need both players on 0.5.0.

#### New
- **Steam joining works (#29)**: on two real PCs the host never got Steam's request, so a guest could not join. Now
  the guest's Steam status says whom it wants to join and the host accepts friends who ask. Tested on a real online
  session between two PCs. Both players need 0.5.0.
- **Stop hosting**: as host, Options > Co-op > Leave co-op no longer restarts the game; you keep playing alone and can
  host again. Guests still restart.
- **The world stays live behind the weapon / rune wheel (Live world in menus)**: the wheel showed a frozen picture of
  the world; now you see the world move behind it (softened by the game's own blur). `SAVAGEWIND_COOP_LWBGWHEEL=0`:
  the frozen picture.
- **Lightning at the guest (#31)**: only the host's game decided where lightning strikes, so a guest with metal gear
  was never targeted, and a guest far from the host got none. Now a strike the guest's game aims at the guest (or any
  strike when the host is far away) happens and the host sees it too. `SAVAGEWIND_COOP_GUESTBOLT=0`: as before.
- **Extra enemies (#54, experimental)**: a host setting in Options > Co-op > Rules (Off / 1 / 2 / 3 more, off by
  default). Bokoblins, Moblins, Lizalfos, Chuchus and Keese near the host come with that many more of their kind,
  for a harder fight with more players, near the host and near partners who are not too far from the host
  (about 150 m). Only the host's setting counts. The extra enemies carry the same weapons as the one they copy
  (`SAVAGEWIND_COOP_EXTRAWEAPON=0`: empty-handed).
- **The world stays live behind the pause menu too (Live world in menus)**: the background behind the inventory and
  menus now shows the running world (blurred, like the game's own), not a frozen picture: you see the day turn,
  enemies coming, your partner moving. `SAVAGEWIND_COOP_LWBG=0`: the frozen picture, as before; `=2`: sharp.

#### Fixed
- **SWMM mods still crashed co-op at startup (#69)**: with SWMM 0.2.6 the setup looked for each mod's package only in
  SWMM's `tmp` folder, which can be empty; the original `.zip` stays in SWMM's `mods` folder. The setup now also looks
  there (for a mod with nothing in `tmp`), so no copying by hand. Thanks to @IhasPeanut.
- **Split screen: player 2's item names floated out of their box when the camera moved (#31)** (with Wide view on):
  the name's text and its dark box were placed differently on a game that starts on a wide window. Thanks to
  @Buzzina-dev.
- **The guest's game could crash in a thunderstorm**: a lightning strike the co-op code cancelled left a bad pointer
  behind.
- **The two players' clocks could differ by a few seconds**: the guest now corrects at half a game minute (about half a
  real second) and counts the time the update took to arrive. `SAVAGEWIND_COOP_TIMEDRIFT=<game minutes>`.
- **A skeleton's head "teleporting" on your partner's screen after it falls off**: both games throw the head their
  own way for a moment; it then jumped to where the other game's head was. Now it rolls over there.
  `SAVAGEWIND_COOP_SKULLGLIDE=0`: as before.
- **A partner standing behind your own Link looked like a white ghost with the player outline on (#73)**: your own
  Link no longer counts as something your partner is "hidden" behind, and the see-through fill for a partner who is
  really hidden is fainter and in their colour (a soft blue when they have none), not white. Thanks to @kriemhild3ds.
  `SAVAGEWIND_COOP_OUTLINE_OWNCOVER=1`: your Link hides your partner like a wall, as before.
- **Lynels standing still and never attacking (#34)**: the co-op code pointed a Lynel at the partner, which its AI
  can't handle, so it only looked around. Now a Lynel fights the player whose game runs it (the nearer one), like
  Guardians. `SAVAGEWIND_COOP_LYNELAIM=0`: as before.
- **Enemies fighting you in a big camp could freeze or drift on your partner's screen (#33)**: each game sends its
  partner up to 16 enemies, nearest first, so nearer idle ones could push a fighting one out. Fighting enemies now go
  first. From PR #56 by @ryanharbaoui24-svg, thank you! `SAVAGEWIND_COOP_FIGHTFIRST=0`: as before.
- **Link missing from the inventory screen with Live world in menus on (#74)**: the menu's picture of Link is back,
  and the world still keeps running. Thanks to @FairoxSama for the report. `SAVAGEWIND_COOP_LWMENULINK=0`: as before.
- **A Guardian's red targeting laser could stay hanging in the air on your partner's screen (#34)**: it now goes away
  and comes back once it points somewhere sensible. Not reproduced here (a fix from reading the code).
  `SAVAGEWIND_COOP_BEAMODDSTOP=0`: as before.
- **Reply choices off the screen with Dialogue text size 150 % (#73)**: in a split-screen half the answers you pick
  in a conversation were pushed past the right edge; now the conversation fits (at most 144 %). Thanks to
  @kriemhild3ds. `SAVAGEWIND_TALK_FIT=0`: as before.
- **Skeletons (Stalkoblins) stuck dying (#31)**: a skeleton body could stand frozen in its "falling apart" pose for
  minutes and ignore every hit. One stuck like that for 8 s now dies normally. `SAVAGEWIND_COOP_STALDEADWAIT=0`: as before.

## 0.4.3 (2026-12-05)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.4.3** (co-op protocol 117; it does not connect to
0.4.2 or older).

#### New
- **Live world in menus (#70, #63, #41)**: a new setting (Options > Co-op > Rules, the host's choice for
  every player, off by default; co-op protocol 117, so everyone needs the new version). When on, your world keeps
  running while your pause menu, map or weapon wheel is open: enemies keep moving and can hit you, so pausing is no
  escape in a fight, and your partner no longer sees your enemies stand frozen.
  An enemy's hit while your menu is open closes it and you take the hit (the game alone would let it pass); the
  host can turn that off with **Hits in menus** (right below it; then nobody can be hurt in a menu). Other pauses (saving, loading, pop-ups) are unchanged. Thanks to
  @ryanharbaoui24-svg, whose PR #64 started this. `SAVAGEWIND_COOP_LIVEWORLD=0/1` overrides the setting;
  `SAVAGEWIND_COOP_LWHITCLOSE=0` keeps the menu open when hit.

#### Fixed
- **The old man on the plateau would not give the paraglider (#72)**: he counts finished shrines with his own
  counter, which only goes up during the monk's blessing at the end of a shrine. A shrine your partner finished while
  you were outside turned blue for you but did not count, so he kept saying one shrine was missing. The mod now
  raises that counter to your finished shrines whenever you are in the overworld; affected saves are fixed on load.
  `SAVAGEWIND_COOP_SHRINECOUNT=0`: off.
- **Extra Spirit Orbs after a shrine (#31)**: finishing a shrine could give the partner 2-4 orbs instead of 1. The
  game that cleared it counted the same orb several times while the closing scene played. Now it's 1.
  `SAVAGEWIND_COOP_GAINDEDUP=0`: as before.
- **Minimap: a partner close to you (#19)** showed at the wrong spot: pushed out to look ~25 m away, and within a
  couple of metres it stayed in one place on screen while the rotating minimap turned. It is now at their real spot
  and turns with the map; while it overlaps your own arrow it is drawn smaller and see-through.
  `SAVAGEWIND_COOP_MAPTRUE=0`: as before.

## 0.4.2 (2026-12-05)

**Needs Savage Wind 0.7.0-beta.1.** **Everyone in a room needs 0.4.2** (co-op protocol 116; it does not connect to
0.4.1 or older). The first launch unpacks your SWMM mods once more and rebuilds the co-op files (about a minute).

#### New
- **Enemies notice and fight both players** (PR #66 by Witredd): an enemy that spots you comes for you, whichever
  player's game runs it; an enemy that loses you after a fight goes after the nearer player; a camp's lookout ringing
  its bell brings the whole camp; camp groups stay together; enemies no longer aim at the partner's armour instead
  of the player. Off switches: `SAVAGEWIND_COOP_NOTICE`, `_ALERTSWAP`, `_CAMPMATES`, `_LOOKOUT`, `_LOSTSWAP`,
  `_ARMORAIM`, `_FETCHAIM`, `_STALEWAKE` (each `=0`).
- **An enemy's weapons are the same for both players** (PR #66): a weapon an enemy picks up (off a stand, a log or
  the ground) is in its hands in the partner's game too, and gone from the stand there. Only the weapon in hand and
  the shield are shared. Off: `SAVAGEWIND_COOP_WEAPONSYNC=0`, `SAVAGEWIND_COOP_WEAPONTAKE=0`.
- **One shared world, optional and experimental** (PR #68 by Witredd): enemy loot, chests and broken crates or
  barrels exist once for both players. Off by default; both players start with `SAVAGEWIND_COOP_ONEWORLD=1` (two
  players only). Limits: a barrel the partner broke disappears only when you come within about 30 m of it; a broken
  thing you never come near is still there in your own save; some camps may replay the chest's scene.
- **A partner's thrown weapon flies like the real one**: the copy follows the thrower's flight and spin smoothly,
  about 0.1 s behind, and lands at the same spot. Off: `SAVAGEWIND_COOP_THROWREPLAY=0`.

#### Fixed
- **Mods installed with SWMM 0.2.6 as `.zip` crashed the game at start** (GitHub #69, e.g. Horse's Ancient Gear,
  Epona Equipment Unlock, Dye Shop Fix with the Linkle mod): SWMM's new "slim" zip packages are now read directly, no
  7z conversion needed. Mods also keep SWMM's load order now (a mod lower in SWMM's list wins over the ones above it).
- **Enemies the partner runs sometimes died with nobody hitting them** (PR #66): two following copies pushed into
  each other counted as a hit. Off: `SAVAGEWIND_COOP_COPYBUMP=0`.
- **Loading a save, or part of the map unloading, broke crates and removed items in the partner's world** (PR #67 by
  Witredd). Off: `SAVAGEWIND_COOP_RELOADGUARD=0`, `SAVAGEWIND_COOP_FARBREAK_HIT=0`.
- **Materials the partner dropped far away vanished** before you got there: they now appear when you come within
  25 m (PR #67). Off: `SAVAGEWIND_COOP_FARDROP=0`.
- **The settings menu was tiny in side-by-side split screen** (GitHub #65): its text now follows the window's height.
- **After clearing an enemy camp, the chest opened for only one player**: the camp's "camp cleared" scene is now
  each player's own (both play it when the camp is cleared), which is what unlocks the chest in each game. Off:
  `SAVAGEWIND_COOP_CAMPSCENE=0`.
- **An enemy aimed at the partner sometimes stood turning on the spot (the "?") and attacked nobody**: after 5 s of
  that it goes for the nearest player of its own game again. Off: `SAVAGEWIND_COOP_LOSTAIM=0`.
- **An enemy fighting your partner could face you on your screen**: the game's animation step turned your copy of
  it back to an old stored facing (e.g. the way it faced before your partner's game took it over). That facing now
  follows the partner's enemy too. Off: `SAVAGEWIND_COOP_FACEDIR=0`.

#### Changed
- **The party panel (partner's hearts and stamina at the left) is off by default**; turn it on in Options > Co-op >
  Markers. It starts off once for everyone after this update.
- **Online connection starts on Direct for everyone once** (a Steam choice saved before is reset): the Steam
  connection is marked experimental in the menu; it is not tested between two PCs yet.
- **The Co-op options page has tabs** (Play, Split screen, Player, Rules, Markers, Voice): one group at a time
  instead of one long list. ZL / ZR (keyboard Z / C) or a click switch tabs; L / R still change pages. Rows that do
  not apply are hidden: the Online rows in Solo, the host address unless joining, voice settings while voice is off,
  marker sizes while that marker is off. The six HUD part sizes are behind "HUD details".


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
