# BAL — La Boîte A Live

<img src="Resources/icon.png" width="128" alt="logo BAL">

*made by French AV 🇫🇷 · logiciel libre (AGPLv3) · version 1.10.2*

Hôte de plugins pour le spectacle vivant (Windows / macOS, Linux en bonus), dans l'esprit de Live Professor :
chaînes de plugins VST3 / AU / LV2, plusieurs moteurs audio simultanés, sandbox anti-crash,
snapshots, contrôle MIDI / OSC avec learn, automations et cues sur timecode LTC / MTC,
une banque de 10 plugins maison à faible latence, et un lecteur audio façon QLab (cue list + jusqu'à 64 pads).

![BAL](docs/screenshot-main.png)

![Lecteur audio](docs/screenshot-player.png)

---

## Fonctions

### Multipiste (balance virtuelle)

- Enregistrement 1 à 64 pistes en WAV mono 24 / 32 bits, nom de piste inscrit dans chaque fichier (INFO/INAM + BWF), écriture disque sur thread séparé.
- Relecture vers les sorties de la carte (retour console, virtual sound check), mute / solo, timeline avec forme d'onde, boucle et marqueurs.

### Live

- **Mode LIVE** (cadenas) : l'édition est verrouillée, le jeu reste libre (GO, pads, snapshots, MIDI/OSC, mutes, bypass, volumes).
- **Presets .balrack** : rack entier ou suite de plugins avec tous les réglages.
- **Automation** de n'importe quel paramètre de n'importe quel plugin, y compris depuis son interface.

- **Annuler / Rétablir** (Ctrl+Z / Ctrl+Maj+Z) sans recharger les plugins, sans jamais rouvrir un MUTE.
- **Fenêtres de plugins épinglables**, panneaux masquables, CPU système affiché.
- **Télécommande web** : téléphone / tablette sur le Wi-Fi (GO, cues, pads, snapshots, mutes), QR code, PIN.
- **Notes** par cue et par snapshot, affichées en gros.
- **Cue list ↔ tableur** (CSV : Excel, LibreOffice, Google Sheets).
- **Préparation sans carte son** : routage prévu conservé, alerte des canaux manquants à l'arrivée.
- **Interface français / anglais** : bouton « EN · English » dans le pied de page ou Réglages > Affichage.

### Moteur audio

- **Zéro verrou audio** : les listes de racks / plugins / voix sont publiées par lecture-copie-mise à jour (RCU) ; le thread audio ne saute jamais un bloc.
- **Plusieurs cartes son** : un moteur par carte, un rack = un moteur (entrées et sorties sur la même carte).
- **Traitement parallèle** (branches A–D) et **compensation de latence** optionnelle.

- **Alerte moteur** : bandeau rouge (carte son déconnectée / muette, reconnexion automatique toutes les 2 s) ou orange (décrochages récents, CPU > 90 %), avec accès direct aux réglages audio.
- **Plusieurs moteurs en parallèle** : chaque moteur ouvre son propre périphérique et son propre driver
  (ASIO, WASAPI, DirectSound sous Windows ; CoreAudio sous macOS ; ALSA / JACK sous Linux).
  Chaque rack est rattaché à un moteur.
- **Racks** mono, stéréo ou jusqu'à 8 canaux, routés vers n'importe quelles entrées / sorties physiques,
  avec gain d'entrée / sortie, mute et VU-mètres.
- Traitement sans verrou bloquant dans le thread audio, gains lissés (pas de clics), fondu de 20 ms sur les mutes.

### Slots de plugins
- **Bypass / Mute / Solo (isolement)** / **gain d'entrée / gain de sortie** / **mix dry-wet** par plugin.
- **Routing in / out par plugin** : matrice (entrée plugin ← canal du rack ou somme mono, sortie plugin → canaux),
  un canal non routé reste sec.
- **Gestion mono / stéréo automatique** : négociation du layout avec le plugin, plugin mono dans un rack stéréo
  = 2 instances liées (dual mono, paramètres synchronisés y compris depuis l'éditeur), plugin stéréo dans un rack
  mono = entrée dupliquée et sortie moyennée. Modes forçables : Stéréo / Dual mono.
- Réorganisation par glisser-déposer, remplacement à chaud sans coupure, renommage.
- Scan des plugins **hors process** : un plugin qui plante au scan est mis en liste noire.

### Sandbox et strap automatique
- Chaque plugin tiers peut tourner dans **son propre process** (activé par défaut pour les plugins tiers).
- Audio échangé par mémoire partagée + sémaphore nommé, attente bornée à une fraction de la durée du bloc.
- **Si le plugin plante, se bloque ou dépasse son temps, son slot passe instantanément en signal sec**
  (strap) : l'audio ne s'arrête jamais. Le process est relancé et l'**état du plugin restauré**
  automatiquement (≈ 0,3 s mesuré). Après 5 crashs en une minute le plugin reste désactivé.
- Détection : process mort (PID, zombies compris), connexion IPC perdue, ou bloc non rendu après 500 ms (réglable).

### Snapshots
- Stocker / mettre à jour / rappeler / renommer / réordonner. Rappel avec ou sans l'état complet des plugins.
- Navigation PRÉC. / SUIV., Program Change MIDI n = snapshot n, OSC, cues timecode.

### Contrôle MIDI / OSC
- **Learn** : clic droit sur n'importe quel bouton ou potard (bypass, mute, solo, gains, mix, paramètres de plugin,
  snapshots, transport) → « MIDI / OSC Learn », puis bougez un contrôleur (CC, note en bascule, pitch bend)
  ou envoyez un message OSC.
- « Learn : dernier réglage touché » dans la fenêtre Paramètres : touchez un réglage dans l'interface du plugin,
  BAL le retrouve (fonctionne aussi pour les plugins en sandbox).
- **Retour d'état** (LED, faders motorisés) vers une sortie MIDI et / ou un hôte OSC.
- Schéma OSC intégré (index à partir de 1), port 9000 par défaut :

```
/bal/snapshot/recall <n | "nom">      /bal/snapshot/next      /bal/snapshot/prev
/bal/rack/<r>/mute <0|1>              /bal/rack/<r>/ingain <dB>      /bal/rack/<r>/outgain <dB>
/bal/rack/<r>/slot/<s>/bypass|mute|solo <0|1>
/bal/rack/<r>/slot/<s>/ingain|outgain <dB>     /bal/rack/<r>/slot/<s>/mix <0..1>
/bal/rack/<r>/slot/<s>/param/<p> <0..1>
/bal/transport/play    /bal/transport/stop    /bal/transport/locate <"hh:mm:ss:ff" | secondes>
```

### Timecode, automations et cues
- Sources : **LTC** décodé sur n'importe quelle entrée audio (24 / 25 / 29.97 / 30 i/s détectés automatiquement),
  **MTC** (quarter-frames + full-frame), ou horloge interne (barre d'espace).
- **Roue libre** réglable en cas de perte de signal, puis position figée (aucun cue redéclenché), offset de début de spectacle.
- **Automations** de n'importe quelle cible (paramètre de plugin, gains, bypass…) : édition à la souris
  dans la timeline (clic = point, glisser = déplacer, double-clic = supprimer), ou **enregistrement** (REC)
  des mouvements UI / MIDI / OSC pendant que le timecode défile. Lecture à 200 Hz ; l'opérateur garde la main
  sur une commande qu'il touche.
- **Cues** : rappel d'un snapshot à un timecode donné (déclenchés au franchissement en avant uniquement).

### Lecteur audio : cue list et pads
- **Cue list** : GO (barre d'espace) lance le cue en standby, puis passe au suivant. Enchaînements
  **auto-continue** (part avec le suivant) et **auto-follow** (le suivant part à la fin), boucle,
  fondus d'entrée / sortie, gain, rappel d'un snapshot au GO, couleur, glisser-déposer de fichiers.
- **Forme d'onde et points d'entrée / sortie** pour chaque cue et chaque pad : repères E et S
  déplaçables, la partie gardée en mémoire suit le point d'entrée (départ toujours instantané).
- **Fenêtre séparée** : le lecteur peut quitter la fenêtre principale (2e écran) et y revenir.
- **Pads (grille de 2 x 2 à 8 x 8, fenêtre séparée possible)** : bascule (appui = lecture / stop), one-shot ou relance ; MIDI / OSC learn par pad
  (pratique avec les pads d'un contrôleur).
- Chaque cue / pad joue sur **les sorties de votre choix** (paire stéréo ou sortie mono) et sur le moteur
  de votre choix. WAV, AIFF, FLAC, MP3, OGG ; rééchantillonnage automatique.
- Départ instantané : les 3 premières secondes de chaque son sont en mémoire, la suite est lue en flux
  par un thread dédié (aucun accès disque dans le thread audio). STOP TOUT (Échap) = fondu d'1 s.
- OSC : `/bal/cue/go`, `/bal/cue/stop`, `/bal/cue/<n>/go`, `/bal/pad/<n>`.

### Latence et charge CPU
- Pour **chaque chaîne** : latence de la chaîne, latence totale entrée → sortie (périphérique + chaîne)
  et charge CPU temps réel (temps de traitement / durée du bloc), affichées dans la liste des racks,
  l'en-tête du rack et l'onglet **Performances**.
- Pour **chaque plugin** : latence et charge CPU dans sa tranche (pour un plugin en sandbox : temps d'aller-retour).
- Par moteur et **au total** : racks, lecteur, callback complet, latence maximale ; résumé permanent en bas de la fenêtre.

### Banque de plugins BAL (zéro latence sauf mention)
| Plugin | Description |
|---|---|
| **BAL EQ8** | EQ paramétrique 8 bandes : cloche, shelfs, coupe-haut/bas 12 à 48 dB/oct, notch, passe-bande ; points déplaçables sur la courbe, double-clic pour ajouter une bande |
| **BAL DynEQ4** | EQ dynamique 4 bandes : seuil, ratio, range ±24 dB, modes Above / Below, détection passe-bande par bande |
| **BAL Comp** | Compresseur : genou doux, crête / RMS, HPF de sidechain, makeup auto, mix parallèle, lien stéréo |
| **BAL MultiComp** | Multibande 4 bandes, crossovers Linkwitz-Riley 24 dB/oct compensés (somme parfaitement plate), solo / bypass par bande |
| **BAL DeEsser** | Bande partagée (crossover LR en phase) ou large bande, détection HP / BP, écoute du sidechain |
| **BAL Gate** | Seuil, range, hystérésis, hold, filtres de clé, écoute de la clé |
| **BAL AntiLarsen** | Détection FFT des larsens (émergence, persistance, rejet des notes harmoniques) et pose de notches étroits qui se creusent progressivement ; mono / stéréo lié ou délié, gel, relâchement optionnel |
| **BAL DeFeed** | Suppresseur de larsen (algorithme original) : détection des départs de larsen toutes les 2,7 ms (montée exponentielle à fréquence fixe, rejet des notes de musique), jusqu'à 48 coupe-bandes à largeur constante pilotés en boucle fermée (creuser ou élargir), plus un moteur spectral court pour les aigus. Latence 1,33 ms (Hybride) ou 0 (Notches) |
| **BAL Exciter** | Harmoniques paires / impaires sur la bande haute, sur-échantillonné x2 (3 échantillons de latence) |
| **BAL BusComp** | Compresseur de bus « glue » : ratios / attaques / relâchements à crans, release auto, HPF de sidechain, vu-mètre à aiguille |

> **À propos de « DeFeed »** : BAL DeFeed n'est pas une copie d'un produit commercial (l'algorithme d'origine n'est
> pas public). C'est un équivalent fonctionnel original, de la même famille (suppression large bande des
> composantes tonales entretenues), à tester et régler sur votre système.

---

## Installation

Installeurs fournis : **Windows** `Installer BAL 1.10.2.exe` (sans droits administrateur, ASIO inclus).
Pour macOS, voir ci-dessous (pipeline GitHub ou compilation sur Mac). Guide rapide : `LISEZMOI.txt`.

### Installeurs Windows et macOS via GitHub (recommandé)
1. Créez un dépôt GitHub et poussez-y ce dossier.
2. L'onglet **Actions** lance automatiquement le pipeline `.github/workflows/build.yml` :
   - **Windows** : `BAL-x.y.z-Windows-x64-Setup.exe` (Inno Setup, association des fichiers .bal) + version portable .zip,
     avec **ASIO** (le SDK Steinberg, disponible sous GPLv3, est téléchargé automatiquement) ;
   - **macOS** : `BAL-x.y.z-macOS-Installer.pkg` + `BAL-x.y.z-macOS.dmg` (universel Apple Silicon + Intel) ;
   - Linux : archive .tar.gz.
3. Récupérez les installeurs dans les artefacts de l'exécution. Un tag `v1.0.0` crée une release GitHub.

**Signature macOS** : sans certificat, l'app est signée ad hoc (premier lancement : clic droit > Ouvrir).
Pour une app signée et notarisée, ajoutez les secrets `MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`,
`MACOS_SIGN_APP`, `MACOS_SIGN_PKG`, `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`.

### Compiler sur sa machine
| Système | Prérequis | Commande |
|---|---|---|
| Windows | Visual Studio 2022 (C++), CMake, Git, Inno Setup 6 | `.\scripts\build_windows.ps1` |
| macOS | Xcode, `brew install cmake ninja` | `./scripts/build_macos.sh` |
| Linux | voir dépendances dans le workflow | `./scripts/build_linux.sh` |

JUCE 8 est téléchargé automatiquement par CMake (ou `-DBAL_JUCE_DIR=chemin`).
Les installeurs sont écrits dans `dist/`.

---

## Interface
Habillage inspiré de Point Vidéo : palette ardoise, touches de console, accent ambre, voyants sur les
boutons bascule, polices Barlow (OFL) intégrées, libellés en clair sur chaque commande
(volumes, gains, sorties, transport timecode).

## Prise en main rapide
1. **Réglages > Audio** : choisissez driver et périphérique (ajoutez des moteurs si besoin).
2. **+ Rack** : choisissez le moteur et la largeur ; dans l'en-tête du rack, routez entrées et sorties.
3. Bouton jaune **Ajouter un plugin** dans l'en-tête du rack (ou case **+** en bout de chaîne).
   **Menu > Plugins** pour scanner vos VST3 / AU.
4. Clic sur le nom d'un plugin = éditeur ; menu ▾ = sandbox, canaux, routing, paramètres, remplacer.
5. **Stocker** vos snapshots ; clic droit sur PRÉC. / SUIV. pour les assigner à un pédalier MIDI.
6. Timecode : clic sur l'afficheur pour choisir LTC / MTC ; **+ Cue** pose le snapshot sélectionné à la position courante.

Lecteur : onglet « Lecteur audio », `+ Audio` ou glisser des fichiers, `Espace` = GO, `Échap` = stop tout.

Raccourcis : `Ctrl/Cmd+S` enregistrer, `Ctrl/Cmd+O` ouvrir, `Ctrl/Cmd+T` stocker un snapshot,
`→` / `Page↓` snapshot suivant, `←` / `Page↑` précédent, `Espace` lecture / stop (horloge interne), `Échap` annule un learn.

Une session de démonstration est fournie : `Examples/Demo_Concert.bal`.
La dernière session est rouverte au démarrage ; une sauvegarde de secours est écrite chaque minute.

---

## Architecture
```
Source/
  Core/      AudioPlayer (cue list, pads, lecture en flux), AudioEngine (1 périphérique), Rack, PluginSlot (routing, gains, dual mono), PluginRunner,
             PluginManager (scan hors process), Session (modèle, snapshots, fichiers), ControlRouter (MIDI/OSC/learn),
             Automation (lanes + cues), Timecode (LTC / MTC / interne)
  Sandbox/   SandboxRunner (côté hôte), SandboxWorker (process enfant), mémoire partagée + sémaphores nommés
  Plugins/   Banque BAL (DSP) + éditeur générique avec affichages (courbes, spectres, GR)
  UI/        Interface (racks, tranches, snapshots, timeline, réglages)
Tests/       117 tests automatiques
```
Le même exécutable sert de process sandbox (lancé avec un argument dédié).

## Tests
`BALTests` vérifie entre autres : réponse mesurée de chaque plugin (ex. EQ +12,00 dB à 1 kHz, compresseur
4:1 conforme à la théorie, somme plate du multibande, larsen simulé réduit de 18 dB par l'anti-larsen,
reconstruction parfaite du DeFeed), décodage LTC 24/25/30 i/s, MTC, routing, solo, dual mono, snapshots,
sauvegarde / rechargement, OSC, MIDI learn, automation, cues, le lecteur audio (lecture continue au-delà
de la partie en mémoire, rééchantillonnage 44,1 → 48 kHz exact, routage, fondus, pads, enchaînements), et la sandbox avec un plugin qui **plante**
puis qui **se bloque** réellement (aucun bloc audio perdu ou corrompu, relance et restauration d'état).

## Limites connues
- Le build Windows fourni est compilé depuis Linux (MinGW, JUCE 7) ; le pipeline GitHub produit la version
  MSVC (JUCE 8). Développé et testé sous Linux. Les builds Windows / macOS sont produits par le pipeline CI
  mais n'ont pas encore été éprouvés en conditions de scène : faites une répétition technique complète avant usage live.
- VST2 non pris en charge (SDK retiré par Steinberg) ; VST3, AU (macOS) et LV2 le sont.
- Pas de compensation de latence entre racks (chaque rack est une chaîne série indépendante).
- La plupart des drivers ASIO n'autorisent qu'un seul périphérique ouvert à la fois.
- Plugins en sandbox : leur fenêtre d'édition appartient au process sandbox.

## Licences
BAL utilise JUCE 8 (AGPLv3 ou licence commerciale) et, sous Windows, le SDK ASIO (GPLv3 ou licence
propriétaire gratuite de Steinberg). Distribué tel quel, le projet doit donc rester open source (AGPLv3) ;
pour une distribution propriétaire il faut une licence JUCE commerciale et la licence ASIO propriétaire.

## Crédits

Générateur de QR code : [Nayuki QR Code generator](https://www.nayuki.io/page/qr-code-generator-library) (licence MIT).


Conçu par **French AV** 🇫🇷 — développé avec **Claude** (Anthropic).
Construit avec JUCE (AGPLv3). ASIO est une marque de Steinberg Media Technologies GmbH.
