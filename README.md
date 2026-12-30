<p align="center">
  <img src="docs/images/logo.png" width="104" alt="Distalink">
</p>

<h1 align="center">Distalink</h1>

<p align="center">
  <b>Play your PS5, PS4 or Xbox on your Windows PC, in 4K.</b><br>
  A free and open-source remote play client with GPU decoding, RTX Video Super Resolution, DLSS 5, DLSS 4.5, FSR and XeSS, frame generation, and an interface you can use with your controller.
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

![The Distalink home screen: the last picture of the game, and one button to be back in it](docs/images/home.jpg)

Distalink streams your PlayStation 5, PlayStation 4 or Xbox (One, Series X|S) to a Windows PC: a PlayStation over your local network with the Remote Play protocol of [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng), an Xbox at home or away through Microsoft's servers, over WebRTC. It also plays what comes into a capture card of the PC. It is built for large, high-refresh-rate displays: the picture is decoded on the graphics card, enlarged to 4K with the best method your PC offers, and shown with as little delay as possible.

Distalink was called PSRemote up to version 0.2. Updating from PSRemote keeps your settings, paired consoles and PlayStation Network sign-in.

## Features

- **Finds and wakes your PlayStation** on the local network, or adds it by address; playing away from home through PSN is in too, but PlayStation Network has refused some sessions (HTTP 403 on its notification connection), for a reason not found yet.
- **Xbox too** (One, Series X|S), at home or away, through Microsoft's servers: sign in with a code on microsoft.com/link, your consoles are listed and woken from here, the picture (H.264, 1080p or 720p at 60 fps) goes through the same 4K upscaling and frame generation as a PS5's, with sound, controller and rumble. Checked end to end against a pretend console.
- **Capture cards**: a console plugged into a capture card of the PC is shown here with its sound, up to native 4K at 60 fps, 1080p at 120 fps or HDR, depending on the card. USB cards and adapters go through Media Foundation, internal and older ones through DirectShow. The picture then takes the same way as a stream's: upscaling, frame generation, HUD, lookout, screenshots. Measured with a pretend 4K60 card on an RTX 5080 PC: 0.5 ms to read a picture, about 6 ms from its arrival to the display at 240 Hz, none lost.
- **Up to 1080p at 60 frames per second**, H.264 or HEVC, HDR 10-bit included, bitrate up to 100 Mb/s, decoded on the GPU (D3D11VA), with a receive path hardened for high bitrates.
- **4K upscaling**, one selector: RTX Video Super Resolution (driven by Distalink with four quality levels, or by the driver), **DLSS 4.5 / 4**, **AMD FSR** (FSR 4 on the Radeon cards that have it, FSR 3.1 elsewhere), **Intel XeSS**, Lanczos, bicubic. DLSS, FSR and XeSS are made for games; on a video stream Distalink enlarges the picture first, then hands it to them to steady it from one picture to the next (see [About 4K](#about-4k) for what that measures).
- **DLSS 5** on the GeForce RTX 50 series: NVIDIA's network draws the light, the shadows and the materials of your game's picture again before it is enlarged, with a strength and three styles to choose from. Its library comes from NVIDIA by itself (see [DLSS 5](#dlss-5)).
- **Frame generation**, from x2 up to a new picture at every refresh of your display, computed by Distalink on the GPU from the stream's motion. Rebuilt in 0.8 the other way round: every refresh has its own instant of the game, and the picture of that instant is made for it. The motion is just as even with a game at 60, at 30 or irregular, with late or lost pictures, and on a 144 or 165 Hz display. Part of the usual delay is spared by carrying the motion of the last picture on for a few milliseconds; you choose how far (see [Frame generation](#frame-generation)). On GeForce RTX 40 series cards and later, NVIDIA Video Frame Generation can be the engine.
- **Lookout**: stuck in a queue, on a loading screen or waiting for a download? Set the lookout from the quick menu and do something else on your PC: Windows notifies you when the controller rumbles, when the screen changes or when sound comes back.
- **10-bit streams without HDR**: a PS5 only sends 10 bits inside its HDR10 picture (measured on a PS5 for every request), so Distalink asks for that picture and brings it back to SDR with the console's own SDR white (247 nits, measured): identical as long as nothing is brighter than white; when something is (HDR games, some artwork), it is softened rather than clipped, and the tones near white a little with it to make room. On a PS5's home screen received both ways, a dark gradient of the background has 39 levels instead of 12.
- **HDR10 output** for HDR streams, **RTX Video HDR** for SDR ones, and a 10-bit colour path.
- **Controllers, keyboard and mouse**: DualSense (touchpad, gyroscope, rumble, adaptive triggers), DualShock 4 and other controllers, remappable keys and buttons, controller shortcuts; on an Xbox, your controller acts as an Xbox controller. Without a controller that rumbles, the game's **rumble is drawn on screen**, as a glow on the edges of the picture; and the mouse can aim **through the gyroscope** (experimental): it is sent as the controller's motion, for PlayStation games with gyro aiming.
- **Even motion**: every picture is shown at a display refresh chosen for it, so that pictures stay on screen the same time each instead of landing on one refresh or the next by luck, on an irregular network too (see [Even motion on the display](#even-motion-on-the-display)).
- **Low latency**: priority threads, pictures kept back only as long as the motion needs, **NVIDIA Reflex** as an option on NVIDIA cards (0.5 to 1.4 ms less to the display, see [NVIDIA Reflex](#nvidia-reflex)), an on-screen HUD with latency, the measured time from a picture's arrival to the screen, bitrate and losses, and a network diagnostic.
- **The picture to your taste**: ready-made styles (Vivid, Cinema, Soft, Visibility, Night, Black and white), shadows, highlights, vibrance, clarity, film grain, `.cube` colour files, a clean-up of what compression leaves; and four **express settings** that change the picture and its motion in one click.
- **An interface that opens on your game**, in English and French: the last picture of each console fills the home, and one button takes you back there. Beside your consoles, **the games you last played**, with their official pictures. The settings of the picture are seen on that same picture, received on one side of a line and shown on the other, with what they cost your graphics card. All of it can be used **with the controller**, in a game too (see [The interface](#the-interface)).
- **Automatic updates** from the releases published here: checked at start-up and every 12 hours (or with **Settings > Application > Check for updates**), downloaded outside streams, verified against GitHub's SHA-256, installed when you close Distalink (Windows asks for consent).
- **Patch notes in the application**: what each release published here changed, shown once after an update and at any time in **Settings > Application > What's new**, in the language of the interface.

## Screenshots

| In the game | Picture | DLSS 5 |
| --- | --- | --- |
| ![The menu over the game](docs/images/game.jpg) | ![The settings of the picture, seen on the last picture of the game](docs/images/picture.jpg) | ![DLSS 5: its strength and its styles](docs/images/dlss5.jpg) |
| **Smoothness** | **Capture card** | **Controls** |
| ![Frame generation and evenness of motion](docs/images/smoothness.jpg) | ![A console played through a capture card, and the settings of the card](docs/images/card.jpg) | ![The controls](docs/images/controls.jpg) |

Taken in the program itself; the consoles and the games are invented.

## Install

Download **`Distalink-…-Setup.exe`** from the [latest release](https://github.com/DJJunova/Distalink/releases/latest) and run it: one file, with everything. It is not signed yet: if Windows says "Windows protected your PC", choose "More info", then "Run anyway". The technologies of NVIDIA (DLSS, RTX Video Super Resolution driven by Distalink, RTX Video HDR), AMD (FSR) and Intel (XeSS) are components of that installer, ticked by default; their licences are shown before anything is installed (see [below](#the-technologies-of-nvidia-amd-and-intel)).

**PlayStation (PS5, PS4)**

1. On the console, enable **Settings > System > Remote Play > Enable Remote Play**. To wake it from the PC, also enable, in **Settings > System > Power Saving > Features Available in Rest Mode**, "Stay Connected to the Internet" and "Enable Turning On PS5 from Network".
2. In Distalink, sign in to PlayStation Network. The sign-in happens on Sony's own page: Distalink never sees your password.
3. Pair the console with the 8-digit code shown in **Settings > System > Remote Play > Pair Device**, then click **Play**.

**Xbox (One, Series X|S)**

1. On the console, open **Settings > Devices & connections > Remote features** and check "Enable remote features". To wake it from the PC, choose the "Sleep" power mode.
2. In Distalink, **Add a console > Link my Microsoft account** shows a code to enter on microsoft.com/link. The sign-in happens on Microsoft's own page: Distalink never sees your password.
3. Your consoles appear in the list, with their state: click **Play**, or **Wake and play** for one in Sleep mode. Away from home, if the connection fails, forward ports 9002 and 3074 to the console on your router.

**With a capture card**

1. Plug the console's HDMI output into the card's input, and the card into the PC. On a PS5, turn off **Settings > System > HDMI > Enable HDCP**: the picture is black otherwise.
2. In Distalink, **Add a console**: the card is listed, click **Add**. Close the programs that use it (OBS, the maker's application): a card serves one at a time.
3. Click **Play**. The best format for playing is chosen (60 fps first, then the largest picture); 120 fps, HDR, the sound input and the colours are on the card's page, and in the menu over the game. The controller stays linked to the console: nothing goes back through a card.

Later versions install themselves (see **Settings > Application**), with the components you chose.

Requirements: 64-bit Windows 10 (1809 or later) or Windows 11, the Microsoft Edge WebView2 component (part of Windows 11), and a PS5 or PS4 with Remote Play enabled, or an Xbox One or Series X|S with remote features enabled and its Microsoft account, or a console plugged into a capture card. A graphics card that decodes HEVC is recommended; RTX Video Super Resolution and DLSS need an NVIDIA RTX card, FSR and XeSS a graphics card with Direct3D 12 (any make).

## The interface

Three places: **Play**, **Settings**, **Captures**. The home shows one console at a time, over the last picture of its game: Distalink keeps one when a session ends, on your PC and nowhere else (**Settings > Appearance** can stop that, or put another picture there). That picture is not the page's: the video engine draws it, under an interface that is transparent, darkens it only where there are words, more so when it is light, and draws nothing at all while nothing changes.

Beside the consoles are the games you last played, with their official pictures, from the history of your PlayStation or Xbox account. For PlayStation, link the list once from the home: you agree to it on Sony's own page. The Xbox one comes with your Microsoft account. The list is asked for when Distalink starts, after a session and when you come back to its window, never during a stream; it is kept on your PC with the pictures, and streamer mode hides it. Neither service lets another program start a game: choosing one takes you to the console. **Settings > Appearance** turns all of it off and deletes what was kept.

With a controller, the D-pad or the left stick moves, the bottom button accepts, the right one goes back, L1 and R1 go from one place to the next, the right stick scrolls. In a game, L1 + R1 + L3 + R3 (or Ctrl+Shift+M) opens the menu: five things to set along the bottom, a few lines for each, and the game stays in sight.

The settings have nine sections. What matters first is in view, the finer settings are one page further in, and the search (Ctrl+K) finds all of them. **Picture** sends the last picture of your game through everything a stream goes through, enlargement included: what you change shows at once, and the cost given is the one your graphics card has just taken.

What it takes, measured against 0.8.4 on the same PC (Ryzen 9 9950X, RTX 5080, 2883 x 1620 window; both processes, program and page):

| | 0.8.4 | 1.0 |
| --- | --- | --- |
| Memory reserved, on the home | 434 MB | 343 MB |
| Video memory, on the home | 272 MB | 201 MB |
| Memory in use, back on the home after a look at every page | 303 MB | 220 MB |
| Memory in use by the page, in a game | 90 MB | 64 MB |
| Work for a change of page (settings, home, controls) | 32, 19, 26 ms | 10, 6, 5 ms |
| First picture of the interface after the launch | 0.32 s | 0.30 s |

The picture settings are the exception: what they show is really made by the graphics card, RTX VSR in 4K included, so the program reserves more while that page is open (about 1330 MB against 890), as in a game, and gives it back four seconds after you leave it.

After a game, NVIDIA's libraries are given back three seconds later: the program goes from about 970 MB reserved to 410. While you play and the interface has nothing to show, its page is put out of the way altogether; it is back 4 ms after being called.

## About 4K

Neither a PlayStation nor an Xbox sends more than 1080p over remote play, whatever the application. Distalink asks for 1080p at the highest bitrate and enlarges it on your PC; it always shows the resolution it really receives. A capture card has no such limit: it brings the console's own HDMI picture, in 4K if the card can pass it to the PC.

DLSS, FSR and XeSS are made for games: they assemble pictures a game shifts by a fraction of a pixel every time, with their exact motion and depth. A video stream has none of that, so Distalink enlarges the picture first (RTX Video Super Resolution when it is there, the Lanczos filter otherwise), then hands it to the chosen technology at its own size, to steady it from one picture to the next. Since 0.8.4 what it gives back is held to the picture of the moment: no colour strays from those that picture has at the same place, and what moves gets back the detail it lost. Measured on a game-like test scene whose exact picture is known at every instant (960 x 540, HEVC at 8 Mb/s, enlarged to 1080p; RTX 5080, DLSS 4.5, FSR 3.1.6, XeSS 2.0.2):

| Method | Fidelity (PSNR) | Share of the picture visibly wrong | Detail kept | Cost from 1080p to 4K |
| --- | --- | --- | --- | --- |
| RTX Video Super Resolution (quality 4) | 31.7 dB | 1.9 % | 0.90 | 3.7 ms |
| RTX VSR then DLSS 4.5 (model M) | 31.4 dB | 2.1 % | 0.76 | 8.9 ms |
| RTX VSR then FSR 3.1.6 | 31.4 dB | 2.1 % | 0.80 | 5.7 ms |
| RTX VSR then XeSS 2.0.2 | 31.5 dB | 2.2 % | 0.67 | 5.9 ms |
| Lanczos | 30.0 dB | 4.9 % | 0.51 | 0.13 ms |
| Lanczos then FSR 3.1.6 | 29.9 dB | 5.0 % | 0.52 | 2.8 ms |
| Lanczos then XeSS 2.0.2 | 29.6 dB | 5.8 % | 0.43 | 3.2 ms |

RTX Video Super Resolution alone stays the most faithful; it is what the "Quality" express setting takes. Automatic uses the Lanczos filter, a sharp picture for hardly any work, or RTX VSR when **Evenness of motion** is set to **Maximum smoothness**. After it, the three technologies are level in fidelity and halve the flicker of a still picture (the change from one picture to the next goes from 0.53 level with RTX VSR alone to 0.23 to 0.30), for some detail and 2 to 5 ms of graphics card. Without RTX VSR, none of them does better than the Lanczos filter alone on this scene; enlarging by themselves, as in a game, all three are below it. DLSS 5 is not compared here: it changes the look of the picture on purpose (see below). AMD's AFMF is a driver feature an application cannot drive; XeSS Frame Generation needs what only a game engine has. More measurements, and their limits, are in the [French README](README.fr.md#à-propos-de-la-4k).

### DLSS 5

DLSS 5 (NVIDIA's 3D-Guided Neural Rendering) does not enlarge anything: it draws the light, the shadows and the materials of the picture again, so the look of the game changes. Distalink runs it on the picture received, before RTX Video Super Resolution (or the Lanczos filter) enlarges it; frame generation then works from what it made. **Strength** sets how much of it is kept, **Style** picks one of NVIDIA's three. It is made for games that hand it their own motion and depth; here the motion is estimated from the pictures and there is no depth.

It needs a GeForce RTX 50 series card, and nothing from you. NVIDIA's library, `nvngx_dlssnr.dll`, is in none of the kits whose files may be passed on, so it is neither in this repository nor in the installer; but NVIDIA publishes it itself, inside [RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix/releases). On a PC that can run DLSS 5, Distalink fetches that one file from there by itself (188 MB), a moment after it starts: never during a game. On a metered connection, on a nearly full disk or with automatic updates off, it waits until you choose DLSS 5. What arrives must be the very file this version was made with (its SHA-256 is in the source code). You can delete it in **Settings > Application > Log and hardware**; it then only comes back when you choose DLSS 5. An HDR stream shown in HDR goes without it.

## Even motion on the display

A display only shows a new picture when it refreshes: every 4.2 ms at 240 Hz, every 16.7 ms at 60 Hz. Some time before each refresh, Windows settles what it will show: what the programs have handed over and the graphics card has finished by then. A picture presented "as soon as it is ready" therefore goes to one refresh or to the next for a few tenths of a millisecond. A console's stream (59.94 pictures per second) and the display never run at exactly the same pace, so pictures keep passing near that limit: instead of four refreshes each, they stay three, then five, then four. No picture is lost and every average is perfect, yet the eye sees stutter, all the more so as the work done on each picture is long.

With V-Sync on, each picture is therefore handed over for a refresh chosen for it from the stream's rhythm: the graphics card says when it has finished the picture, the rhythm is the straight line that best fits when the last pictures were ready (with the room nineteen pictures in twenty need, nearly all of them on a 60 Hz display where a late one has no other refresh; next to none on a regular stream), and the picture is handed to Windows as soon as the refresh before its own has gone by. The display's refreshes are a grid drawn through the times Windows gives for them, and through many of them: on a busy desktop one such time in twenty is late. Windows' display statistics then tell at which refresh each picture was really shown. **Settings > Smoothness > Evenness of motion** sets how much room is taken: Automatic, Lowest latency or Maximum smoothness.

On a display hardly faster than the stream (60 Hz), the pictures that come at once after a network hiccup queue up in front of the display, and all the next ones behind them: that delay never goes away by itself. When six pictures in a row find the one before still waiting, one is given up and the next ones come a refresh sooner. When the display is slower than the stream (50 or 30 Hz), or the graphics card has no time to make them all, the newest picture is taken each time.

Measured with 0.8 by asking Windows when each picture really reaches the screen (RTX 5080, 240 Hz display, 3132 x 1760 window, 1080p test stream at 59.94 pictures per second): the delay from a picture's arrival to its display, on a regular stream (each picture up to 0.5 ms late) and on an irregular one (up to 6 ms). In every case at least 98 % of the pictures stay on screen for the same number of refreshes; with 0.7.4 and its default settings, 83 % on the irregular stream (DLSS 4.5 by itself).

| Upscaling | Regular stream | Irregular stream |
| --- | --- | --- |
| Lanczos | 4.2 ms | 6.9 ms |
| RTX Video Super Resolution | 7.7 ms | 10.5 ms |
| DLSS 4.5 by itself | 7.6 ms | 10.1 ms |
| RTX VSR then DLSS 4.5 | 11.4 ms | 13.2 to 14.0 ms |
| RTX VSR then FSR 3.1.6 | | 12.1 ms |
| RTX VSR then XeSS 2.0.2 | | 12.5 ms |

With the test stream played at the display's own rate and a 20 ms hiccup every two and a half seconds, a picture is on screen 3 to 6 ms after its arrival, instead of 10 to 15 with 0.7.4; played a quarter faster than the display, 6 ms instead of 14. At 60 Hz a refresh lasts four times longer, and so does the difference.

During a stream the window has square corners: Windows 11 then sends the picture straight to the display instead of composing it with the desktop, one refresh sooner. More in the [French README](README.fr.md#un-rythme-régulier-à-lécran), including what the simulated tests shipped with the sources cover.

## Frame generation

**Settings > Smoothness > Frame generation** (off by default, also in the quick menu and with Ctrl+Shift+F). It is not DLSS Frame Generation, which needs what only a game engine has: Distalink estimates the motion between two pictures of the stream on the graphics card and draws every point where its own motion puts it at the instant wanted. What is in front wins, and what is fixed on screen (a HUD) is recognised from the pictures themselves and left alone. Since 0.8.4, with either engine, a picture is first made at 1920 x 1080 without the game's texts and bars, then finished: wherever the two real pictures show the same thing, it is read from them, at their full size and as sharp as they are. A change of scene is told from a sudden fall in what is found again from one picture to the other, and nothing is shown in between.

Up to 0.7, pictures were computed at set places between two pictures of the stream and shown when they were ready. Since 0.8 the display's refreshes are what is fixed: the motion follows the game's own by a constant delay, each refresh has its instant, and the console's own pictures are shown as they are when they fall on one. To show what lies between two pictures, the second must be there; part of that wait is spared by carrying the motion of the last picture received on for a few milliseconds. **What generation favours** says how far. Measured from a picture's arrival to the screen (as above, DLSS 4.5 by itself, irregular stream):

| | 0.7.4 | Quality | Balanced (default) | Responsive | Lowest latency |
| --- | --- | --- | --- | --- | --- |
| Without frame generation | 11.9 ms | | 10.1 ms | | |
| x2 | 23.6 ms | | 17.2 ms | | |
| x4 | 28.6 ms | 21.8 ms | 18.5 ms | 13.3 ms | 8.8 ms |
| x4, game at 30 frames per second | 44.7 ms | | 31.1 ms | | 22.7 ms |

The 240 pictures per second asked for are shown, one refresh each. At x4 this takes a little over a tenth of a processor core, and 140 W for the whole graphics card (RTX 5080; 88 W with 0.8.3, which did not finish its pictures, 35 W without frame generation). The delay is 0.3 to 1.5 ms longer than in the table, which was measured with 0.8.0.

On a game-like test scene whose every instant is known exactly (game at 60, HEVC at 30 Mb/s), 0.9 % of a picture made between two of the console's is visibly wrong and 0.1 % plainly wrong; 1.6 % and 0.4 % with the motion carried on by a third of a picture, 3.4 % and 1.1 % by two thirds. With a game at 30, whose pictures the console sends twice each, the motion is computed from one real picture of the game to the next: 2.1 % and 0.6 % in between, 3.1 % and 1.0 % a quarter of a picture on.

**NVIDIA Video Frame Generation** (GeForce RTX 40 series and later) can make the pictures between two of the console's instead; Distalink finishes them as it does its own, and leaves out what the graphics card has no time for. Its files are NVIDIA's and come neither with this repository nor with the installer: Distalink fetches them from NVIDIA's server when you ask for them and have accepted NVIDIA's licence, checks each one, and deletes them when you want.

## NVIDIA Reflex

In a game, NVIDIA Reflex does two things. Its low latency mode holds the game back so that no picture waits behind the one the graphics card is drawing; its "Boost" keeps the card at its highest clock. A stream has no such queue to empty: pictures come from the console at their own pace, and Distalink hands each to the display when the card has finished it. The second part does help. The card only has a few milliseconds of work every 16.7 ms: its driver takes it for idle and slows it down (with the Lanczos filter an RTX 5080 runs at about 350 to 600 MHz, against 2,200 to 2,700 with Reflex), and every picture waits for it to pick up again.

The setting **Settings > Smoothness > NVIDIA Reflex** (off by default, NVIDIA cards only) asks the driver for both while the stream is shown. Measured with 0.7.3 (same display, window and regular test stream), without and with Reflex in turn, 3 100 stream pictures per cell with V-Sync and 2 300 without; the power is that of the whole graphics card, read separately:

| Upscaling | Arrival to display, without Reflex | With | Graphics card, without | With |
| --- | --- | --- | --- | --- |
| Lanczos | 4.8 ms | 4.1 ms | 34 W | 56 W |
| RTX Video Super Resolution | 8.4 ms | 7.4 ms | 117 W | 130 W |
| DLSS 4.5 by itself | 7.5 ms | 6.2 ms | 87 W | 102 W |
| RTX VSR then DLSS 4.5 | 11.0 ms | 11.0 ms | 211 W | 212 W |
| Lanczos, V-Sync off | 1.7 ms | 1.2 ms | | |
| RTX Video Super Resolution, V-Sync off | 5.1 ms | 4.6 ms | | |
| DLSS 4.5 by itself, V-Sync off | 4.7 ms | 3.3 ms | | |

All of the gain comes from the clock: the low latency mode alone changes nothing that can be measured. There is none when the card works enough to run fast by itself: RTX VSR then DLSS, or frame generation (x2 and x4: the same delays within 0.4 ms, one way or the other). A driver can also hold a program back to keep to a limit of pictures per second (its own with a variable refresh rate and V-Sync, or one set in the NVIDIA app); a stream cannot slow down to it, so Distalink measures what the driver holds back and gives the low latency mode up for that stream when it costs more than half a millisecond per picture, keeping the clock. The card goes back to its ordinary management when the stream ends and while the window is minimised. A GeForce 900 series card or later and NVIDIA driver 455 or later are needed. More in the [French README](README.fr.md#nvidia-reflex).

## The technologies of NVIDIA, AMD and Intel

DLSS, RTX Video Super Resolution driven directly, RTX Video HDR (NVIDIA), FSR (AMD) and XeSS (Intel) are not free software, and none of them is in this repository. Each lives in a module of its own that Distalink loads at run time when it finds it next to itself, through a small C interface, and Distalink works the same without them:

- `nvidia\distalink_nvidia.dll` holds everything done with NVIDIA's SDKs (the NGX library, `nvngx_dlss.dll`, `nvngx_vsr.dll`, `nvngx_truehdr.dll`), under the NVIDIA RTX SDKs licence. It also carries NVIDIA Reflex, which needs no SDK: it goes through the interface every NVIDIA driver installs on the PC (NVAPI); and what drives DLSS 5, whose library is neither in this repository nor in the installer;
- `upscalers\distalink_upscalers.dll` drives AMD's and Intel's own signed libraries (`amd_fidelityfx_*.dll`, `libxess.dll`), each under its maker's licence. FSR and XeSS only exist for Direct3D 12, so this module opens a Direct3D 12 device of its own on the same graphics card and exchanges pictures with Distalink's Direct3D 11 one.

The code Distalink adds to these modules is under the MIT licence ([`nvidia/LICENSE.txt`](nvidia/LICENSE.txt), [`upscalers/LICENSE.txt`](upscalers/LICENSE.txt)). **Distalink itself** is free software under the GNU AGPL v3, and that is what this repository holds.

The installer published with each release contains the program and these modules as separate components: each in its own folder with its maker's licence, shown before installing, and each can be left unticked. Built from this repository alone, Distalink has none of them; the build scripts fetch the kits that are public (DLSS, FSR, XeSS), and the application says in **Settings > Picture** what a copy lacks.

## Status

Version 1.0. Distalink is used every day on a PS5: sign-in, pairing, waking from rest mode, 1080p HEVC stream, controller and keyboard. Playing away from home through PSN can be refused by PlayStation Network (see above). Xbox remote play and what came with 0.6 (the lookout, rumble on screen, gyro mouse aiming) are checked against a pretend console and on test streams. Frame generation is measured on the display itself and on a test scene whose every instant is known. The [French README](README.fr.md#état-du-projet) lists what was verified, and how.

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
ui\          the interface (HTML, CSS, JavaScript modules, no build step); tools\check_ui.py checks it
nvidia\      distalink_nvidia.dll: the module for NVIDIA's technologies (MIT licence for its own code)
upscalers\   distalink_upscalers.dll: the module for AMD FSR and Intel XeSS (MIT licence for its own code)
installer\   the Inno Setup script and the installer's texts
patches\     changes applied to third-party sources
```

## Contributing

Bug reports, ideas and pull requests are welcome, in English or French: see [CONTRIBUTING.md](CONTRIBUTING.md). Questions and ideas can also go to [Discussions](https://github.com/DJJunova/Distalink/discussions). Report security problems privately, as [SECURITY.md](SECURITY.md) explains.

If Distalink is useful to you, a ⭐ on GitHub helps other players find it.

## License and credits

Distalink is distributed under the GNU Affero General Public License version 3 ([LICENSE](LICENSE)), like chiaki-ng, whose protocol library it uses. Thanks to Florian Märkl (Chiaki) and to the chiaki-ng team. Xbox remote play follows what the public projects Greenlight, xbox-xcloud-player and xal-node (UnknownSKL), XStreaming (Geocld) and Better xCloud (redphx) described of it. Libraries: FFmpeg, SDL 3, OpenSSL, libcurl, Opus, zlib, [libdatachannel](https://github.com/paullouisageneau/libdatachannel) and [libjuice](https://github.com/paullouisageneau/libjuice) (MPL 2.0), nlohmann/json, WIL, Microsoft Edge WebView2, Preact and htm. Font: [Mona Sans](https://github.com/github/mona-sans) (SIL Open Font License).

Distalink is affiliated with neither Sony Interactive Entertainment nor Microsoft, nor endorsed by them. "PlayStation", "PS5", "PS4" and "DualSense" are trademarks of Sony Interactive Entertainment; "Xbox" is a trademark of Microsoft. Distalink is neither sponsored nor endorsed by NVIDIA, AMD or Intel; NVIDIA, RTX, DLSS and Reflex are trademarks of NVIDIA Corporation, AMD, Radeon and FidelityFX of Advanced Micro Devices, Inc., Intel, Arc and XeSS of Intel Corporation.
