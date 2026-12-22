# Distalink

**[English](README.md)** · **[Télécharger la dernière version](https://github.com/DJJunova/Distalink/releases/latest)**

Application Windows pour jouer à distance sur une PS5, une PS4 ou une Xbox (One, Series X|S), dans l'esprit de chiaki et de PXPlay : découverte et réveil des consoles, flux vidéo et audio, manette DualSense, et mise à l'échelle 4K par RTX Video Super Resolution, DLSS, FSR ou XeSS. Une PlayStation passe par le réseau local avec le protocole de chiaki-ng ; une Xbox, chez toi comme ailleurs, par les serveurs de Microsoft.

![L'accueil de Distalink](docs/images/home.png)

Distalink n'est affilié ni à Sony Interactive Entertainment ni à Microsoft, ni approuvé par eux. « PlayStation », « PS5 », « PS4 » et « DualSense » sont des marques de Sony Interactive Entertainment ; « Xbox » est une marque de Microsoft.

Distalink s’appelait PSRemote jusqu’à la version 0.2. La mise à jour depuis PSRemote garde tes réglages, tes consoles appairées et ta connexion PlayStation Network.

## État du projet

Version 0.7, en cours de développement.

| Fonction | État |
| --- | --- |
| Découverte des consoles sur le réseau local, ajout par adresse | fait, vérifié avec une console simulée et avec une vraie PS5 présente sur le réseau (non appairée) |
| Connexion au compte PlayStation Network (page de Sony), appairage, réveil | fait, utilisé avec une vraie PS5 (réveil depuis le mode repos compris) |
| Session : sonde, réveil, tentatives, reconnexion automatique, chien de garde | Cas d’échec testés. Flux HEVC 1080p reçu et décodé depuis une PS5 appairée sur le réseau local. |
| Réglages du flux dans l'interface : résolution, images par seconde, codec, débit jusqu'à 100 Mb/s, robustesse, décodeur ; profils fournis modifiables | fait ; le débit est une demande : une PS5 à qui l'on demande 30 Mb/s en envoie en moyenne 10 à 13 |
| Réception renforcée pour les hauts débits (tampon réseau, très grandes images) | fait, vérifié par un programme de contrôle (`scripts\build-core.ps1 -Check`) |
| Décodage H.264 / HEVC / HEVC 10 bits sur la carte graphique, repli processeur | fait, vérifié sur flux de test jusqu'à 110 Mb/s |
| Mise à l'échelle : RTX Video Super Resolution (SDK), super résolution du pilote, Lanczos, bicubique… | fait, vérifié (1080p → 4K à 60 i/s) |
| Technologies de NVIDIA (DLSS, RTX VSR piloté par l'application, RTX Video HDR), d'AMD (FSR) et d'Intel (XeSS) dans des modules à part (dossiers `nvidia` et `upscalers`), chargés par Distalink quand ils sont là ; un seul installeur, où chacune est un composant | fait, vérifié : chaque fonction passe par son module, et sans lui l'application le signale dans « Image et 4K » ; installeur essayé avec chaque choix de composants (`scripts\test-installer.ps1`) |
| DLSS 4.5 (modèles M et L) et DLSS 4 (modèle K), AMD FSR (FSR 4 sur les Radeon qui l'ont, FSR 3.1 ailleurs), Intel XeSS, au choix dans un sélecteur : l'image est agrandie d'abord (RTX VSR, sinon Lanczos), puis la technologie la stabilise d'une image à l'autre, avec le mouvement estimé par l'application | fait, mesuré avec DLSS 4.5, FSR 3.1.6 et XeSS 2.0.2 sur une scène d'essai dont chaque image exacte est connue (voir « À propos de la 4K ») |
| Génération d'images x2 à x6 : images intermédiaires calculées par l'application à partir du mouvement, cadencées à la fréquence de l'écran | refaite en 0.7 après un essai sur une vraie PS5 (trop d'artefacts avec la première version) ; mesurée sur une scène d'essai façon jeu dont chaque instant est connu exactement (voir « Génération d'images ») |
| Génération d'images calée sur le jeu : un jeu à 30 (ou 20) images par seconde dans un flux à 60 est reconnu, et les images calculées sont réparties entre deux vraies images du jeu | fait ; cadence d'un jeu à 30 images par seconde reconnue sur une vraie PS5 (copies strictement identiques) ; depuis la 0.7 elle est gardée quand le jeu a un écart de rythme (vérifié par un test permanent) |
| Rythme régulier à l'écran : avec la synchronisation verticale, chaque image est remise pour un rafraîchissement de l'écran choisi d'après le rythme du flux, au lieu de partir à l'un ou au suivant selon sa chance | fait en 0.7.1 ; mesuré sur l'écran lui-même avec chaque agrandissement et avec la génération d'images x2 (voir « Un rythme régulier à l'écran ») |
| NVIDIA Reflex (au choix, cartes NVIDIA) : la carte graphique gardée à sa fréquence maximale tant que le flux est affiché, et le mode faible latence du pilote | fait en 0.7.3 ; mesuré sur l'écran lui-même avec chaque agrandissement : 0,5 à 1,4 ms de moins (voir « NVIDIA Reflex ») |
| Vigie : pendant que tu fais autre chose, une alerte Windows quand la manette vibre, quand l'écran change ou quand le son reprend | fait ; vibration et son vérifiés contre une Xbox simulée, écran sur une séquence de test (fenêtre réduite comprise) |
| Vibrations à l'écran : la vibration demandée par le jeu dessinée en halo sur les bords de l'image, pour jouer au clavier ou avec une manette sans moteurs | fait, vérifié avec une vibration simulée |
| Visée à la souris par le gyroscope (expérimental) : la souris envoyée comme le mouvement de la manette | fait, l'angle transmis est vérifié par un programme de contrôle |
| Réglages en deux niveaux : 33 réglages essentiels en clair, les 87 autres derrière « Réglages avancés » | fait |
| Réglages d'image : netteté, zoom, luminosité, contraste, saturation, gamma, teinte, température de couleur, lissage des dégradés | fait, vérifié sur flux de test |
| Image en 10 bits par couleur de la conversion à l'écran (au choix), sortie HDR10 pour un flux HDR, RTX Video HDR pour un flux SDR | fait ; les valeurs envoyées à l'écran sont vérifiées sur une mire |
| Flux 10 bits sans HDR : l'image HDR10 de la PS5 ramenée exactement en SDR, ses reflets plus clairs que le blanc adoucis | fait en 0.7.2 ; ce qu'envoie une PS5 pour chaque demande et le niveau de son blanc SDR mesurés sur une vraie PS5, conversion vérifiée sur ses propres images (voir « 10 bits et HDR ») |
| Manettes (DualSense : gâchettes adaptatives, pavé tactile, gyroscope, vibration), clavier, souris | Appuis brefs, relâchements et rebranchement vérifiés avec une manette virtuelle. Navigation à la croix directionnelle vérifiée sur l’accueil d’une PS5 en streaming. Les effets DualSense en jeu restent à vérifier. |
| Touches du clavier et boutons de la manette réaffectables, raccourcis à la manette, glissements tactiles avec les flèches | fait |
| Captures d'écran, profils, raccourcis | fait |
| Xbox (One, Series X et S) : connexion au compte Microsoft avec un code (microsoft.com/link), liste et réveil des consoles par Xbox Live, lecture à distance en WebRTC (H.264 1080p ou 720p à 60 i/s, son Opus, manette et vibrations, clavier de la console), image passée par la même chaîne que la PS5 (RTX VSR, DLSS, génération d'images, HUD, captures) | fait, vérifié de bout en bout contre une Xbox simulée (`tests/xbox_fake_console.cpp` : session, connexion chiffrée, 60 i/s affichées en 4K, paquets perdus redemandés et récupérés, bouton et vibration) |
| Mises à jour automatiques depuis les versions publiées sur GitHub, bouton « Rechercher les mises à jour » | fait ; recherche, téléchargement et vérification SHA-256 essayés contre la version 0.3.0 publiée, **l'installation silencieuse elle-même sera vue à la première mise à jour réelle** |
| Diagnostic réseau (latence, gigue et pertes par ping, vérification que la Lecture à distance répond) | fait, vérifié face à une vraie PS5 : 2,8 ms mesurés en Ethernet |
| Flux sans image ou sans son, action à la mise en veille du PC, consoles masquées, mode diffusion, journal nettoyé | fait |
| Jeu hors domicile par PSN (profil à part, aide pour les réseaux mobiles) | écrit ; essayé sur une vraie PS5 : PlayStation Network refuse pour l’instant la session (erreur HTTP 403 de sa connexion de notifications), cause pas encore trouvée. Depuis la 0.6.1, l’application dit quelle étape a échoué au lieu d’« erreur réseau » |
| Enregistrement vidéo, rediffusion, micro, haptique DualSense natif, réduction dans la zone de notification | à venir : rien dans l'interface ne les propose tant qu'ils n'existent pas |

## Utilisation

1. Télécharge l'installeur de la dernière version (`Distalink-…-Setup.exe`) dans les [Releases](https://github.com/DJJunova/Distalink/releases) et lance-le : un seul fichier, avec tout. Les technologies de NVIDIA, d'AMD et d'Intel y sont des composants cochés par défaut, et leurs licences sont affichées avant l'installation. Il n'est pas signé : si Windows affiche « Windows a protégé votre ordinateur », clique sur « Informations complémentaires » puis « Exécuter quand même ». Au premier lancement, Windows peut demander d'autoriser l'application sur le réseau : accepte pour le réseau privé, sinon la recherche des consoles ne voit rien.
2. Pour une PlayStation, sur la PS5 : **Paramètres > Système > Lecture à distance > Activer la Lecture à distance**. Pour pouvoir la réveiller depuis le PC, coche aussi, dans **Paramètres > Système > Gestion de l'alimentation > Fonctionnalités disponibles en mode repos**, « Rester connecté à Internet » et « Activer la mise en marche de la PS5 depuis le réseau ».
3. Dans Distalink, connecte-toi à ton compte PlayStation Network. La fenêtre qui s'ouvre affiche la page de Sony ; Distalink ne voit jamais ton mot de passe, il ne garde que l'identifiant du compte et les jetons de session, chiffrés pour ton compte Windows.
4. Appaire la console : sur la PS5, **Paramètres > Système > Lecture à distance > Associer un appareil** affiche un code à 8 chiffres, à saisir dans Distalink.
5. Clique sur **Se connecter**.

Une Xbox ne s'appaire pas : connecte ton compte Microsoft, ses consoles arrivent dans la liste (voir [Xbox](#xbox) plus bas).

Sans les technologies NVIDIA (composant décoché, ou copie compilée sans leurs kits), RTX Video Super Resolution passe par le pilote, à activer dans l'application NVIDIA (**Système > Vidéo > Super résolution RTX Video**).

### Les technologies de NVIDIA, d'AMD et d'Intel

DLSS, RTX Video Super Resolution piloté directement, RTX Video HDR (NVIDIA), FSR (AMD) et XeSS (Intel) ne sont pas des logiciels libres, et aucun n'est dans ce dépôt. Chacun vit dans un module à part, que Distalink charge au lancement quand il le trouve à côté de lui, par une petite interface C ; sans eux, Distalink fonctionne de la même façon.

- `nvidia\distalink_nvidia.dll` réunit tout ce qui se fait avec les SDK de NVIDIA (la bibliothèque NGX, `nvngx_dlss.dll`, `nvngx_vsr.dll`, `nvngx_truehdr.dll`), sous la licence NVIDIA RTX SDKs. Il porte aussi NVIDIA Reflex, qui ne demande aucun SDK : il passe par l'interface que chaque pilote NVIDIA installe sur le PC (NVAPI).
- `upscalers\distalink_upscalers.dll` pilote les bibliothèques signées d'AMD et d'Intel (`amd_fidelityfx_*.dll`, `libxess.dll`), chacune sous la licence de son éditeur. FSR et XeSS n'existent qu'en Direct3D 12 : ce module ouvre donc son propre périphérique Direct3D 12 sur la même carte graphique et échange les images avec celui, Direct3D 11, de Distalink.

Le code que Distalink ajoute dans ces modules est sous licence MIT (`nvidia\LICENSE.txt`, `upscalers\LICENSE.txt`). **Distalink lui-même** est un logiciel libre sous licence GNU AGPL : c'est lui, et lui seul, que contient ce dépôt.

L'installeur publié avec chaque version contient le programme et ces modules, en composants distincts : chacun dans son dossier, avec la licence de son éditeur, affichée avant l'installation, et chacun peut être décoché. Compilé à partir de ce dépôt seul, Distalink n'en a aucun ; les scripts récupèrent les kits qui sont publics (DLSS, FSR, XeSS), et l'application dit dans « Image et 4K » ce qui manque à une copie.

### Xbox

Distalink joue aussi sur une Xbox One ou Series X|S, chez toi comme ailleurs, par les serveurs de Microsoft (la même lecture à distance que l'application Xbox).

1. Sur la console : **Paramètres > Appareils et connexions > Fonctionnalités à distance**, coche « Activer les fonctionnalités à distance ». Pour pouvoir l'allumer depuis le PC, choisis le mode d'alimentation « Veille » (mise en route instantanée).
2. Dans Distalink, **Se connecter avec Microsoft (Xbox)** (sur la page Consoles ou par le bouton « Xbox » en haut) affiche un code : ouvre microsoft.com/link, entre le code et connecte-toi avec le compte de ta Xbox. Distalink ne voit jamais ton mot de passe ; il garde, chiffré pour ton compte Windows, le jeton qui renouvelle la connexion.
3. Tes Xbox apparaissent dans la liste des consoles, avec leur état (allumée, en veille, éteinte). **Se connecter**, ou **Réveiller et jouer** pour une console en veille.

Ce que la console envoie : du H.264 en 1080p ou 720p à 60 images par seconde, selon le profil (Flux) ; le débit du profil est un plafond. L'image passe ensuite par les mêmes réglages que celle d'une PS5 (mise à l'échelle 4K, génération d'images, HUD). La manette est vue comme une manette Xbox : croix A, rond B, carré X, triangle Y, Options Menu, Create (ou le clic du pavé tactile) Affichage, PS le bouton Xbox. Hors de chez toi, si la connexion échoue, ouvre les ports 9002 et 3074 vers la console sur ta box.

Distalink suit ce que les projets publics Greenlight, xbox-xcloud-player et xal-node (UnknownSKL), XStreaming (Geocld) et Better xCloud (redphx) ont décrit de ce protocole ; la connexion WebRTC passe par [libdatachannel](https://github.com/paullouisageneau/libdatachannel) et [libjuice](https://github.com/paullouisageneau/libjuice) (licence MPL 2.0).

### Mises à jour

Distalink demande à GitHub, au démarrage puis toutes les 12 heures, si une nouvelle version est publiée (**À propos > Mises à jour**, où se trouve aussi le bouton **Rechercher les mises à jour**). Il n'envoie rien d'autre que sa propre version.

- **Télécharger et installer** (par défaut) : la nouvelle version est téléchargée en arrière-plan, jamais pendant un flux, et chaque fichier est vérifié contre l'empreinte SHA-256 que GitHub publie ; un fichier qui ne correspond pas est supprimé sans être ouvert. Elle s'installe quand tu fermes Distalink, ou tout de suite avec **Installer maintenant** (Distalink se ferme puis redémarre). Windows demande ton accord, puisque l'installation se fait dans Program Files. Les technologies choisies à l'installation sont mises à jour avec le programme : c'est le même fichier.
- **Prévenir seulement** : un message annonce la nouvelle version ; rien n'est téléchargé avant que tu cliques sur « Installer ».
- **Désactivées** : seul le bouton cherche une nouvelle version.

Une installation ne démarre jamais pendant un flux, ni quand Windows s'éteint. Une copie qui ne vient pas de l'installeur (compilée ou portable) ne s'installe pas elle-même : elle propose la page de la nouvelle version.

**Patch notes.** Le bouton **Patch notes** (**À propos > Mises à jour**) affiche celles de toutes les versions publiées ici, dans la langue de l'interface, y compris celles d'une version trouvée mais pas encore installée. Au premier lancement d'une nouvelle version, Distalink montre une fois ce qui a changé, versions sautées comprises. Les textes sont ceux de GitHub, tels quels ; une copie est gardée pour les lire sans connexion. Avec les mises à jour automatiques désactivées, GitHub n'est interrogé que lorsque tu ouvres la page.

### À propos de la 4K

Ni une PS5 ni une Xbox n'envoient plus que du 1080p en lecture à distance, quelle que soit l'application. Distalink demande donc du 1080p au débit le plus élevé et l'agrandit sur le PC. Les profils « 1440p (essai) » et « 2160p (essai) » demandent quand même ces résolutions à la console ; si elle refuse, l'application le dit, et dans tous les cas elle affiche la résolution réellement reçue.

La cadence **Latence minimale** est activée par défaut. Distalink choisit la dernière image décodée lorsque l’écran est prêt et, si la mise à l’échelle est sur **Automatique**, utilise le filtre **Lanczos** : une image nette pour un coût presque nul. Avec les cadences **Équilibrée** et **Fluide**, Automatique privilégie **RTX Video Super Resolution** sur les cartes compatibles. Les méthodes choisies manuellement s’appliquent dans les trois modes : RTX VSR, DLSS, FSR et XeSS restent disponibles par leur nom avec la cadence Latence minimale.

Ce que chaque méthode coûte à la carte graphique, par image, de 1080p vers la 4K (mesuré sur une RTX 5080) :

| Méthode | Temps de carte graphique |
| --- | --- |
| Léger (bilinéaire) | 0,04 ms |
| Lanczos | 0,13 ms |
| RTX Video Super Resolution, qualité 4 | 3,7 ms |
| RTX VSR puis FSR 3.1.6 | 5,5 ms |
| RTX VSR puis XeSS 2.0.2 | 5,8 ms |
| RTX VSR puis DLSS 4 (modèle K) | 5,3 ms |
| RTX VSR puis DLSS 4.5 (modèle M, le choix par défaut) | 8,8 ms |
| RTX VSR puis DLSS 4.5 (modèle L) | 10,0 ms |
| Lanczos puis FSR 3.1.6 / XeSS 2.0.2 / DLSS 4.5 (M) | 2,7 / 3,0 / 5,2 ms |

Automatique en Latence minimale utilisait le filtre bilinéaire, visiblement plus flou ; Lanczos donne une image nette pour 0,1 ms de plus.

**DLSS, FSR et XeSS** sont faits pour les jeux : ils assemblent des images que le jeu décale d'une fraction de pixel à chaque fois, et dont il donne le mouvement exact et la profondeur. Un flux vidéo n'apporte rien de cela. Distalink estime donc lui-même le mouvement entre deux images, sur la carte graphique, et s'en sert là où ces technologies aident : l'image est **agrandie d'abord** (par RTX Video Super Resolution quand il est là, sinon par le filtre Lanczos), puis la technologie choisie reçoit l'image agrandie, à sa propre taille (DLAA pour DLSS, « Native AA » pour FSR, « Anti-aliasing » pour XeSS), pour la stabiliser d'une image à l'autre. **Image et 4K > Technologie** les propose dans le même sélecteur que les autres méthodes ; « Agrandissement avant DLSS, FSR ou XeSS » (réglage avancé) choisit ce qui agrandit.

Mesuré sur une scène d'essai façon jeu dont l'image exacte est connue à chaque instant : réduite à 960 x 540, compressée en HEVC à 8 Mb/s, agrandie en 1080p par chaque méthode, puis comparée à l'original (carte RTX 5080, DLSS 4.5, FSR 3.1.6, XeSS 2.0.2).

| Méthode | Fidélité (PSNR) | Part de l'image visiblement fausse | Détail conservé | Coût à cette taille |
| --- | --- | --- | --- | --- |
| RTX Video Super Resolution (qualité 4) | 31,7 dB | 1,9 % | 0,90 | 1,0 ms |
| RTX VSR puis DLSS 4.5, modèle M | 31,2 dB | 2,4 % | 0,74 | 3,2 ms |
| RTX VSR puis DLSS 4.5, modèle L | 31,1 dB | 2,4 % | 0,74 | 3,5 ms |
| RTX VSR puis DLSS 4, modèle K | 30,2 dB | 3,4 % | 0,66 | 2,1 ms |
| RTX VSR puis FSR 3.1.6 | 31,2 dB | 2,4 % | 0,78 | 2,1 ms |
| RTX VSR puis XeSS 2.0.2 | 31,2 dB | 2,7 % | 0,60 | 2,5 ms |
| Lanczos | 30,0 dB | 4,9 % | 0,51 | 0,03 ms |
| Lanczos puis FSR 3.1.6 | 29,8 dB | 5,1 % | 0,52 | 1,0 ms |
| Lanczos puis XeSS 2.0.2 | 29,5 dB | 6,2 % | 0,42 | 1,5 ms |
| Lanczos puis DLSS 4.5, modèle M | 29,2 dB | 5,6 % | 0,53 | 2,1 ms |
| DLSS 4.5 seul (modèle M) | 29,7 dB | 5,2 % | 0,60 | 1,0 ms |
| XeSS 2.0.2 seul | 29,2 dB | 6,2 % | 0,68 | 1,4 ms |
| FSR 3.1.6 seul | 28,0 dB | 9,0 % | 0,54 | 0,8 ms |

Ce que ces mesures disent :

- **RTX Video Super Resolution seul reste le plus fidèle**, et c'est ce que choisit Automatique. C'est la technologie que NVIDIA a conçue pour la vidéo compressée.
- **Après RTX VSR, les trois technologies se valent en fidélité** (31,2 dB) et font ce pour quoi Distalink les emploie : sur une image fixe, la variation d'une image à la suivante (ce qui se voit comme un scintillement du grain de compression) passe de 1,0 niveau en moyenne avec RTX VSR seul à 0,53 avec DLSS, 0,45 avec FSR et 0,43 avec XeSS. Le prix : un peu de détail (0,90 → 0,60 à 0,78) et 2 à 6 ms de carte graphique de plus en 4K.
- **Sans RTX VSR** (agrandissement par Lanczos, ce qu'obtient une carte sans RTX Video), aucune des trois ne fait mieux que le filtre Lanczos seul sur cette scène.
- **Seules**, c'est-à-dire en agrandissant elles-mêmes l'image comme dans un jeu, elles sont toutes en dessous du filtre Lanczos : le choix « Aucun : la technologie agrandit seule » n'existe que pour comparer.
- Pour DLSS, le modèle M (DLSS 4.5) donne la meilleure image pour le moindre coût et devient le choix par défaut ; le modèle K (DLSS 4) est le plus léger et le moins fidèle. Jusqu'à la version 0.6, le mode DLSS montrait DLSS par-dessus RTX VSR zone par zone : sur la même scène il donnait 30,6 dB, 3,6 % de l'image visiblement fausse et 0,63 de détail conservé. La nouvelle organisation fait mieux sur les trois (31,2 dB, 2,4 %, 0,74).
- À 3 Mb/s, le classement est le même : Lanczos 28,7 dB, RTX VSR 29,9 dB, RTX VSR puis FSR 29,7 dB, puis XeSS 29,6 dB, puis DLSS 29,6 dB.

Une technologie qui prend plus de 12,5 ms par image sur ta carte graphique (les trois quarts d'une image d'un flux à 60 images par seconde) est retirée pour le flux en cours, et l'application le dit ; ce qui agrandit l'image reste. Pendant qu'une fenêtre change de taille, la technologie attend que la taille soit stable.

**Ce qui n'est pas là, et pourquoi.** DLSS 5 : NVIDIA n'en a pas publié le SDK (le SDK DLSS public, 310.x, s'arrête aux modèles de DLSS 4.5). AFMF d'AMD est une fonction du pilote Radeon, qui s'active dans AMD Software pour toute application en plein écran : une application ne peut pas la piloter elle-même, et la génération d'images de Distalink (x2 à x6) fonctionne sur toutes les cartes. XeSS Frame Generation demande un moteur de jeu (profondeur, matrices de caméra, chaîne d'affichage Direct3D 12) et, au-delà de x2, une carte Intel : même réponse.

### Génération d'images

**Image et 4K > Fluidité > Génération d'images** (désactivée par défaut ; aussi dans le menu rapide pendant le flux) fait afficher plus d'images que la console n'en envoie : x2 en montre une de plus entre deux images du flux, x6 cinq de plus. Un flux à 60 images par seconde devient 240 images par seconde en x4.

Ce n'est pas la « Frame Generation » de DLSS : celle-ci a besoin de données que seul le moteur du jeu possède (profondeur, vecteurs de mouvement exacts, interface séparée de l'image) et ne s'applique pas à un flux vidéo. Distalink calcule donc lui-même ces images, sur la carte graphique, à partir du mouvement qu'il estime entre deux images du flux.

La première version (0.3 à 0.6.1) a été essayée sur une vraie PS5 le 6 décembre 2026, avec un jeu à 30 images par seconde : beaucoup trop d'artefacts. Elle a été refaite en 0.7, sur un autre principe, en la mesurant sur une scène d'essai faite pour ressembler à un jeu (une marche parmi des arbres, des poteaux, des murs et des passants, une caméra qui tourne à quatre vitesses, un personnage qui reste au centre de l'écran, de la neige, et un HUD posé sur le tout : textes, barres, carte, panneaux translucides), dont chaque instant peut être dessiné exactement : chaque image générée est comparée à l'image exacte de son instant, et le mouvement estimé au mouvement exact.

Ce que ces mesures ont montré, et ce qui a été fait :

- **La question posée à chaque pixel était la mauvaise.** L'ancienne version demandait à chaque pixel de l'image intermédiaire « quel mouvement t'explique ? » et gardait celui pour lequel l'image d'avant et l'image d'après montrent la même chose. Or deux endroits d'un sol uni se ressemblent toujours : une ligne fine, un bras, un poteau qui *passent* sur ce pixel entre les deux images étaient effacés, et un texte fixe du HUD était emporté par le décor qui défile derrière lui. Même avec le mouvement exact, il restait 2 à 4 % de l'image visiblement fausse. Désormais chaque point des deux images est dessiné là où son propre mouvement le place à l'instant voulu, et ce qui arrive sur un pixel est ce que ce pixel montre.
- **Quand deux choses arrivent au même endroit, celle qui est devant gagne.** Ce qu'une seule des deux images montre est derrière (l'autre ne le montre pas parce que quelque chose le cache) ; ce qui cache, dans une image, quelque chose que l'autre montrait est devant ; à défaut, ce qui bouge le plus (quand la caméra tourne ou glisse, ce qui est près défile plus vite). Le décor qu'un objet découvre ou recouvre est lu dans la seule image qui le montre, le long du mouvement du décor.
- **Le mouvement est cherché, plus seulement suivi.** L'ancien estimateur suivait la pente de l'image, ce qui ne trouve un mouvement que jusqu'à la taille d'un détail : sur la scène d'essai il se trompait de plus de deux pixels sur 43 à 75 % des zones détaillées. Des mouvements sont maintenant proposés (ceux des voisins, celui du même endroit une image plus tôt, celui trouvé dans l'autre sens, aucun, quelques essais autour) et celui qui rapproche le mieux les deux images est gardé, puis affiné. Il est estimé deux fois, pour les points de l'image d'avant et pour ceux de l'image d'après, puis les deux champs sont confrontés : ce que l'autre image ne montre pas prend le mouvement de ce qui lui ressemble autour (le sol derrière un personnage bouge avec le sol, pas avec le personnage).
- **Ce qui est fixe à l'écran est reconnu dans les images elles-mêmes.** Un détail qui montre le même motif, au même endroit, dans les deux images, image après image, ne bouge pas : il est recopié tel quel et n'est jamais emporté ailleurs. C'est ce qui garde les textes et les cadres d'un HUD intacts même quand tout défile derrière (le trait d'une lettre fait deux pixels : aucun champ de mouvement ne le sépare du décor).
- **Quand rien ne permet de trancher**, le pixel prend, couleur par couleur, la valeur du milieu entre ses deux lectures et le simple mélange des deux images : jamais une couleur inventée, jamais une seconde image posée sur la première. Et entre deux images sans rapport (changement de plan), aucune image intermédiaire n'est montrée.

Part de l'image visiblement fausse (blocs de 16 pixels dont l'écart à l'image exacte se voit, un pixel de décalage toléré, flocons de neige à part), et, après la barre, part franchement fausse, sur la scène d'essai encodée en HEVC à 30 Mb/s :

| | 0.6.1 | 0.7.0 |
| --- | --- | --- |
| Jeu à 60 images par seconde, x2 | 2,55 % / 0,92 % | 1,16 % / 0,21 % |
| Jeu à 60 images par seconde, x4 | 2,09 % / 0,71 % | 0,92 % / 0,17 % |
| Jeu à 30 images par seconde, cadence suivie, x2 | 5,90 % / 2,29 % | 2,79 % / 0,81 % |
| Jeu à 30 images par seconde, cadence non suivie, x2 | 7,57 % / 3,09 % | 3,46 % / 1,02 % |
| Jeu à 20 images par seconde, cadence suivie, x2 | 9,74 % / 4,13 % | 4,91 % / 1,74 % |

À 12 Mb/s (ce qu'une PS5 envoie vraiment) les chiffres sont les mêmes à 0,1 près. Une vraie image du flux est à 0,05 %. Par vitesse de caméra, pour un jeu à 30 images par seconde, cadence suivie : marche avec caméra lente 3,34 → 1,48 % ; virage (22 pixels par image du jeu) 4,01 → 2,05 % ; virage rapide (66 pixels par image du jeu, un écran de large par seconde) 10,88 → 5,06 %. Ce qui reste, et qui se voit encore dans un virage rapide à 30 images par seconde : un poteau fin devant un fond chargé peut être en partie rongé, ce qui entre ou sort par le bord de l'écran est approximatif, l'intérieur d'un panneau translucide du HUD se brouille quand le décor file derrière, et ce qui ne va pas à vitesse constante entre deux images (un demi-tour brusque de la caméra) est placé là où une vitesse constante l'aurait mis.

Le prix est un retard : il faut avoir reçu l'image suivante pour calculer celles d'avant. Il vaut (facteur − 1) / facteur d'une image du flux, soit à 60 images par seconde 8,3 ms en x2, 12,5 ms en x4 et 13,9 ms en x6, plus le temps de calcul : la première image intermédiaire ne peut pas être à l'écran avant que la carte graphique l'ait faite, et tout l'intervalle est décalé d'autant, pour que chaque image reste à l'écran aussi longtemps que les autres. Mesuré sur une RTX 5080 et un écran 240 Hz, entre le moment où l'image du flux devait être montrée et celui où elle l'est : 12,4 ms en x2, 12,6 ms en x3, 13,5 à 16,6 ms en x4 (15,1 ms sans synchronisation verticale) ; en x4 dans une fenêtre 4K, 17 ms avec RTX VSR, 20 ms avec FSR après lui, 21 ms avec XeSS, 23 ms avec DLSS. C'est ce retard mesuré, et non un calcul, que le HUD affiche, avec le facteur réellement utilisé et les images affichées par seconde.

Quand l'écran montre autant d'images qu'il a de rafraîchissements (x4 d'un flux à 60 images par seconde sur un écran 240 Hz, avec la synchronisation verticale), c'est lui qui donne le rythme : chaque image attend qu'il ait pris la précédente, et la carte graphique commence le calcul d'un intervalle pendant que l'écran prend la dernière image du précédent. Rien ne rattrape alors de lui-même un rafraîchissement perdu (une image du flux arrivée en retard, un flux un rien plus rapide que l'écran), et toutes les images suivantes seraient montrées un rafraîchissement plus tard qu'elles ne pourraient l'être. L'application le voit (l'écran a de la place plus tard que le moment où la première image aurait pu être prête) et montre alors une image de moins dans l'intervalle, réparties également, ce qui regagne ce rafraîchissement : 3 ms de retard en moins en x4 qu'en laissant faire, mesurés. Sur 240 images par seconde demandées, 240 sont affichées, sans une image abandonnée, dans une fenêtre 1080p comme dans une fenêtre 4K. Si l'image suivante du flux est déjà arrivée, les images intermédiaires restantes sont abandonnées plutôt que de prendre du retard. Ce rythme repose sur des minuteries précises : elles sont gardées même quand la fenêtre est recouverte et que le son est coupé (Windows 11 les retire sinon aux programmes qu'on ne voit ni n'entend, et les images arrivent alors par à-coups de 15,6 ms).

Le calcul coûte plus qu'avant. Mesuré sur une RTX 5080, d'un flux 1080p vers une fenêtre de 3132 × 1760, par image du flux : 4,0 ms de carte graphique en x2, 5,6 ms en x4, 7,0 ms en x6 (1,0, 2,2 et 3,3 ms avec l'ancienne version) ; 2,8 ms en x2 et 4,2 ms en x4 pour un jeu à 30 images par seconde dont la cadence est suivie. Aucune image perdue dans ces cas, 360 images par seconde affichées en x6. Si la carte graphique ne tient pas la cadence, le champ de mouvement est d'abord calculé deux fois moins fin (2,3 fois moins de travail, pour 3,06 % au lieu de 2,79 % sur la scène d'essai), puis le facteur est réduit pour le flux en cours et l'application le dit. Vérifié en faisant redessiner chaque image calculée jusqu'à quarante fois, pour tenir lieu d'une carte bien plus lente, avec et sans synchronisation verticale : champ moins fin, puis x3, puis x2, jusqu'à l'arrêt de la génération quand même x2 ne tient pas ; et rien n'est réduit tant que tout tient, DLSS en 4K compris. La carte n'est jugée que sur ce qui vient d'elle : le temps qu'elle met elle-même à faire le travail d'une image du flux, la durée d'un tour complet, un intervalle écourté alors que l'image suivante est arrivée à son heure. Une image du flux arrivée en retard, comme sur un réseau, ne compte pas : vérifié avec des flux dont une image sur quatre à vingt arrive 4 à 9 ms en retard, rien n'est réduit.

Le facteur ne dépasse jamais ce que l'écran affiche : sur un écran 240 Hz, un flux à 60 images par seconde va jusqu'à x4 (x6 demande 360 Hz, ou un flux à 30 images par seconde). La page des réglages dit ce qui sera réellement utilisé.

**Quand le jeu tourne moins vite que le flux.** Une console envoie 60 images par seconde quel que soit le jeu. Un jeu à 30 images par seconde arrive donc en double : chaque image du jeu est envoyée deux fois. Pour une génération d'images qui l'ignore, c'est le pire des cas : entre une image et sa copie il n'y a rien à calculer, et tout le mouvement se retrouve entre la copie et l'image suivante. Le réglage **Suivre la cadence du jeu** (activé dès que la génération d'images l'est) reconnaît ce cas et répartit alors les images calculées entre deux vraies images du jeu. Trois images affichées sur quatre sont alors des images calculées (une sur quatre sinon), sur un mouvement deux fois plus grand : c'est là que les défauts de l'ancienne version se voyaient le plus.

- Pour chaque image du flux, la carte graphique mesure de combien elle diffère de la précédente (sur la luminance moyennée par blocs de 8 × 8 pixels). Il n'y a pas de seuil fixe, mais deux familles d'images qui diffèrent de quantités très éloignées, selon un motif régulier (une image neuve sur deux, sur trois ou sur quatre).
- La cadence est reconnue en 36 images (0,6 s). Un jeu ne tient pas son rythme à l'image près : de temps en temps une image arrive un cran en retard et la suivante à l'heure, ou deux se suivent. La cadence est gardée à travers ces écarts (l'image arrivée trop tôt est montrée avec la suivante, sur le temps) ; elle n'est abandonnée que si un tiers des derniers intervalles sont trop courts (le jeu est vraiment remonté à 60 images par seconde), si moins de la moitié sont les siens, ou quand les deux familles ne se distinguent plus. Sur un écran fixe, ou quand le jeu rate une image, l'affichage reprend le rythme du flux en attendant.
- La mesure ne fait jamais attendre l'affichage : la réponse de la carte graphique est lue une ou deux images plus tard, et d'ici là chaque image est prise pour ce que la cadence annonce. Les réponses, même en retard, disent quand elle ne tient plus.

Vu sur une vraie PS5 (6 décembre 2026, version 0.6.1) : la cadence d'un jeu à 30 images par seconde est bien reconnue, et les copies envoyées par la console sont strictement identiques à leur original (différence mesurée 0,0000 contre 2,7 pour une image neuve). Mais elle était abandonnée puis retrouvée sept fois en cent secondes, pour deux images arrivées en avance en une demi-seconde : c'est ce que la tolérance décrite ci-dessus corrige.

Mesuré sur un panoramique à 30 images par seconde encodé dans un flux à 60 (8 pixels de déplacement par image du jeu), en x2 sur 120 Hz, en comparant les quatre images affichées pour une image du jeu à l'image exacte de chaque position (52,7 dB à chaque fois) :

| | Positions montrées, en pixels | Retard ajouté |
| --- | --- | --- |
| Cadence du jeu suivie | 594, 596, 598, 600 : un pas égal à chaque image affichée | 25,0 ms + calcul |
| Rythme du flux (réglage désactivé) | 596, 600, 600, 600 : trois images sur quatre montrent la même chose | 8,3 ms + calcul |

Le prix est donc une image du flux de retard en plus (16,7 ms), seulement tant que le jeu tourne ainsi : 25,0 ms en x2 et 29,2 ms en x4 pour un jeu à 30 images par seconde, 41,6 ms en x2 pour un jeu à 20, temps de calcul en plus comme toujours (mesurés sur une RTX 5080 : 29,0 ms en x2 et 29,4 à 31,8 ms en x4 pour un jeu à 30 images par seconde, 45,8 ms en x2 pour un jeu à 20). Le HUD détaillé et le menu rapide disent quand la cadence du jeu est suivie (« jeu à 30 i/s »).

Vérifié dans 18 configurations (avec et sans synchronisation verticale, les trois cadences d'affichage, H.264 et HEVC, image avec grain, RTX VSR et DLSS en 4K, x2 et x4) : cadence trouvée une seule fois par séquence, aucune image jugée à tort une fois la cadence trouvée (trois au plus quand le jeu change de cadence), aucune image en retard. Un jeu à 60 ou à 45 images par seconde et un écran fixe ne sont jamais pris pour une cadence : rien ne change pour eux.

Avec la synchronisation verticale et sans fréquence variable, la cadence n'est parfaitement régulière que si la fréquence de l'écran est un multiple de celle obtenue (60 × 4 = 240 Hz, par exemple).

Si un défaut se voit dans un jeu, il peut être rejoué à l'identique : lancée avec `--record-stream`, l'application écrit aussi la vidéo de chaque session, telle que la console l'envoie, dans le dossier des captures (`flux-date-heure.h265`, 1 Go au plus par connexion) ; ce fichier se relit avec `--play`, image par image, sans la console.

### La vigie

Une file d'attente, un chargement, un téléchargement, une partie qui se cherche : la **vigie** surveille le flux pendant que tu fais autre chose sur le PC, et te prévient quand il s'y passe quelque chose. Elle s'active depuis le menu rapide du flux (tuile **Vigie**) ou avec son raccourci (Ctrl+Maj+V par défaut), et se règle dans **Réglages > Application > Vigie**.

Trois signaux, au choix :

- **la manette vibre** (activé) : la console demande une vibration, que ta manette la rende ou non. C'est le signal le plus sûr quand le jeu en envoie une au moment où l'attente se termine ;
- **l'écran change** (activé, sensibilité moyenne) : l'application garde une miniature de l'image (64 × 36 points), la compare quatre fois par seconde à une image de référence (celle du moment où la vigie a été activée, reprise toutes les 15 secondes tant que presque rien ne change), et prévient quand 30 % de l'image a changé pour de bon, sur deux mesures de suite (60 % en sensibilité faible, 10 % en forte). Un changement de luminosité de tout l'écran (la console qui assombrit une image fixe) ne compte pas. Les deux premières secondes servent à mesurer ce qui bouge tout seul sur cet écran : s'il bouge déjà trop pour qu'un changement s'en distingue (une vidéo d'attente), ce signal est écarté plutôt que de sonner pour rien, et un message le dit ;
- **le son reprend** (réglage avancé, désactivé) : après au moins trois secondes de silence, du son revient.

L'alerte : un message dans Distalink, un son, le bouton de la barre des tâches qui clignote et une notification Windows (un clic dessus ramène Distalink devant) ; en option, la fenêtre passe devant les autres sans prendre le clavier. La surveillance continue fenêtre réduite. La vigie s'arrête d'elle-même après son alerte, dès que tu reprends la manette ou le clavier du jeu (une manette utilisée pour autre chose pendant que la fenêtre est derrière ne compte pas), et quand tu quittes le flux ; elle prévient aussi si la connexion est perdue ou si la console met fin à la session d'elle-même (extinction, mode repos).

Ce qui a été vérifié : la vibration et le retour du son contre une Xbox simulée (alerte 0,06 s après la vibration, environ 0,2 s après le retour du son, aucune alerte quand le son ne s'arrête jamais), la perte de la console simulée, le changement d'écran sur une séquence de test, fenêtre réduite comprise, et la notification, acceptée par Windows.

### Vibrations à l'écran

Au clavier et à la souris, ou avec une manette sans moteurs, les vibrations du jeu sont perdues, et avec elles ce qu'elles disent : un coup reçu, un moteur qui cale, une touche à presser. **Réglages > Commandes > Manette > Vibrations à l'écran** les dessine : un halo sur le bord gauche de l'image pour le moteur gauche (les vibrations graves), sur le bord droit pour le moteur droit (les aiguës), d'autant plus marqué que la vibration est forte.

- **Automatique** (par défaut) : quand tu joues au clavier ou à la souris, ou quand aucune manette branchée ne vibre (manette sans moteurs, vibrations désactivées) ;
- **Toujours** : en plus de la manette ; **Désactivées** : jamais.

Le réglage avancé **Force du halo** va de 25 à 200 %. Le halo est dessiné par l'interface, au-dessus de l'image du jeu, qu'il ne modifie pas ; les captures d'écran ne le contiennent pas. Vérifié avec une vibration simulée.

### Viser à la souris par le gyroscope

Expérimental. Avec **Réglages > Commandes > Clavier et souris > Rôle de la souris > Gyroscope (visée directe)**, la souris n'imite plus le stick droit : elle est envoyée à la console comme le mouvement de la manette. Dans un jeu PlayStation qui propose la visée au gyroscope (à activer dans les options du jeu), la visée suit alors la main, sans la zone morte ni l'accélération qu'un jeu applique à un stick. Clic gauche : R2 ; clic droit : L2 ; clic du milieu : R3. Une Xbox ne reçoit pas le mouvement de la manette : ce rôle n'y fait rien.

Ce que l'application garantit, et qu'un programme de contrôle vérifie (`psr_input_check`) : l'angle que le jeu reconstitue en lisant la manette une fois par image est celui que la main a fait, à 4 % près pour un mouvement continu, quel que soit l'instant où le jeu lit la manette (0,022° par point de souris à 100 % de sensibilité). Pour cela, chaque mouvement est réparti sur la durée d'une image du jeu (réglage avancé **Visée au gyroscope : cadence du jeu**, 120, 60 ou 30 images par seconde), et un geste plus rapide que ce que la manette sait annoncer (28 radians par seconde) est rattrapé aussitôt après au lieu d'être perdu. La manette paraît posée à plat : seule sa rotation change.

La sensibilité finale dépend aussi de celle que le jeu applique lui-même au gyroscope.

### Réglages simples et réglages avancés

**Réglages** (la roue dentée en haut à droite) s'ouvre sur l'essentiel : quelques réglages, chacun avec une phrase qui dit ce qu'il change. L'interrupteur **Réglages avancés**, en haut de la page (et de l'éditeur de profil), montre les autres ; chaque page indique combien elle en masque. Les sections : Image et 4K, Son, Commandes (manette, clavier, souris), Connexion (réseau et session), Raccourcis, Application, puis Apparence et À propos.

Chaque réglage n'a qu'une place dans l'interface : ce que la console envoie se règle dans **Flux** (barre du haut), les captures dans **Captures**, le HUD dans **Apparence**, les mises à jour dans **À propos**. La recherche des Réglages les trouve tous et mène à leur place ; un lien vers un réglage avancé l'affiche quel que soit le mode.

### Flux, codecs et débit

Tout ce que la console envoie se règle dans **Flux**, dans la barre du haut : résolution demandée, 30 ou 60 images par seconde, codec (H.264, HEVC, HEVC HDR 10 bits), débit vidéo, robustesse face aux pertes. Ces valeurs vivent dans des **profils** ; le décodeur, lui, est dans **Réglages > Image et 4K**.

- Le **profil par défaut**, choisi en haut de la page Flux, sert à toutes les consoles qui n'ont pas le leur ; la page dit lesquelles en ont un. Une console peut garder un profil à elle (menu « Profil » sur l'accueil et dans Consoles), et un autre profil peut servir hors domicile.
- Les profils fournis (Équilibré, Qualité 4K, Stabilité…) se modifient comme les tiens ; « Valeurs d'origine » les rétablit.
- Le **débit** va de 2 à 100 Mb/s, comme dans chiaki-ng, ou reste sur Automatique (15 Mb/s en 1080p, la valeur de l'application officielle). C'est une demande : la console reste libre d'envoyer moins. Le HUD affiche le débit réellement reçu à côté du débit demandé. Au-delà de 30 Mb/s, relie la console et le PC par câble.

Ce qui a été vérifié, sur des flux de test encodés pour l'occasion :

- décodage par la carte graphique : un flux 1080p60 HEVC de 110 Mb/s (8 ou 10 bits) passe à 60 images par seconde sans une image en retard, agrandi en 4K par RTX VSR ou en mode DLSS ; le décodage lui-même occupe le processeur 0,2 ms par image ;
- décodage par le processeur (réglage « Logiciel », pour dépanner) : 11 ms par image à 55 Mb/s, 22 ms à 110 Mb/s, soit 45 images par seconde seulement. L'application prévient quand ce décodeur est choisi avec un débit supérieur à 50 Mb/s.

Deux limites de la bibliothèque de protocole gênaient les hauts débits ; elles sont levées par `patches\chiaki-ng\0002-receive-path-for-high-bitrates.patch` :

- le tampon de réception du réseau faisait 100 Ko, soit 72 paquets. Comme le fil qui lit le réseau assemble et décode aussi les images, un retard de 20 ms lui faisait perdre 59 % des paquets d'un flux à 100 Mb/s, et un retard de 50 ms 45 % de ceux d'un flux à 30 Mb/s (mesuré sur ce PC). Il fait maintenant 2 Mo : plus aucune perte dans ces cas, jusqu'à 100 ms de retard à 100 Mb/s. Ce gain vaut aussi aux débits ordinaires ;
- une image de plus de 512 paquets (environ 700 Ko) était refusée en bloc, à commencer par l'image clé que l'on redemande justement après un refus. La limite est maintenant celle du protocole lui-même (2048 paquets).

`scripts\build-core.ps1 -Check` rejoue ces vérifications.

Une troisième correction, `patches\chiaki-ng\0003-read-the-stream-socket-without-an-event-per-packet.patch`, allège la lecture du réseau sous Windows. Pour chaque paquet, la bibliothèque créait un événement, l'attachait à la connexion, attendait, le détruisait, puis lisait le paquet : cinq appels au système, 9000 fois par seconde à 100 Mb/s. Un seul événement sert maintenant toute la durée du flux, et tant que les paquets arrivent plus vite qu'ils ne sont lus (une image arrive en rafale), ils sont lus sans attente intermédiaire.

`scripts\build-core.ps1 -Bench` le mesure : une fausse console, sur ce PC, envoie des images chiffrées et authentifiées au fil de réception de la bibliothèque, avec l'ancienne lecture puis la nouvelle (`tests\receive_bench.c`). Sur un Ryzen 9 9950X, à 100 Mb/s :

| | Ancienne lecture | Nouvelle lecture |
| --- | --- | --- |
| Processeur du fil de réception, par paquet | 7,0 µs | 3,9 µs |
| Image assemblée quand le fil avait 2 ms de retard à son début | 2,6 ms après son premier paquet | 2,2 ms |
| Image assemblée quand ses paquets arrivent d'un bloc (95 % des images) | 1,1 ms | 0,6 ms |

Quand les paquets arrivent espacés comme sur un câble à 1 Gb/s et que le fil n'est pas en retard, l'image est assemblée au même instant dans les deux cas (dès l'arrivée de son dernier paquet utile) : le gain est alors le processeur. Toutes les images de ces essais arrivent intactes, y compris celles dont deux paquets sont perdus en route et que la correction d'erreurs répare.

Ce même essai montre une limite du protocole que Distalink ne change pas : quand un paquet manque, la bibliothèque attend 16 ms qu'il arrive avant de laisser passer la suite, même si l'image pourrait déjà être réparée. Sur un réseau sans pertes (un câble Ethernet), cela n'arrive pas.

### Un rythme régulier à l'écran

Un écran ne montre une nouvelle image qu'à ses rafraîchissements : toutes les 4,2 ms à 240 Hz, toutes les 16,7 ms à 60 Hz. Quelque temps avant chacun, Windows arrête ce qu'il montrera : ce que les programmes lui ont remis et que la carte graphique a fini à ce moment-là. Une image remise « dès qu'elle est prête » part donc à un rafraîchissement ou au suivant pour quelques dixièmes de milliseconde. Or le flux d'une console (59,94 images par seconde) et l'écran ne vont jamais exactement du même pas : les images passent régulièrement près de cette limite, et celles qui devraient rester quatre rafraîchissements à l'écran en restent trois, puis cinq, puis quatre. Aucune image n'est perdue, les moyennes sont parfaites (60 images par seconde, rien d'abandonné), et pourtant l'œil voit des saccades, d'autant plus que le travail fait sur chaque image est long : l'instant où il finit est moins régulier.

Depuis la 0.7.1, avec la synchronisation verticale, chaque image est remise pour un rafraîchissement choisi, d'après le rythme du flux et non d'après la chance de l'image :

- la carte graphique dit elle-même quand elle a fini une image ; l'application n'a pas à l'estimer ni à la surveiller ;
- le rythme du flux est la droite qui passe au mieux par les instants où les dernières images étaient prêtes. La marge qu'on lui ajoute est celle qu'il faut à neuf images sur dix, pas à la plus tardive : de temps en temps un autre programme occupe la carte graphique une milliseconde ou deux, et toutes les images paieraient pour une sur cinquante. Sur un lien irrégulier (sans fil), les images en retard font partie du rythme ; seule une image loin de ce que cette irrégularité explique (un à-coup du réseau, une image perdue avant elle) est laissée hors de la droite ;
- l'image va au premier rafraîchissement que cette droite atteint à temps, et elle est remise à Windows dès que le rafraîchissement précédent est passé : elle ne peut alors faire partie que du sien, et Windows a le plus de temps possible pour composer l'écran ;
- quand la droite passe d'un rafraîchissement au suivant, elle le fait une seule fois. Pour une console sur un écran 240 Hz, cela arrive toutes les quatre secondes : une image sur 250 doit rester cinq rafraîchissements au lieu de quatre, et celle-là est dans la nature des choses ;
- l'heure des rafraîchissements vient de Windows, et elle n'est pas toujours juste : quand le bureau est chargé, une heure sur vingt est en retard de 0,3 à 1,3 ms, et le compteur de rafraîchissements en saute (un sur quatre par moments). Distalink ne se fie donc qu'aux instants, et à beaucoup d'entre eux : la grille des rafraîchissements est là où se trouvent la plupart, et sa période est mesurée (Windows appelle « 59 Hz » un écran à 59,94) ;
- après coup, les statistiques d'affichage de Windows disent à quel rafraîchissement chaque image a réellement été montrée. Windows montre les images d'une fenêtre de deux façons, et passe de l'une à l'autre de lui-même quand le bureau est chargé : directement à l'écran, ou composées avec le bureau, un rafraîchissement plus tard et arrêtées jusqu'à une milliseconde et demie plus tôt. Chaque façon a donc sa limite, qui suit ce qui est constaté (deux images montrées trop tard, pas une seule) et revient d'elle-même quand le bureau se calme. Un changement de façon décale tout d'un rafraîchissement : une image inégale, que rien n'évite ;
- si même les images remises au tout début de leur temps arrivent tantôt à un rafraîchissement, tantôt à un autre (un écran à fréquence variable, ou un bureau trop chargé pour tenir son propre rythme), le procédé est mis de côté, les images repartent dès qu'elles sont prêtes, et il est réessayé quelques minutes plus tard.

La génération d'images suit la même règle quand ce n'est pas déjà l'écran qui donne le rythme et que le travail d'un intervalle tient dans les rafraîchissements qu'il dure (quatre pour un flux à 60 images par seconde sur un écran 240 Hz, deux sur un écran 165 Hz) : la première image de l'intervalle reçoit son rafraîchissement du rythme du flux, les autres la suivent d'un nombre entier de rafraîchissements. Un seul fil calcule et montre ces images : il n'attend jamais un rafraîchissement au-delà du moment où l'image suivante du flux a besoin de lui, et quand son propre retard a coûté un rafraîchissement aux images, il le regagne en en montrant une un rafraîchissement plus tôt, une fois. Quand le travail est trop long (RTX VSR puis DLSS en x2 dans une fenêtre 4K : la première image calculée n'est prête qu'au bout de 11 ms), l'ancienne façon de faire est gardée, avec ses images inégales ; x4, où l'écran donne le rythme, convient mieux à ce cas.

Mesuré en demandant à Windows l'instant où chaque image arrive réellement à l'écran (RTX 5080, écran 240 Hz, fenêtre de 3132 × 1760, flux d'essai 1080p à 59,94 images par seconde dont chaque image arrive avec jusqu'à 0,5 ms d'irrégularité, 1 560 images du flux par case) : la part des images qui ne restent pas à l'écran le même nombre de rafraîchissements que les autres, et le délai entre l'arrivée d'une image du flux et son affichage. Le minimum possible ici est 0,4 % (0,2 % avec la génération d'images x2). Ces chiffres bougent d'une mesure à l'autre avec ce que fait le bureau ; les deux versions ont été mesurées en alternance.

| Agrandissement | Images inégales, 0.7.0 | 0.7.1 | Délai, 0.7.0 | 0.7.1 |
| --- | --- | --- | --- | --- |
| Lanczos | 6,1 % | 0,6 % | 4,0 ms | 4,9 ms |
| RTX Video Super Resolution | 4,4 % | 1,2 % | 7,2 ms | 8,2 ms |
| DLSS 4.5 seul | 4,6 % | 1,0 % | 6,7 ms | 7,4 ms |
| RTX VSR puis DLSS 4.5 | 7,7 % | 1,7 % | 10,6 ms | 11,6 ms |
| FSR 3.1.6 seul | 4,9 % | 1,4 % | 5,0 ms | 5,8 ms |
| XeSS 2.0.2 seul | 4,1 % | 1,4 % | 5,7 ms | 6,8 ms |
| Génération d'images x2, Lanczos | 11,5 % | 0,9 % | 15,7 ms | 17,2 ms |
| Génération d'images x2, DLSS 4.5 seul | 44,3 % | 0,7 % | 15,9 ms | 19,1 ms |
| Génération d'images x2, RTX VSR | 51,9 % | 1,3 % | 15,1 ms | 20,4 ms |

Le prix est un délai : 0,6 à 1,1 ms de plus sans génération d'images. Avec la génération d'images x2 il est plus élevé : 1,5 ms avec Lanczos, 3,2 ms avec DLSS, 5,3 ms avec RTX VSR. Pour que l'image calculée et l'image du flux restent deux rafraîchissements chacune, l'image du flux doit suivre l'image calculée de deux rafraîchissements, et celle-ci ne peut pas être montrée avant d'être faite ; avant, l'image calculée arrivait en retard et ne restait qu'un rafraîchissement, l'image du flux trois.

Les essais simulés livrés avec les sources (`tests/logic_check.cpp`) couvrent ce qui ne se mesure pas sur cette machine : un écran 144 Hz, où 60 images par seconde font 2,4 rafraîchissements par image (deux et trois en alternance, jamais deux longues de suite), des écrans 165, 120 et 60 Hz, un flux plus rapide que l'écran, un lien sans fil dont les images arrivent avec jusqu'à 6 ms d'irrégularité (46 % d'images inégales sans le procédé, 14 % avec la cadence d'affichage « Latence minimale », 1,6 % avec « Fluide », qui lui laisse la marge qu'il faut), des images perdues, des à-coups du réseau, une carte graphique occupée par moments, un bureau chargé un moment ou pour de bon, les deux façons qu'a Windows de montrer une fenêtre et des heures de rafraîchissement en retard. Chaque règle du procédé a été retirée tour à tour pour vérifier qu'un essai le remarque.

Sans la synchronisation verticale, rien ne change : l'image part à l'écran dès qu'elle est prête, au milieu d'un rafraîchissement s'il le faut. Mesuré de la même façon : 1,8 ms au lieu de 4,9 entre l'arrivée et l'affichage avec Lanczos, 3,9 au lieu de 7,4 avec DLSS. L'image peut se déchirer, et son rythme dépend de ce que fait Windows : de 0 à 9 % d'images inégales d'une mesure à l'autre, selon qu'il envoie l'image directement à l'écran ou qu'il compose le bureau à ce moment-là.

Une fois par minute et à la fin de chaque flux, le journal dit combien de rafraîchissements les images sont restées à l'écran (« Display rhythm ») : c'est la première ligne à regarder si l'image saccade.

### NVIDIA Reflex

Dans un jeu, NVIDIA Reflex fait deux choses. Son mode faible latence retient le jeu pour qu'aucune image n'attende derrière celle que la carte graphique dessine ; son « Boost » garde la carte à sa fréquence maximale. Un flux n'a pas la file d'attente que le premier supprime : les images viennent de la console à leur rythme, et Distalink remet chacune à l'écran quand la carte l'a finie. Le second, lui, sert. La carte n'a que quelques millisecondes de travail toutes les 16,7 ms : son pilote la croit au repos et la ralentit (avec le filtre Lanczos, une RTX 5080 tourne autour de 350 à 600 MHz, contre 2 200 à 2 700 avec Reflex), et chaque image attend qu'elle reparte.

Le réglage **Image et 4K > Fluidité > NVIDIA Reflex** (désactivé par défaut, cartes NVIDIA seulement) demande les deux au pilote tant que le flux est affiché. Mesuré comme ci-dessus (même écran, même fenêtre de 3132 × 1760, même flux d'essai), sans et avec Reflex en alternance, 3 100 images du flux par case avec la synchronisation verticale et 2 300 sans ; la puissance est celle de toute la carte graphique, relevée à part :

| Agrandissement | De l'arrivée à l'écran, sans Reflex | Avec | Carte graphique, sans | Avec |
| --- | --- | --- | --- | --- |
| Lanczos | 4,8 ms | 4,1 ms | 34 W | 56 W |
| RTX Video Super Resolution | 8,4 ms | 7,4 ms | 117 W | 130 W |
| DLSS 4.5 seul | 7,5 ms | 6,2 ms | 87 W | 102 W |
| RTX VSR puis DLSS 4.5 | 11,0 ms | 11,0 ms | 211 W | 212 W |
| Lanczos, sans synchronisation verticale | 1,7 ms | 1,2 ms | | |
| RTX Video Super Resolution, sans synchronisation verticale | 5,1 ms | 4,6 ms | | |
| DLSS 4.5 seul, sans synchronisation verticale | 4,7 ms | 3,3 ms | | |

Le gain vient tout entier de la fréquence : le mode faible latence seul ne change rien de mesurable. Il disparaît quand la carte travaille assez pour tourner vite d'elle-même : RTX VSR puis DLSS, ou la génération d'images (x2 et x4, avec Lanczos et avec DLSS : mêmes délais à 0,4 ms près, dans un sens ou dans l'autre). Le rythme des images reste le même.

Deux précautions :

- Un pilote peut aussi retenir un programme pour tenir une limite d'images par seconde : la sienne, juste sous la fréquence de l'écran, avec un écran à fréquence variable et la synchronisation verticale, ou un maximum choisi dans l'application NVIDIA. Un jeu ralentit ; un flux ne le peut pas, et ses images seraient montrées en retard, puis perdues. Distalink mesure donc ce que le pilote retient : au-delà d'une demi-milliseconde par image en moyenne, alors que la carte a le temps de faire son travail, il renonce au mode faible latence pour ce flux et garde la fréquence. Vérifié en imposant au pilote des limites de 59 et de 50 images par seconde : reconnues à chaque fois, en moins de dix images, et le flux garde ses 60 images par seconde.
- La carte retrouve sa gestion ordinaire dès que le flux s'arrête et tant que la fenêtre est réduite.

Il faut une GeForce série 900 ou plus récente et un pilote NVIDIA 455 ou plus récent. Rien n'est livré pour Reflex : le module NVIDIA appelle l'interface du pilote (NVAPI), dont les déclarations sont publiques et sous licence MIT. À la fin d'un flux, le journal dit ce que le pilote a fait (« NVIDIA Reflex during this stream »).

### Latence et ressources

Ce que l'application fait pour que rien n'attende inutilement, et ce que cela coûte, mesuré sur un Ryzen 9 9950X et une RTX 5080 :

- **Fils prioritaires.** Le fil qui lit le flux et remet images et son, celui qui envoie l'état de la manette à la console et celui qui lit les manettes passent devant le travail ordinaire quand le processeur est occupé ; le fil d'affichage l'était déjà. Ils travaillent par à-coups très brefs : rien d'autre n'en est ralenti. Chaque fil de la bibliothèque de protocole porte aussi un nom, lisible dans un profil ou un rapport d'incident.
- **Démarrage.** Le navigateur de l'interface (WebView2) est demandé en premier et démarre pendant que la carte graphique, l'affichage et les manettes sont mis en place, au lieu d'après eux ; les manettes et le son (SDL) s'initialisent sur leur propre fil. L'interface est prête en un quart de seconde au lieu d'une demi-seconde (244 ms contre 513 ms entre la première ligne du journal et le moment où la page demande son état).
- **En arrière-plan.** Le clavier et la souris bruts ne sont demandés à Windows que pendant que la fenêtre est active : avant, chaque mouvement de souris réveillait l'application tant qu'elle était ouverte, même réduite. Fenêtre réduite, les images du flux ne sont plus ni agrandies ni dessinées (depuis la 0.7.3 ; Windows ne signalait pas toujours que la fenêtre n'était plus visible) : avec DLSS, la carte graphique redescend de 86 à 28 W. La vigie reçoit toujours les siennes. Pendant un flux, le journal n'est plus envoyé ligne par ligne à la page, qui ne l'affiche pas à ce moment-là (elle demande les dernières lignes quand on ouvre le journal).
- **Coût pendant un flux.** Lecture d'un flux de test 1080p60 HEVC à 100 Mb/s agrandi par DLSS (modèle L) dans une fenêtre de 3154 × 1772, HUD masqué : 4,6 % d'un cœur pour l'application, 0,3 % pour l'interface, 60 images par seconde sans image perdue. Au repos sur l'accueil : 0,3 % d'un cœur et 60 Mo pour l'application, environ 340 Mo pour les processus de l'interface.

Le temps entre la présentation d'une image et son affichage réel par Windows (composition du bureau) n'est pas compris dans ces chiffres ; il est mesuré à part, voir [Un rythme régulier à l'écran](#un-rythme-régulier-à-lécran).

### La fenêtre pendant le flux

Pendant le flux, l'image occupe toute la fenêtre. En approchant le pointeur du haut de l'image, on retrouve les trois boutons de la fenêtre principale, en haut à droite : réduire, agrandir (ou quitter le plein écran) et la croix, qui quitte le flux et ramène à la fenêtre principale. Une bande portant le nom de la console apparaît en même temps : hors plein écran, elle sert à déplacer la fenêtre. Le réglage avancé **Image et 4K > Fenêtre et cadrage > Boutons de fenêtre pendant le flux** peut laisser les boutons visibles en permanence. Ils disparaissent tant que la souris est donnée au jeu.

### Le HUD

Le HUD affiche par-dessus l'image les images par seconde, la latence, le débit reçu et les pertes. Il se règle dans **Apparence**, avec son habillage (style, opacité, taille) : masqué, compact, détaillé ou avec graphique, position, affichage seulement en cas de problème réseau. Pendant le flux, le raccourci « Afficher ou masquer le HUD » (Ctrl+Maj+S par défaut) le fait apparaître et disparaître, et le menu rapide en change le niveau.

### Les options de chiaki

Les réglages que propose chiaki-ng et qui ont un sens sous Windows existent dans l'interface de Distalink (l'interface de chiaki n'est ni compilée ni livrée) : touches du clavier et boutons de la manette réaffectables, combinaison de boutons pour le menu rapide, glissements tactiles avec les flèches, action quand le PC se met en veille, flux sans image ou sans son, zoom, plein écran par double-clic, seuil d'alerte de pertes réseau, mode diffusion (adresses masquées), profil à part hors domicile, consoles masquées, aide pour les réseaux mobiles, teinte, température de couleur et lissage des dégradés, journal nettoyé de ses informations sensibles. Les réglages propres au moteur d'affichage de chiaki (libplacebo, Vulkan) et ceux du Steam Deck n'ont pas d'équivalent ici.

### 10 bits et HDR

Une PS5 n'envoie du 10 bits que dans son image HDR10. Mesuré sur une PS5 en lui demandant chaque combinaison : demandée en SDR, elle envoie du HEVC 8 bits (BT.709), quel que soit le type de flux annoncé ; demandée en HDR, du HEVC Main 10 (PQ, BT.2020). Trois réglages, dans **Image et 4K > HDR**, disent ce que Distalink en fait :

- **Sortie HDR** (Automatique par défaut). Quand l'écran est en mode HDR dans Windows (« Utiliser HDR »), un flux HDR garde ses valeurs, PQ et BT.2020, de la conversion jusqu'à l'écran, en 10 bits. Sur une mire aux valeurs connues, ce qui part vers l'écran correspond à ce que contient le flux à moins d'un millième près. Sur un écran en mode SDR, ou avec « Toujours SDR », le flux HDR est converti en SDR comme avant. Un flux gardé en HDR est agrandi par le filtre Lanczos : les filtres RTX sont faits pour des images SDR.
- **Précision des couleurs** (8 bits par défaut). En 10 bits, ou en Automatique quand l'écran reçoit 10 bits, Distalink demande à une PS5 son image HDR10 et la ramène en SDR : un flux 10 bits sans HDR sur l'écran. L'image reste ensuite en 10 bits jusqu'à l'écran, RTX VSR et DLSS compris (à la taille d'une grande fenêtre, 3132 × 1760, DLSS modèle M tient 60 images par seconde comme en 8 bits). Le retour en SDR suit ce que fait la console : sur une PS5 qui a envoyé le même écran d'accueil en SDR puis en HDR10, chaque niveau SDR V y reçoit 247 × V^2,2 nits (1,3 % d'écart moyen sur les gris), et l'image HDR10 ramenée ainsi par Distalink retrouve l'image SDR à 36,6 dB (deux encodages différents du même écran ; 30,7 dB avec la conversion d'avant, qui prenait le blanc à 203 nits). Ce retour est à l'identique tant que rien ne dépasse le blanc. Ce que la console montre au-dessus du blanc SDR (les reflets des jeux HDR, et déjà certaines illustrations de l'écran d'accueil) est adouci plutôt que coupé, d'après la lumière la plus forte mesurée sur les images précédentes, et les tons proches du blanc le sont un peu aussi pour lui faire de la place : sur l'écran d'accueil, le blanc du texte sort alors à 97,5 %. Le gain est dans les ombres : sur ce même écran, un dégradé sombre du fond compte 39 niveaux au lieu de 12. Par le calcul, les tons sombres ont trois à neuf fois plus de nuances qu'en 8 bits, les tons moyens deux fois plus, les tons très clairs autant (le HDR10 garde ses niveaux pour les lumières au-dessus du blanc). Il faut le codec HEVC, un décodage 10 bits par la carte graphique et le HDR activé sur la PS5 ; si la console envoie malgré tout du 8 bits, Distalink le signale. Le flux change à la session suivante. Avec un écran en mode SDR, un flux 8 bits garde aussi le bénéfice des 10 bits après la conversion : moins d'arrondis à chaque étape (quelques centièmes de décibel mesurés).
- **RTX Video HDR** (désactivé par défaut, carte RTX). Un flux SDR, une fois agrandi, est transformé en image HDR par la carte graphique, pour un écran en mode HDR. Coût mesuré : environ 1 ms par image en 4K.

Les captures d'écran restent des images ordinaires, en SDR 8 bits, quel que soit le mode.

## Compiler

Prérequis, tous gratuits :

- Visual Studio Build Tools 2022 avec la charge « Développement Desktop en C++ » (ses composants CMake et vcpkg sont utilisés tels quels) ;
- MSYS2 dans `C:\msys64` avec la chaîne UCRT64 (`pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf`) ;
- git et Python 3.

```powershell
git clone https://github.com/DJJunova/Distalink.git
cd Distalink
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

Le premier passage télécharge et compile les bibliothèques (FFmpeg, SDL, OpenSSL…) : compte vingt à quarante minutes. Le résultat est dans `dist\Distalink`. Les fichiers intermédiaires vont dans `C:\DistalinkBuild`, hors du dépôt, parce que plusieurs outils ne supportent pas les accents dans les chemins (variable `DISTALINK_BUILD_ROOT` pour choisir un autre dossier).

Les sources tierces ne sont pas dans le dépôt. `scripts\fetch-deps.ps1`, appelé par `build.ps1`, récupère chiaki-ng à la version prévue et lui applique les correctifs de `patches\chiaki-ng`, puis les kits qui sont publics : le SDK DLSS de NVIDIA, le SDK FSR d'AMD et le SDK XeSS d'Intel (chaque bibliothèque est vérifiée contre la signature de son éditeur). Le RTX Video SDK demande un compte NVIDIA Developer : il se télécharge à la main, comme l'explique `third_party\nvidia\LISEZMOI.txt` ; `third_party\upscalers\LISEZMOI.txt` décrit les kits d'AMD et d'Intel. Avec un kit, la compilation produit aussi son module, dans `dist\Distalink\nvidia` ou `dist\Distalink\upscalers` (sans le RTX Video SDK, le module NVIDIA n'a que DLSS). `Distalink.exe` est le même dans tous les cas : il ne contient aucun code de NVIDIA, d'AMD ou d'Intel. `build.ps1 -NoNvidia -NoUpscalers` ne fabrique aucun module, même quand les kits sont là : le programme est alors exactement ce que contient ce dépôt.

### Créer l'installeur

Double-clique sur `creer_installeur.bat`. Il vérifie les outils, compile l'application, puis fabrique `installer_output\Distalink_Setup.exe` avec [Inno Setup 6](https://jrsoftware.org/isdl.php). Un journal de chaque création est gardé dans `build_logs`.

- `creer_installeur.bat --check` vérifie les outils et les fichiers sans rien compiler.
- `creer_installeur.bat --sans-pause` n'attend aucune touche (automatisation).
- `creer_installeur.bat` fabrique un seul installeur. Les technologies dont les kits sont là y sont des composants : chacune s'installe dans son dossier, avec la licence de son éditeur, affichée avant l'installation.
- `creer_installeur.bat --sans-technos` fabrique l'installeur du programme seul, sans NVIDIA, FSR ni XeSS.
- `scripts\test-installer.ps1` essaie l'installeur qui vient d'être préparé sans toucher à une copie installée : installation à part, sans droits d'administrateur, avec chaque choix de composants, puis désinstallation.

L'installeur est en français et en anglais. Il installe Distalink dans `Program Files`, crée les raccourcis, propose d'ajouter la règle de pare-feu qui laisse passer les réponses de la console sur le réseau local, et retire tout à la désinstallation (tes réglages ne sont supprimés que si tu le demandes). Son contenu est décrit dans `installer\installer.iss`.

Scripts utiles pendant le développement :

| Script | Rôle |
| --- | --- |
| `scripts\fetch-deps.ps1` | récupère chiaki-ng à la bonne version et applique `patches\` |
| `scripts\build-core.ps1` | compile `distalink_core.dll` (GCC) ; avec `-Check`, compile et lance aussi `tests\receive_check.c`, le contrôle du chemin de réception ; avec `-Bench`, `tests\receive_bench.c`, qui mesure ce que coûte la réception d'un flux (rien ne quitte le PC) |
| `scripts\build-app.ps1` | compile `Distalink.exe` (MSVC) et assemble `dist\Distalink` |
| `scripts\dev-build.ps1` | recompile vite et n'affiche que les erreurs |
| `scripts\dev-run.ps1` | lance la version fraîchement compilée avec des données de test à part |
| `tools\mock_console.py` | fausse console qui répond à la découverte |
| `tools\make_icon.py` | dessine l'icône de l'application (`app\res\Distalink.ico`) |

`Distalink.exe` accepte des options de test, décrites en tête de `app\src\main.cpp` : lecture d'un flux H.264 / HEVC à la place d'une console (`--play`), capture de l'image rendue (`--shot`, `--shot-window` pour la fenêtre entière telle qu'elle est présentée, un fichier `.raw` pour les valeurs exactes envoyées à l'écran), sortie HDR forcée sur un écran qui ne l'est pas (`--force-hdr`), capture d'une image générée précise et fréquence d'écran simulée pour la génération d'images (`--shot-phase`, `--display-hz`, `--play-fps`, et `--shot-series` pour enregistrer toutes les images affichées d'une suite d'images du flux), enregistrement du flux reçu d'une console pour le rejouer (`--record-stream`), console simulée (`--dev-console`), autotest de toutes les commandes de l'interface (`--bridge-test`), vigie et vibration simulée (`--dev-watch`, `--dev-rumble`), etc. Trois programmes de contrôle se compilent à la demande (`cmake --build <dossier> --target <nom>`) : `psr_input_check` (manettes, clavier et souris, avec une manette virtuelle), `psr_logic_check` (cadence du jeu et vigie, sur des chiffres construits) et `xbox_fake_console` (une Xbox simulée).

## Organisation

```
core\        distalink_core.dll : le protocole (chiaki-ng) derrière une interface C stable
app\         Distalink.exe : fenêtre, rendu Direct3D 11, décodage, son, manettes, session
ui\          l'interface (HTML, CSS, modules JavaScript, sans étape de compilation)
nvidia\      distalink_nvidia.dll : le module des technologies NVIDIA (DLSS, RTX VSR, RTX Video HDR, Reflex), licence MIT
upscalers\   distalink_upscalers.dll : le module de FSR (AMD) et de XeSS (Intel), licence MIT
installer\   le script Inno Setup et les textes de l'installeur
patches\     corrections appliquées aux sources tierces
third_party\ sources tierces récupérées par fetch-deps.ps1 (non versionnées)
```

- Le protocole de Lecture à distance vient de [chiaki-ng](https://github.com/chiaki-ng/chiaki-ng). Il est compilé avec GCC, comme sa version officielle pour Windows, dans une DLL dont l'interface (`core\include\psr_core.h`) ne dépend d'aucun compilateur.
- L'image est décodée par FFmpeg sur la carte graphique (D3D11VA) et reste en mémoire vidéo jusqu'à l'affichage. Le rendu se fait dans la fenêtre principale ; l'interface est une page WebView2 transparente posée par-dessus.
- `ui\js\contract.d.ts` décrit tous les échanges entre l'interface et le programme, et `ui\data\settings.schema.json` est la liste unique des réglages, lue par les deux côtés.
- Réglages : `%APPDATA%\Distalink`. Journaux : `%LOCALAPPDATA%\Distalink\logs`. Un fichier `portable.txt` à côté de l'exécutable place tout dans un dossier `data` voisin.

## Contribuer

Les rapports de bugs et les idées sont les bienvenus dans les [issues](https://github.com/DJJunova/Distalink/issues), les questions dans les [discussions](https://github.com/DJJunova/Distalink/discussions), les corrections dans des pull requests : voir [CONTRIBUTING.md](CONTRIBUTING.md). Une faille de sécurité se signale en privé, comme l'explique [SECURITY.md](SECURITY.md). Si Distalink te sert, une ⭐ sur GitHub aide d'autres joueurs à le trouver.

- Pour un problème pendant un flux, joins le journal `%LOCALAPPDATA%\Distalink\logs\distalink.log`. Le réglage « Retirer les informations sensibles du journal », actif par défaut, y remplace les adresses IP, les identifiants des consoles et du compte PSN, et le nom de ton compte Windows. Ne publie jamais les fichiers de `%APPDATA%\Distalink` (`consoles.json`, `psn.json`, `xbox.json`) : ils contiennent les clés d'appairage de tes consoles, ta connexion PlayStation Network et celle de ton compte Microsoft.
- Les scripts `.ps1` et `.bat` restent en ASCII : Windows PowerShell 5.1 lit un fichier sans BOM comme de l'ANSI. Les `.bat` sont en CRLF, ce que `.gitattributes` garantit.
- Une modification de chiaki-ng prend la forme d'un correctif dans `patches\chiaki-ng`, appliqué par `scripts\fetch-deps.ps1` ; le dossier `third_party` n'est jamais versionné.
- Un nouveau réglage s'ajoute dans `ui\data\settings.schema.json`, et un nouvel échange entre l'interface et le programme dans `ui\js\contract.d.ts`.

## Licence et remerciements

Distalink est distribué sous licence GNU Affero General Public License version 3 (voir `LICENSE`), comme chiaki-ng dont il utilise la bibliothèque de protocole. Merci à Florian Märkl (Chiaki) et à l'équipe de chiaki-ng. La lecture à distance Xbox suit ce qu'en ont décrit les projets publics Greenlight, xbox-xcloud-player et xal-node (UnknownSKL), XStreaming (Geocld) et Better xCloud (redphx).

Bibliothèques : FFmpeg, SDL 3, OpenSSL, libcurl, Opus, libdatachannel et libjuice (MPL 2.0), nlohmann/json, WIL, Microsoft Edge WebView2, Preact et htm (voir `ui\vendor\NOTICE.txt`). Polices : Bricolage Grotesque, Inter, JetBrains Mono (SIL Open Font License).

Distalink ne contient aucun code de NVIDIA, d'AMD ou d'Intel. Leurs technologies sont dans des modules à part (dossiers `nvidia` et `upscalers`), dont le code propre à Distalink est sous licence MIT (`nvidia\LICENSE.txt`, `upscalers\LICENSE.txt`). Une fois compilés, ces modules contiennent ou accompagnent des bibliothèques de leurs éditeurs (NGX et `nvngx_*.dll` sous la licence NVIDIA RTX SDKs, `amd_fidelityfx_*.dll` sous la licence d'AMD, `libxess.dll` sous l'Intel Simplified Software License), qui ne sont pas des licences libres : ce sont des composants distincts de Distalink, jamais dans ce dépôt, que l'installeur publié réunit avec lui. NVIDIA, RTX, DLSS et Reflex sont des marques de NVIDIA Corporation ; AMD, Radeon et FidelityFX, d'Advanced Micro Devices, Inc. ; Intel, Arc et XeSS, d'Intel Corporation. Distalink n'est ni soutenu ni approuvé par NVIDIA, AMD ou Intel.
