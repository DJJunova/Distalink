<p align="center">
  <img src="docs/images/logo.png" width="104" alt="Distalink">
</p>

<h1 align="center">Distalink</h1>

<p align="center">
  <b>Play your PS5, PS4 or Xbox on your Windows PC, enlarged to 4K.</b><br>
  A free and open-source remote play client with GPU decoding, RTX Video Super Resolution, DLSS, FSR and XeSS, frame generation and a modern interface.
</p>

<p align="center">
  <a href="https://github.com/DJJunova/Distalink/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/DJJunova/Distalink?label=release&color=4b3fe4"></a>
  <a href="https://github.com/DJJunova/Distalink/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/DJJunova/Distalink/total?color=4b3fe4"></a>
  <a href="LICENSE"><img alt="License: AGPL-3.0" src="https://img.shields.io/github/license/DJJunova/Distalink?color=4b3fe4"></a>
  <img alt="Windows 10 and 11, 64-bit" src="https://img.shields.io/badge/Windows-10%20%7C%2011%20(x64)-4b3fe4">
  <a href="https://github.com/DJJunova/Distalink/stargazers"><img alt="Stars" src="https://img.shields.io/github/stars/DJJunova/Distalink?style=flat&color=4b3fe4"></a>
</p>

<p align="center">
  <a href="https://github.com/DJJunova/Distalink/releases/latest"><b>Download</b></a> ·
  <a href="#features">Features</a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#install">Install</a> ·
  <a href="#building-from-source">Build</a> ·
  <a href="README.fr.md">Français</a>
</p>

![The Distalink home screen](docs/images/home.png)

Distalink streams your PlayStation 5, PlayStation 4 or Xbox (One, Series X|S) to a Windows PC: a PlayStation over your local network with the Remote Play protocol of [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng), an Xbox at home or away through Microsoft's servers, over WebRTC. It is built for large, high-refresh-rate displays: the picture is decoded on the graphics card, enlarged to 4K with the best method your PC offers, and shown with as little delay as possible.

Distalink was called PSRemote up to version 0.2. Updating from PSRemote keeps your settings, paired consoles and PlayStation Network sign-in.

## Features

