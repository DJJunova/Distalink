# Contributing to Distalink

Thanks for helping! Issues, discussions and pull requests can be written in **English or French** (*les contributions en français sont les bienvenues*).

## Reporting a bug

Open an [issue](https://github.com/DJJunova/Distalink/issues/new/choose) with the bug report form, and attach the log:

- the log is `%LOCALAPPDATA%\Distalink\logs\distalink.log` (**About > Log folder** opens it);
- the setting **Remove sensitive information from the log** (on by default) replaces IP addresses, console and PSN account identifiers and your Windows account name before anything is written;
- **never** attach the files of `%APPDATA%\Distalink` (`consoles.json`, `psn.json`, `xbox.json`): they hold your consoles' pairing keys, your PlayStation Network sign-in and your Microsoft (Xbox) sign-in.

Say which version you use, your Windows version, graphics card and console (PS5, PS4, Xbox Series X|S or Xbox One), which upscaling method you chose in Picture and 4K, and what you did right before the problem.

## Suggesting a feature

Open a [discussion](https://github.com/DJJunova/Distalink/discussions) in **Ideas**, or an issue with the feature request form.

## Pull requests

1. Build the project as the [README](README.md#building-from-source) explains.
2. Keep each pull request to one subject, and say what you tested (the program has test options, listed at the top of `app/src/main.cpp`: `--play`, `--shot`, `--bridge-test`…; three check programs are built on demand with `cmake --build <build folder> --target <name>`: `psr_input_check` for controllers, keyboard and mouse, `psr_logic_check` for the game cadence detector and the lookout, `xbox_fake_console`, a pretend Xbox).
3. The interface has no build step: `ui/index.html` runs in a browser with a simulated backend (`python -m http.server --directory ui`), handy to work on screens.

Rules of the repository:

- `.ps1` and `.bat` scripts stay **ASCII-only** (Windows PowerShell 5.1 reads files without a BOM as ANSI); `.bat` files are CRLF, which `.gitattributes` enforces.
- A change to chiaki-ng is a patch in `patches/chiaki-ng`, applied by `scripts/fetch-deps.ps1`; `third_party/` is never committed.
- A new setting goes into `ui/data/settings.schema.json`, the single list both sides read, with its French and English texts; a new message between the interface and the program goes into `ui/js/contract.d.ts`.
- Code that uses NVIDIA's SDKs belongs in `nvidia/` (MIT licence), never in the rest of the program (AGPL): see [`nvidia/LICENSE.txt`](nvidia/LICENSE.txt).

## Licence

By contributing, you agree that your contribution is distributed under the licence of the files it changes: the GNU AGPL v3 for Distalink, the MIT licence for the `nvidia/` folder.
