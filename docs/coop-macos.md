# Savage Wind Co-op on macOS (experimental, untested)

Online, LAN and split-screen co-op for the macOS (Apple Silicon) version of Savage Wind. Mac players can host or join
Windows, Linux and other Mac players running the same co-op protocol version.

> **Experimental:** the Mac version is built and checked automatically on GitHub's Apple Silicon machines (it builds,
> the co-op network tests pass), but nobody on the co-op team has a Mac: it has **not been played on a real Mac yet**.
> If you try it, please report what happens (see "Reporting a problem" below), good or bad.

## Requirements

- A Mac with Apple Silicon (M1 or newer) and macOS 15 (Sequoia) or newer. Intel Macs are not supported (as for
  Savage Wind itself).
- Your own legally dumped Savage Wind game files (BOTW 1.9.0).

## Quick start

1. Set up normal **Savage Wind 0.7.2-beta.1** for macOS (the
   [macOS disk image](https://github.com/Revivedx/SavageWindRecomp/releases/tag/v0.7.2-beta.1)): open it, choose your
   game files on its start screen, let it finish and check that the game plays.
2. Download `SavageWind-Coop-macos-arm64.zip` from the
   [co-op releases](https://github.com/Jaumjvrs/SavageWind-Coop/releases/latest), unzip it and move
   **Savage Wind Co-op** to Applications (or anywhere).
3. Open it. The first time macOS says it can't check the app (it is not notarized by Apple): **Control-click** (or
   right-click) the app and choose **Open**, then **Open** again. On newer macOS you may have to allow it in System
   Settings > Privacy & Security > "Open Anyway". Or, in Terminal:

   ```sh
   xattr -dr com.apple.quarantine "/Applications/Savage Wind Co-op.app"
   ```

The first start builds the co-op files from your game files (a few minutes; a notification says so), then the game
opens. Set up co-op in the game: title screen > **Co-op** (or Options > Co-op): host, join, or split screen.

Where things are:

- Savage Wind's own files (game files, normal save): `~/Library/Application Support/local.savagewind`. The co-op
  version never writes your normal save.
- The co-op files: `~/Library/Application Support/SavageWind-Coop/Co-op`. `play/` there is the co-op data: a
  **co-op copy of your save** (copied from normal Savage Wind the first time), settings, `savagewind.log`.
  `local/overlay` is what the setup built.
- The app's own log: `~/Library/Application Support/SavageWind-Coop/launcher.log`.

## Split screen

Co-op > Split screen > Add player 2. On a Mac each player gets **their own window** (a Mac program can't put another
program's window inside its own): player 1 takes one half of the screen, player 2 the other (left/right or top/bottom,
as chosen in the menu). Together they cover the whole screen: the menu bar and the Dock hide while you play and slide in
when the pointer touches their edge. With **Split windows: Two screens** and a second display, player 2 is fullscreen there.
Two players for now (Windows and Linux allow up to 4 in one window).

Each player needs a controller (player 1 can also use keyboard and mouse). The keyboard goes to the window you
clicked last.

## Playing online

As on Windows: one player hosts (Co-op > Host), the others join with the host's address and room code. Hosting over
the internet needs the UDP port (47000 by default) forwarded on the host's router, or a VPN such as Tailscale or
ZeroTier. The first time, macOS may ask whether Savage Wind may accept incoming network connections: allow it.

## Starting from Terminal (advanced)

The app runs `play_coop.sh` from its co-op folder; every option of the Linux guide works there too:

```sh
cd ~/Library/Application\ Support/SavageWind-Coop/Co-op
bash play_coop.sh --menu
bash play_coop.sh --join 1.2.3.4 --code ROOMCODE
```

## Reporting a problem

Open an issue on [the co-op repository](https://github.com/Jaumjvrs/SavageWind-Coop/issues) with: your Mac (chip,
memory, macOS version), what you did and what happened, and these files:

- `~/Library/Application Support/SavageWind-Coop/launcher.log`
- `~/Library/Application Support/SavageWind-Coop/Co-op/play/savagewind.log`
- `~/Library/Application Support/SavageWind-Coop/Co-op/local/overlay-setup.log` (if the setup failed)
- for split screen also `.../Co-op/play/split-player2/savagewind.log`

## Building it yourself

On an Apple Silicon Mac with the Xcode command line tools (`xcode-select --install`), [Homebrew](https://brew.sh),
`brew install ninja molten-vk` and Python 3.12, from the repository root:

```sh
bash Co-op/package_macos.sh
```

It makes `build/dist/SavageWind-Coop-macos-arm64.zip` (the libraries come from pinned sources, as for Savage Wind's
own app: the first run takes a while).
