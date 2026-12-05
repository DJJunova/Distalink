# Distalink

**[English](README.md)** · **[Télécharger la dernière version](https://github.com/DJJunova/Distalink/releases/latest)**

Application Windows pour jouer à distance sur une PS5, une PS4 ou une Xbox (One, Series X|S), dans l'esprit de chiaki et de PXPlay : découverte et réveil des consoles, flux vidéo et audio, manette DualSense, et mise à l'échelle 4K par RTX Video Super Resolution. Une PlayStation passe par le réseau local avec le protocole de chiaki-ng ; une Xbox, chez toi comme ailleurs, par les serveurs de Microsoft.

![L'accueil de Distalink](docs/images/home.png)

Distalink n'est affilié ni à Sony Interactive Entertainment ni à Microsoft, ni approuvé par eux. « PlayStation », « PS5 », « PS4 » et « DualSense » sont des marques de Sony Interactive Entertainment ; « Xbox » est une marque de Microsoft.

Distalink s’appelait PSRemote jusqu’à la version 0.2. La mise à jour depuis PSRemote garde tes réglages, tes consoles appairées et ta connexion PlayStation Network.

## État du projet

Version 0.6, en cours de développement.

| Fonction | État |
| --- | --- |
| Découverte des consoles sur le réseau local, ajout par adresse | fait, vérifié avec une console simulée et avec une vraie PS5 présente sur le réseau (non appairée) |
| Connexion au compte PlayStation Network (page de Sony), appairage, réveil | fait, utilisé avec une vraie PS5 (réveil depuis le mode repos compris) |
| Session : sonde, réveil, tentatives, reconnexion automatique, chien de garde | Cas d’échec testés. Flux HEVC 1080p reçu et décodé depuis une PS5 appairée sur le réseau local. |
| Réglages du flux dans l'interface : résolution, images par seconde, codec, débit jusqu'à 100 Mb/s, robustesse, décodeur ; profils fournis modifiables | fait ; **le débit que la console envoie vraiment quand on lui en demande autant n'a pas pu être mesuré sans console** |
| Réception renforcée pour les hauts débits (tampon réseau, très grandes images) | fait, vérifié par un programme de contrôle (`scripts\build-core.ps1 -Check`) |
| Décodage H.264 / HEVC / HEVC 10 bits sur la carte graphique, repli processeur | fait, vérifié sur flux de test jusqu'à 110 Mb/s |
| Mise à l'échelle : RTX Video Super Resolution (SDK), super résolution du pilote, Lanczos, bicubique… | fait, vérifié (1080p → 4K à 60 i/s) |
| Module NVIDIA séparé (DLSS, RTX VSR piloté par l'application, RTX Video HDR), chargé par Distalink quand il est installé | fait, vérifié : les trois fonctions passent par le module, et sans lui l'application le signale dans « Image et 4K » |
| Mode DLSS expérimental (DLSS 4.5, modèles L et M ; DLSS 4, modèle K), avec le mouvement estimé par l'application | fait, mesuré sur des séquences de test, **jamais vu sur un vrai flux de console** |
| Génération d'images x2 à x6 : images intermédiaires calculées par l'application à partir du mouvement, cadencées à la fréquence de l'écran | fait, mesuré sur des séquences de test à mouvement connu (voir « Génération d'images ») ; **jamais vu sur un vrai flux de PS5** |
| Génération d'images calée sur le jeu : un jeu à 30 (ou 20) images par seconde dans un flux à 60 est reconnu, et les images calculées sont réparties entre deux vraies images du jeu | fait, mesuré sur des séquences de test encodées comme un flux (voir « Génération d'images ») ; **jamais vu sur un vrai flux de console** |
| Vigie : pendant que tu fais autre chose, une alerte Windows quand la manette vibre, quand l'écran change ou quand le son reprend | fait ; vibration et son vérifiés contre une Xbox simulée, écran sur une séquence de test (fenêtre réduite comprise) ; **jamais essayée sur une vraie console** |
| Vibrations à l'écran : la vibration demandée par le jeu dessinée en halo sur les bords de l'image, pour jouer au clavier ou avec une manette sans moteurs | fait, vérifié avec une vibration simulée ; **jamais vu en jeu** |
| Visée à la souris par le gyroscope (expérimental) : la souris envoyée comme le mouvement de la manette | fait, l'angle transmis est vérifié par un programme de contrôle ; **jamais essayée dans un jeu** |
| Réglages en deux niveaux : 32 réglages essentiels en clair, les 86 autres derrière « Réglages avancés » | fait |
| Réglages d'image : netteté, zoom, luminosité, contraste, saturation, gamma, teinte, température de couleur, lissage des dégradés | fait, vérifié sur flux de test |
| Image en 10 bits par couleur de la conversion à l'écran (au choix), sortie HDR10 pour un flux HDR, RTX Video HDR pour un flux SDR | fait ; les valeurs envoyées à l'écran sont vérifiées sur une mire, **l'affichage lui-même n'a pas encore été vu sur un écran en mode HDR** |
| Manettes (DualSense : gâchettes adaptatives, pavé tactile, gyroscope, vibration), clavier, souris | Appuis brefs, relâchements et rebranchement vérifiés avec une manette virtuelle. Navigation à la croix directionnelle vérifiée sur l’accueil d’une PS5 en streaming. Les effets DualSense en jeu restent à vérifier. |
| Touches du clavier et boutons de la manette réaffectables, raccourcis à la manette, glissements tactiles avec les flèches | fait, la logique n'a pas encore été essayée en jeu |
| Captures d'écran, profils, raccourcis | fait |
| Xbox (One, Series X et S) : connexion au compte Microsoft avec un code (microsoft.com/link), liste et réveil des consoles par Xbox Live, lecture à distance en WebRTC (H.264 1080p ou 720p à 60 i/s, son Opus, manette et vibrations, clavier de la console), image passée par la même chaîne que la PS5 (RTX VSR, DLSS, génération d'images, HUD, captures) | fait, vérifié de bout en bout contre une Xbox simulée (`tests/xbox_fake_console.cpp` : session, connexion chiffrée, 60 i/s affichées en 4K, paquets perdus redemandés et récupérés, bouton et vibration) ; **jamais essayé sur une vraie Xbox ni avec un vrai compte Microsoft** |
| Mises à jour automatiques depuis les versions publiées sur GitHub, bouton « Rechercher les mises à jour », module NVIDIA mis à jour avec le programme | fait ; recherche, téléchargement et vérification SHA-256 essayés contre la version 0.3.0 publiée, **l'installation silencieuse elle-même sera vue à la première mise à jour réelle** |
| Diagnostic réseau (latence, gigue et pertes par ping, vérification que la Lecture à distance répond) | fait, vérifié face à une vraie PS5 : 2,8 ms mesurés en Ethernet |
| Flux sans image ou sans son, action à la mise en veille du PC, consoles masquées, mode diffusion, journal nettoyé | fait |
| Jeu hors domicile par PSN (profil à part, aide pour les réseaux mobiles) | écrit ; essayé sur une vraie PS5 : PlayStation Network refuse pour l’instant la session (erreur HTTP 403 de sa connexion de notifications), cause pas encore trouvée. Depuis la 0.6.1, l’application dit quelle étape a échoué au lieu d’« erreur réseau » |
| Enregistrement vidéo, rediffusion, micro, haptique DualSense natif, réduction dans la zone de notification | à venir : rien dans l'interface ne les propose tant qu'ils n'existent pas |

## Utilisation

1. Télécharge l'installeur de la dernière version (`Distalink-…-Setup.exe`) dans les [Releases](https://github.com/DJJunova/Distalink/releases) et lance-le. Il n'est pas signé : si Windows affiche « Windows a protégé votre ordinateur », clique sur « Informations complémentaires » puis « Exécuter quand même ». Au premier lancement, Windows peut demander d'autoriser l'application sur le réseau : accepte pour le réseau privé, sinon la recherche des consoles ne voit rien.
2. Pour une PlayStation, sur la PS5 : **Paramètres > Système > Lecture à distance > Activer la Lecture à distance**. Pour pouvoir la réveiller depuis le PC, coche aussi, dans **Paramètres > Système > Gestion de l'alimentation > Fonctionnalités disponibles en mode repos**, « Rester connecté à Internet » et « Activer la mise en marche de la PS5 depuis le réseau ».
3. Dans Distalink, connecte-toi à ton compte PlayStation Network. La fenêtre qui s'ouvre affiche la page de Sony ; Distalink ne voit jamais ton mot de passe, il ne garde que l'identifiant du compte et les jetons de session, chiffrés pour ton compte Windows.
4. Appaire la console : sur la PS5, **Paramètres > Système > Lecture à distance > Associer un appareil** affiche un code à 8 chiffres, à saisir dans Distalink.
5. Clique sur **Se connecter**.

Une Xbox ne s'appaire pas : connecte ton compte Microsoft, ses consoles arrivent dans la liste (voir [Xbox](#xbox) plus bas).

Avec une carte NVIDIA RTX, installe aussi le **module NVIDIA** (`Distalink-NVIDIA-…-Setup.exe`, publié à côté de chaque version) : il apporte DLSS, RTX Video Super Resolution piloté par l'application et RTX Video HDR. Sans lui, RTX Video Super Resolution passe par le pilote, à activer dans l'application NVIDIA (**Système > Vidéo > Super résolution RTX Video**).

### Le module NVIDIA

Distalink ne contient aucun code NVIDIA. Tout ce qu'il fait avec les SDK de NVIDIA (DLSS, RTX Video Super Resolution piloté directement, RTX Video HDR) se trouve dans un module à part, `distalink_nvidia.dll`, que Distalink charge au lancement s'il le trouve dans son dossier `nvidia`. Il y a une raison à ce découpage : la licence de NVIDIA interdit de soumettre ses SDK à une licence libre, et celle de chiaki-ng (l'AGPL) exige les sources de tout ce qui est livré avec son code dans un même programme.

- **Distalink**, sous licence GNU AGPL, s'installe avec `Distalink-…-Setup.exe`.
- **Le module NVIDIA** s'installe à part avec `Distalink-NVIDIA-…-Setup.exe`, dans le dossier de Distalink déjà installé. Ce n'est pas un logiciel libre : son propre code est sous licence MIT (`nvidia\LICENSE.txt`), mais il contient la bibliothèque NGX et les fichiers `nvngx_*.dll` de NVIDIA, distribués selon la licence de NVIDIA. Installe toujours le module de la même version que Distalink : sinon, « Image et 4K » demande de le mettre à jour.

### Xbox

Distalink joue aussi sur une Xbox One ou Series X|S, chez toi comme ailleurs, par les serveurs de Microsoft (la même lecture à distance que l'application Xbox).

1. Sur la console : **Paramètres > Appareils et connexions > Fonctionnalités à distance**, coche « Activer les fonctionnalités à distance ». Pour pouvoir l'allumer depuis le PC, choisis le mode d'alimentation « Veille » (mise en route instantanée).
2. Dans Distalink, **Se connecter avec Microsoft (Xbox)** (sur la page Consoles ou par le bouton « Xbox » en haut) affiche un code : ouvre microsoft.com/link, entre le code et connecte-toi avec le compte de ta Xbox. Distalink ne voit jamais ton mot de passe ; il garde, chiffré pour ton compte Windows, le jeton qui renouvelle la connexion.
3. Tes Xbox apparaissent dans la liste des consoles, avec leur état (allumée, en veille, éteinte). **Se connecter**, ou **Réveiller et jouer** pour une console en veille.

Ce que la console envoie : du H.264 en 1080p ou 720p à 60 images par seconde, selon le profil (Flux) ; le débit du profil est un plafond. L'image passe ensuite par les mêmes réglages que celle d'une PS5 (mise à l'échelle 4K, génération d'images, HUD). La manette est vue comme une manette Xbox : croix A, rond B, carré X, triangle Y, Options Menu, Create (ou le clic du pavé tactile) Affichage, PS le bouton Xbox. Hors de chez toi, si la connexion échoue, ouvre les ports 9002 et 3074 vers la console sur ta box.

Distalink suit ce que les projets publics Greenlight, xbox-xcloud-player et xal-node (UnknownSKL), XStreaming (Geocld) et Better xCloud (redphx) ont décrit de ce protocole ; la connexion WebRTC passe par [libdatachannel](https://github.com/paullouisageneau/libdatachannel) et [libjuice](https://github.com/paullouisageneau/libjuice) (licence MPL 2.0).

### Mises à jour

Distalink demande à GitHub, au démarrage puis toutes les 12 heures, si une nouvelle version est publiée (**À propos > Mises à jour**, où se trouve aussi le bouton **Rechercher les mises à jour**). Il n'envoie rien d'autre que sa propre version.

- **Télécharger et installer** (par défaut) : la nouvelle version est téléchargée en arrière-plan, jamais pendant un flux, et chaque fichier est vérifié contre l'empreinte SHA-256 que GitHub publie ; un fichier qui ne correspond pas est supprimé sans être ouvert. Elle s'installe quand tu fermes Distalink, ou tout de suite avec **Installer maintenant** (Distalink se ferme puis redémarre). Windows demande ton accord, puisque l'installation se fait dans Program Files. Si le module NVIDIA est installé, il est mis à jour en même temps, sans seconde demande.
- **Prévenir seulement** : un message annonce la nouvelle version ; rien n'est téléchargé avant que tu cliques sur « Installer ».
- **Désactivées** : seul le bouton cherche une nouvelle version.

Une installation ne démarre jamais pendant un flux, ni quand Windows s'éteint. Une copie qui ne vient pas de l'installeur (compilée ou portable) ne s'installe pas elle-même : elle propose la page de la nouvelle version.

### À propos de la 4K

Ni une PS5 ni une Xbox n'envoient plus que du 1080p en lecture à distance, quelle que soit l'application. Distalink demande donc du 1080p au débit le plus élevé et l'agrandit sur le PC. Les profils « 1440p (essai) » et « 2160p (essai) » demandent quand même ces résolutions à la console ; si elle refuse, l'application le dit, et dans tous les cas elle affiche la résolution réellement reçue.

La cadence **Latence minimale** est activée par défaut. Distalink choisit la dernière image décodée lorsque l’écran est prêt et, si la mise à l’échelle est sur **Automatique**, utilise le filtre **Lanczos** : une image nette pour un coût presque nul. Avec les cadences **Équilibrée** et **Fluide**, Automatique privilégie **RTX Video Super Resolution** sur les cartes compatibles. Les filtres choisis manuellement s’appliquent dans les trois modes : RTX VSR et DLSS restent disponibles par leur nom avec la cadence Latence minimale.

Ce que chaque méthode coûte à la carte graphique, par image, de 1080p vers la 4K (mesuré sur une RTX 5080) :

| Méthode | Temps de carte graphique |
| --- | --- |
| Léger (bilinéaire) | 0,04 ms |
| Lanczos | 0,11 ms |
| DLSS, modèle L | 2,5 à 3,5 ms |
| RTX Video Super Resolution, qualité 4 | 3,4 ms |

Automatique en Latence minimale utilisait le filtre bilinéaire, visiblement plus flou ; Lanczos donne une image nette pour 0,07 ms de plus.

**DLSS** est proposé en mode expérimental. DLSS a besoin d'informations que seul le moteur du jeu possède (vecteurs de mouvement, profondeur) et qu'un flux vidéo ne contient pas : Distalink estime donc lui-même le mouvement entre deux images, sur la carte graphique, et le donne à DLSS. Ce que les mesures sur des séquences de test ont montré :

- DLSS ne gagne que là où l'image bouge et où le mouvement estimé est juste. Sur une image fixe (menus, texte, HUD), il est plus doux qu'un filtre Lanczos et loin derrière RTX VSR. Le mode affiche donc DLSS par-dessus RTX VSR (ou Lanczos), zone par zone, selon la confiance accordée au mouvement.
- Les modèles L et M (DLSS 4.5) supportent un mouvement estimé ; le modèle K (DLSS 4) exige un mouvement exact et bave sur de la vidéo. L est le choix par défaut, M est plus léger.
- En fidélité à l'image d'origine, ce mode fait au moins aussi bien que RTX VSR sur les séquences essayées et mieux sur les travellings ; RTX VSR reste plus mordant à l'œil. Rien de tout cela n'a encore été vu sur un vrai flux de PS5.
- Sur une scène faite de petit texte et de motifs fins réguliers (lignes d'un pixel, grilles, rayures, anneaux), le classement s'inverse. Mesure du 28/11 : flux 1080p à 15 Mb/s, affiché en 3132 x 1760 (une fenêtre entre deux agrandissements de DLSS), netteté à 20 %, fidélité à la scène d'origine en PSNR :

  | Méthode | Mouvement lent (un quart de pixel par image) | Mouvement rapide (2 pixels par image) |
  | --- | --- | --- |
  | RTX Video Super Resolution | 20,6 dB | 20,7 dB |
  | Lanczos | 19,4 dB | 19,3 dB |
  | DLSS, zones immobiles « Automatique » | 19,2 dB | 18,2 dB |
  | DLSS, zones immobiles en Lanczos | 18,6 dB | 18,2 dB |
  | DLSS partout | 15,5 dB | 18,2 dB |

  « DLSS partout » y dissout le petit texte et efface les motifs réguliers dès que l'image bouge lentement, et c'est le rendu qui change le plus d'une image à la suivante (ce qui se voit comme un scintillement) : ce choix est à garder pour des essais, et le réglage le dit. En mouvement rapide les trois variantes de DLSS donnent la même image (le mouvement est jugé fiable partout) et restent derrière les deux autres méthodes sur ces motifs.
- Là où DLSS garde l'avantage : le grain de la compression. Sur une image naturelle fixe avec du grain, il varie le moins d'une image à la suivante (0,31 niveau en moyenne, contre 0,37 pour Lanczos et 1,0 pour RTX VSR), et de même en travelling. RTX VSR, lui, ajoute un léger grain dans les aplats (0,9 contre 0,33 pour Lanczos).
- La netteté à 20 % ne change rien de mesurable à ces chiffres (0,1 dB). Un filtre fait pour réduire (Lanczos étiré) a été essayé pour ramener l'image DLSS à la taille de la fenêtre à la place du filtre bicubique : aucun gain mesuré, il n'a pas été gardé.

### Génération d'images

**Image et 4K > Fluidité > Génération d'images** (désactivée par défaut ; aussi dans le menu rapide pendant le flux) fait afficher plus d'images que la console n'en envoie : x2 en montre une de plus entre deux images du flux, x6 cinq de plus. Un flux à 60 images par seconde devient 240 images par seconde en x4.

Ce n'est pas la « Frame Generation » de DLSS : celle-ci a besoin de données que seul le moteur du jeu possède (profondeur, vecteurs de mouvement exacts, interface séparée de l'image) et ne s'applique pas à un flux vidéo. Distalink calcule donc lui-même ces images, sur la carte graphique, à partir du mouvement qu'il estime entre deux images du flux (le même estimateur que pour le mode DLSS). Ce qui a été fait pour limiter les artefacts :

- chaque pixel d'une image intermédiaire essaie plusieurs mouvements (le sien, ceux trouvés autour de lui, « rien ne bouge ») et garde celui pour lequel l'image d'avant et l'image d'après montrent la même chose : le bord d'un objet qui bouge reste net ;
- là où une seule des deux images montre ce qu'il faut (le décor qu'un objet découvre ou recouvre, ce qui entre dans le champ), seule celle-là est utilisée, au lieu d'un mélange qui dessinerait un fantôme autour de l'objet ;
- ce qui ne bouge pas est recopié tel quel : un HUD fixe reste aussi net que dans les images du flux ;
- quand rien n'est fiable (fumée, éclairs, mouvement introuvable), l'image est le simple mélange des deux images réelles, qui floute mais n'invente rien ; et entre deux images sans rapport (changement de plan), aucune image mélangée n'est montrée.

Le prix est un retard : il faut avoir reçu l'image suivante pour calculer celles d'avant. Il vaut (facteur − 1) / facteur d'une image du flux, soit à 60 images par seconde 8,3 ms en x2, 12,5 ms en x4 et 13,9 ms en x6, plus le calcul lui-même. Rien d'autre n'est ajouté : la première image intermédiaire part dès que l'image du flux est prête, et si l'image suivante du flux est déjà arrivée, les images intermédiaires restantes sont abandonnées plutôt que de prendre du retard. Le HUD affiche le facteur réellement utilisé, les images affichées par seconde et ce retard.

Le facteur ne dépasse jamais ce que l'écran affiche : sur un écran 240 Hz, un flux à 60 images par seconde va jusqu'à x4 (x6 demande 360 Hz, ou un flux à 30 images par seconde). La page des réglages dit ce qui sera réellement utilisé. Si la carte graphique ne tient pas la cadence, le facteur est réduit pour le flux en cours et l'application le dit.

**Quand le jeu tourne moins vite que le flux.** Une console envoie 60 images par seconde quel que soit le jeu. Un jeu à 30 images par seconde arrive donc en double : chaque image du jeu est envoyée deux fois. Pour une génération d'images qui l'ignore, c'est le pire des cas : entre une image et sa copie il n'y a rien à calculer, et tout le mouvement se retrouve entre la copie et l'image suivante. Le réglage **Suivre la cadence du jeu** (activé dès que la génération d'images l'est) reconnaît ce cas et répartit alors les images calculées entre deux vraies images du jeu.

- Pour chaque image du flux, la carte graphique mesure de combien elle diffère de la précédente (sur la luminance moyennée par blocs de 8 × 8 pixels). Une copie n'est jamais identique à son original, l'encodeur profite du répit pour la retoucher : il n'y a donc pas de seuil fixe, mais deux familles d'images qui diffèrent de quantités très éloignées, selon un motif régulier (une image neuve sur deux, sur trois ou sur quatre).
- La cadence est reconnue en 36 images (0,6 s). Elle est abandonnée à la deuxième image neuve arrivée plus tôt que prévu (le jeu est remonté à 60 images par seconde), ou quand les deux familles ne se distinguent plus. Sur un écran fixe, ou quand le jeu rate une image, l'affichage reprend le rythme du flux en attendant.
- La mesure ne fait jamais attendre l'affichage : la réponse de la carte graphique est lue une ou deux images plus tard, et d'ici là chaque image est prise pour ce que la cadence annonce. Les réponses, même en retard, disent quand elle ne tient plus.

Mesuré sur un panoramique à 30 images par seconde encodé dans un flux à 60 (8 pixels de déplacement par image du jeu), en x2 sur 120 Hz, en comparant les quatre images affichées pour une image du jeu à l'image exacte de chaque position (52,7 dB à chaque fois) :

| | Positions montrées, en pixels | Retard ajouté |
| --- | --- | --- |
| Cadence du jeu suivie | 594, 596, 598, 600 : un pas égal à chaque image affichée | 25,0 ms |
| Rythme du flux (réglage désactivé) | 596, 600, 600, 600 : trois images sur quatre montrent la même chose | 8,3 ms |

Le prix est donc une image du flux de retard en plus (16,7 ms), seulement tant que le jeu tourne ainsi : 25,0 ms en x2 et 29,2 ms en x4 pour un jeu à 30 images par seconde, 41,6 ms en x2 pour un jeu à 20. Le HUD détaillé et le menu rapide disent quand la cadence du jeu est suivie (« jeu à 30 i/s »).

Vérifié dans 18 configurations (avec et sans synchronisation verticale, les trois cadences d'affichage, H.264 et HEVC, image avec grain, RTX VSR et DLSS en 4K, x2 et x4) : cadence trouvée une seule fois par séquence, aucune image jugée à tort une fois la cadence trouvée (une seule au passage de 60 à 30), aucune image en retard. Un jeu à 60 ou à 45 images par seconde et un écran fixe ne sont jamais pris pour une cadence : rien ne change pour eux. Sur ces séquences, encodées par NVENC, une image neuve diffère de la précédente de 0,3 à 7 (dans l'unité de la mesure) et une copie de 0,0001 à 0,03 : soixante fois moins dans le pire des cas, une image avec du grain, quand quatre suffisent.

Ce qui n'a pas pu être vérifié : ce que l'encodeur d'une vraie console fait des images répétées. S'il les retouchait beaucoup plus fort, la cadence ne serait simplement pas reconnue et la génération d'images resterait celle d'avant ; le journal le dit (« Frame generation follows the game », puis un bilan « Game cadence » par minute).

Mesuré sur des séquences de test dont le mouvement est connu, en comparant chaque image générée à l'image exacte de cet instant (flux 720p agrandi en 1440p, x2) :

| Séquence | Image générée | Vraie image du flux | Image réelle répétée |
| --- | --- | --- | --- |
| Panoramique (6 pixels par image) | 42,3 dB | 42,3 dB | 30,8 dB |
| Panoramique rapide (24 pixels par image) | 42,1 dB | 42,3 dB | 28,0 dB |
| Coup de caméra (48 pixels par image) | 41,4 dB | 41,7 dB | 24,9 dB |
| Coup de caméra violent (96 pixels par image) | 35,9 dB | 41,2 dB | 21,3 dB |
| Caméra qui tourne et se déplace | 44,2 dB | 44,0 dB | 34,3 dB |
| Objet rapide devant un décor fixe | 39,3 dB | 39,6 dB | 24,2 dB |
| Panoramique, objet qui croise, incrustation fixe | 23,5 dB | 23,6 dB | 21,3 dB |
| La même à 2,5 Mb/s | 23,5 dB | 23,6 dB | 21,3 dB |
| HUD fixe devant un panoramique | 37,0 dB | 37,0 dB | 30,3 dB |

En x6, les cinq images intermédiaires restent au même niveau (39,3 à 39,4 dB pour l'objet rapide, 23,5 dB pour la scène avec croisement). Coût mesuré sur une RTX 5080, de 1080p vers la 4K : 1,0 ms de carte graphique par image du flux en x2, 2,2 ms en x4, 3,3 ms en x6, RTX VSR ou DLSS actifs ou non.

Ce qui n'a pas pu être vérifié : le résultat sur un vrai jeu (particules, transparences, interfaces animées sont plus difficiles que ces séquences), sur un écran en mode HDR, et l'effet d'un écran à fréquence variable. Avec la synchronisation verticale et sans fréquence variable, la cadence n'est parfaitement régulière que si la fréquence de l'écran est un multiple de celle obtenue (60 × 4 = 240 Hz, par exemple).

### La vigie

Une file d'attente, un chargement, un téléchargement, une partie qui se cherche : la **vigie** surveille le flux pendant que tu fais autre chose sur le PC, et te prévient quand il s'y passe quelque chose. Elle s'active depuis le menu rapide du flux (tuile **Vigie**) ou avec son raccourci (Ctrl+Maj+V par défaut), et se règle dans **Réglages > Application > Vigie**.

Trois signaux, au choix :

- **la manette vibre** (activé) : la console demande une vibration, que ta manette la rende ou non. C'est le signal le plus sûr quand le jeu en envoie une au moment où l'attente se termine ;
- **l'écran change** (activé, sensibilité moyenne) : l'application garde une miniature de l'image (64 × 36 points), la compare quatre fois par seconde à une image de référence (celle du moment où la vigie a été activée, reprise toutes les 15 secondes tant que presque rien ne change), et prévient quand 30 % de l'image a changé pour de bon, sur deux mesures de suite (60 % en sensibilité faible, 10 % en forte). Un changement de luminosité de tout l'écran (la console qui assombrit une image fixe) ne compte pas. Les deux premières secondes servent à mesurer ce qui bouge tout seul sur cet écran : s'il bouge déjà trop pour qu'un changement s'en distingue (une vidéo d'attente), ce signal est écarté plutôt que de sonner pour rien, et un message le dit ;
- **le son reprend** (réglage avancé, désactivé) : après au moins trois secondes de silence, du son revient.

L'alerte : un message dans Distalink, un son, le bouton de la barre des tâches qui clignote et une notification Windows (un clic dessus ramène Distalink devant) ; en option, la fenêtre passe devant les autres sans prendre le clavier. La surveillance continue fenêtre réduite. La vigie s'arrête d'elle-même après son alerte, dès que tu reprends la manette ou le clavier du jeu (une manette utilisée pour autre chose pendant que la fenêtre est derrière ne compte pas), et quand tu quittes le flux ; elle prévient aussi si la connexion est perdue ou si la console met fin à la session d'elle-même (extinction, mode repos).

Ce qui a été vérifié : la vibration et le retour du son contre une Xbox simulée (alerte 0,06 s après la vibration, environ 0,2 s après le retour du son, aucune alerte quand le son ne s'arrête jamais), la perte de la console simulée, le changement d'écran sur une séquence de test, fenêtre réduite comprise, et la notification, acceptée par Windows. **Jamais essayée sur une vraie console** : ce que les jeux font vibrer, et à quel moment, se verra à l'usage.

### Vibrations à l'écran

Au clavier et à la souris, ou avec une manette sans moteurs, les vibrations du jeu sont perdues, et avec elles ce qu'elles disent : un coup reçu, un moteur qui cale, une touche à presser. **Réglages > Commandes > Manette > Vibrations à l'écran** les dessine : un halo sur le bord gauche de l'image pour le moteur gauche (les vibrations graves), sur le bord droit pour le moteur droit (les aiguës), d'autant plus marqué que la vibration est forte.

- **Automatique** (par défaut) : quand tu joues au clavier ou à la souris, ou quand aucune manette branchée ne vibre (manette sans moteurs, vibrations désactivées) ;
- **Toujours** : en plus de la manette ; **Désactivées** : jamais.

Le réglage avancé **Force du halo** va de 25 à 200 %. Le halo est dessiné par l'interface, au-dessus de l'image du jeu, qu'il ne modifie pas ; les captures d'écran ne le contiennent pas. Vérifié avec une vibration simulée ; **jamais vu en jeu**.

### Viser à la souris par le gyroscope

Expérimental. Avec **Réglages > Commandes > Clavier et souris > Rôle de la souris > Gyroscope (visée directe)**, la souris n'imite plus le stick droit : elle est envoyée à la console comme le mouvement de la manette. Dans un jeu PlayStation qui propose la visée au gyroscope (à activer dans les options du jeu), la visée suit alors la main, sans la zone morte ni l'accélération qu'un jeu applique à un stick. Clic gauche : R2 ; clic droit : L2 ; clic du milieu : R3. Une Xbox ne reçoit pas le mouvement de la manette : ce rôle n'y fait rien.

Ce que l'application garantit, et qu'un programme de contrôle vérifie (`psr_input_check`) : l'angle que le jeu reconstitue en lisant la manette une fois par image est celui que la main a fait, à 4 % près pour un mouvement continu, quel que soit l'instant où le jeu lit la manette (0,022° par point de souris à 100 % de sensibilité). Pour cela, chaque mouvement est réparti sur la durée d'une image du jeu (réglage avancé **Visée au gyroscope : cadence du jeu**, 120, 60 ou 30 images par seconde), et un geste plus rapide que ce que la manette sait annoncer (28 radians par seconde) est rattrapé aussitôt après au lieu d'être perdu. La manette paraît posée à plat : seule sa rotation change.

**Jamais essayée dans un jeu** : la sensibilité qu'un jeu applique au gyroscope, et le fait qu'il lise bien la vitesse de rotation, restent à voir.

### Réglages simples et réglages avancés

**Réglages** (la roue dentée en haut à droite) s'ouvre sur l'essentiel : quelques réglages, chacun avec une phrase qui dit ce qu'il change. L'interrupteur **Réglages avancés**, en haut de la page (et de l'éditeur de profil), montre les autres ; chaque page indique combien elle en masque. Les sections : Image et 4K, Son, Commandes (manette, clavier, souris), Connexion (réseau et session), Raccourcis, Application, puis Apparence et À propos.

Chaque réglage n'a qu'une place dans l'interface : ce que la console envoie se règle dans **Flux** (barre du haut), les captures dans **Captures**, le HUD dans **Apparence**, les mises à jour dans **À propos**. La recherche des Réglages les trouve tous et mène à leur place ; un lien vers un réglage avancé l'affiche quel que soit le mode.

### Flux, codecs et débit

Tout ce que la console envoie se règle dans **Flux**, dans la barre du haut : résolution demandée, 30 ou 60 images par seconde, codec (H.264, HEVC, HEVC HDR 10 bits), débit vidéo, robustesse face aux pertes. Ces valeurs vivent dans des **profils** ; le décodeur, lui, est dans **Réglages > Image et 4K**.

- Le **profil par défaut**, choisi en haut de la page Flux, sert à toutes les consoles qui n'ont pas le leur ; la page dit lesquelles en ont un. Une console peut garder un profil à elle (menu « Profil » sur l'accueil et dans Consoles), et un autre profil peut servir hors domicile.
- Les profils fournis (Équilibré, Qualité 4K, Stabilité…) se modifient comme les tiens ; « Valeurs d'origine » les rétablit.
- Le **débit** va de 2 à 100 Mb/s, comme dans chiaki-ng, ou reste sur Automatique (15 Mb/s en 1080p, la valeur de l'application officielle). C'est une demande : la console reste libre d'envoyer moins. Le HUD affiche le débit réellement reçu à côté du débit demandé. Au-delà de 30 Mb/s, relie la console et le PC par câble.

Ce qui a été vérifié sans console, sur des flux de test encodés pour l'occasion :

- décodage par la carte graphique : un flux 1080p60 HEVC de 110 Mb/s (8 ou 10 bits) passe à 60 images par seconde sans une image en retard, agrandi en 4K par RTX VSR ou en mode DLSS ; le décodage lui-même occupe le processeur 0,2 ms par image ;
- décodage par le processeur (réglage « Logiciel », pour dépanner) : 11 ms par image à 55 Mb/s, 22 ms à 110 Mb/s, soit 45 images par seconde seulement. L'application prévient quand ce décodeur est choisi avec un débit supérieur à 50 Mb/s.

Deux limites de la bibliothèque de protocole gênaient les hauts débits ; elles sont levées par `patches\chiaki-ng\0002-receive-path-for-high-bitrates.patch` :

- le tampon de réception du réseau faisait 100 Ko, soit 72 paquets. Comme le fil qui lit le réseau assemble et décode aussi les images, un retard de 20 ms lui faisait perdre 59 % des paquets d'un flux à 100 Mb/s, et un retard de 50 ms 45 % de ceux d'un flux à 30 Mb/s (mesuré sur ce PC). Il fait maintenant 2 Mo : plus aucune perte dans ces cas, jusqu'à 100 ms de retard à 100 Mb/s. Ce gain vaut aussi aux débits ordinaires ;
- une image de plus de 512 paquets (environ 700 Ko) était refusée en bloc, à commencer par l'image clé que l'on redemande justement après un refus. La limite est maintenant celle du protocole lui-même (2048 paquets).

`scripts\build-core.ps1 -Check` rejoue ces vérifications. Ce qui reste à voir sur une vraie PS5 : le débit qu'elle envoie réellement quand on lui en demande 100.

Une troisième correction, `patches\chiaki-ng\0003-read-the-stream-socket-without-an-event-per-packet.patch`, allège la lecture du réseau sous Windows. Pour chaque paquet, la bibliothèque créait un événement, l'attachait à la connexion, attendait, le détruisait, puis lisait le paquet : cinq appels au système, 9000 fois par seconde à 100 Mb/s. Un seul événement sert maintenant toute la durée du flux, et tant que les paquets arrivent plus vite qu'ils ne sont lus (une image arrive en rafale), ils sont lus sans attente intermédiaire.

`scripts\build-core.ps1 -Bench` le mesure : une fausse console, sur ce PC, envoie des images chiffrées et authentifiées au fil de réception de la bibliothèque, avec l'ancienne lecture puis la nouvelle (`tests\receive_bench.c`). Sur un Ryzen 9 9950X, à 100 Mb/s :

| | Ancienne lecture | Nouvelle lecture |
| --- | --- | --- |
| Processeur du fil de réception, par paquet | 7,0 µs | 3,9 µs |
| Image assemblée quand le fil avait 2 ms de retard à son début | 2,6 ms après son premier paquet | 2,2 ms |
| Image assemblée quand ses paquets arrivent d'un bloc (95 % des images) | 1,1 ms | 0,6 ms |

Quand les paquets arrivent espacés comme sur un câble à 1 Gb/s et que le fil n'est pas en retard, l'image est assemblée au même instant dans les deux cas (dès l'arrivée de son dernier paquet utile) : le gain est alors le processeur. Toutes les images de ces essais arrivent intactes, y compris celles dont deux paquets sont perdus en route et que la correction d'erreurs répare.

Ce même essai montre une limite du protocole que Distalink ne change pas : quand un paquet manque, la bibliothèque attend 16 ms qu'il arrive avant de laisser passer la suite, même si l'image pourrait déjà être réparée. Sur un réseau sans pertes (un câble Ethernet), cela n'arrive pas.

### Latence et ressources

Ce que l'application fait pour que rien n'attende inutilement, et ce que cela coûte, mesuré sur un Ryzen 9 9950X et une RTX 5080 :

- **Fils prioritaires.** Le fil qui lit le flux et remet images et son, celui qui envoie l'état de la manette à la console et celui qui lit les manettes passent devant le travail ordinaire quand le processeur est occupé ; le fil d'affichage l'était déjà. Ils travaillent par à-coups très brefs : rien d'autre n'en est ralenti. Chaque fil de la bibliothèque de protocole porte aussi un nom, lisible dans un profil ou un rapport d'incident.
- **Démarrage.** Le navigateur de l'interface (WebView2) est demandé en premier et démarre pendant que la carte graphique, l'affichage et les manettes sont mis en place, au lieu d'après eux ; les manettes et le son (SDL) s'initialisent sur leur propre fil. L'interface est prête en un quart de seconde au lieu d'une demi-seconde (244 ms contre 513 ms entre la première ligne du journal et le moment où la page demande son état).
- **En arrière-plan.** Le clavier et la souris bruts ne sont demandés à Windows que pendant que la fenêtre est active : avant, chaque mouvement de souris réveillait l'application tant qu'elle était ouverte, même réduite. Pendant un flux, le journal n'est plus envoyé ligne par ligne à la page, qui ne l'affiche pas à ce moment-là (elle demande les dernières lignes quand on ouvre le journal).
- **Coût pendant un flux.** Lecture d'un flux de test 1080p60 HEVC à 100 Mb/s agrandi par DLSS (modèle L) dans une fenêtre de 3154 × 1772, HUD masqué : 4,6 % d'un cœur pour l'application, 0,3 % pour l'interface, 60 images par seconde sans image perdue. Au repos sur l'accueil : 0,3 % d'un cœur et 60 Mo pour l'application, environ 340 Mo pour les processus de l'interface.

Ce qui n'a pas pu être mesuré d'ici : le temps entre la présentation d'une image et son affichage réel par Windows (composition du bureau), qui demande un outil de trace lancé en administrateur, et tout ce qui dépend de la console elle-même.

### La fenêtre pendant le flux

Pendant le flux, l'image occupe toute la fenêtre. En approchant le pointeur du haut de l'image, on retrouve les trois boutons de la fenêtre principale, en haut à droite : réduire, agrandir (ou quitter le plein écran) et la croix, qui quitte le flux et ramène à la fenêtre principale. Une bande portant le nom de la console apparaît en même temps : hors plein écran, elle sert à déplacer la fenêtre. Le réglage avancé **Image et 4K > Fenêtre et cadrage > Boutons de fenêtre pendant le flux** peut laisser les boutons visibles en permanence. Ils disparaissent tant que la souris est donnée au jeu.

### Le HUD

Le HUD affiche par-dessus l'image les images par seconde, la latence, le débit reçu et les pertes. Il se règle dans **Apparence**, avec son habillage (style, opacité, taille) : masqué, compact, détaillé ou avec graphique, position, affichage seulement en cas de problème réseau. Pendant le flux, le raccourci « Afficher ou masquer le HUD » (Ctrl+Maj+S par défaut) le fait apparaître et disparaître, et le menu rapide en change le niveau.

### Les options de chiaki

Les réglages que propose chiaki-ng et qui ont un sens sous Windows existent dans l'interface de Distalink (l'interface de chiaki n'est ni compilée ni livrée) : touches du clavier et boutons de la manette réaffectables, combinaison de boutons pour le menu rapide, glissements tactiles avec les flèches, action quand le PC se met en veille, flux sans image ou sans son, zoom, plein écran par double-clic, seuil d'alerte de pertes réseau, mode diffusion (adresses masquées), profil à part hors domicile, consoles masquées, aide pour les réseaux mobiles, teinte, température de couleur et lissage des dégradés, journal nettoyé de ses informations sensibles. Les réglages propres au moteur d'affichage de chiaki (libplacebo, Vulkan) et ceux du Steam Deck n'ont pas d'équivalent ici.

### 10 bits et HDR

La PS5 n'envoie du 10 bits qu'en HDR (codec « HEVC HDR 10 bits », profil « Qualité 4K HDR ») : il n'existe pas de flux 10 bits en SDR. Trois réglages, dans **Image et 4K > HDR**, disent ce que Distalink en fait :

- **Sortie HDR** (Automatique par défaut). Quand l'écran est en mode HDR dans Windows (« Utiliser HDR »), un flux HDR garde ses valeurs, PQ et BT.2020, de la conversion jusqu'à l'écran, en 10 bits. Sur une mire aux valeurs connues, ce qui part vers l'écran correspond à ce que contient le flux à moins d'un millième près. Sur un écran en mode SDR, ou avec « Toujours SDR », le flux HDR est converti en SDR comme avant. Un flux gardé en HDR est agrandi par le filtre Lanczos : les filtres RTX sont faits pour des images SDR.
- **Précision des couleurs** (8 bits par défaut). En 10 bits, ou en Automatique quand l'écran reçoit 10 bits, l'image d'un flux SDR est portée en 10 bits de la conversion à l'écran, RTX VSR et DLSS compris. Cela ne coûte rien et n'invente rien : cela évite seulement d'arrondir après chaque étape (gain mesuré sur les séquences de test : quelques centièmes de décibel). Que Windows transmette vraiment ces 10 bits à un écran en mode SDR n'a pas pu être vérifié.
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

Les sources tierces ne sont pas dans le dépôt. `scripts\fetch-deps.ps1`, appelé par `build.ps1`, récupère chiaki-ng à la version prévue et lui applique les correctifs de `patches\chiaki-ng`, puis le SDK DLSS public de NVIDIA. Le RTX Video SDK demande un compte NVIDIA Developer : il se télécharge à la main, comme l'explique `third_party\nvidia\LISEZMOI.txt`. Avec au moins un de ces SDK, la compilation produit aussi le module NVIDIA, dans `dist\Distalink\nvidia` (sans le RTX Video SDK, le module n'a que DLSS ; sans le SDK DLSS, il n'a pas de mode DLSS). `Distalink.exe` est le même dans tous les cas : il ne contient aucun code NVIDIA. `build.ps1 -NoNvidia` ne fabrique pas le module, même quand les SDK sont dans `third_party\nvidia`.

### Créer l'installeur

Double-clique sur `creer_installeur.bat`. Il vérifie les outils, compile l'application, puis fabrique `installer_output\Distalink_Setup.exe` avec [Inno Setup 6](https://jrsoftware.org/isdl.php). Un journal de chaque création est gardé dans `build_logs`.

- `creer_installeur.bat --check` vérifie les outils et les fichiers sans rien compiler.
- `creer_installeur.bat --sans-pause` n'attend aucune touche (automatisation).
- Avec les SDK NVIDIA, `creer_installeur.bat` fabrique deux installeurs. `Distalink_Setup.exe` contient Distalink et le module : il est pour ton usage personnel, à ne pas redistribuer tel quel. `Distalink_Module_NVIDIA_Setup.exe` ne contient que le module : c'est lui qui se publie à part.
- `creer_installeur.bat --sans-nvidia` fabrique un installeur sans aucun code NVIDIA, le seul de Distalink lui-même qui puisse être redistribué. Les versions des Releases sont faites ainsi, à partir d'une copie propre du dépôt au tag de la version ; le module qui les accompagne est compilé à partir du même tag.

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

`Distalink.exe` accepte des options de test, décrites en tête de `app\src\main.cpp` : lecture d'un flux H.264 / HEVC à la place d'une console (`--play`), capture de l'image rendue (`--shot`, `--shot-window` pour la fenêtre entière telle qu'elle est présentée, un fichier `.raw` pour les valeurs exactes envoyées à l'écran), sortie HDR forcée sur un écran qui ne l'est pas (`--force-hdr`), capture d'une image générée précise et fréquence d'écran simulée pour la génération d'images (`--shot-phase`, `--display-hz`, `--play-fps`), console simulée (`--dev-console`), autotest de toutes les commandes de l'interface (`--bridge-test`), vigie et vibration simulée (`--dev-watch`, `--dev-rumble`), etc. Trois programmes de contrôle se compilent à la demande (`cmake --build <dossier> --target <nom>`) : `psr_input_check` (manettes, clavier et souris, avec une manette virtuelle), `psr_logic_check` (cadence du jeu et vigie, sur des chiffres construits) et `xbox_fake_console` (une Xbox simulée).

## Organisation

```
core\        distalink_core.dll : le protocole (chiaki-ng) derrière une interface C stable
app\         Distalink.exe : fenêtre, rendu Direct3D 11, décodage, son, manettes, session
ui\          l'interface (HTML, CSS, modules JavaScript, sans étape de compilation)
nvidia\      distalink_nvidia.dll : le module NVIDIA (DLSS, RTX VSR, RTX Video HDR), licence MIT
installer\   les scripts Inno Setup (Distalink, module NVIDIA) et les textes des installeurs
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

Distalink ne contient aucun code NVIDIA. Le module NVIDIA (dossier `nvidia`) est à part. Son propre code est sous licence MIT (`nvidia\LICENSE.txt`), mais une fois compilé, il contient la bibliothèque NGX et les fichiers `nvngx_*.dll` de NVIDIA, distribués selon la licence NVIDIA RTX SDKs, qui n'est pas une licence libre : le module n'est donc pas un logiciel libre et se publie à côté de Distalink, jamais dedans. Les SDK de NVIDIA ne sont jamais dans ce dépôt. Un installeur qui contient à la fois Distalink et le module sert à un usage personnel et ne se redistribue pas. NVIDIA, RTX et DLSS sont des marques de NVIDIA Corporation ; Distalink n'est ni soutenu ni approuvé par NVIDIA.
