# Distalink

**[English](README.md)** · **[Télécharger la dernière version](https://github.com/DJJunova/Distalink/releases/latest)**

Application Windows pour jouer à distance sur une PS5, une PS4 ou une Xbox (One, Series X|S), dans l'esprit de chiaki et de PXPlay : découverte et réveil des consoles, flux vidéo et audio, manette DualSense, et mise à l'échelle 4K par RTX Video Super Resolution, DLSS, FSR ou XeSS. Une PlayStation passe par le réseau local avec le protocole de chiaki-ng ; une Xbox, chez toi comme ailleurs, par les serveurs de Microsoft ; toute autre console, par une carte de capture.

![L'accueil de Distalink : la dernière image du jeu, et un bouton pour y retourner](docs/images/home.jpg)

Distalink n'est affilié ni à Sony Interactive Entertainment ni à Microsoft, ni approuvé par eux. « PlayStation », « PS5 », « PS4 » et « DualSense » sont des marques de Sony Interactive Entertainment ; « Xbox » est une marque de Microsoft.

Distalink s’appelait PSRemote jusqu’à la version 0.2. La mise à jour depuis PSRemote garde tes réglages, tes consoles appairées et ta connexion PlayStation Network.

## État du projet

Version 1.0.

| Fonction | État |
| --- | --- |
| Découverte des consoles sur le réseau local, ajout par adresse | fait, vérifié avec une console simulée et avec une vraie PS5 présente sur le réseau (non appairée) |
| Connexion au compte PlayStation Network (page de Sony), appairage, réveil | fait, utilisé avec une vraie PS5 (réveil depuis le mode repos compris) |
| Session : sonde, réveil, tentatives, reconnexion automatique, chien de garde | Cas d’échec testés. Flux HEVC 1080p reçu et décodé depuis une PS5 appairée sur le réseau local. |
| Réglages du flux dans l'interface : résolution, images par seconde, codec, débit jusqu'à 100 Mb/s, robustesse, décodeur ; profils fournis modifiables | fait ; le débit est une demande : une PS5 à qui l'on demande 30 Mb/s en envoie en moyenne 10 à 13 |
| Réception renforcée pour les hauts débits (tampon réseau, très grandes images) | fait, vérifié par un programme de contrôle (`scripts\build-core.ps1 -Check`) |
| Décodage H.264 / HEVC / HEVC 10 bits sur la carte graphique, repli processeur | fait, vérifié sur flux de test jusqu'à 110 Mb/s |
| Mise à l'échelle : RTX Video Super Resolution (SDK), super résolution du pilote, Lanczos, bicubique… | fait, vérifié (1080p → 4K à 60 i/s) |
| Technologies de NVIDIA (DLSS, RTX VSR piloté par l'application, RTX Video HDR), d'AMD (FSR) et d'Intel (XeSS) dans des modules à part (dossiers `nvidia` et `upscalers`), chargés par Distalink quand ils sont là ; un seul installeur, où chacune est un composant | fait, vérifié : chaque fonction passe par son module, et sans lui l'application le signale dans « Réglages > Image » ; installeur essayé avec chaque choix de composants (`scripts\test-installer.ps1`) |
| DLSS 4.5 (modèles M et L) et DLSS 4 (modèle K), AMD FSR (FSR 4 sur les Radeon qui l'ont, FSR 3.1 ailleurs), Intel XeSS, au choix dans un sélecteur : l'image est agrandie d'abord (RTX VSR, sinon Lanczos), puis la technologie la stabilise d'une image à l'autre, avec le mouvement estimé par l'application, et reste tenue à l'image du moment | fait, mesuré avec DLSS 4.5, FSR 3.1.6 et XeSS 2.0.2 sur une scène d'essai dont chaque image exacte est connue (voir « À propos de la 4K ») |
| DLSS 5 (GeForce RTX série 50) sur l'image reçue, avant l'agrandissement : intensité, trois styles ; sa bibliothèque vient toute seule de chez NVIDIA | fait, vérifié sur flux de test : 8 et 10 bits, 360p à 1440p, avec et sans génération d'images ; quand il ne peut pas tourner, l'agrandissement continue sans lui et l'application le dit |
| Génération d'images, de x2 jusqu'à une nouvelle image à chaque rafraîchissement de l'écran : images calculées par l'application à partir du mouvement | son principe a été refait en 0.8 (chaque rafraîchissement reçoit l'image de son instant précis) ; mesurée sur l'écran lui-même, et sur une scène d'essai façon jeu dont chaque instant est connu exactement (voir « Génération d'images ») |
| Génération d'images calée sur le jeu : un jeu à 30 (ou 20) images par seconde dans un flux à 60 est reconnu, un jeu irrégulier (45, 50) aussi, et le mouvement est calculé d'une vraie image du jeu à la suivante | fait ; cadence d'un jeu à 30 images par seconde reconnue sur une vraie PS5 (copies strictement identiques) |
| NVIDIA Video Frame Generation comme moteur de la génération d'images (au choix, GeForce RTX série 40 et plus récentes) ; ses fichiers viennent du serveur de NVIDIA, à ta demande | fait en 0.8 : téléchargement, vérification et suppression essayés |
| Rythme régulier à l'écran : chaque image est remise pour un rafraîchissement de l'écran choisi d'après le rythme du flux, au lieu de partir à l'un ou au suivant selon sa chance | fait en 0.7.1, étendu en 0.8 aux flux irréguliers et activé par défaut ; mesuré sur l'écran lui-même avec chaque agrandissement (voir « Un rythme régulier à l'écran ») |
| NVIDIA Reflex (au choix, cartes NVIDIA) : la carte graphique gardée à sa fréquence maximale tant que le flux est affiché, et le mode faible latence du pilote | fait en 0.7.3 ; mesuré sur l'écran lui-même avec chaque agrandissement : 0,5 à 1,4 ms de moins (voir « NVIDIA Reflex ») |
| Vigie : pendant que tu fais autre chose, une alerte Windows quand la manette vibre, quand l'écran change ou quand le son reprend | fait ; vibration et son vérifiés contre une Xbox simulée, écran sur une séquence de test (fenêtre réduite comprise) |
| Vibrations à l'écran : la vibration demandée par le jeu dessinée en halo sur les bords de l'image, pour jouer au clavier ou avec une manette sans moteurs | fait, vérifié avec une vibration simulée |
| Visée à la souris par le gyroscope (expérimental) : la souris envoyée comme le mouvement de la manette | fait, l'angle transmis est vérifié par un programme de contrôle |
| Interface : la dernière image du jeu en accueil, réglages de l'image vus sur elle, tout à la manette comme au clavier et à la souris ; quatre réglages express | fait, vérifié dans le programme avec une manette virtuelle ; mémoire et temps mesurés (voir [L'interface](#linterface)) |
| Réglages d'image : styles prêts à l'emploi, netteté, zoom, luminosité, contraste, saturation, gamma, teinte, température de couleur, ombres, hautes lumières, vibrance, clarté, grain, tables de couleurs `.cube`, lissage des dégradés, nettoyage de la compression | fait, vérifié sur flux de test |
| Image en 10 bits par couleur de la conversion à l'écran (au choix), sortie HDR10 pour un flux HDR, RTX Video HDR pour un flux SDR | fait ; les valeurs envoyées à l'écran sont vérifiées sur une mire |
| Flux 10 bits sans HDR : l'image HDR10 de la PS5 ramenée exactement en SDR, ses reflets plus clairs que le blanc adoucis | fait en 0.7.2 ; ce qu'envoie une PS5 pour chaque demande et le niveau de son blanc SDR mesurés sur une vraie PS5, conversion vérifiée sur ses propres images (voir « 10 bits et HDR ») |
| Derniers jeux joués sur l'accueil, avec leur image officielle (comptes PlayStation et Xbox) | fait, vérifié dans le programme avec de faux services (`tools\mock_games.py`) : liaison, liste, images, redémarrage sans réseau, session refusée |
| Manettes (DualSense : gâchettes adaptatives, pavé tactile, gyroscope, vibration), clavier, souris | Appuis brefs, relâchements et rebranchement vérifiés avec une manette virtuelle. Navigation à la croix directionnelle vérifiée sur l’accueil d’une PS5 en streaming. Les effets DualSense en jeu restent à vérifier. |
| Touches du clavier et boutons de la manette réaffectables, raccourcis à la manette, glissements tactiles avec les flèches | fait |
| Captures d'écran, profils, raccourcis | fait |
| Xbox (One, Series X et S) : connexion au compte Microsoft avec un code (microsoft.com/link), liste et réveil des consoles par Xbox Live, lecture à distance en WebRTC (H.264 1080p ou 720p à 60 i/s, son Opus, manette et vibrations, clavier de la console), image passée par la même chaîne que la PS5 (RTX VSR, DLSS, génération d'images, HUD, captures) | fait, vérifié de bout en bout contre une Xbox simulée (`tests/xbox_fake_console.cpp` : session, connexion chiffrée, 60 i/s affichées en 4K, paquets perdus redemandés et récupérés, bouton et vibration) |
| Cartes de capture (USB par Media Foundation, internes et anciennes par DirectShow) : image jusqu'en 4K à 60 i/s, 1080p à 120 i/s ou HDR selon la carte, son, choix automatique du format, reprise après un débranchement ou une coupure, même chaîne d'image que la PS5 | fait, vérifié dans le programme avec une fausse carte que Windows liste comme une vraie (`tests/fake_card.cpp`) : 4K à 60 i/s sans image perdue, 1080p à 120 i/s, tous les formats de pixels, carte occupée, débranchée, muette ; et par Media Foundation avec une fausse source (`tests/capture_check.cpp`) |
| Mises à jour automatiques depuis les versions publiées sur GitHub, bouton « Rechercher les mises à jour » | fait ; recherche, téléchargement et vérification SHA-256 essayés contre la version 0.3.0 publiée, **l'installation silencieuse elle-même sera vue à la première mise à jour réelle** |
| Diagnostic réseau (latence, gigue et pertes par ping, vérification que la Lecture à distance répond) | fait, vérifié face à une vraie PS5 : 2,8 ms mesurés en Ethernet |
| Flux sans image ou sans son, action à la mise en veille du PC, consoles masquées, mode diffusion, journal nettoyé | fait |
| Jeu hors domicile par PSN (profil à part, aide pour les réseaux mobiles) | écrit ; PlayStation Network a refusé certaines sessions (erreur HTTP 403 de sa connexion de notifications), cause pas encore trouvée. Depuis la 0.6.1, l’application dit quelle étape a échoué au lieu d’« erreur réseau » |
| Enregistrement vidéo, rediffusion, micro, haptique DualSense natif, réduction dans la zone de notification | à venir : rien dans l'interface ne les propose tant qu'ils n'existent pas |

## Utilisation

1. Télécharge l'installeur de la dernière version (`Distalink-…-Setup.exe`) dans les [Releases](https://github.com/DJJunova/Distalink/releases) et lance-le : un seul fichier, avec tout. Les technologies de NVIDIA, d'AMD et d'Intel y sont des composants cochés par défaut, et leurs licences sont affichées avant l'installation. Il n'est pas signé : si Windows affiche « Windows a protégé votre ordinateur », clique sur « Informations complémentaires » puis « Exécuter quand même ». Au premier lancement, Windows peut demander d'autoriser l'application sur le réseau : accepte pour le réseau privé, sinon la recherche des consoles ne voit rien.
2. Pour une PlayStation, sur la PS5 : **Paramètres > Système > Lecture à distance > Activer la Lecture à distance**. Pour pouvoir la réveiller depuis le PC, coche aussi, dans **Paramètres > Système > Gestion de l'alimentation > Fonctionnalités disponibles en mode repos**, « Rester connecté à Internet » et « Activer la mise en marche de la PS5 depuis le réseau ».
3. Dans Distalink, connecte-toi à ton compte PlayStation Network. La fenêtre qui s'ouvre affiche la page de Sony ; Distalink ne voit jamais ton mot de passe, il ne garde que l'identifiant du compte et les jetons de session, chiffrés pour ton compte Windows.
4. Appaire la console : sur la PS5, **Paramètres > Système > Lecture à distance > Associer un appareil** affiche un code à 8 chiffres, à saisir dans Distalink.
5. Clique sur **Jouer**.

Une Xbox ne s'appaire pas : connecte ton compte Microsoft, ses consoles arrivent dans la liste (voir [Xbox](#xbox) plus bas).

Sans les technologies NVIDIA (composant décoché, ou copie compilée sans leurs kits), RTX Video Super Resolution passe par le pilote, à activer dans l'application NVIDIA (**Système > Vidéo > Super résolution RTX Video**).

### Les technologies de NVIDIA, d'AMD et d'Intel

DLSS, RTX Video Super Resolution piloté directement, RTX Video HDR (NVIDIA), FSR (AMD) et XeSS (Intel) ne sont pas des logiciels libres, et aucun n'est dans ce dépôt. Chacun vit dans un module à part, que Distalink charge au lancement quand il le trouve à côté de lui, par une petite interface C ; sans eux, Distalink fonctionne de la même façon.

- `nvidia\distalink_nvidia.dll` réunit tout ce qui se fait avec les SDK de NVIDIA (la bibliothèque NGX, `nvngx_dlss.dll`, `nvngx_vsr.dll`, `nvngx_truehdr.dll`), sous la licence NVIDIA RTX SDKs. Il porte aussi NVIDIA Reflex, qui ne demande aucun SDK : il passe par l'interface que chaque pilote NVIDIA installe sur le PC (NVAPI).
- `upscalers\distalink_upscalers.dll` pilote les bibliothèques signées d'AMD et d'Intel (`amd_fidelityfx_*.dll`, `libxess.dll`), chacune sous la licence de son éditeur. FSR et XeSS n'existent qu'en Direct3D 12 : ce module ouvre donc son propre périphérique Direct3D 12 sur la même carte graphique et échange les images avec celui, Direct3D 11, de Distalink.

Le code que Distalink ajoute dans ces modules est sous licence MIT (`nvidia\LICENSE.txt`, `upscalers\LICENSE.txt`). **Distalink lui-même** est un logiciel libre sous licence GNU AGPL : c'est lui, et lui seul, que contient ce dépôt.

L'installeur publié avec chaque version contient le programme et ces modules, en composants distincts : chacun dans son dossier, avec la licence de son éditeur, affichée avant l'installation, et chacun peut être décoché. Compilé à partir de ce dépôt seul, Distalink n'en a aucun ; les scripts récupèrent les kits qui sont publics (DLSS, FSR, XeSS), et l'application dit dans « Réglages > Image » ce qui manque à une copie.

### Xbox

Distalink joue aussi sur une Xbox One ou Series X|S, chez toi comme ailleurs, par les serveurs de Microsoft (la même lecture à distance que l'application Xbox).

1. Sur la console : **Paramètres > Appareils et connexions > Fonctionnalités à distance**, coche « Activer les fonctionnalités à distance ». Pour pouvoir l'allumer depuis le PC, choisis le mode d'alimentation « Veille » (mise en route instantanée).
2. Dans Distalink, **Ajouter une console > Relier mon compte Microsoft** affiche un code : ouvre microsoft.com/link, entre le code et connecte-toi avec le compte de ta Xbox. Distalink ne voit jamais ton mot de passe ; il garde, chiffré pour ton compte Windows, le jeton qui renouvelle la connexion.
3. Tes Xbox apparaissent dans la liste des consoles, avec leur état (allumée, en veille, éteinte). **Jouer**, ou **Réveiller et jouer** pour une console en veille.

Ce que la console envoie : du H.264 en 1080p ou 720p à 60 images par seconde, selon le profil (Flux) ; le débit du profil est un plafond. L'image passe ensuite par les mêmes réglages que celle d'une PS5 (mise à l'échelle 4K, génération d'images, HUD). La manette est vue comme une manette Xbox : croix A, rond B, carré X, triangle Y, Options Menu, Create (ou le clic du pavé tactile) Affichage, PS le bouton Xbox. Hors de chez toi, si la connexion échoue, ouvre les ports 9002 et 3074 vers la console sur ta box.

Distalink suit ce que les projets publics Greenlight, xbox-xcloud-player et xal-node (UnknownSKL), XStreaming (Geocld) et Better xCloud (redphx) ont décrit de ce protocole ; la connexion WebRTC passe par [libdatachannel](https://github.com/paullouisageneau/libdatachannel) et [libjuice](https://github.com/paullouisageneau/libjuice) (licence MPL 2.0).

### Carte de capture

Une carte de capture amène dans Distalink l'image HDMI de n'importe quelle console (PS5, Switch, console rétro) : la vraie image, en 4K si la carte sait la transmettre au PC, sans la limite de 1080p de la lecture à distance.

1. Branche la sortie HDMI de la console à l'entrée (IN) de la carte, et la carte au PC. Sur une PS5, désactive **Paramètres > Système > HDMI > Activer HDCP** : sinon l'image est noire.
2. Dans Distalink, **Ajouter une console** : la carte est dans la liste, clique sur **Ajouter**. Si elle n'y est pas, « Ma carte n'est pas dans la liste » montre toutes les sources vidéo de Windows, webcams comprises. Lister n'allume aucune caméra.
3. Clique sur **Jouer**. Une carte ne sert qu'un programme à la fois : ferme OBS ou l'application du fabricant.

La page de la carte (**Réglages > Consoles et profils**), et la rubrique **Carte** du menu en jeu, règlent :

- **Format** : en automatique, 60 images par seconde d'abord, puis la plus grande image, sans compression si possible. Le 120 images par seconde et le HDR (10 bits) se choisissent, et s'activent aussi sur la console.
- **Son** : celui de la carte, reconnu tout seul, ou n'importe quelle entrée son de Windows.
- **Niveaux** et **Couleurs** : pour une carte qui décrit mal son image (noirs gris ou bouchés, teintes de travers).

Rien ne repart vers la console : la manette reste reliée à elle. Si la console change d'image ou si la carte est débranchée, Distalink attend et reprend tout seul.

Mesuré avec la fausse carte, sur un PC à RTX 5080 et écran 240 Hz : 0,5 ms pour lire une image 4K (0,1 ms en 1080p, 8 ms en 4K compressée MJPEG), environ 6 ms de son arrivée à l'écran, aucune image perdue.

### Mises à jour

Distalink demande à GitHub, au démarrage puis toutes les 12 heures, si une nouvelle version est publiée (**Réglages > Application**, où se trouve aussi le bouton **Rechercher les mises à jour**). Il n'envoie rien d'autre que sa propre version.

- **Télécharger et installer** (par défaut) : la nouvelle version est téléchargée en arrière-plan, jamais pendant un flux, et chaque fichier est vérifié contre l'empreinte SHA-256 que GitHub publie ; un fichier qui ne correspond pas est supprimé sans être ouvert. Elle s'installe quand tu fermes Distalink, ou tout de suite avec **Installer maintenant** (Distalink se ferme puis redémarre). Windows demande ton accord, puisque l'installation se fait dans Program Files. Les technologies choisies à l'installation sont mises à jour avec le programme : c'est le même fichier.
- **Prévenir seulement** : un message annonce la nouvelle version ; rien n'est téléchargé avant que tu cliques sur « Installer ».
- **Désactivées** : seul le bouton cherche une nouvelle version.

Une installation ne démarre jamais pendant un flux, ni quand Windows s'éteint. Une copie qui ne vient pas de l'installeur (compilée ou portable) ne s'installe pas elle-même : elle propose la page de la nouvelle version.

**Patch notes.** **Réglages > Application > Nouveautés** affiche celles de toutes les versions publiées ici, dans la langue de l'interface, y compris celles d'une version trouvée mais pas encore installée. Au premier lancement d'une nouvelle version, Distalink montre une fois ce qui a changé, versions sautées comprises. Les textes sont ceux de GitHub, tels quels ; une copie est gardée pour les lire sans connexion. Avec les mises à jour automatiques désactivées, GitHub n'est interrogé que lorsque tu ouvres la page.

### À propos de la 4K

Ni une PS5 ni une Xbox n'envoient plus que du 1080p en lecture à distance, quelle que soit l'application. Distalink demande donc du 1080p au débit le plus élevé et l'agrandit sur le PC. Les profils « 1440p (essai) » et « 2160p (essai) » demandent quand même ces résolutions à la console ; si elle refuse, l'application le dit, et dans tous les cas elle affiche la résolution réellement reçue. Une carte de capture n'a pas cette limite.

La mise à l'échelle **Automatique** utilise le filtre **Lanczos** : une image nette pour un coût presque nul. Quand **Régularité du mouvement** est sur **Fluidité maximale**, elle prend **RTX Video Super Resolution** sur les cartes compatibles. Une méthode choisie par son nom (RTX VSR, DLSS, FSR, XeSS…) s'applique toujours telle quelle.

Ce que chaque méthode coûte à la carte graphique, par image, de 1080p vers la 4K (mesuré sur une RTX 5080) :

| Méthode | Temps de carte graphique |
| --- | --- |
| Léger (bilinéaire) | 0,04 ms |
| Lanczos | 0,13 ms |
| RTX Video Super Resolution, qualité 4 | 3,7 ms |
| RTX VSR puis FSR 3.1.6 | 5,7 ms |
| RTX VSR puis XeSS 2.0.2 | 5,9 ms |
| RTX VSR puis DLSS 4.5 (modèle M, le choix par défaut) | 8,9 ms |
| RTX VSR puis DLSS 4.5 (modèle L) | 8,8 ms |
| Lanczos puis FSR 3.1.6 / XeSS 2.0.2 / DLSS 4.5 (M) | 2,8 / 3,2 / 5,4 ms |

**DLSS, FSR et XeSS** sont faits pour les jeux : ils assemblent des images que le jeu décale d'une fraction de pixel à chaque fois, et dont il donne le mouvement exact et la profondeur. Un flux vidéo n'apporte rien de cela. Distalink estime donc lui-même le mouvement entre deux images, sur la carte graphique, et s'en sert là où ces technologies aident : l'image est **agrandie d'abord** (par RTX Video Super Resolution quand il est là, sinon par le filtre Lanczos), puis la technologie choisie reçoit l'image agrandie, à sa propre taille (DLAA pour DLSS, « Native AA » pour FSR, « Anti-aliasing » pour XeSS), pour la stabiliser d'une image à l'autre. **Réglages > Image > Technologie** les propose dans le même sélecteur que les autres méthodes ; « Agrandissement avant DLSS, FSR ou XeSS » (réglage avancé) choisit ce qui agrandit.

Ces technologies composent leur image à partir des précédentes, le long d'un mouvement qui n'est ici qu'estimé : ce qui bouge peut laisser une traînée derrière lui, et perdre de son détail. Depuis la 0.8.4, ce qu'elles rendent est donc **tenu à l'image du moment**, simplement agrandie : aucune couleur ne s'écarte plus de celles que cette image a au même endroit, et ce qui bouge reprend le détail qui lui manque. Ce qui ne bouge pas garde tout ce qu'elles apportent.

Mesuré sur une scène d'essai façon jeu dont l'image exacte est connue à chaque instant : réduite à 960 x 540, compressée en HEVC à 8 Mb/s, agrandie en 1080p par chaque méthode, puis comparée à l'original (carte RTX 5080, DLSS 4.5, FSR 3.1.6, XeSS 2.0.2).

| Méthode | Fidélité (PSNR) | Part de l'image visiblement fausse | Détail conservé | Coût à cette taille |
| --- | --- | --- | --- | --- |
| RTX Video Super Resolution (qualité 4) | 31,7 dB | 1,9 % | 0,90 | 1,0 ms |
| RTX VSR puis DLSS 4.5, modèle M | 31,4 dB | 2,1 % | 0,76 | 3,2 ms |
| RTX VSR puis DLSS 4.5, modèle L | 31,4 dB | 2,1 % | 0,76 | 3,3 ms |
| RTX VSR puis FSR 3.1.6 | 31,4 dB | 2,1 % | 0,80 | 2,1 ms |
| RTX VSR puis XeSS 2.0.2 | 31,5 dB | 2,2 % | 0,67 | 2,5 ms |
| Lanczos | 30,0 dB | 4,9 % | 0,51 | 0,03 ms |
| Lanczos puis FSR 3.1.6 | 29,9 dB | 5,0 % | 0,52 | 1,1 ms |
| Lanczos puis XeSS 2.0.2 | 29,6 dB | 5,8 % | 0,43 | 1,5 ms |
| Lanczos puis DLSS 4.5, modèle M | 29,5 dB | 5,3 % | 0,54 | 2,2 ms |
| DLSS 4.5 seul (modèle M) | 29,7 dB | 5,0 % | 0,59 | 1,1 ms |
| XeSS 2.0.2 seul | 29,4 dB | 5,6 % | 0,64 | 1,5 ms |
| FSR 3.1.6 seul | 28,7 dB | 7,0 % | 0,54 | 0,9 ms |

Ce que ces mesures disent :

- **RTX Video Super Resolution seul reste le plus fidèle** ; c'est aussi ce que prend le réglage express « Qualité ». C'est la technologie que NVIDIA a conçue pour la vidéo compressée.
- **Après RTX VSR, les trois technologies se valent en fidélité** (31,4 à 31,5 dB, 31,2 avant la 0.8.4) et font ce pour quoi Distalink les emploie : sur une image fixe, la variation d'une image à la suivante (ce qui se voit comme un scintillement du grain de compression) passe de 0,53 niveau en moyenne avec RTX VSR seul à 0,30 avec DLSS, 0,24 avec XeSS et 0,23 avec FSR (flux à 12 Mb/s, fenêtre de 3132 × 1760). Le prix : un peu de détail (0,90 → 0,67 à 0,80) et 2 à 5 ms de carte graphique de plus en 4K.
- **Sans RTX VSR** (agrandissement par Lanczos, ce qu'obtient une carte sans RTX Video), aucune des trois ne fait mieux que le filtre Lanczos seul sur cette scène.
- **Seules**, c'est-à-dire en agrandissant elles-mêmes l'image comme dans un jeu, elles sont toutes en dessous du filtre Lanczos : le choix « Aucun : la technologie agrandit seule » n'existe que pour comparer.
- Pour DLSS, le modèle M (DLSS 4.5) donne la meilleure image pour le moindre coût et devient le choix par défaut ; le modèle K (DLSS 4) est le plus léger et le moins fidèle (mesuré avec la 0.7 : 30,2 dB, 3,4 %, 0,66, pour 2,1 ms). Jusqu'à la version 0.6, le mode DLSS montrait DLSS par-dessus RTX VSR zone par zone : sur la même scène il donnait 30,6 dB, 3,6 % de l'image visiblement fausse et 0,63 de détail conservé. L'organisation actuelle fait mieux sur les trois (31,4 dB, 2,1 %, 0,76).
- À 3 Mb/s, le classement est le même : Lanczos 28,7 dB, RTX VSR 29,9 dB, RTX VSR puis FSR, XeSS ou DLSS 29,7 dB.

Une technologie qui prend plus de 12,5 ms par image sur ta carte graphique (les trois quarts d'une image d'un flux à 60 images par seconde) est retirée pour le flux en cours, et l'application le dit ; ce qui agrandit l'image reste. Pendant qu'une fenêtre change de taille, la technologie attend que la taille soit stable.

**DLSS 5** (le rendu neuronal de NVIDIA) n'agrandit rien : il refait la lumière, les ombres et les matières de l'image, et change donc l'aspect du jeu. Distalink le fait travailler sur l'image reçue, avant que RTX VSR (ou le filtre Lanczos) ne l'agrandisse ; la génération d'images part ensuite de ce qu'il a fait. **Intensité** dose l'effet, **Style** choisit l'un des trois de NVIDIA. Il est conçu pour des jeux qui lui donnent leur mouvement et leur profondeur ; ici, le mouvement est estimé à partir des images et la profondeur manque.

Il lui faut une GeForce RTX série 50, et rien de ta part. La bibliothèque de NVIDIA, `nvngx_dlssnr.dll`, n'est dans aucun des kits dont on a le droit de redonner les fichiers : elle n'est donc ni dans ce dépôt, ni dans l'installeur. Mais NVIDIA la publie elle-même, dans [RTX Remix](https://github.com/NVIDIAGameWorks/rtx-remix/releases). Sur un PC qui peut s'en servir, Distalink va y chercher ce seul fichier (188 Mo), un instant après son démarrage : jamais pendant une partie. Sur une connexion limitée, sur un disque presque plein ou quand les mises à jour automatiques sont coupées, il attend que tu choisisses DLSS 5. Ce qui arrive doit être exactement le fichier avec lequel cette version a été faite (son empreinte SHA-256 est dans le code source). Tu peux le supprimer dans **Réglages > Application > Journal et matériel** ; il ne revient alors que si tu choisis DLSS 5. Si le serveur de NVIDIA ne répond pas, tu peux aussi indiquer un fichier que tu as déjà : il n'est accepté que si la signature de NVIDIA est intacte. Un flux HDR affiché en HDR s'en passe.

**Ce qui n'est pas là, et pourquoi.** AFMF d'AMD est une fonction du pilote Radeon, qui s'active dans AMD Software pour toute application en plein écran : une application ne peut pas la piloter elle-même, et la génération d'images de Distalink fonctionne sur toutes les cartes. XeSS Frame Generation demande un moteur de jeu (profondeur, matrices de caméra, chaîne d'affichage Direct3D 12) et, au-delà de x2, une carte Intel : même réponse.

### L'image à ton goût

Sur l'accueil, les **réglages express** changent d'un coup tout ce qui touche à l'image et à sa fluidité : **Réactivité**, **Équilibre**, **Fluidité** ou **Qualité**. Celui dont toutes les valeurs sont en place est indiqué ; rien n'empêche d'en changer une ensuite.

**Réglages > Image > Style d'image** propose des rendus prêts à l'emploi (Éclatant, Cinéma, Doux, Visibilité, Nuit, Noir et blanc), que Ctrl+Maj+L fait défiler pendant le flux. Ils s'ajoutent à tes propres réglages : aux curseurs habituels s'ajoutent les **ombres** et les **hautes lumières** (une courbe qui ne touche ni au noir ni au blanc), la **vibrance** (les couleurs ternes d'abord), la **clarté** (le contraste local) et un **grain** de film. **Fichier de couleurs** applique une table `.cube`, comme ceux des logiciels d'étalonnage. Sur un écran en HDR, le blanc ordinaire reste où il est : les hautes lumières commencent au-dessus.

**Nettoyage de la compression** retire de l'image reçue, avant de l'agrandir, le grésillement et les blocs légers que laisse l'encodeur. Mesuré sur la scène d'essai de 4 à 15 Mb/s : une image plus proche de l'exacte (0,2, 0,3 et 0,35 dB) au prix de 3, 5 et 8 % du détail le plus fin ; au-delà, l'image s'éloigne de nouveau. Utile surtout à faible débit, désactivé par défaut.

### Génération d'images

**Réglages > Fluidité > Génération d'images** (désactivée par défaut ; aussi dans le menu rapide pendant le flux, et avec Ctrl+Maj+F) fait afficher plus d'images que la console n'en envoie : un flux à 60 images par seconde en montre 240 sur un écran 240 Hz. **Maximale** montre une nouvelle image à chaque rafraîchissement ; x2, x3… en calculent moins, pour une carte graphique plus modeste.

Ce n'est pas la « Frame Generation » de DLSS : celle-ci a besoin de données que seul le moteur du jeu possède (profondeur, vecteurs de mouvement exacts, interface séparée de l'image) et ne s'applique pas à un flux vidéo. Distalink calcule donc lui-même ces images, sur la carte graphique, à partir du mouvement qu'il estime entre deux images du flux.

**Chaque rafraîchissement a son instant.** Jusqu'à la 0.7, les images étaient calculées à des places fixes entre deux images du flux, puis montrées l'une après l'autre quand elles étaient prêtes. Depuis la 0.8, c'est l'inverse : ce qui est fixe, ce sont les rafraîchissements de l'écran. Le mouvement affiché suit celui du jeu avec un retard constant ; chaque rafraîchissement a donc son instant précis du jeu, et l'image de cet instant est faite pour lui : celle de la console quand il tombe dessus, une image calculée sinon. Un jeu à 60, à 30 ou à 45 images par seconde, une image en retard ou perdue, un écran à 144 ou à 165 Hz : le mouvement est aussi régulier dans tous les cas, il n'y a plus rien à répartir. Quand la fréquence de l'écran est un multiple de celle du flux, les images de la console tombent sur des rafraîchissements et sont montrées telles quelles, à leur instant exact.

**Le retard, et ce qui en est évité.** Montrer ce qui se passe entre deux images oblige à attendre la seconde. Distalink évite une partie de cette attente en prolongeant de quelques millisecondes le mouvement de la dernière image reçue : la suivante a d'autant plus de temps pour arriver. **Priorité de la génération** dit jusqu'où aller. Mesuré en demandant à Windows l'instant où chaque image arrive réellement à l'écran, depuis son arrivée sur le PC (RTX 5080, écran 240 Hz, fenêtre de 3132 × 1760, DLSS 4.5 seul, flux d'essai 1080p à 59,94 images par seconde dont chaque image arrive avec jusqu'à 6 ms d'irrégularité) :

| | 0.7.4 | Qualité | Équilibrée (par défaut) | Réactivité | Latence minimale |
| --- | --- | --- | --- | --- | --- |
| Sans génération d'images | 11,9 ms | | 10,1 ms | | |
| x2 | 23,6 ms | | 17,2 ms | | |
| x4 | 28,6 ms | 21,8 ms | 18,5 ms | 13,3 ms | 8,8 ms |
| x4, jeu à 30 images par seconde | 44,7 ms | | 31,1 ms | | 22,7 ms |

Les 240 images par seconde demandées sont affichées, chacune pendant un rafraîchissement, et d'une image à la suivante le mouvement montré s'écarte du temps écoulé de 0,02 à 0,15 ms (0,2 à 1 ms avec la 0.7.4). La page des réglages dit ce que chaque choix donne sur ton écran ; le HUD affiche le retard mesuré.

**Une image en retard ou perdue** ne fige plus le mouvement : il continue, jusqu'à 25 ms (« Combler les images en retard », réglage avancé). Vérifié en perdant une image sur quarante et en en retardant une sur cinquante de 20 ms, puis avec un autre programme qui occupe la carte graphique.

**Comment une image est calculée.** Sur une scène d'essai faite pour ressembler à un jeu (une marche parmi des arbres, des poteaux, des murs et des passants, une caméra qui tourne à quatre vitesses, un personnage au centre de l'écran, de la neige, et un HUD posé sur le tout), chaque instant peut être dessiné exactement : chaque image générée est comparée à l'image exacte de son instant. C'est ce qui a fixé le procédé :

- **Chaque point va où son mouvement le mène.** Chaque point des deux images est dessiné là où son propre mouvement le place à l'instant voulu, et ce qui arrive sur un pixel est ce que ce pixel montre. Demander à l'inverse à chaque pixel « quel mouvement t'explique ? », comme le faisaient les versions jusqu'à la 0.6, efface une ligne fine, un bras ou un poteau qui *passent* sur lui entre les deux images, et laisse le décor emporter un texte fixe du HUD.
- **Quand deux choses arrivent au même endroit, celle qui est devant gagne.** Ce qu'une seule des deux images montre est derrière (l'autre ne le montre pas parce que quelque chose le cache) ; ce qui cache, dans une image, quelque chose que l'autre montrait est devant ; à défaut, ce qui bouge le plus (quand la caméra tourne ou glisse, ce qui est près défile plus vite). Le décor qu'un objet découvre ou recouvre est lu dans la seule image qui le montre, le long du mouvement du décor.
- **Le mouvement est cherché, pas seulement suivi.** Suivre la pente de l'image ne trouve un mouvement que jusqu'à la taille d'un détail. Des mouvements sont donc proposés (ceux des voisins, celui du même endroit une image plus tôt, celui trouvé dans l'autre sens, aucun, quelques essais autour) et celui qui rapproche le mieux les deux images est gardé, puis affiné. Il est estimé deux fois, pour les points de l'image d'avant et pour ceux de l'image d'après, puis les deux champs sont confrontés : ce que l'autre image ne montre pas prend le mouvement de ce qui lui ressemble autour (le sol derrière un personnage bouge avec le sol, pas avec le personnage).
- **Ce qui est fixe à l'écran est reconnu dans les images elles-mêmes.** Un détail qui montre le même motif, au même endroit, image après image, alors qu'il aurait bougé s'il allait avec ce qui l'entoure, est posé sur l'écran : il est montré tel quel et n'est jamais emporté ailleurs. C'est ce qui garde les textes et les cadres d'un HUD intacts même quand tout défile derrière (le trait d'une lettre fait deux pixels : aucun champ de mouvement ne le sépare du décor). Quand la caméra ne bouge pas (une cinématique), tout le décor est aussi fixe que le HUD : rien n'est alors appris.
- **Quand rien ne permet de trancher**, le pixel prend, couleur par couleur, la valeur du milieu entre ses deux lectures et le simple mélange des deux images : jamais une couleur inventée, jamais une seconde image posée sur la première.
- **Entre deux plans, il n'y a rien à montrer.** Un changement de plan se reconnaît à la chute soudaine de ce que l'on retrouve d'une image à l'autre dans les deux sens : moins de la moitié, contre 94 % au moins quand la caméra bouge, même vite. Les deux vraies images sont alors montrées telles quelles. Une pluie ou des étincelles sur tout l'écran, qui ne se retrouvent pas non plus, durent : elles ne sont pas prises pour un changement de plan.
- **Elle est faite petite, puis finie** (depuis la 0.8.4, quel que soit le moteur). Les images intermédiaires sont calculées en 1920 × 1080, à partir des deux images de la console sans les textes, les barres ni les icônes du jeu : ce qui est derrière eux est pris dans l'autre image, où le décor a défilé. Elles disent où est chaque chose à cet instant. L'image montrée, elle, est lue dans les deux vraies images, à leur pleine taille et aussi nettes qu'elles, partout où l'on y retrouve la même chose, de petits morceaux comparés un à un ; puis ce qui est fixe à l'écran est reposé à sa place. Une carte graphique qui n'en a pas le temps les calcule en une fois, comme avant.

Part de l'image visiblement fausse (blocs de 16 pixels dont l'écart à l'image exacte se voit, un pixel de décalage toléré, flocons de neige à part), et, après la barre, part franchement fausse, sur cette scène encodée en HEVC à 30 Mb/s :

| Instant montré | Jeu à 60 images par seconde | Jeu à 30, cadence suivie |
| --- | --- | --- |
| Entre deux images de la console | 0,9 % / 0,1 % | 2,1 % / 0,6 % |
| Mouvement prolongé d'un tiers d'image (un quart à 30) | 1,6 % / 0,4 % | 3,1 % / 1,0 % |
| Mouvement prolongé de deux tiers (une moitié à 30) | 3,4 % / 1,1 % | 6,5 % / 2,6 % |

Une vraie image du flux est à 0,05 %. « Équilibrée » ne prolonge le mouvement que d'un quart d'image, « Qualité » jamais (sauf pour combler un retard). Ce qui reste, et qui se voit encore dans un virage rapide à 30 images par seconde : un poteau fin devant un fond chargé peut être en partie rongé, ce qui entre ou sort par le bord de l'écran est approximatif, l'intérieur d'un panneau translucide du HUD se brouille quand le décor file derrière, et ce qui ne va pas à vitesse constante entre deux images est placé là où une vitesse constante l'aurait mis.

**NVIDIA Video Frame Generation.** Sur une GeForce RTX série 40 ou plus récente, **Moteur de génération > NVIDIA VFG** confie les images entre deux images de la console à un réseau de neurones de NVIDIA (Video Effects SDK) ; Distalink les finit comme les siennes, et calcule toujours celles qui prolongent le mouvement, ce que ce réseau ne fait pas. Il demande nettement plus de travail à la carte graphique ; ce qu'elle n'a pas le temps de faire est laissé de côté, puis réessayé un peu plus tard. Ses fichiers sont à NVIDIA : ils ne sont ni dans ce dépôt ni dans l'installeur. Distalink les télécharge sur le serveur de NVIDIA (188 Mo) quand tu le demandes et que tu as accepté sa licence, vérifie chacun d'eux (SHA-256) à son arrivée et avant de s'en servir, attend la fin d'un flux en cours pour le faire, et les supprime quand tu veux.

**Ce que cela coûte.** En x4 dans une fenêtre de 3132 × 1760 : un peu plus d'un dixième d'un cœur de processeur, et 140 W pour toute la carte graphique (RTX 5080), contre 88 avec la 0.8.3, qui ne finissait pas ses images, et 35 sans génération d'images. Le retard, lui, ne change presque pas (0,3 à 1,5 ms de plus que dans le tableau). Sur un écran fixe (une pause, un menu), presque rien n'est calculé ; un réglage ou une taille de fenêtre qui change s'y voit quand même tout de suite (15 à 18 ms). Si la carte graphique ne suit pas, le champ de mouvement est d'abord calculé deux fois moins fin, puis une nouvelle image est montrée tous les deux rafraîchissements, tous les trois, et l'application le dit ; un autre choix (niveau, moteur, agrandissement) est jugé à neuf. Le réglage avancé « S'adapter à la carte graphique » permet de l'en empêcher.

**Quand le jeu tourne moins vite que le flux.** Une console envoie 60 images par seconde quel que soit le jeu : un jeu à 30 images par seconde arrive donc en double. Entre une image et sa copie il n'y a rien à calculer, et tout le mouvement se retrouverait entre la copie et l'image suivante. **Suivre la cadence du jeu** (activé) reconnaît les copies et calcule le mouvement d'une vraie image du jeu à la suivante.

- Pour chaque image du flux, la carte graphique mesure de combien elle diffère de la précédente (sur la luminance moyennée par blocs de 8 × 8 pixels). Il n'y a pas de seuil fixe, mais deux familles d'images qui diffèrent de quantités très éloignées.
- Une cadence régulière (une image neuve sur deux, sur trois ou sur quatre) est reconnue en 0,6 seconde et gardée quand le jeu a un écart de rythme. Un jeu irrégulier, entre 30 et 60 images par seconde, est suivi image par image, sans cadence à trouver.
- Sur une vraie PS5, les copies d'un jeu à 30 images par seconde sont strictement identiques à leur original (différence mesurée 0,0000 contre 2,7 pour une image neuve).

Le prix est d'attendre une image du flux de plus (17 ms), seulement tant que le jeu tourne ainsi. Le HUD détaillé et le menu rapide disent quand la cadence du jeu est suivie (« jeu à 30 i/s »).

Si un défaut se voit dans un jeu, il peut être rejoué à l'identique : lancée avec `--record-stream`, l'application écrit aussi la vidéo de chaque session, telle que la console l'envoie, dans le dossier des captures (`flux-date-heure.h265`, 1 Go au plus par connexion) ; ce fichier se relit avec `--play`, image par image, sans la console.

### La vigie

Une file d'attente, un chargement, un téléchargement, une partie qui se cherche : la **vigie** surveille le flux pendant que tu fais autre chose sur le PC, et te prévient quand il s'y passe quelque chose. Elle s'active depuis le menu rapide du flux (**Vigie**) ou avec son raccourci (Ctrl+Maj+V par défaut), et se règle dans **Réglages > Application > Vigie**.

Trois signaux, au choix :

- **la manette vibre** (activé) : la console demande une vibration, que ta manette la rende ou non. C'est le signal le plus sûr quand le jeu en envoie une au moment où l'attente se termine ;
- **l'écran change** (activé, sensibilité moyenne) : l'application garde une miniature de l'image (64 × 36 points), la compare quatre fois par seconde à une image de référence (celle du moment où la vigie a été activée, reprise toutes les 15 secondes tant que presque rien ne change), et prévient quand 30 % de l'image a changé pour de bon, sur deux mesures de suite (60 % en sensibilité faible, 10 % en forte). Un changement de luminosité de tout l'écran (la console qui assombrit une image fixe) ne compte pas. Les deux premières secondes servent à mesurer ce qui bouge tout seul sur cet écran : s'il bouge déjà trop pour qu'un changement s'en distingue (une vidéo d'attente), ce signal est écarté plutôt que de sonner pour rien, et un message le dit ;
- **le son reprend** (réglage avancé, désactivé) : après au moins trois secondes de silence, du son revient.

L'alerte : un message dans Distalink, un son, le bouton de la barre des tâches qui clignote et une notification Windows (un clic dessus ramène Distalink devant) ; en option, la fenêtre passe devant les autres sans prendre le clavier. La surveillance continue fenêtre réduite. La vigie s'arrête d'elle-même après son alerte, dès que tu reprends la manette ou le clavier du jeu (une manette utilisée pour autre chose pendant que la fenêtre est derrière ne compte pas), et quand tu quittes le flux ; elle prévient aussi si la connexion est perdue ou si la console met fin à la session d'elle-même (extinction, mode repos).

Ce qui a été vérifié : la vibration et le retour du son contre une Xbox simulée (alerte 0,06 s après la vibration, environ 0,2 s après le retour du son, aucune alerte quand le son ne s'arrête jamais), la perte de la console simulée, le changement d'écran sur une séquence de test, fenêtre réduite comprise, et la notification, acceptée par Windows.

### Vibrations à l'écran

Au clavier et à la souris, ou avec une manette sans moteurs, les vibrations du jeu sont perdues, et avec elles ce qu'elles disent : un coup reçu, un moteur qui cale, une touche à presser. **Réglages > Commandes > Vibrations à l'écran** les dessine : un halo sur le bord gauche de l'image pour le moteur gauche (les vibrations graves), sur le bord droit pour le moteur droit (les aiguës), d'autant plus marqué que la vibration est forte.

- **Automatique** (par défaut) : quand tu joues au clavier ou à la souris, ou quand aucune manette branchée ne vibre (manette sans moteurs, vibrations désactivées) ;
- **Toujours** : en plus de la manette ; **Désactivées** : jamais.

**Force du halo**, dans **Manette en détail**, va de 25 à 200 %. Le halo est dessiné par l'interface, au-dessus de l'image du jeu, qu'il ne modifie pas ; les captures d'écran ne le contiennent pas. Vérifié avec une vibration simulée.

### Viser à la souris par le gyroscope

Expérimental. Avec **Réglages > Commandes > Rôle de la souris > Gyroscope (visée directe)**, la souris n'imite plus le stick droit : elle est envoyée à la console comme le mouvement de la manette. Dans un jeu PlayStation qui propose la visée au gyroscope (à activer dans les options du jeu), la visée suit alors la main, sans la zone morte ni l'accélération qu'un jeu applique à un stick. Clic gauche : R2 ; clic droit : L2 ; clic du milieu : R3. Une Xbox ne reçoit pas le mouvement de la manette : ce rôle n'y fait rien.

Ce que l'application garantit, et qu'un programme de contrôle vérifie (`psr_input_check`) : l'angle que le jeu reconstitue en lisant la manette une fois par image est celui que la main a fait, à 4 % près pour un mouvement continu, quel que soit l'instant où le jeu lit la manette (0,022° par point de souris à 100 % de sensibilité). Pour cela, chaque mouvement est réparti sur la durée d'une image du jeu (réglage avancé **Visée au gyroscope : cadence du jeu**, 120, 60 ou 30 images par seconde), et un geste plus rapide que ce que la manette sait annoncer (28 radians par seconde) est rattrapé aussitôt après au lieu d'être perdu. La manette paraît posée à plat : seule sa rotation change.

La sensibilité finale dépend aussi de celle que le jeu applique lui-même au gyroscope.

### L'interface

Trois endroits : **Jouer**, **Réglages**, **Captures**. L'accueil montre une console à la fois, sur la dernière image de son jeu : Distalink en garde une à la fin de chaque partie, sur ton PC et nulle part ailleurs (**Réglages > Apparence** permet de ne pas le faire, ou d'y mettre une autre image). Un bouton suffit pour y retourner ; les autres consoles sont en bas.

À côté des consoles, tes derniers jeux joués, avec leur image officielle, d'après l'historique de ton compte PlayStation ou Xbox. Pour PlayStation, relie la liste une fois depuis l'accueil : l'accord se donne sur la page de Sony. Celle de l'Xbox vient avec ton compte Microsoft. La liste est demandée au démarrage de Distalink, après une partie et quand tu reviens à sa fenêtre, jamais pendant un flux ; elle est gardée sur ton PC avec les images, et le mode diffusion la cache. Aucun des deux services ne laisse un autre programme lancer un jeu : en choisir un t'emmène sur la console. **Réglages > Apparence** permet de tout couper, ce qui efface ce qui était gardé.

À la manette, les flèches ou le stick gauche déplacent, le bouton du bas valide, celui de droite revient en arrière, L1 et R1 passent d'un endroit à l'autre, le stick droit fait défiler. Celui de gauche ouvre les options de la console. Pendant le jeu, L1 + R1 + L3 + R3 (ou Ctrl+Maj+M) ouvre le menu : cinq choses à régler en bas de l'image, quelques lignes pour chacune, et le jeu reste visible. Un bouton pressé pour l'interface n'est jamais envoyé au jeu.

**Réglages** a neuf rubriques : Image, Fluidité, Son, Commandes, Connexion, Consoles et profils, Raccourcis, Apparence, Application. L'essentiel de chacune se voit d'un coup d'œil, les réglages plus fins sont une page plus loin, et la recherche (Ctrl+K) les trouve tous. Chaque réglage n'a qu'une place ; ceux des captures sont avec les captures. **Image** fait passer la dernière image de ton jeu par tout ce que traverse un flux, agrandissement compris : reçue à gauche d'une ligne, affichée à droite. Le temps indiqué est celui que ta carte graphique vient de prendre.

L'image derrière l'interface n'est pas celle de la page : c'est le moteur vidéo qui la dessine, sous une page transparente. Il ne l'assombrit que là où il y a des mots, davantage quand elle est claire, et ne dessine rien tant que rien ne change. C'est de là que vient l'essentiel de ce qui suit, mesuré face à la 0.8.4 sur le même PC (Ryzen 9 9950X, RTX 5080, fenêtre de 2883 × 1620 ; programme et page ensemble) :

| | 0.8.4 | 1.0 |
| --- | --- | --- |
| Mémoire réservée, à l'accueil | 434 Mo | 343 Mo |
| Mémoire vidéo, à l'accueil | 272 Mo | 201 Mo |
| Mémoire occupée, de retour à l'accueil après un tour de toutes les pages | 303 Mo | 220 Mo |
| Mémoire occupée par la page, en jeu | 90 Mo | 64 Mo |
| Travail pour un changement de page (réglages, accueil, commandes) | 32, 19, 26 ms | 10, 6, 5 ms |
| Première image de l'interface après le lancement | 0,32 s | 0,30 s |

- **Les réglages de l'image** font exception : ce qu'ils montrent est vraiment calculé par la carte graphique, RTX VSR en 4K compris. Le programme réserve donc plus de mémoire tant que cette page est ouverte (environ 1330 Mo, contre 890), comme pendant une partie, et la rend quatre secondes après qu'on l'a quittée.
- **Après une partie**, les bibliothèques de NVIDIA sont rendues au bout de trois secondes : le programme passe d'environ 970 Mo réservés à 410. Leurs réseaux restent chargés, à dessein : les décharger laissait derrière eux une centaine de mégaoctets à chaque partie.
- **Pendant le jeu**, quand l'interface n'a rien à montrer (HUD masqué, pointeur immobile), sa page est retirée : plus d'image à garder pour elle, plus rien à calculer. Elle est de retour 4 ms après avoir été appelée.
- **Les captures** sont montrées en petit : Distalink en fait une version réduite une seule fois, au lieu de faire relire à la page des fichiers de plusieurs mégaoctets.
- **Au défilement**, à 240 Hz, aucune image n'est en retard (vérifié sur les pages les plus longues).

### Flux, codecs et débit

Tout ce que la console envoie se règle dans **Réglages > Consoles et profils** : résolution demandée, 30 ou 60 images par seconde, codec (H.264, HEVC, HEVC HDR 10 bits), débit vidéo, robustesse face aux pertes. Ces valeurs vivent dans des **profils** ; le décodeur, lui, est dans **Réglages > Image > HDR, 10 bits, décodage**.

- Le **profil par défaut** sert à toutes les consoles qui n'ont pas le leur ; la page dit lesquelles en ont un. Une console peut garder un profil à elle (sur sa page, dans la même rubrique), et un autre profil peut servir hors de chez toi (**Connexion > Hors de chez toi**).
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

Avec la synchronisation verticale, chaque image est donc remise pour un rafraîchissement choisi, d'après le rythme du flux et non d'après la chance de l'image :

- la carte graphique dit elle-même quand elle a fini une image ; l'application n'a pas à l'estimer ni à la surveiller ;
- le rythme du flux est la droite qui passe au mieux par les instants où les dernières images étaient prêtes. La marge qu'on lui ajoute est celle qu'il faut à dix-neuf images sur vingt (à presque toutes sur un écran à 60 Hz, où une image en retard n'a pas d'autre rafraîchissement), et elle est presque nulle quand le flux est régulier. **Régularité du mouvement** la règle : neuf sur dix et au plus 2 ms avec Latence minimale, presque toutes avec Fluidité maximale. Ce que l'application retarde elle-même (une image gardée pour son rafraîchissement fait attendre la suivante) n'est pas compté comme un retard du flux. Sur un lien irrégulier (sans fil), les images en retard font partie du rythme ; seule une image loin de ce que cette irrégularité explique (un à-coup du réseau, une image perdue avant elle) est laissée hors de la droite ;
- l'image va au premier rafraîchissement que cette droite atteint à temps, et elle est remise à Windows dès que le rafraîchissement précédent est passé : elle ne peut alors faire partie que du sien, et Windows a le plus de temps possible pour composer l'écran ;
- quand la droite passe d'un rafraîchissement au suivant, elle le fait une seule fois. Pour une console sur un écran 240 Hz, cela arrive toutes les quatre secondes : une image sur 250 doit rester cinq rafraîchissements au lieu de quatre, et celle-là est dans la nature des choses ;
- l'heure des rafraîchissements vient de Windows, et elle n'est pas toujours juste : quand le bureau est chargé, une heure sur vingt est en retard de 0,3 à 1,3 ms, et le compteur de rafraîchissements en saute (un sur quatre par moments). Distalink ne se fie donc qu'aux instants, et à beaucoup d'entre eux : la grille des rafraîchissements est là où se trouvent la plupart, et sa période est mesurée (Windows appelle « 59 Hz » un écran à 59,94) ;
- après coup, les statistiques d'affichage de Windows disent à quel rafraîchissement chaque image a réellement été montrée. Windows montre les images d'une fenêtre de deux façons, et passe de l'une à l'autre de lui-même quand le bureau est chargé : directement à l'écran, ou composées avec le bureau, un rafraîchissement plus tard et arrêtées jusqu'à une milliseconde et demie plus tôt. Chaque façon a donc sa limite, qui suit ce qui est constaté (deux images montrées trop tard, pas une seule) et revient d'elle-même quand le bureau se calme. Un changement de façon décale tout d'un rafraîchissement : une image inégale, que rien n'évite ;
- si même les images remises au tout début de leur temps arrivent tantôt à un rafraîchissement, tantôt à un autre (un écran à fréquence variable, ou un bureau trop chargé pour tenir son propre rythme), le procédé est mis de côté, les images repartent dès qu'elles sont prêtes, et il est réessayé quelques minutes plus tard ;
- sur un écran à peine aussi rapide que le flux (60 Hz), les images qui arrivent d'un coup après une coupure du réseau font la queue devant l'écran, et toutes les suivantes derrière elles : ce retard-là ne se rattrape pas tout seul. Quand six images de suite trouvent la précédente encore en attente, une est abandonnée, et les suivantes passent un rafraîchissement plus tôt ;
- quand l'écran est plus lent que le flux (50 ou 30 Hz), ou que la carte graphique n'a pas le temps de faire toutes les images, c'est la plus récente qui est prise à chaque fois : les autres auraient attendu pour rien.

La génération d'images n'a pas besoin de ce choix : chaque rafraîchissement y a son image (voir plus haut).

Mesuré avec la 0.8 en demandant à Windows l'instant où chaque image arrive réellement à l'écran (RTX 5080, écran 240 Hz, fenêtre de 3132 × 1760, flux d'essai 1080p à 59,94 images par seconde) : le délai entre l'arrivée d'une image et son affichage, pour un flux régulier (chaque image arrive avec jusqu'à 0,5 ms d'irrégularité) et pour un flux irrégulier (jusqu'à 6 ms). Dans tous ces cas, au moins 98 % des images restent à l'écran le même nombre de rafraîchissements ; avec la 0.7.4 et ses réglages par défaut, 83 % sur le flux irrégulier (DLSS 4.5 seul).

| Agrandissement | Flux régulier | Flux irrégulier |
| --- | --- | --- |
| Lanczos | 4,2 ms | 6,9 ms |
| RTX Video Super Resolution | 7,7 ms | 10,5 ms |
| DLSS 4.5 seul | 7,6 ms | 10,1 ms |
| RTX VSR puis DLSS 4.5 | 11,4 ms | 13,2 à 14,0 ms |
| RTX VSR puis FSR 3.1.6 | | 12,1 ms |
| RTX VSR puis XeSS 2.0.2 | | 12,5 ms |

Les deux derniers points de la liste se mesurent sur ce même écran en jouant le flux d'essai plus vite. À la cadence même de l'écran, avec une coupure de 20 ms toutes les deux secondes et demie : une image est affichée 3 à 6 ms après son arrivée, au lieu de 10 à 15 avec la 0.7.4. Un quart plus vite que l'écran : 6 ms au lieu de 14. À 60 Hz, où un rafraîchissement dure quatre fois plus longtemps, l'écart l'est d'autant.

**Affichage direct en fenêtre** (réglage avancé, activé) donne des coins droits à la fenêtre pendant le flux : Windows 11 envoie alors l'image directement à l'écran au lieu de la recomposer avec le bureau, ce qui gagne un rafraîchissement (7,4 ms au lieu de 11,1 à 240 Hz).

Les essais simulés livrés avec les sources (`tests/logic_check.cpp`) couvrent ce qui ne se mesure pas sur cette machine : un écran 144 Hz, où 60 images par seconde font 2,4 rafraîchissements par image (deux et trois en alternance, jamais deux longues de suite), des écrans 165, 120, 75, 60, 59,94, 50, 30 et 24 Hz, un flux plus rapide que l'écran, un lien sans fil dont les images arrivent avec jusqu'à 6 ms d'irrégularité (46 % d'images inégales sans le procédé, 14 % avec « Latence minimale », 1,6 % quand la marge qu'il faut lui est laissée), des images perdues, des coupures du réseau de 40 à 400 ms (une seconde après, il n'en reste rien), un flux qui commence mal (tel qu'enregistré), des flux aux ennuis tirés au hasard, une carte graphique occupée par moments ou qui a beaucoup à faire, un bureau chargé un moment ou pour de bon, les deux façons qu'a Windows de montrer une fenêtre et des heures de rafraîchissement en retard. Chaque règle du procédé a été retirée tour à tour pour vérifier qu'un essai le remarque.

Sans la synchronisation verticale, l'image part à l'écran au milieu d'un rafraîchissement s'il le faut : un peu plus tôt, mais elle peut se déchirer (sauf avec un écran G-Sync ou FreeSync en plein écran). Distalink garde quand même les images à intervalles réguliers, sauf avec Latence minimale. La génération d'images reste toujours synchronisée.

Une fois par minute et à la fin de chaque flux, le journal dit combien de rafraîchissements les images sont restées à l'écran (« Display rhythm ») : c'est la première ligne à regarder si l'image saccade.

### NVIDIA Reflex

Dans un jeu, NVIDIA Reflex fait deux choses. Son mode faible latence retient le jeu pour qu'aucune image n'attende derrière celle que la carte graphique dessine ; son « Boost » garde la carte à sa fréquence maximale. Un flux n'a pas la file d'attente que le premier supprime : les images viennent de la console à leur rythme, et Distalink remet chacune à l'écran quand la carte l'a finie. Le second, lui, sert. La carte n'a que quelques millisecondes de travail toutes les 16,7 ms : son pilote la croit au repos et la ralentit (avec le filtre Lanczos, une RTX 5080 tourne autour de 350 à 600 MHz, contre 2 200 à 2 700 avec Reflex), et chaque image attend qu'elle reparte.

Le réglage **Réglages > Fluidité > NVIDIA Reflex** (désactivé par défaut, cartes NVIDIA seulement) demande les deux au pilote tant que le flux est affiché. Mesuré avec la 0.7.3 (même écran, même fenêtre de 3132 × 1760, même flux d'essai régulier), sans et avec Reflex en alternance, 3 100 images du flux par case avec la synchronisation verticale et 2 300 sans ; la puissance est celle de toute la carte graphique, relevée à part :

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
- **Démarrage.** Le pilote graphique et le navigateur de l'interface (WebView2) sont ce qui prend le plus de temps : ils démarrent tous les deux dès le premier instant, chacun de son côté, et tout le reste se met en place pendant ce temps. La fenêtre n'attend ni l'un ni l'autre : elle s'ouvre 0,06 s après le lancement, au lieu de 0,19 avec la 0.7.4, dans la couleur du fond de l'interface, qui s'y dessine 0,30 s après le lancement. Les manettes et le son (SDL) s'initialisent sur leur propre fil.
- **En arrière-plan.** Le clavier et la souris bruts ne sont demandés à Windows que pendant que la fenêtre est active : avant, chaque mouvement de souris réveillait l'application tant qu'elle était ouverte, même réduite. Fenêtre réduite, les images du flux ne sont plus ni agrandies ni dessinées (depuis la 0.7.3 ; Windows ne signalait pas toujours que la fenêtre n'était plus visible) : avec DLSS, la carte graphique redescend de 86 à 28 W. La vigie reçoit toujours les siennes. Pendant un flux, le journal n'est plus envoyé ligne par ligne à la page, qui ne l'affiche pas à ce moment-là (elle demande les dernières lignes quand on ouvre le journal).
- **Coût pendant un flux.** Lecture d'un flux de test 1080p60 HEVC à 100 Mb/s agrandi par DLSS (modèle L) dans une fenêtre de 3154 × 1772, HUD masqué : 4,6 % d'un cœur pour l'application, 0,3 % pour l'interface, 60 images par seconde sans image perdue. Au repos sur l'accueil : 0,3 % d'un cœur (la mémoire est dans [L'interface](#linterface)).

Le temps entre la présentation d'une image et son affichage réel par Windows (composition du bureau) n'est pas compris dans ces chiffres ; il est mesuré à part, voir [Un rythme régulier à l'écran](#un-rythme-régulier-à-lécran).

### La fenêtre pendant le flux

Pendant le flux, l'image occupe toute la fenêtre. En approchant le pointeur du haut de l'image, on retrouve les trois boutons de la fenêtre principale, en haut à droite : réduire, agrandir (ou quitter le plein écran) et la croix, qui quitte le flux et ramène à la fenêtre principale. Hors plein écran, la bande du haut sert à déplacer la fenêtre. **Réglages > Image > Fenêtre et cadrage > Boutons de fenêtre pendant le flux** peut laisser les boutons visibles en permanence. Ils disparaissent tant que la souris est donnée au jeu.

### Le HUD

Le HUD affiche par-dessus l'image les images par seconde, la latence, le débit reçu et les pertes ; détaillé, il ajoute le temps mesuré entre l'arrivée d'une image et son affichage, la régularité du mouvement et ce que fait la génération d'images. Il se règle dans **Réglages > Apparence > HUD**, avec son habillage (forme, opacité, taille) : masqué, compact, détaillé ou avec graphique, position, affichage seulement en cas de problème réseau. Pendant le flux, le raccourci « Afficher ou masquer le HUD » (Ctrl+Maj+S par défaut) le fait apparaître et disparaître, et le menu rapide en change le niveau.

### Les options de chiaki

Les réglages que propose chiaki-ng et qui ont un sens sous Windows existent dans l'interface de Distalink (l'interface de chiaki n'est ni compilée ni livrée) : touches du clavier et boutons de la manette réaffectables, combinaison de boutons pour le menu rapide, glissements tactiles avec les flèches, action quand le PC se met en veille, flux sans image ou sans son, zoom, plein écran par double-clic, seuil d'alerte de pertes réseau, mode diffusion (adresses masquées), profil à part hors domicile, consoles masquées, aide pour les réseaux mobiles, teinte, température de couleur et lissage des dégradés, journal nettoyé de ses informations sensibles. Les réglages propres au moteur d'affichage de chiaki (libplacebo, Vulkan) et ceux du Steam Deck n'ont pas d'équivalent ici.

### 10 bits et HDR

Une PS5 n'envoie du 10 bits que dans son image HDR10. Mesuré sur une PS5 en lui demandant chaque combinaison : demandée en SDR, elle envoie du HEVC 8 bits (BT.709), quel que soit le type de flux annoncé ; demandée en HDR, du HEVC Main 10 (PQ, BT.2020). Trois réglages, dans **Réglages > Image > HDR, 10 bits, décodage**, disent ce que Distalink en fait :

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
| `tools\mock_games.py` | faux services de Sony et de Microsoft pour la liste des derniers jeux (option `--dev-games`) |
| `tools\make_icon.py` | dessine l'icône de l'application (`app\res\Distalink.ico`) |

`Distalink.exe` accepte des options de test, décrites en tête de `app\src\main.cpp` : lecture d'un flux H.264 / HEVC à la place d'une console (`--play`), capture de l'image rendue (`--shot`, `--shot-window` pour la fenêtre entière telle qu'elle est présentée, un fichier `.raw` pour les valeurs exactes envoyées à l'écran), sortie HDR forcée sur un écran qui ne l'est pas (`--force-hdr`), capture d'une image générée précise et fréquence d'écran simulée pour la génération d'images (`--shot-phase`, `--display-hz`, `--play-fps`, et `--shot-series` pour enregistrer toutes les images affichées d'une suite d'images du flux), images en retard ou perdues (`--play-late`, `--play-lost`), enregistrement du flux reçu d'une console pour le rejouer (`--record-stream`), console simulée (`--dev-console`), autotest de toutes les commandes de l'interface (`--bridge-test`), vigie et vibration simulée (`--dev-watch`, `--dev-rumble`), etc. Des programmes de contrôle se compilent à la demande (`cmake --build <dossier> --target <nom>`) : `psr_input_check` (manettes, clavier et souris, avec une manette virtuelle), `psr_logic_check` (rythme à l'écran, génération d'images, cadence du jeu, tables de couleurs, vigie et formats des cartes de capture, sur des chiffres construits ou enregistrés), `psr_capture_check` (cartes de capture, avec une fausse carte et une fausse source ; `--register` la laisse dans la liste de Windows pour un essai du programme, `--unregister` l'en retire), `psr_games_check` (derniers jeux joués), `psr_package_check` (téléchargement d'un seul fichier d'un paquet publié : coupures, reprise, mauvais octets) et `xbox_fake_console` (une Xbox simulée).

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
- `ui\js\contract.d.ts` décrit tous les échanges entre l'interface et le programme, et `ui\data\settings.schema.json` est la liste unique des réglages, lue par les deux côtés. `ui\js\lib\settings-map.js` dit où chacun se trouve, et `tools\check_ui.py` vérifie que rien ne manque ni ne traîne (réglages, textes des deux langues, modules).
- Réglages : `%APPDATA%\Distalink`. Journaux : `%LOCALAPPDATA%\Distalink\logs`. Un fichier `portable.txt` à côté de l'exécutable place tout dans un dossier `data` voisin.

## Contribuer

Les rapports de bugs et les idées sont les bienvenus dans les [issues](https://github.com/DJJunova/Distalink/issues), les questions dans les [discussions](https://github.com/DJJunova/Distalink/discussions), les corrections dans des pull requests : voir [CONTRIBUTING.md](CONTRIBUTING.md). Une faille de sécurité se signale en privé, comme l'explique [SECURITY.md](SECURITY.md). Si Distalink te sert, une ⭐ sur GitHub aide d'autres joueurs à le trouver.

- Pour un problème pendant un flux, joins le journal `%LOCALAPPDATA%\Distalink\logs\distalink.log`. Le réglage « Retirer les informations sensibles du journal », actif par défaut, y remplace les adresses IP, les identifiants des consoles et du compte PSN, et le nom de ton compte Windows. Ne publie jamais les fichiers de `%APPDATA%\Distalink` (`consoles.json`, `psn.json`, `xbox.json`) : ils contiennent les clés d'appairage de tes consoles, ta connexion PlayStation Network et celle de ton compte Microsoft.
- Les scripts `.ps1` et `.bat` restent en ASCII : Windows PowerShell 5.1 lit un fichier sans BOM comme de l'ANSI. Les `.bat` sont en CRLF, ce que `.gitattributes` garantit.
- Une modification de chiaki-ng prend la forme d'un correctif dans `patches\chiaki-ng`, appliqué par `scripts\fetch-deps.ps1` ; le dossier `third_party` n'est jamais versionné.
- Un nouveau réglage s'ajoute dans `ui\data\settings.schema.json`, sa place dans `ui\js\lib\settings-map.js`, et un nouvel échange entre l'interface et le programme dans `ui\js\contract.d.ts`.

## Licence et remerciements

Distalink est distribué sous licence GNU Affero General Public License version 3 (voir `LICENSE`), comme chiaki-ng dont il utilise la bibliothèque de protocole. Merci à Florian Märkl (Chiaki) et à l'équipe de chiaki-ng. La lecture à distance Xbox suit ce qu'en ont décrit les projets publics Greenlight, xbox-xcloud-player et xal-node (UnknownSKL), XStreaming (Geocld) et Better xCloud (redphx).

Bibliothèques : FFmpeg, SDL 3, OpenSSL, libcurl, Opus, zlib, libdatachannel et libjuice (MPL 2.0), nlohmann/json, WIL, Microsoft Edge WebView2, Preact et htm (voir `ui\vendor\NOTICE.txt`). Police : [Mona Sans](https://github.com/github/mona-sans) (SIL Open Font License).

Distalink ne contient aucun code de NVIDIA, d'AMD ou d'Intel. Leurs technologies sont dans des modules à part (dossiers `nvidia` et `upscalers`), dont le code propre à Distalink est sous licence MIT (`nvidia\LICENSE.txt`, `upscalers\LICENSE.txt`). Une fois compilés, ces modules contiennent ou accompagnent des bibliothèques de leurs éditeurs (NGX et `nvngx_*.dll` sous la licence NVIDIA RTX SDKs, `amd_fidelityfx_*.dll` sous la licence d'AMD, `libxess.dll` sous l'Intel Simplified Software License), qui ne sont pas des licences libres : ce sont des composants distincts de Distalink, jamais dans ce dépôt, que l'installeur publié réunit avec lui. NVIDIA, RTX, DLSS et Reflex sont des marques de NVIDIA Corporation ; AMD, Radeon et FidelityFX, d'Advanced Micro Devices, Inc. ; Intel, Arc et XeSS, d'Intel Corporation. Distalink n'est ni soutenu ni approuvé par NVIDIA, AMD ou Intel. Les fichiers de NVIDIA Video Frame Generation ne sont livrés nulle part avec Distalink : ton PC les prend chez NVIDIA, sous la licence de NVIDIA, si tu choisis ce moteur.
