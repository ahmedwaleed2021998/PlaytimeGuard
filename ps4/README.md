# Playtime Guard for PS4

A native PS4 TV application (`.pkg`, Title ID `PTGD00001`) and lightweight background daemon (`.elf`) that enforces playtime limits on GoldHEN PS4 consoles. Set a timer from your couch, get system toast warnings over running games, and automatically close the game and power off or suspend the console when time expires.

> Tested on **PS4 Firmware 12.02** with GoldHEN.

![Playtime Guard — Playtime Limit Setup](docs/screenshots/01_idle_setup.png)

## Screenshots

| Active Countdown & 5-Minute Warning | Settings & Alerts |
| :---: | :---: |
| ![Active Countdown & 5-Minute Warning](docs/screenshots/02_active_5min_warning.png) | ![Settings & Alerts](docs/screenshots/03_settings.png) |

| Parental Control PIN Modal | Background Service Loader Prompt |
| :---: | :---: |
| ![Parental Control PIN Modal](docs/screenshots/05_parental_pin_modal.png) | ![Background Service Loader Prompt](docs/screenshots/04_offline_loader.png) |

## Features

- **In-App Timer & Custom Limits**: Presets (`15m`, `30m`, `45m`, `1h`, `1h 30m`, `2h`, `3h`) or any custom duration from `1 min` up to `12h` (`720` minutes).
- **Session or Daily Budget Scope**:
  - **Per Session**: Fresh countdown every time a timer starts.
  - **Per Day (Daily Budget)**: Persists daily usage (`usedTodaySeconds`) across sessions and console reboots, and resets automatically at local midnight via `libkernel` (`sceKernelConvertUtcToLocaltime`).
- **Two Counting Modes**:
  - **In-Game Only (Recommended)**: Pauses automatically on the PS4 Home Screen or when no game (`BigApp`) is active, and counts down only while an active game is running (`sysctl` + `sceKernelGetAppInfo`).
  - **Total Session Countdown**: Counts down continuously from the moment the timer is armed.
- **In-Game Overlay Notifications** (`sceKernelSendNotificationRequest`, rendered over active games):
  - Mandatory **5-minute** warning (`Playtime Guard: 5 minutes left! Save your game.`)
  - Optional **1-minute** and **15-second** save reminders
  - **Test Alert** shortcut (`Square` or UI button) to verify PS4 notifications immediately without waiting
- **Time-Up Actions**:
  - **Turn Off PS4**: Closes the running game (`sceLncUtilKillApp`) and powers off the PS4 (`SceSysCoreReboot` `RB_POWEROFF` + `kill(1, 30)`, with `sceSystemStateMgrTurnOff` fallback).
  - **Rest Mode**: Closes the running game and enters Rest Mode (`sceShellCoreUtilRequestShutdown(2)`).
  - **Close Game Only**: Exits the running game cleanly without shutting down the console.
- **Start Automatically With System**: Registers GoldHEN `[AutoRun]` (`/data/GoldHEN/payloads.ini` -> `/user/data/payloads/playtime_guard.elf = 1`) and automatically arms your configured timer on PS4 boot.
- **Parental Control 4-Digit PIN Lock**: Protects starting, extending, pausing, cancelling, and changing timer/power/boot defaults using a salted SHA-256 PIN (`state.json`).

## Installation & Quick Start

1. On your PS4, enable **GoldHEN -> Server Settings -> Enable PayLoader Server** (`9090`), or have `elfldr` listening on port `9021`.
2. Copy `build/PlaytimeGuard-PS4.pkg` (or `app/dist/UP9000-PTGD00001_00-PLAYTIMEGUARD001.pkg`) to a USB drive and install it via **GoldHEN -> Package Installer**.
3. Open **Playtime Guard** (`PTGD00001`) from the PS4 Home Screen:
   - The app launches its bundled background service (`playtime_guard.elf`) via `elfldr` / GoldHEN and syncs runtime files to `/data/playtime-guard/`.
   - Pick your limit, scope, counting mode, and power action, or switch to **Settings & Alerts** (`R1`) to toggle **Start Automatically With System**, **Rest Mode / Turn Off**, and **Parental Control PIN**.
