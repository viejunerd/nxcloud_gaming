<p align="center"><img src="assets/logo.png" width="220" alt="NXCloud Gaming logo"></p>

# NXCloud Gaming

A standalone, open-source **Xbox Cloud Gaming (xCloud) client for the Nintendo
Switch and Nintendo Switch 2** (homebrew). Sign in with your Microsoft account
and stream your Game Pass library natively — WebRTC connection, hardware H.264
decoding and GPU rendering are all done on the console, with no companion apps
or PCs involved.

It is based on [green-nx](https://github.com/rmrf404/green-nx) and its
[Switch 2 port](https://github.com/davidkalil10/green-nx_switch-2), and was
called that until version 1.1.0. Coming from there, the app moves its folder on
the SD card to the new name by itself (sign-in, favorites and settings stay);
only the old `.nro` has to be deleted by hand.

**Fully working:** sign-in, game library with box art and search, and smooth
720p / 1080p / 1080p HQ streaming with audio and full controller input. 1440p
on Switch 2 is new and has been tried little.

> **Nintendo Switch 2 support** added by **David Kalil Braga** ([@davidkalil10](https://github.com/davidkalil10)), compatible with **hbmenu** (`ounce-hbmenu`) and **kaiHEN**, using [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (`libounce` + `OunceVK` + `GSV1/viddec`).
> Special thanks to **rmrf404** and the original **[rmrf404/green-nx](https://github.com/rmrf404/green-nx)** project (and its contributors) for creating and maintaining the original Nintendo Switch client that made this Switch 2 port possible.

## What it looks like

![Going through the styles in Settings](docs/screenshots/styles.webp)

**Twenty-six library styles**, one press of the right stick apart. Settings shows
the one in use live, with your own games in it.

| | |
| --- | --- |
| ![Coverflow, with the latest additions](docs/screenshots/library-news.jpg) **Coverflow**, and the notice of the latest additions | ![Classic](docs/screenshots/library-classic.jpg) **Classic**, the app's own grid |
| ![Glass, changing its colours](docs/screenshots/look.jpg) **Colours & fonts** of each style, seen as you change them | ![List of styles](docs/screenshots/styles-list.jpg) **The list of styles**, each shown as you move over it |

![Twenty more of the styles](docs/screenshots/all-styles.jpg)

### What this version adds

What is in neither green-nx nor its Switch 2 port, besides the styles above,
which come with their engine from
[nx2-flow](https://github.com/Olmectron/nx2-flow).

**Over the game, without leaving it.** A wheel of shortcuts, a panel that puts
the achievements, the clock and the battery around a smaller game, and a menu
with the picture, the controls, the widgets and the achievements.

![The wheel, the panel and the menu over the game](docs/screenshots/playing.webp)

| | |
| --- | --- |
| ![Shortcuts wheel](docs/screenshots/wheel.jpg) **Shortcuts wheel** (hold ZL + ZR + right, right stick, let go) | ![Panel](docs/screenshots/panel.jpg) **Panel**: the game a little smaller, the rest around it |
| ![Menu over the game](docs/screenshots/menu.jpg) **Menu over the game** (ZL + ZR + down) | ![Achievements in the menu](docs/screenshots/menu-achievements.jpg) **The achievements, while you play**: A pins one |
| ![Widgets and the pinned achievement](docs/screenshots/widgets.jpg) **Small widgets** in a corner, and the pinned achievement | ![Achievement unlocked](docs/screenshots/achievement-unlocked.jpg) **Notice** when you unlock an achievement |
| ![Picture of one game](docs/screenshots/menu-picture.jpg) **Picture of each game**: brightness, contrast, saturation and colour blindness | ![Controls profile](docs/screenshots/controls-profile.jpg) **Controls profiles**, ready-made or your own |
| ![Captures](docs/screenshots/captures.jpg) **Captures** of each game: clean screenshots and 30-second clips | ![Turbo and two buttons at once](docs/screenshots/buttons.jpg) **Your own buttons**, with turbo and two at once |
| ![Continue when opening](docs/screenshots/continue.jpg) **Straight back** to where you left it | ![Weak connection](docs/screenshots/weak.jpg) **Weak connection notice**, here with the debug HUD |

**Know before you wait, and while you play.** How long the queue is, on the
game's page; which of Xbox's servers is near, and playing on the one you like;
and the connection in figures, over the game.

| | |
| --- | --- |
| ![Queue on the game's page](docs/screenshots/queue.jpg) **The queue, before you go in** | ![Servers](docs/screenshots/servers.jpg) **Xbox's servers**, how far each is, and the one you choose |
| ![Connection](docs/screenshots/menu-connection.jpg) **The connection in figures**, with the last minute of ping | ![Ping and data widgets](docs/screenshots/widget-ping.jpg) **Ping and data used**, as widgets |
| ![Guide of an achievement](docs/screenshots/menu-guide.jpg) **An achievement's guide on your phone**, in TrueAchievements | ![Mouse in games](docs/screenshots/menu-mouse.jpg) **The Joy-Con 2 as a mouse in the game** (Switch 2) |

**A loading screen worth looking at.** The game's pictures and its case, the
achievements nearest to you and the last you got, and each step of the
connection with the time it usually takes. It wears the colours of the style in
use.

![Loading a game](docs/screenshots/loading.webp)

| | |
| --- | --- |
| ![Game page](docs/screenshots/game-page.jpg) **Fuller game pages**: pictures, price, time played and achievements | ![Achievements](docs/screenshots/achievements.jpg) **Achievements**, with the date and how far along the others are |
| ![Browse tab](docs/screenshots/browse.jpg) **Browse tab**: the whole catalog | ![Sort and filter](docs/screenshots/filters.jpg) **Sort & filter**, and save the search |
| ![Settings of the TV](docs/screenshots/settings-upscale.jpg) **TV and handheld** with settings of their own | ![Mouse pointer](docs/screenshots/mouse.jpg) **Mouse in the menus** (Joy-Con 2, Switch 2) |

**Upscaling up to 4K** (Switch 2), with AMD FSR 1. A piece of a 1080p picture
taken to 2160p; open it to see it whole:

![Off, clean and textured](docs/screenshots/upscaling.jpg)

<sub>These are drawn on a computer by the app's own code, not captured on a
console. The catalog, covers and pictures are the Microsoft store's, and belong
to their owners; the achievements, the captures, the time played and the figures of the
connection are made up, and the game behind the menu and the upscaling is one of the store's
pictures.</sub>

## Features

- Microsoft **device-code sign-in** (no password typed on console); tokens
  cached on SD
- **Game library** with box-art covers, quality settings, and search that
  covers the **whole xCloud catalog** — titles you cannot stream yet are
  flagged with what they need (Game Pass, ad-supported), and a game that is
  not on xCloud at all says so instead of "nothing found"
- **Game pages** with the store's description, screenshots and US price, and
  **how long you have played** each game. The last one waits first in the list.
- **Random game** out of what is listed, filters included.
- **Saved filters**: keep a search of the Browse tab and go back to it.
- **Library news**: the first time, the games added in the last week; from then
  on, the ones new since you last looked. And a notice before one of your
  favorites leaves Game Pass.
- **Updates itself**: when a new version comes out here it says so, downloads it
  while you are in the library, checks it and puts it in place. Switch 2 only
  needs the app opened again; Switch 1 installs it as the app closes.
- **A loading screen worth looking at**: the game's own pictures and its case,
  your achievements in it (the nearest ones first), how long you have played,
  what the buttons do, and each step of the connection with the time it usually
  takes. **◀ ▶** goes through it.
- **Achievements** of each game on its page, with the date, the Gamerscore and
  how far along the others are.
- **Settings of each game**: any of them can have its own quality, buttons and
  the rest. And, if you like, **other settings for the TV and for the handheld
  screen**: picture, volume, vibration, gyro and touch.
- **Your own buttons**: each one can be whatever you want in the game.
- **Aiming by moving** the controller or the console (off by default): always,
  or only with LT pressed, with five sensitivities.
- **Sticks** to your liking: inverted, gentler or quicker, with a deadzone.
- **Mouse in the menus** (Switch 2): slide a Joy-Con 2 on its edge over the
  table and a pointer comes out; R or ZR click, its stick is the wheel.
- **Mouse in games** (Switch 2, off by default, in Settings and in the menu over
  the game): the same Joy-Con 2 looks around. *Right stick* works in any game;
  *Mouse* (experimental) sends a real one, with ZR and R as its buttons, in the
  games Xbox marks as playable with mouse and keyboard. Five sensitivities.
- **The queue on the game's page**, before you go in: whether there is one, and
  about how long.
- **Choose the server** (Settings → *Xbox server*): the list Xbox gives your
  account, with how far each one is. Left on *Automatic*, Xbox chooses.
- **1440p streaming** (Switch 2), for the games Xbox gives it in with Game Pass
  Ultimate; the rest come in 1080p.
- **The wait, estimated**, when Xbox has a queue, and a **weak connection
  notice** over the game when the network is to blame.
- **Upscaling up to 4K** (Switch 2, off by default, in Settings and in the menu
  over the game): AMD FSR 1 to 1080p, 1440p or 2160p, sharpened by *Sharpness*.
  Its *Textured* style keeps the grain of wood, stone and cloth.
  It is for a 1440p or 4K TV; the handheld screen is 1080p.
- **Menu over the game** (**ZL + ZR + down**) in six sections: the game, its
  picture and sound, the controls, the widgets, the achievements and the
  connection.
- **The connection in figures**: server, ping with its last minute, speed, lost
  packets and frames, decoding time and the data used, in all and per hour.
- **Guides of the achievements**: a code to scan with the phone opens the one
  chosen in [TrueAchievements](https://www.trueachievements.com), from the
  game's page or while you play.
- **Shortcuts wheel** (hold **ZL + ZR + right**, or any button you give it):
  panel, screenshot, last 30 seconds, volume, menu, Xbox button and leaving.
- **Panel**: the game a little smaller, with your achievements, the clock, the
  battery, the time played and the connection around it.
- **Widgets** over the game, each on its own, all off by default: clock,
  battery, time played, connection with its ping and data used, in the corner and
  strength you like.
- **One achievement pinned** over the game, with how far along it is, and a
  **notice** when you unlock one. Xbox is asked once a minute.
- **Clean screenshots**, without menus, at the size the video comes in, and the
  **last 30 seconds** as an MP4 with sound, untouched (*Keep the last 30
  seconds* has to be on; nothing is written until you ask). They are on the
  game's page (**L**), behind its loading screen, and in
  `sdmc:/switch/nxcloud-gaming/captures/`. Clips are watched on a computer or a
  phone.
- **Picture of each game**: brightness, contrast, saturation and three
  corrections for colour blindness.
- **Controls profiles**: standard, shooter, racing and left-handed, or your own
  with a name, for all games or for one.
- **Turbo**, and **two buttons with one press**, in *Change buttons*.
- **Continue when opening**: the app offers the last game as it opens, and **A**
  takes you straight into it (it can be turned off in Settings).
- **Up to four players**: the controllers paired with the console as players 2,
  3 and 4 play too, in games that allow it. Only the first one vibrates.
- **Touch in games** (experimental, off by default, in Settings): one finger on
  the screen reaches the game, for those made for touch.
- The screen stays on while you play.
- **Browse tab** to sort and filter the library like xbox.com: recently added,
  release date, title, popularity or price; by genre, availability,
  subscription, players, input, age rating, price, technical features,
  language and accessibility
- **26 library styles**: 3D shelves, cover flow, carousels, grids, lists, glass
  and pixel-art cartridges, or the classic grid — each with its
  colours, font, glass and 3D cases to change, and a live preview in Settings,
  plus styles of your own from the SD card (see [Styles](#styles))
- Menus in **English, Spanish, French, German, Italian and Portuguese**: the console's language by default, or the one
  picked in Settings → Language (the games' own is *Game language*)
- **Native WebRTC streaming**: ICE (Teredo), DTLS-SRTP, SCTP data channels,
  RTP video/audio, NACK/PLI recovery — implemented on-console
- **Hardware H.264 decoding** (`NVDEC` via FFmpeg's `NVTEGRA` hwaccel on Switch 1; native `GSV1` / `viddec` on Switch 2) with **GPU rendering** (`deko3d` zero-copy on Switch 1; `OunceVK` OpenGL ES 3.0 with luma sharpening and debug HUD on Switch 2)
- Opus audio, 60 fps video, quality tiers of 720p, 1080p, 1080p HQ and, on
  Switch 2, 1440p
- **Ad-supported streaming** for free-to-play titles: no subscription needed,
  streamed from Microsoft's ad-supported offering (sessions are capped by the
  server, and the console tells you before you start)

## Requirements

- **Nintendo Switch:** running the [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) custom firmware
- **Nintendo Switch 2:** compatible with **hbmenu** (`ounce-hbmenu`) and **[kaiHEN](https://github.com/ouncebrew/kaihen)** (use `nxcloud-gaming-switch2.nro`)
- An **Xbox Game Pass** subscription for the subscription catalog — every tier
  (Essential, Premium, Ultimate) includes Cloud Gaming; Ultimate streams the
  largest catalog at the highest quality. Games you already own stream without
  one, and so do free-to-play titles offered with ads
- A 5 GHz Wi-Fi connection is recommended

## Install

1. From the [latest release](https://github.com/viejunerd/nxcloud_gaming/releases/latest), copy `nxcloud-gaming.nro` (Switch 1) or `nxcloud-gaming-switch2.nro` (Switch 2) to `sdmc:/switch/` on your SD card (or send via Netloader / `nxlink`).
2. On Switch 1, launch **in title mode** — hold **R** while starting an installed game.
   (Applet mode does not have enough memory for hardware video decoding.)
   On Switch 2, launch `nxcloud-gaming-switch2.nro` from `ounce-hbmenu`.
3. Sign in once with the device code shown on screen (`microsoft.com/link`).
   Tokens and the game list are cached in `sdmc:/switch/nxcloud-gaming/`.

### Controls

| Context | Buttons |
| --- | --- |
| Library | Left stick / d-pad move (hold to scroll) · **A** open · **X** favorite · **Y** search · **L** / **R** tabs · **-** sort & filter · **left stick press** random game · **ZR** refresh · **ZL** settings · **+** exit |
| Styles | Press the **right stick** for the next style · right stick turns the selected case · touch works everywhere |
| Game page | D-pad buttons and screenshots · **A** select · **X** favorite · **Y** full description · **R** achievements · **L** captures · **-** its settings · **B** back |
| Achievements | D-pad move · **A** its guide on your phone · **B** back |
| Sort & filter | D-pad move · **A** pick · **X** clear filters · **B** back |
| Settings | Style, colours & fonts, language, stream quality, button layout and the rest · **◀ ▶** change · **A** open |
| Mouse (Switch 2) | A Joy-Con 2 on its edge: **R** / **ZR** click (**L** / **ZL** on the left one) · its stick scrolls · any other button puts the pointer away. In a game, with *Mouse in games* on, it looks around |
| In stream | Xbox controls mapped from the Switch pad · hold **-** + **+** to quit · **ZL + ZR + down** menu · hold **ZL + ZR + right** shortcuts wheel · **ZL + ZR + up** controller recovery · **ZL + ZR + -** debug HUD |
| Menu over the game | **L** / **R** section · d-pad up and down choose · **◀ ▶** change · **A** do it, or pin an achievement · **X** its guide · **B** back to the game · touch works too |
| Shortcuts wheel | Right stick points · let go to do it · let go in the middle for nothing |
| Change buttons | **◀ ▶** change · **A** turbo · **ZL** / **ZR** second button · **X** as it was · **Y** all as they were · **B** back |

## Styles

**Settings → Style** shows the style in use, live and with your own games:
**◀ ▶** goes to another one. **A** opens the list of them all, each shown as you
move over it: there **A** uses it, **◀ ▶** leaves it out of (or puts it back in) the ones a
stick press goes through. **Settings → Colours & fonts** changes the look of
the style in use — background, accent, text and panel colours (from swatches,
or typed as `#RRGGBB`), font, text size, glass, reflections, 3D cases. Every
style keeps its own look, and "The style's own look again" undoes it.

The styles and their engine come from
[nx2-flow](https://github.com/Olmectron/nx2-flow). A style is a folder with a
`style.json` (background, palette, texts, buttons) and a `layout.js` (where each
game stands), and nx2-flow's own can be used as they are:

- Put it, as a folder or a `.zip`, in `sdmc:/switch/nxcloud-gaming/styles/`.
- Or press **X** on a built-in style in the list to copy it there, edit the
  copy, and press **Y** to read it again without leaving the app.

A style with an error is marked in the list with what is wrong, and the app goes
back to Classic rather than leaving a broken screen. Not supported from
nx2-flow: its sounds and music, launch screens, pointer, animated GIFs (only
their first frame shows) and moving games between places. The built-in styles
live in `styles/`; after changing one, run `python3 tools/embed_styles.py`.

## Build

No local toolchain needed — everything builds inside the
`devkitpro/devkita64` Docker image:

```sh
# 1. Build the WebRTC dependencies once (libpeer, libsrtp, usrsctp, mbedTLS)
bash deps/build-switch.sh

# 2. Build the app
docker run --rm -v "$PWD":/src -w /src devkitpro/devkita64 make
```

The result is `nxcloud-gaming.nro`. A small desktop harness
(`make -f Makefile.pc`) builds the core (auth/catalog/signaling) for
development on a PC:

```sh
./build/pc/nxcloud login            # device-code sign-in
./build/pc/nxcloud games            # the playable library, with names
./build/pc/nxcloud search cyberpunk # the whole catalog, with availability
./build/pc/nxcloud stream-test FORTNITE --ads   # ad-supported offering
```

### Nintendo Switch 2 (`nxcloud-gaming-switch2.nro`)

Built with devkitA64 + [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (`libounce` + `OunceVK`):

```sh
# 1. Build the Switch 2 WebRTC dependencies once (libpeer, libsrtp, usrsctp, mbedTLS)
bash deps/build-switch2.sh

# 2. Build the Switch 2 .nro inside an ounce-devkit container
docker run --rm -v "$PWD":/src -w /src ounce-devkit make -f Makefile.switch2

# 3. Verify Switch 2 OUN0 startup header, ASET assets and link map
python3 tools/verify_switch2_package.py nxcloud-gaming-switch2.nro --link-map build-switch2/nxcloud-gaming-switch2.map
```

### Layout

```
src/core/            auth, catalog, HTTP, xCloud session + protocol,
                     the menus' translations (i18n.*, lang_es.hpp)
src/switch/          UI (SDL2), covers, input, the library's styles (skin.*)
src/switch/styles/   nx2-flow's style engine, and its drawing on SDL2
styles/              the built-in styles (style.json + layout.js each)
src/switch/stream/   streaming engine: WebRTC glue, RTP jitter buffer,
                     NVDEC/deko3d (Switch 1) & viddec/OunceVK GLES3 (Switch 2),
                     Opus audio
shaders/             deko3d video shaders (compiled by uam during Switch 1 make)
deps/                build scripts (build-switch.sh / build-switch2.sh) + patches
tools/               Switch 2 NRO & link-map verifier (verify_switch2_package.py),
                     styles and logo embedders (embed_styles.py, embed_logo.py)
assets/              the logo (icon.jpg is the one the home menu shows)
vendor/              single-file libraries and QuickJS-ng
```

## Credits & Third-party software

- **Original project:** [rmrf404/green-nx](https://github.com/rmrf404/green-nx) by **rmrf404** and contributors — thank you for building and open-sourcing `green-nx`!
- **Nintendo Switch 2 port:** **David Kalil Braga** ([@davidkalil10](https://github.com/davidkalil10)) — Switch 2 `libounce` (`GSV1`/`viddec`) hardware H.264 decoder, `OunceVK` OpenGL ES 3.0 renderer, `Makefile.switch2`, dependency builder and CI verification.
- **Switch 2 toolchain & libraries:** [ounce-devkit](https://github.com/ouncebrew/ounce-devkit), [libounce](https://github.com/ouncebrew/libounce), [OunceVK](https://github.com/ouncebrew/ouncevk), and [kaiHEN](https://github.com/ouncebrew/kaihen).

- **Guides of the achievements:** they are [TrueAchievements](https://www.trueachievements.com)', a site of its own with no relation to this project; the app only shows the code of their address.
- **Protocol reference:** [Better xCloud](https://github.com/redphx/better-xcloud) and [xbox-xcloud-player](https://github.com/unknownskl/xbox-xcloud-player), for the mouse, the servers and the queue.
- **Library styles:** [nx2-flow](https://github.com/Olmectron/nx2-flow) by **Olmectron** — the styles, their engine and pixel font (GPL-2.0-or-later; used here under the GPL's version 3).

NXCloud Gaming builds on these open-source projects:

| Project | License | Use |
| --- | --- | --- |
| [libpeer](https://github.com/sepfy/libpeer) (patched) | MIT | WebRTC: ICE / DTLS-SRTP / SCTP |
| [libsrtp](https://github.com/cisco/libsrtp) | BSD-3 | SRTP encryption |
| [usrsctp](https://github.com/sctplab/usrsctp) | BSD-3 | SCTP data channels |
| [mbedTLS](https://github.com/Mbed-TLS/mbedtls) | Apache-2.0 | TLS / DTLS crypto |
| [FFmpeg](https://ffmpeg.org) (devkitPro build with [averne's](https://github.com/averne/FFmpeg) NVTEGRA hwaccel) | LGPL-2.1+ | H.264 hardware decoding |
| [deko3d](https://github.com/devkitPro/deko3d) | zlib | GPU rendering |
| [SDL2](https://libsdl.org), SDL2_ttf, SDL2_image | zlib | UI rendering, input |
| [Opus](https://opus-codec.org) | BSD-3 | Audio decoding |
| [libcurl](https://curl.se) | curl | HTTPS |
| [AMD FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | MIT | Upscaling of the video (Switch 2) |
| [QuickJS-ng](https://github.com/quickjs-ng/quickjs) | MIT | Runs the styles' layouts |
| [nlohmann/json](https://github.com/nlohmann/json) | MIT | JSON |
| [devkitPro / libnx](https://devkitpro.org) | various | Switch toolchain and OS interface |

The patches applied to libpeer (keyframe requests, NACK, receiver reports,
REMB, data-channel fixes, Switch port) are in `deps/patches/`.

## Disclaimer

NXCloud Gaming is a **fun, experimental, non-commercial** hobby project, provided
as-is for personal use. It is **not affiliated with, endorsed by, or supported
by Microsoft or Nintendo** in any way. Xbox, Xbox Cloud Gaming and Game Pass
are trademarks of Microsoft. Nintendo Switch is a trademark of Nintendo. You
need your own valid Game Pass subscription; this project only
implements a client for a service you already pay for.

## License

[GPL-3.0](LICENSE)
