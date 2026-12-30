# Contributing to Distalink

Thanks for helping! Issues, discussions and pull requests can be written in **English or French** (*les contributions en français sont les bienvenues*).

## Reporting a bug

Open an [issue](https://github.com/DJJunova/Distalink/issues/new/choose) with the bug report form, and attach the log:

- the log is `%LOCALAPPDATA%\Distalink\logs\distalink.log` (**Settings > Application > Log and hardware > Log folder** opens it);
- the setting **Remove sensitive information from the log** (on by default) replaces IP addresses, console and PSN account identifiers and your Windows account name before anything is written;
- **never** attach the files of `%APPDATA%\Distalink` (`consoles.json`, `psn.json`, `xbox.json`, `games.json`): they hold your consoles' pairing keys, your PlayStation Network sign-in and your Microsoft (Xbox) sign-in.

Say which version you use, your Windows version, graphics card and console (PS5, PS4, Xbox Series X|S or Xbox One, or the model of your capture card), which technology you chose in Settings > Picture, and what you did right before the problem.

## Suggesting a feature

Open a [discussion](https://github.com/DJJunova/Distalink/discussions) in **Ideas**, or an issue with the feature request form.

## Pull requests

1. Build the project as the [README](README.md#building-from-source) explains.
2. Keep each pull request to one subject, and say what you tested (the program has test options, listed at the top of `app/src/main.cpp`: `--play`, `--shot`, `--bridge-test`…; six check programs are built on demand with `cmake --build <build folder> --target <name>`: `psr_input_check` for controllers, keyboard and mouse, `psr_logic_check` for the game cadence detector and the lookout, `psr_games_check` for the lists of games last played, `psr_capture_check` for capture cards (with a pretend one that Windows lists like a real one), `psr_package_check` for the download of one file out of a published package, `xbox_fake_console`, a pretend Xbox).
3. The interface has no build step: `ui/index.html` runs in a browser with a simulated backend (`python -m http.server --directory ui`), handy to work on screens. `python tools/check_ui.py` checks it (imports, texts in both languages, every setting in one place), and `--fix` keeps its lists up to date.

Rules of the repository:

- `.ps1` and `.bat` scripts stay **ASCII-only** (Windows PowerShell 5.1 reads files without a BOM as ANSI); `.bat` files are CRLF, which `.gitattributes` enforces.
- A change to chiaki-ng is a patch in `patches/chiaki-ng`, applied by `scripts/fetch-deps.ps1`; `third_party/` is never committed.
- A new setting goes into `ui/data/settings.schema.json`, the single list both sides read, with its French and English texts, and its place into `ui/js/lib/settings-map.js`; a new message between the interface and the program goes into `ui/js/contract.d.ts`.
- The interface paints no ground of its own: what is behind it is drawn by the renderer (`ui/js/lib/scene.js`). What moves only changes its opacity or its transform, and everything must be reachable with a controller (`ui/js/lib/nav.js`).
- Code that uses NVIDIA's SDKs belongs in `nvidia/` (MIT licence), never in the rest of the program (AGPL): see [`nvidia/LICENSE.txt`](nvidia/LICENSE.txt).

## Licence

By contributing, you agree that your contribution is distributed under the licence of the files it changes: the GNU AGPL v3 for Distalink, the MIT licence for the `nvidia/` folder.
