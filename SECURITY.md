# Security policy

## Supported versions

Only the [latest release](https://github.com/DJJunova/Distalink/releases/latest) receives fixes.

## Reporting a vulnerability

Please do **not** open a public issue for a security problem. Report it privately through GitHub: **Security > Report a vulnerability** on this repository ([direct link](https://github.com/DJJunova/Distalink/security/advisories/new)). Describe what an attacker could do, the version and the steps to reproduce it.

Areas where a vulnerability matters most:

- the handling of the PlayStation Network sign-in and of its tokens (kept encrypted for the Windows account with DPAPI);
- the handling of the Microsoft (Xbox) sign-in and of its tokens (the renewal token kept encrypted with DPAPI in `%APPDATA%\Distalink\xbox.json`);
- the session that opens the list of games of the PlayStation account (kept encrypted with DPAPI in `%APPDATA%\Distalink\games.json`);
- the pairing keys of the consoles (`%APPDATA%\Distalink\consoles.json`);
- what Distalink accepts from the network (console discovery, stream, the protocol library, the Xbox WebRTC session);
- what it downloads and then runs: its own updates (checked against the SHA-256 GitHub publishes), and NVIDIA's libraries for DLSS 5 and NVIDIA VFG (checked against the SHA-256 written in the source code).

*En français : ne publie pas de faille dans une issue ; signale-la en privé par l'onglet **Security > Report a vulnerability** du dépôt.*
