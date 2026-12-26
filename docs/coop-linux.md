# Savage Wind Co-op on Linux (experimental)

Online and LAN co-op for the Linux x86-64 version of Savage Wind (Vulkan + SDL3). Linux players can host or join
other Linux or Windows players running the same co-op protocol version.

> **Split screen on Linux (experimental, X11):** up to 4 players on one PC in one window, as on Windows. It needs
> X11: on a Wayland desktop or the Steam Deck the game runs through **XWayland** (`Co-op/play_coop.sh` starts it with
> `SDL_VIDEO_DRIVER=x11` by default). A pure Wayland window cannot hold the other players' windows, so with
> `--wayland` there is no split screen. See "Split screen" below.

## Requirements

- Linux x86-64 (glibc 2.35+, for example Ubuntu 22.04, Debian 12, Fedora 36 or newer), a Vulkan 1.3 driver and a CPU
  with SSE4.2 (AVX2 recommended), as for [Savage Wind itself](https://github.com/Revivedx/SavageWindRecomp/blob/main/docs/linux.md).
- Your own legally dumped Savage Wind game files (BOTW 1.9.0).

## Quick start (ready-made package)

No compiler or Python needed.

1. Set up normal **Savage Wind 0.7.2-beta.1** for Linux (the
   [x86_64 AppImage](https://github.com/Revivedx/SavageWindRecomp/releases/tag/v0.7.2-beta.1)): choose your game files
   on its start screen, let it finish and check that the game plays.
2. Download `SavageWind-Coop-linux-x86_64.tar.gz` from the
   [co-op releases](https://github.com/Jaumjvrs/SavageWind-Coop/releases/latest) and extract it anywhere you can write:

   ```sh
   tar -xzf SavageWind-Coop-linux-x86_64.tar.gz
   ```

3. Start it:

   ```sh
   bash Co-op/play_coop.sh --menu
   ```

The first start builds the co-op files from your game files (about a minute). The script finds the game files in
`~/.local/share/savagewind/extracted`; if yours are elsewhere, put `SAVAGEWIND_EXTRACTED=/path/to/extracted` in front
of the command.

To update, extract the newer package over the same place (your co-op saves in `Co-op/play` stay). There is no
automatic update on Linux.

## Building from source (instead of the package)

Needs Python 3.10-3.13 with `venv` and `pip`, and these packages (Debian 13 / Ubuntu 25.04+ names):

```sh
sudo apt install clang lld make pkg-config python3-venv python3-pip \
    libsdl3-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev \
    libvulkan-dev libshaderc-dev libopus-dev zlib1g-dev
```

All commands start in the folder of this repository (the one with the `Makefile`).

1. Get the source:

   ```sh
   git clone https://github.com/Jaumjvrs/SavageWind-Coop.git
   cd SavageWind-Coop
   ```

2. Put (or symlink) your `extracted/` folder there, then generate and build the game program and the game code
   library:

   ```sh
   python3 -m venv tools/venv && tools/venv/bin/pip install lz4 capstone unicorn
   make gen          # once: generates C from your extracted/exefs (~10-15 min)
   make -j$(nproc)   # builds build/savagewind and build/swgame.so
   ```

3. Build the co-op files once from your own `extracted/romfs`:

   ```sh
   bash Co-op/setup_coop.sh
   ```

   This creates a Python virtualenv in `Co-op/tools-ext/oead-venv`, installs `oead==1.3.0` and writes
   `Co-op/local/overlay` (`Dm_CoopLinkE.sbactorpack`, `Dm_CoopSword.sbactorpack`, `coop_astree.dat`).
   (`play_coop.sh` runs this step itself if the files are missing.)

## Playing

The commands are the same for the package and a source build.

- **Set up inside the game's Co-op menu (recommended):**

  ```sh
  bash Co-op/play_coop.sh --menu
  ```

  On the title screen choose **Co-op** (or **Options > Co-op** in game), choose **Host** or **Join**, set your name,
  port (`47000` by default) and room code, and press **Start**.

### Mods (SWMM+ and Mods tab) and per-player look

- **SWMM+ (`Revivedx/SWMMPlus`):** Co-op automatically detects mods deployed by **SWMM+** (`~/.config/SWMM/settings.yml`,
  `SWMM+/config/settings.yml`, `savagewind-mods.txt`, or `SWMM_LAUNCHED=1`), builds the co-op overlay on top of them,
  and lists them under **Settings > Mods > From SWMM+** (with a **Load SWMM+'s mods** toggle). You can also launch
  `Co-op/play_coop.sh` directly from SWMM+.
- **Savage Wind 0.7.0's Mods tab:** Co-op also picks up enabled mods from Savage Wind's **Mods tab** (`mods.txt` +
  `mods/<id>/` in `Co-op/play/`, the folder next to `Co-op/`, or `~/.local/share/savagewind/`). When you enable,
  disable, reorder, or change mods in either SWMM+ or the Mods tab, `play_coop.sh` rebuilds the co-op overlay
  automatically on the next start.
- **Several character mods:** each character mod (e.g. Linkle and Zelda's Ballad) becomes its own look. Mods-tab
  mods need nothing extra. For SWMM+ mods the setup unpacks each enabled mod's package from SWMM's storage
  (`tmp/*.bnp`, `*.7z`) into `Co-op/play/looks-cache/`, which needs `7z` (package `p7zip-full` / `7zip`) or `bsdtar`
  (`libarchive-tools`); without one, SWMM+'s mods give a single combined "Mod look". The options ticked for a mod in
  SWMM+ (for example Linkle's Umbrella Glider) are unpacked too and laid over that mod's look.
  `SAVAGEWIND_COOP_PERMOD=0` turns this split off.
- **Per-player look:** if you have a character/armor mod (such as Linkle), each player can choose **Link** or
  one of the mod looks in **Options > Co-op > Your look** (`coop_look` in `savagewind.ini`). Per-look textures,
  `Player_Animation`, and hair cloth are isolated so one player can use a character mod while another plays as vanilla
  Link without cross-contamination. In split screen, each player has their own
  `Co-op/play/split-playerN/savagewind.ini` (made from player 1's at each start, with each player's own look, name,
  controls and sound kept), so each player can pick their own look independently.
- Off switches (same as Windows): `SAVAGEWIND_COOP_SWMMPLUS=0` disables SWMM+ integration, `SAVAGEWIND_COOP_MODSTAB=0`
  disables Mods-tab integration, and `SAVAGEWIND_COOP_MODS=0` disables all mod integration.

### Feature parity with Windows (0.3.1 / 0.3.2)

Linux shares the same co-op runtime and protocol (107) as Windows, including:
- **Voice chat:** proximity voice chat (Opus), **Normalize quiet mics** (AGC/compressor, on by default), and
  host-controlled **Voice range** (15 m / 30 m / 60 m / Everywhere).
- **Optional Shared progression & Shared inventory** (with initial reconciliation to the higher count, live stackable
  updates while paused, and pickup toasts).
- **Campfire / bed rest vote** (`Vote (all players)` 15 s Hold D-Pad Down prompt, or `Host only`).
- **Revive & HUD QoL:** **Revive window (solo)**, `[A] Revive` progress ring, corner revive countdown, off-screen
  partner arrow, **Respawn after Game Over**, **HUD Size** up to **200%** + per-element sliders, and click-to-copy
  **Room code** in the lobby (host & guest).
- **Split screen polish:** instant guest boot splash in an up-front-sized pane, automatic Vulkan shader cache seeding
  from Player 1's `cache/` on first boot, and again when theirs lacks most of it (`SAVAGEWIND_COOP_SPLITCACHE=0` off
  switch), and SteamOS/Gamescope
  `STEAM_GAME` / `_STEAM_GAME` property forwarding on the split container window. In Gaming Mode the container comes on
  screen before the game's window moves into it: gamescope 3.17.2 could crash otherwise (`SAVAGEWIND_COOP_SPLITSHOWN=0`
  off switch).
- **Upscalers:** Savage Wind's built-in **FSR 3.1** works on Linux Vulkan; NVIDIA DLSS and Intel XeSS DLLs are
  Windows-only in upstream Savage Wind 0.7.0.

- **Host directly from the command line:**

  ```sh
  bash Co-op/play_coop.sh --code MYCODE
  ```

  (Omit `--code` to generate a random 8-character room code.)

- **Join a host directly from the command line:**

  ```sh
  bash Co-op/play_coop.sh --join 203.0.113.5 --code MYCODE
  ```

Your normal Savage Wind save is never touched: `play_coop.sh` creates a separate co-op data folder at `Co-op/play/`
(copied on the first run from the save in the repository folder or in `~/.local/share/savagewind/`; without either it
starts a new adventure). The co-op log is written to `Co-op/play/savagewind.log`.

### Split screen

```sh
bash Co-op/play_coop.sh --split
```

Then **Co-op > Split screen > Add player 2** (and 3, 4). Player 1's window becomes one window with a pane per player
(halves for two, quarters for three or four; with three, the free quarter shows the players' map). Each player has
their own game, controller (the **Player N controller** row) and data folder `Co-op/play/split-playerN` (a copy of player
1's save, made the first time). **Remove a player** ends the last one added; closing the window ends everyone.

- **Join with a controller** (Co-op > Split screen, off by default): hold **L and R** for a second on a controller nobody
  uses and the next player joins with it, no menu needed (made for Steam's Gaming Mode). Player 1 keeps the controller
  they pressed last (more in COOP-HOWTO.md). From the next start of the game after the option is turned on, player 1's
  game also leaves the part of the GPU's memory that player 2's needs.
- Keyboard and mouse belong to one pane at a time: click a pane, or press **Ctrl+Tab** to go to the next one.
- **F11** (or Alt+Enter) in any pane: the whole window fullscreen.
- **Steam's Gaming Mode on a handheld whose screen the game knows** (Steam Deck, ROG Ally, Legion Go...): the window has
  the size picked in **Video > Window size** (up to 2560 x 1600) and Gaming Mode scales it to the screen. With none picked
  it has the size Steam gives the game, 1280 x 800 unless changed there: each of two players then has 640 x 800. The
  screen's own size is the sharpest. A mouse or the touch screen can't reach past the size Steam gives the game: for them,
  raise it in Steam (the game's properties, Game Resolution).
- Sound: Player 2 sound can be Off, Shared speakers or Own device (Co-op > Split screen), as on Windows; players 3 and
  4 are silent.
- **Same settings for all players** (Co-op > Split screen, on by default): the other players start with player 1's
  graphics and gameplay settings each time; their name, look, controls and sound stay their own.
- Off switch: `SAVAGEWIND_COOP_LINUXSPLIT=0` (the Split screen rows are hidden).
- How it works: player 1 makes a plain X11 window and moves its own game window into it; the other players' games are
  started by player 1, each makes an X11 child window of it, and they end together with player 1.

### Networking notes on Linux

- **Automatic router port forwarding (UPnP), public IP copy, CGNAT warning, and Same Wi-Fi address copy** now work on
  Linux just like on Windows: when you host, the game asks your router to forward **UDP port 47000** (or your chosen
  `--port`) automatically and removes the mapping when you stop, shows your public address (or warns if your ISP uses
  CGNAT), and provides the clickable **Same Wi-Fi address** row for local LAN players.
  - Off switches: `SAVAGEWIND_COOP_LINUX_UPNP=0` disables Linux UPnP, `SAVAGEWIND_COOP_LINUX_LAN=0` disables Linux LAN
    address lookup, and `SAVAGEWIND_COOP_UPNP=0` disables UPnP everywhere.
  - If your router has UPnP disabled, forward **UDP port 47000** by hand in your router's settings, or use a mesh VPN
    such as Tailscale / WireGuard.
- If your Linux firewall (`ufw` / `firewalld` / `nftables`) blocks incoming UDP when hosting, allow UDP port `47000`
  (or whichever `--port` you chose).

## What was tested vs. not tested

I don't have a Linux system: everything below ran in Linux containers on a Windows PC.

### Tested
- The ready-made package (built on Ubuntu 22.04) on Debian 13: extracting it, building the co-op files without Python,
  and starting the game as a host up to the opening movie. The game library used was built from this source, not by
  the official Savage Wind AppImage: that match is expected but not tried.
- Full Linux x86-64 builds (clang 19, SDL3 3.2.10, FFmpeg 7.1, lld) including 0.3.2 runtime parity changes. The Linux
  game library id differs from the Windows one, which is expected.
- The network unit tests (`tests/test_coop_net.c`) on Linux (host, guest, sim, events).
- Live Linux UPnP + LAN address verification against a mock SSDP + SOAP IGD router inside the Linux container
  (`coop_lan_address()`, `/proc/net/route` gateway discovery, `GetExternalIPAddress`, `AddPortMapping`, and
  `DeletePortMapping` cleanup on shutdown).
- `setup_coop.sh` building the co-op files from the game files, and `play_coop.sh` SWMM+ / font / LUT handling.
- Booting into the 3D world with software rendering (`llvmpipe`) and joining a Windows host.
- Split screen under Xvfb (`test_linuxsplit.sh`): adding/removing players, instant guest boot splash (`[boot] picture up`
  in an up-front `1024x288` pane, `FATAL=0`), keyboard switching, resizing, and clean exit.

### Not tested
- Any real Linux desktop or Steam Deck hardware (Gamescope, real GPU drivers, controllers, mouse camera, fullscreen,
  or sound).
- Real home router UPnP on Linux hardware, Linux as the host with a Windows guest over the internet, two Linux PCs, or
  long play sessions.