4. Press **Circle** (or the PS button) to leave the app and launch any game—the background guard stays active until time runs out.

### Controller Shortcuts

| Control | Action |
| --- | --- |
| **D-Pad / Left Stick** | Navigate controls and adjust presets |
| **Cross** | Select / start / confirm |
| **Circle** | Back to main tab / exit app |
| **L1 / R1** | Switch between **Playtime Limit** and **Settings & Alerts** tabs |
| **L2 / R2** | Fine-adjust custom minutes (`-1m` / `+1m`) |
| **Square** | Send an instant test notification to the PS4 |

## Architecture

```
ps4-playtime-guard/
├── service/          # C11 background daemon (loopback HTTP API on 127.0.0.1:34288, timer engine, GoldHEN AutoRun, PS4 game probe & power actions)
├── app/              # C++20 native Piglet GLES2 TV UI (PTGD00001 .pkg, model, client, starter)
│   ├── host/         # Host preview & desktop harness
│   ├── assets/       # Inter fonts, GLSL/compiled shader binaries, UI SFX
│   ├── sce_sys/      # PS4 param.json & icon0.png
│   └── tools/        # OpenOrbis toolchain bootstrap, asset validator, Ninja & PKG build scripts
├── tests/            # C engine unit tests & Python HTTP daemon lifecycle/integration suite
├── docker/           # Self-contained Dockerfiles for PS4 payload SDK and TV app builds
├── .deps/            # Vendored cJSON and pinned elfldr.elf
└── Makefile          # Top-level Docker, test, PS4 ELF payload, and PKG targets
```

### Runtime Files on PS4

- `/data/playtime-guard/state.json` — Saved limits, scope, daily usage counter, power action, and salted SHA-256 PIN hash
- `/data/playtime-guard/guard.log` — Service startup, notification, kill, and shutdown trace log
- `/data/playtime-guard/playtime_guard.elf` & `elfldr.elf` — Synced runtime binaries used by GoldHEN `[AutoRun]`
- `/data/GoldHEN/payloads.ini` & `/data/payloads/playtime_guard.elf` — Boot starter configuration when **Start with system** is enabled
- `/download0/playtime-guard/native-startup.log` — TV app initialization and starter log

### Local Control API (`127.0.0.1:34288`)

- `GET /api/status` — Current countdown state, active game probe, daily remaining budget, capabilities, and defaults
- `POST /api/start`, `/api/extend`, `/api/pause`, `/api/cancel` — Timer control
- `POST /api/defaults` — Persist default duration, mode, scope, alerts, power action, and GoldHEN `[AutoRun]` toggle
- `POST /api/parental/verify`, `/api/parental/enable`, `/api/parental/disable` — 4-digit PIN management
- `POST /api/test-notify`, `/api/stop` — Trigger overlay test notification or stop the daemon cleanly

## Build & Test

Host service unit/integration tests run natively with `clang`/`python3`. C++ TV app tests, PS4 ELF payloads, and `.pkg` builds run inside self-contained Docker images built directly from upstream sources (`ps4-payload-dev/sdk` and `OpenOrbis/OpenOrbis-PS4-Toolchain`) via the Dockerfiles in `docker/`:

```sh
make docker-images   # Build local ps4-payload-sdk and ps4-app-build Docker images (one-time)
make bootstrap-deps  # Download OpenOrbis toolchain & GoogleTest into app/.deps/ (one-time)
make test            # Run C service unit/integration tests + C++ TV app GoogleTest suite (ASAN/UBSAN)
make payload         # Build PS4 service ELFs -> build/playtime_guard.elf
make pkg             # Package PS4 TV app -> build/PlaytimeGuard-PS4.pkg
make preview         # Render 1920x1080 headless GLES2 UI screenshots -> app/build/preview/pictures/
make clean           # Remove build/, app/build/, and app/dist/
```

## License

Licensed under the [GNU General Public License v3.0 or later](LICENSE).
