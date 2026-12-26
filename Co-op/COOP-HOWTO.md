# Savage Wind co-op — how to play (experimental)

Two players in the same Hyrule: online on two PCs, or split screen on one PC. This is an unofficial, experimental
mod for [Savage Wind](https://github.com/Revivedx/SavageWindRecomp). Expect bugs. What changed is in
`CHANGELOG.md`.

**0.7.7 in one line:** each player gets their own Master Sword, Hestu and the Great Fairy Fountains agree for everyone, Divine Beast bosses show up after a reload, shared weapons keep their durability, and rocks and road travellers look right.
**Everyone in the room needs 0.7.1 to 0.7.7** (protocol 129; best all 0.7.7) and Savage Wind 0.7.2-beta.1.
(0.7.6.1: worn armor follows an upgrade. 0.7.6: shared weapons keep their bonus, armor and hair stay on in the Divine Beast boss fights. 0.7.4: names, sound and music for each split-screen player. 0.7.3: a PC that joins a room can add split-screen players too. 0.7.2: stuck saves recover, balls in moving shrine sockets stay still.)

## Quick start

**You need:** Windows, and a working Savage Wind set up with **your own** game files (the normal Savage Wind setup;
the game must start and play normally first). **Co-op 0.7.x needs Savage Wind 0.7.2-beta.1** (0.6.x needs
0.7.1-beta.1; 0.5.8.2 and older need 0.7.0-beta.1): update normal Savage Wind and start it once before the co-op.
The co-op files contain no game files: each player's co-op files are built from their own game files.

1. Download `SavageWind-Coop.zip` (everyone in the room should have the **same** version: **0.7.7** needs Savage
   Wind 0.7.2-beta.1 and plays with 0.7.1 to 0.7.7).
2. Right-click it, **Extract All**, and put its `Co-op` folder inside your Savage Wind folder, next to
   `savagewind.exe`: the result is `Savage Wind\Co-op\Savage Wind Co-op.exe`.
3. Double-click **`Savage Wind Co-op.exe`**. The first time (and after a newer zip) it prepares the co-op files from
   your game files, which takes about a minute. On the title screen choose **Co-op** (with the DLC set up it
   sits under **Options**; there the title's Achievements button is left out, Achievements stays in Options):
   - **Split screen (one PC):** pick the layout and player 2's controller, then **Add player 2**. Done.
   - **Online, hosting:** Mode **Host**, your name, **Start**. The game opens UDP port 47000 on your router by itself
     when the router allows it, and shows the **address** and **room code** to send your friends. If Windows asks
     whether the game may use the network, click **Allow**.
   - **Online, joining:** Mode **Join**, the host's address, port 47000, the host's room code, **Start**.
4. Back at the title screen choose **Continue** or **New Game** and play. When you are both in the world, the other
   player appears after a few seconds.

Coming from an older version with a `coop-dev` folder? Your co-op saves are copied over the first time you start the
new version; when everything works, you can delete the old `coop-dev` folder.

Your normal save is never changed: co-op plays on its own copy.

## Updates

When you start `Savage Wind Co-op.exe`, it checks GitHub for a newer release and asks if you want to update (keeping
your saves and settings). If you are offline or GitHub cannot be reached, the game starts normally. To turn update
checks off, set the environment variable `SAVAGEWIND_COOP_UPDATE=0` or add `enabled = 0` to `Co-op\local\updater.ini`.

## Hosting online

The host's PC must be reachable from the internet on **UDP port 47000** (only this port).

- When you host, the game asks your router to forward the port to your PC (UPnP) and closes it again when you stop.
  Options > Co-op shows how it went and the **address** to send. You can turn this off there ("Open router port
  automatically"). If the router does not answer, forward UDP 47000 to your PC by hand in the router's settings
  ("port forwarding").
- If the game says your router's address is **shared (CGNAT)**, your internet company does not let anyone reach you
  from outside: let your friend host, or use a VPN such as Tailscale (then use the VPN address and skip the router).
- On the same home network (same Wi-Fi), join with the host PC's local address, not the internet one (that one
  often does not work from inside the same network). The host sees it in Options > Co-op on the "Same Wi-Fi
  address" row (A copies it). No router port needed.
- Both host and guest can click (or press A on) the **Room code** row in Options > Co-op or Settings > Co-op to copy
  the room code to the clipboard.
- Windows may warn that `Savage Wind Co-op.exe` comes from the internet ("Windows protected your PC"): click
  **More info** > **Run anyway**. It is not signed, like most free mods; its source code is on GitHub.
- The first time, Windows may ask whether `savagewind.exe` may use the network: allow it.
- The **room code** keeps strangers out: the game ignores anyone without the same code. Don't post it publicly.

### Steam connection (optional, no router port)

**Experimental (works since 0.5.0):** tested on two real PCs (both players need 0.5.0). If it doesn't connect for
you, play with Direct (IP and port) and send us both players' logs.

If the port above won't open, you can connect through Steam's network instead: Options > Co-op > Play > Online >
**Connection: Steam**.

- **What you need:** both players have Steam running, are signed in, and are **Steam friends**.
- **Setup:** setup copies Steam's network library (`steam_api64.dll`, Linux: `libsteam_api.so`) from a Steam game you
  already have installed. The mod does not include it. If you have no Steam game with that library, the menu says
  Steam is unavailable. Direct still works.
- **Host:** choose Steam and start hosting.
- **Guest:** choose Steam, pick the host on the **Steam host** row (it lists your friends who are hosting), and join.
  Use the same room code as the host.
- **What Steam shows:** while you play, Steam shows you as playing **"Spacewar"**. This is Valve's free test app, which
  the mod uses to reach Steam's network.
- Direct (IP address and port) stays the default.
- Scripts and launchers: `SAVAGEWIND_COOP_STEAM=1` turns Steam on, `=0` turns it off. A guest joins with the peer
  `steam:<host's SteamID64>`.

## Saves

**Main** is your co-op save (a copy of your normal save, made the first time). Options > Co-op > **Save** can make a
**New save** for a different group; choose it and press **Use this save** (the game restarts at the title screen,
so save first). Each PC keeps its own saves.

## Split screen (both players on one PC)

Options > Co-op > **Split screen** tab: choose a layout (top/bottom or side by side) and player 2's controller, then **Add player 2**.
Both games share one window. Player 2 loads a save in their half (their own copy, in the `split-player2` folder).

**Split screen in an online room:** the PC that hosts and, since 0.7.3, a PC that joined can add players, up to 8 in the
room. On a PC that joins: **Start** with Mode **Join** first, then **Add player 2** in the Split screen tab (adding a player
first opens a room of your own instead). It does not work in a room joined over Steam.

- **Split-screen windows:** **One window** (both games in one window, as before), **Two windows** (each player's game
  in its own window, side by side on the main display; try this if one window stutters while it is focused, seen on
  an AMD laptop, #121) or **Two screens** (player 2 borderless on a second monitor; with one monitor it falls back to
  two windows). Changes apply the next time you add player 2.
- **Player 1 controller:** **Auto** or controller 1-4, if the wrong pad drives player 1.
- **Join with a controller** (off by default): hold **L and R** for a second on a controller nobody uses, and the next
  player joins with it. Player 1 keeps the controller they pressed last, or the keyboard if they play with it; if nobody
  had pressed anything yet, the first other controller pressed is theirs. The start screen says so while a controller is
  free. On a handheld PC (Steam Deck, Legion Go...) this adds player 2 only.
- Click a half or press **Ctrl+Tab** to move the keyboard and mouse there. **F11**: fullscreen. **Remove player 2**
  ends their game; closing the window ends both.
- **Names (players 2-4):** type a name for each added player; it is remembered. Empty: "Player 2", or your name and a number in
  a room you joined. A change applies the next time you add that player.
- **Player 2 sound:** **Off** (only player 1's game makes sound), **own device** (player 2 hears everything on another
  output, e.g. headphones, chosen in the next row), or **shared speakers** (player 2's game plays quieter, without
  music, and goes silent while the two of you are close together). A change applies at once.
- **Player 3 and 4 sound:** **Off** (as they start) or **own device**, for example one headset per player.
- **Music (players 2-4):** **Auto** (on with an own device, off on shared speakers), **On** or **Off**. When you can hear each
  other's speakers, leave the music on in one game only. Switched back on while playing, it can take until the next track.
- **One controller per player:** each player needs their own real controller. Apps that show a PlayStation pad a
  second time as an Xbox controller (DSX, DS4Windows) are handled: that copy is ignored while the real pad is
  connected, so one controller no longer moves two players.
- **Same settings for all players** (on by default): each time split screen starts, the other players get player 1's
  settings (graphics, display, HUD, game rules), so you change them once in player 1's game. Each player keeps their
  own name, look, controls and sound. Turn it off to give each player their own settings.
- Two games at once need a strong PC: lower the graphics settings in each half if it stutters.
- **Up to four players:** after player 2, pick the next player's controller and press **Add player 3**, then
  **Add player 4**. With three or four players each game gets a quarter of the window (player 1 top left); with three, the
  fourth quarter shows a map with everyone's dot and name, and each player's hearts and stamina
  (and "In a shrine" when someone is in one), with the map's stamps and pins. The map zooms out as you spread out; **Map zoom (3 players)** (Near / Normal / Far) sets
  how close it gets. **Remove a player** ends the last one added. Each extra game is a full copy of the game:
  four at once need a very strong PC (lots of memory and a fast processor); use the Potato graphics preset in each.

## What is shared

Each player plays their own copy of the game; the mod keeps the important parts in step:

- Each other's Link (gear, animations, riding), enemies placed on the map (including Chuchus and night skeletons; the
  nearer player's game runs them, and an enemy that notices you comes for you whichever game runs it; a weapon an
  enemy picks up is in its hands in both games), time of day and weather, chests and items picked up near each other (queued if your
  menu is open), physics objects and puzzles in shrines and nearby in the open world, switches, doors, Divine Beast and
  shrine progress, map pins and stamps (Options > Co-op > Markers > Shared map markers: Off / Pins only / All), cooked dishes you
  hand over.
- Sheikah Towers: with **Shared progression** on, one of you can start a tower alone; a far partner gets the map region
  without the scene. The first tower (Great Plateau) waits for everyone, and so do all towers with it off.
- Shrines and towers: when one of you opens a shrine, it opens for a partner nearby. Each rides the elevator alone,
  or both together when both stand on it.
- **Optional Shared progression & Shared inventory** (Options > Co-op, host's choice, both **Off** by default; protocol
  107): **Shared progression** syncs Heart Containers, Stamina Vessels, rune upgrades from Purah, map-wide shrine (with their Spirit Orbs)/tower/Divine Beast progress,
  quest steps with their rewards (also the quests your mods add, e.g. Second Wind's), and the shrines you can travel
  to, however far apart you are;
  **Shared inventory** syncs pickups and uses of materials, roasted/frozen food, arrows, Spirit Orbs, Korok Seeds,
  weapons, shields, bows and armor (cooked meals still use **Give a dish**). Joining or turning these on reconciles
  existing items, Koroks, orbs, hearts, stamina, shrines and towers to the higher count (never lowering anyone's),
  updates stackable items live even while paused, and shows the right-side pickup popup on live gains.
- **Share rupees** (Options > Co-op, host's choice, **Off** by default; needs **Shared inventory**): rupees picked up or
  spent apply to everyone.
- **Campfire / bed rest** (Options > Co-op, host's choice; protocol 107): **Vote (all players)** (default) prompts
  partners for 15 seconds (**Hold D-Pad Down**) before advancing time together; **Host only** lets only the host rest.
- **Shared cutscenes** (Options > Co-op, host's choice): **On**, story cutscenes play for every player nearby at once;
  **Off**, each player sees their own. Meeting Sidon and the Test of Strength intro are always each player's own.
- **Player damage** (Options > Co-op, host's choice): **On**, players can hurt each other with weapons, arrows and
  bombs (never down to 0 hearts); **Off**, they can't.
- **Live world in menus** (Options > Co-op > **Rules** tab, host's choice for everyone, **Off** by default): **On**, your
  game keeps running while your pause menu, map or weapon wheel is open (the world keeps moving behind the pause menu
  and the weapon / rune wheel), so enemies keep moving and can hit you; if
  an enemy hits you, the menu closes and you take the hit; for a moment after that, + / - / the D-pad don't reopen it
  until you let go. The new-item pop-up (picture and text after picking up a new kind of item) also keeps the world
  running; it waits for A as usual, and a hit closes it. **Hits in menus** (host's choice, **On** by default):
  **Off**, nobody can be hurt while their menu is open. Other screens (saving, loading, story pop-ups) still pause.
- **Host saves for everyone** (Options > Co-op > **Rules** tab, host's choice, **Off** by default; protocol 118):
  **On**, only the host saves and loads. When the host saves, every player's game saves too; when the host loads a
  save, everyone loads the save made at the same moment (a player who has none loads their newest). The others can't
  save or load themselves while it is on. Everyone keeps their own save files.
- **Extra enemies** (Options > Co-op > **Rules** tab, host's choice, **Off** by default, experimental): **x2**
  doubles each group of Bokoblins, Moblins, Lizalfos, Chuchus or Keese near the host, **x3** triples it and **x4** makes
  it four times as big, with the same weapons, for harder fights with more players. Bosses and big enemies are not multiplied.
- **Lynels:** the Ploymus Mountain Lynel and the Coliseum Ruins Lynel are the same Lynel for everyone (at the
  Coliseum, the host's Lynel is used). Wild horses are each player's own; the horse you ride is shown to the others.
- **HUD scaling** (Options > Co-op > **Player** tab, or pause menu > System > Options > **Gameplay**; each player
  sets their own, also in split screen):
  **HUD size** goes up to **200%**; **HUD elements** sizes each part on its own, 50–200% of HUD size (**Hearts**,
  **Stamina**, **Minimap**, **D-pad & abilities**, **Sensors & weather**, **Action prompts**), and can hide parts.

## Voice chat (optional)

Off by default. Turn it on in Options > Co-op > **Voice** tab (each player chooses for themselves; a player with it
off neither hears nor sends anything, and no microphone is opened).
- **Push to talk** (default): hold **V** on the keyboard, or on a controller the Capture / Share / Mute button, or
  L3 + Minus together. **Open mic**: sends only while you make sound.
- **Voice range** (host's choice, synced to everyone): 15, 30 (default), 60 m or Everywhere. A voice is full volume
  close by, quieter further away and silent beyond the range (or in another area, unless Everywhere).
- **Normalize quiet mics** (on by default): boosts quiet microphones while avoiding background room noise. **Volume**
  and **Microphone** are in the same section.
- A speaker icon shows next to the name of whoever is talking; "Talking" shows bottom-left while you talk.
- Split screen: only player 1's microphone and speakers are used (you are in the same room).
- Nothing is recorded or saved. This came with co-op protocol 105 (host range & mic normalization in protocol 107):
  every player needs the same version.

## Known limits

- The other player only shows when you are both in the same area (the overworld, or the same shrine / Divine Beast).
- Each player gets their own loot from enemies and broken objects (both get a share), unless you play in **one shared
  world** (below).
- **One shared world (optional, experimental, off by default):** enemy loot, chests and broken crates or barrels exist
  once for both players: whoever picks something up has it, and what one player destroys stays gone for the other.
  Both players must start the game with the environment variable `SAVAGEWIND_COOP_ONEWORLD=1` (two players only;
  everyone in the room must use the same setting).
- Birds, fish and insects that appear at random are each player's own (random enemies and animals are shared).
- If the other player stops for 3 seconds (closed game, loading screen), they are hidden until they are back.
- Everyone in a room is trusted: a player in your room can change shared things in your game (items, progress).
  Only play with people you know.

## Mods (SWMM+ or Savage Wind's Mods tab)

Mods work in co-op, whether you install them with **SWMM+** (`Revivedx/SWMMPlus`) or with Savage Wind's own **Mods**
tab (Savage Wind 0.7.0 and newer):
- **With SWMM+:** keep SWMM+ pointed at your normal `Savage Wind\savagewind.exe`, enable and deploy your mods in
  SWMM+, and launch `Savage Wind Co-op.exe` as usual. Co-op detects SWMM+'s deployed mods automatically, builds the
  co-op files on top of them, and lists them under **Settings > Mods > From SWMM+** (where you can also toggle **Load
  SWMM+'s mods** on or off). Launching `Savage Wind Co-op.exe` directly from SWMM+ also works.
- **With Savage Wind's Mods tab (or legacy SWMM):** the co-op starter reads the mods that are switched on (in the Mods
  tab's order) and builds the co-op files on top of them. When you add, remove, reorder or update a mod, the next start
  runs the short setup again. If a file is in both, SWMM+'s version wins over the Mods tab's.
- Each player picks their own look in Options > Co-op > "Your look": **Link** or one of the mod looks your installed mods
  provide (e.g. **Linkle**, **Zelda**). It applies at the next start. So one player can be Linkle and the other Zelda, also
  in split screen (each player has their own choice).
- Options you ticked for a mod in SWMM+ (for example Linkle's **Umbrella Glider**) come with that mod's look. If you
  change them, the next start runs the setup again.
- Each look keeps its **own animations and its own voice**: the partner's figure moves and sounds like their character, not
  like yours (the voice is played from their character's voice bank, quieter with distance).
- The other players see your mod look only if they have that look's mod installed; without it they see you as Link.
- This came with co-op protocol 104: every player needs the new version.
- Mods that change the world or items should be the same on every PC, or things can differ between players.
- Mods keep SWMM's load order (a mod lower in SWMM's list wins over the ones above it). SWMM 0.2.6's "slim" `.zip`
  packages are read directly (no conversion needed).
- SWMM+ stores many mods as `.7z` packages. Windows' own unpacker can't open most of them: if the setup log says a mod
  was "taken from SWMM's merged overlay" or names 7-Zip, install **7-Zip** (https://www.7-zip.org) and start again.
  Until then those mods still load (from SWMM+'s merged files), but their look can't be picked separately. The list
  of mods the co-op files were built with is in `Co-op\local\overlay\savagewind-mods.txt`.
- To play co-op without your mods, turn off **Load SWMM+'s mods** in **Settings > Mods**, turn them off in SWMM+ / the
  Mods tab, or set `SAVAGEWIND_COOP_MODS=0`.
- A Linkle-style mod without trousers: the other players now see her legs and shorts (before, the legs vanished).
- **If your mods don't load in co-op** (thanks to ryanharbaoui24-svg's guide, PR #52): check that the `Co-op` folder is
  inside your main `Savage Wind` folder (next to `savagewind.exe`); that **Load SWMM+'s mods** is on in
  **Settings > Mods** if you use SWMM+; and the `mods:` lines in `Co-op\play\savagewind.log`, which say whether SWMM+ or
  the Mods tab was found, whether 7-Zip was missing, and which looks and mods went into the co-op files.

## Off switches

Every co-op feature can be turned off with an environment variable `SAVAGEWIND_COOP_<NAME>=0` set before the game
starts (for example `SAVAGEWIND_COOP_SPLITAUDIO=0`). Players normally never need these; the names are in the
source code (`runtime/coop`).

Enemy life: enemies have the game's normal life by default. For a harder game with more players, the host can give
them more life for each extra player in Options > Co-op > "Enemy life"; the others use the host's choice.

When a player dies (Options > Co-op > "When a player dies", the host's choice counts for everyone):
- **Game Over** (default): the normal Game Over; after it you respawn according to **Respawn after Game Over**.
- **Revive window (all die)**: a player who dies on land stays down for 30 seconds; an **`[A] Revive`** badge appears
  above them. Walk up to them and hold A for about 1.5 seconds (a green stamina-style ring fills around the badge):
  they get up with 3 hearts. If nobody revives them in time, or the death can't be revived (drowning, lava, falling into
  the abyss, no partner nearby), everyone dies. Deaths from enemy hits and falls can be revived.
- **Revive window (solo)** (protocol 106): same 30-second revive window, except if time runs out or the death can't be
  revived, **only that player gets Game Over** while everyone else keeps playing.
- **Shared fate**: when one player dies, everyone dies.
- **Respawn after Game Over** (host's choice, protocol 106): **Partner's location** (default), **Death location**, or
  **Last save point**. If reloading an older save rolls back shrines, towers or Koroks earned in the current session,
  co-op automatically restores them.
- **Revive countdown** (Top right [default] / Top left / Off) shows a corner countdown timer while you or a partner are
  downed; **Partner arrow** (Off [default] / When downed / Always) points toward an off-screen partner.
- **Teleport to partner** (Options > Co-op > "Teleport to partner", switched on or off in the same list): takes you next
  to the nearest other player who is in the same area and standing on the ground. In the pause menu choose
  **Teleport to partner > Go**, then close the menu; or open the **map**, put the cursor on a partner's arrow (the map's
  own label shows their name and "Teleport") and press **A**, like picking a shrine or tower. It works at
  any distance in the open world: a far trip (over about 1 km) travels like the game's own fast travel (loading
  screen) to the shrine or tower nearest your partner, then jumps the last bit. It refuses with a short
  message when your partner is already within 10 m, is loading or in another area, when you are in a cutscene, downed or
  on a horse, and for 10 seconds after each use. Teleporting next to a partner counts as being close for shared items
  and progress.
Every player in a room needs the same co-op protocol (0.7.1 to 0.7.7: **129**; 0.6.9 to 0.7.0: 128; 0.6.7 and 0.6.8: 127; 0.6.3 to 0.6.6.1: 126; 0.5.6 to 0.5.8.2: 123).

## Problems

- Log: `Co-op\play\savagewind.log`. Lines starting with `[coop]` show the connection (`peer ... connected`).
- "not the same join code": the room codes differ.
- "runs co-op protocol N, this build has M": the two PCs have different versions. Everyone extracts the newest zip.
- "Missing ..." or a setup error: extract the zip again and start `Savage Wind Co-op.exe` again.
- The co-op version only works with the Savage Wind version it was built for; if Savage Wind updates, wait for a
  matching co-op zip.
- When asking for help (for example in a GitHub issue), attach the zip from **Options > Problem report**. It holds the
  logs and settings with private details removed: internet addresses, the room code, the host address you typed,
  the players' names and your Windows user name. The co-op log itself never writes anyone's name or full address,
  and once a minute it notes who is connected (by player number), their ping and the shared settings.
  Never send game files, saves or the `extracted` folder.