- **Finds and wakes your PlayStation** on the local network, or adds it by address; playing away from home through PSN is in, but does not work yet: on a real PS5, PlayStation Network refuses the session (HTTP 403 on its notification connection), cause under investigation.
- **Xbox too** (One, Series X|S), at home or away, through Microsoft's servers: sign in with a code on microsoft.com/link, your consoles are listed and woken from here, the picture (H.264, 1080p or 720p at 60 fps) goes through the same 4K upscaling and frame generation as a PS5's, with sound, controller and rumble. Checked end to end against a pretend console.
- **Up to 1080p at 60 frames per second**, H.264 or HEVC, HDR 10-bit included, bitrate up to 100 Mb/s, decoded on the GPU (D3D11VA), with a receive path hardened for high bitrates.
- **4K upscaling**, one selector: RTX Video Super Resolution (driven by Distalink with four quality levels, or by the driver), **DLSS 4.5 / 4**, **AMD FSR** (FSR 4 on the Radeon cards that have it, FSR 3.1 elsewhere), **Intel XeSS**, Lanczos, bicubic. DLSS, FSR and XeSS are made for games; on a video stream Distalink enlarges the picture first, then hands it to them to steady it from one picture to the next (see [About 4K](#about-4k) for what that measures).
- **Frame generation x2 to x6**, computed by Distalink on the GPU from the stream's motion and paced to your display's refresh rate. It recognises a game running at 30 frames per second inside the 60 fps stream (every picture then arrives twice) and spreads the computed pictures evenly between two real pictures of the game, instead of between a picture and its copy. Rebuilt in 0.7 after a first try on a real PS5 showed far too many artifacts: every point of both pictures is now drawn where its own motion puts it, what is in front wins, what is fixed on screen (a HUD) is recognised from the pictures themselves and left alone. On a game-like test scene whose every instant is known exactly, the share of the picture that is visibly wrong went from 5.9 % to 2.8 % (game at 30) and from 2.6 % to 1.2 % (game at 60), the plainly wrong share from 2.3 % to 0.8 % and from 0.9 % to 0.2 %.
- **Lookout**: stuck in a queue, on a loading screen or waiting for a download? Set the lookout from the quick menu and do something else on your PC: Windows notifies you when the controller rumbles, when the screen changes or when sound comes back.
- **HDR10 output** for HDR streams, **RTX Video HDR** for SDR ones, and a 10-bit colour path.
- **Controllers, keyboard and mouse**: DualSense (touchpad, gyroscope, rumble, adaptive triggers), DualShock 4 and other controllers, remappable keys and buttons, controller shortcuts; on an Xbox, your controller acts as an Xbox controller. Without a controller that rumbles, the game's **rumble is drawn on screen**, as a glow on the edges of the picture; and the mouse can aim **through the gyroscope** (experimental): it is sent as the controller's motion, for PlayStation games with gyro aiming.
- **Low latency**: priority threads, "latest frame" pacing, an on-screen HUD with latency, bitrate and losses, and a network diagnostic.
- **A modern interface** in English and French: simple settings with an "Advanced settings" switch, each setting in a single place, stream profiles, screenshots, shortcuts, themes.
- **Automatic updates** from the releases published here: checked at start-up and every 12 hours (or with **About > Check for updates**), downloaded outside streams, verified against GitHub's SHA-256, installed when you close Distalink (Windows asks for consent).

## Screenshots

| Welcome | Picture and 4K | Settings |
| --- | --- | --- |
| ![Welcome screen](docs/images/welcome.png) | ![Picture and 4K](docs/images/image.png) | ![Stream settings](docs/images/settings.png) |

## Install

Download **`Distalink-…-Setup.exe`** from the [latest release](https://github.com/DJJunova/Distalink/releases/latest) and run it: one file, with everything. It is not signed yet: if Windows says "Windows protected your PC", choose "More info", then "Run anyway". The technologies of NVIDIA (DLSS, RTX Video Super Resolution driven by Distalink, RTX Video HDR), AMD (FSR) and Intel (XeSS) are components of that installer, ticked by default; their licences are shown before anything is installed (see [below](#the-technologies-of-nvidia-amd-and-intel)).

**PlayStation (PS5, PS4)**

1. On the console, enable **Settings > System > Remote Play > Enable Remote Play**. To wake it from the PC, also enable, in **Settings > System > Power Saving > Features Available in Rest Mode**, "Stay Connected to the Internet" and "Enable Turning On PS5 from Network".
2. In Distalink, sign in to PlayStation Network. The sign-in happens on Sony's own page: Distalink never sees your password.
3. Pair the console with the 8-digit code shown in **Settings > System > Remote Play > Pair Device**, then click **Connect**.

**Xbox (One, Series X|S)**

1. On the console, open **Settings > Devices & connections > Remote features** and check "Enable remote features". To wake it from the PC, choose the "Sleep" power mode.
2. In Distalink, **Sign in with Microsoft (Xbox)** (on the Consoles page, or with the Xbox button at the top) shows a code to enter on microsoft.com/link. The sign-in happens on Microsoft's own page: Distalink never sees your password.
3. Your consoles appear in the list, with their state: click **Connect**, or **Wake and play** for one in Sleep mode. Away from home, if the connection fails, forward ports 9002 and 3074 to the console on your router.

Later versions install themselves (see **About > Updates**), with the components you chose.

Requirements: 64-bit Windows 10 (1809 or later) or Windows 11, the Microsoft Edge WebView2 component (part of Windows 11), and a PS5 or PS4 with Remote Play enabled, or an Xbox One or Series X|S with remote features enabled and its Microsoft account. A graphics card that decodes HEVC is recommended; RTX Video Super Resolution and DLSS need an NVIDIA RTX card, FSR and XeSS a graphics card with Direct3D 12 (any make).

## About 4K

Neither a PlayStation nor an Xbox sends more than 1080p over remote play, whatever the application. Distalink asks for 1080p at the highest bitrate and enlarges it on your PC; it always shows the resolution it really receives.

DLSS, FSR and XeSS are made for games: they assemble pictures a game shifts by a fraction of a pixel every time, with their exact motion and depth. A video stream has none of that, so Distalink enlarges the picture first (RTX Video Super Resolution when it is there, the Lanczos filter otherwise), then hands it to the chosen technology at its own size, to steady it from one picture to the next. Measured on a game-like test scene whose exact picture is known at every instant (960 x 540, HEVC at 8 Mb/s, enlarged to 1080p; RTX 5080, DLSS 4.5, FSR 3.1.6, XeSS 2.0.2):

| Method | Fidelity (PSNR) | Share of the picture visibly wrong | Detail kept | Cost from 1080p to 4K |
| --- | --- | --- | --- | --- |
| RTX Video Super Resolution (quality 4) | 31.7 dB | 1.9 % | 0.90 | 3.7 ms |
| RTX VSR then DLSS 4.5 (model M) | 31.2 dB | 2.4 % | 0.74 | 8.8 ms |
| RTX VSR then FSR 3.1.6 | 31.2 dB | 2.4 % | 0.78 | 5.5 ms |
| RTX VSR then XeSS 2.0.2 | 31.2 dB | 2.7 % | 0.60 | 5.8 ms |
| Lanczos | 30.0 dB | 4.9 % | 0.51 | 0.13 ms |
| Lanczos then FSR 3.1.6 | 29.8 dB | 5.1 % | 0.52 | 2.7 ms |
| Lanczos then XeSS 2.0.2 | 29.5 dB | 6.2 % | 0.42 | 3.0 ms |

RTX Video Super Resolution alone stays the most faithful, and Automatic chooses it. After it, the three technologies are level in fidelity and halve the flicker of a still picture (the change from one picture to the next goes from 1.0 level with RTX VSR alone to 0.43 to 0.53), for some detail and 2 to 5 ms of graphics card. Without RTX VSR, none of them does better than the Lanczos filter alone on this scene; enlarging by themselves, as in a game, all three are below it. DLSS 5 is not there because NVIDIA has not published its SDK; AMD's AFMF is a driver feature an application cannot drive; XeSS Frame Generation needs what only a game engine has. More measurements, and their limits, are in the [French README](README.fr.md#à-propos-de-la-4k).

## The technologies of NVIDIA, AMD and Intel

DLSS, RTX Video Super Resolution driven directly, RTX Video HDR (NVIDIA), FSR (AMD) and XeSS (Intel) are not free software, and none of them is in this repository. Each lives in a module of its own that Distalink loads at run time when it finds it next to itself, through a small C interface, and Distalink works the same without them:

- `nvidia\distalink_nvidia.dll` holds everything done with NVIDIA's SDKs (the NGX library, `nvngx_dlss.dll`, `nvngx_vsr.dll`, `nvngx_truehdr.dll`), under the NVIDIA RTX SDKs licence;
- `upscalers\distalink_upscalers.dll` drives AMD's and Intel's own signed libraries (`amd_fidelityfx_*.dll`, `libxess.dll`), each under its maker's licence. FSR and XeSS only exist for Direct3D 12, so this module opens a Direct3D 12 device of its own on the same graphics card and exchanges pictures with Distalink's Direct3D 11 one.

The code Distalink adds to these modules is under the MIT licence ([`nvidia/LICENSE.txt`](nvidia/LICENSE.txt), [`upscalers/LICENSE.txt`](upscalers/LICENSE.txt)). **Distalink itself** is free software under the GNU AGPL v3, and that is what this repository holds.

The installer published with each release contains the program and these modules as separate components: each in its own folder with its maker's licence, shown before installing, and each can be left unticked. Built from this repository alone, Distalink has none of them; the build scripts fetch the kits that are public (DLSS, FSR, XeSS), and the application says in **Picture and 4K** what a copy lacks.

## Status

Version 0.7. Distalink is used every day on a PS5: sign-in, pairing, waking from rest mode, 1080p HEVC stream, controller and keyboard. Playing away from home through PSN was tried on a real PS5 and does not work yet (see above). Xbox remote play and what came with 0.6 (the lookout, rumble on screen, gyro mouse aiming) are checked against a pretend console and on test streams. Frame generation was rebuilt in 0.7 after a first try on a real PS5 with a game at 30 frames per second: its rate was recognised, but the pictures showed too many artifacts. The [French README](README.fr.md#état-du-projet) lists what was verified, and how.

## Building from source

Requirements, all free: Visual Studio Build Tools 2022 with the "Desktop development with C++" workload (its CMake and vcpkg components are used as they are), MSYS2 in `C:\msys64` with the UCRT64 toolchain (`pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf`), git and Python 3.

```powershell
git clone https://github.com/DJJunova/Distalink.git
cd Distalink
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

The first build downloads and compiles the libraries (FFmpeg, SDL, OpenSSL…): count twenty to forty minutes. The result is in `dist\Distalink`. Intermediate files go to `C:\DistalinkBuild` (set `DISTALINK_BUILD_ROOT` to change it). `scripts\fetch-deps.ps1` fetches chiaki-ng at the expected version and applies `patches\chiaki-ng`. It also fetches the kits that are public: NVIDIA's DLSS SDK, AMD's FSR SDK and Intel's XeSS SDK (each library is checked against its maker's signature); the RTX Video SDK needs an NVIDIA Developer account (see [`third_party/nvidia/LISEZMOI.txt`](third_party/nvidia/LISEZMOI.txt) and [`third_party/upscalers/LISEZMOI.txt`](third_party/upscalers/LISEZMOI.txt)). With a kit there, the build also produces its module; `-NoNvidia` and `-NoUpscalers` leave them out, and the program is then exactly what this repository holds. `creer_installeur.bat` makes the installer with [Inno Setup 6](https://jrsoftware.org/isdl.php) (`--sans-technos`: the program alone), and `scripts\test-installer.ps1` tries it without touching an installed copy.

```
core\        distalink_core.dll: the protocol (chiaki-ng) behind a stable C interface
app\         Distalink.exe: window, Direct3D 11 rendering, decoding, sound, controllers, session
ui\          the interface (HTML, CSS, JavaScript modules, no build step)
nvidia\      distalink_nvidia.dll: the module for NVIDIA's technologies (MIT licence for its own code)
upscalers\   distalink_upscalers.dll: the module for AMD FSR and Intel XeSS (MIT licence for its own code)
installer\   the Inno Setup script and the installer's texts
patches\     changes applied to third-party sources
```

## Contributing

Bug reports, ideas and pull requests are welcome, in English or French: see [CONTRIBUTING.md](CONTRIBUTING.md). Questions and ideas can also go to [Discussions](https://github.com/DJJunova/Distalink/discussions). Report security problems privately, as [SECURITY.md](SECURITY.md) explains.

If Distalink is useful to you, a ⭐ on GitHub helps other players find it.

## License and credits

Distalink is distributed under the GNU Affero General Public License version 3 ([LICENSE](LICENSE)), like chiaki-ng, whose protocol library it uses. Thanks to Florian Märkl (Chiaki) and to the chiaki-ng team. Xbox remote play follows what the public projects Greenlight, xbox-xcloud-player and xal-node (UnknownSKL), XStreaming (Geocld) and Better xCloud (redphx) described of it. Libraries: FFmpeg, SDL 3, OpenSSL, libcurl, Opus, [libdatachannel](https://github.com/paullouisageneau/libdatachannel) and [libjuice](https://github.com/paullouisageneau/libjuice) (MPL 2.0), nlohmann/json, WIL, Microsoft Edge WebView2, Preact and htm. Fonts: Bricolage Grotesque, Inter, JetBrains Mono (SIL Open Font License).

Distalink is affiliated with neither Sony Interactive Entertainment nor Microsoft, nor endorsed by them. "PlayStation", "PS5", "PS4" and "DualSense" are trademarks of Sony Interactive Entertainment; "Xbox" is a trademark of Microsoft. Distalink is neither sponsored nor endorsed by NVIDIA, AMD or Intel; NVIDIA, RTX and DLSS are trademarks of NVIDIA Corporation, AMD, Radeon and FidelityFX of Advanced Micro Devices, Inc., Intel, Arc and XeSS of Intel Corporation.
