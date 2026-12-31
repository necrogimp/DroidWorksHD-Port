# Star Wars: DroidWorks HD — Surcouche Moderne PC (1080p 60 FPS + Co-op)

Surcouche moderne via proxy `ddraw.dll` Direct3D 11 pour **Star Wars: DroidWorks** (1998, Lucas Learning, moteur Sith).
Compatible automatiquement avec les versions **Française (`v1.01`, avril 1999)** et **Anglaise (`v1.0`, juillet 1998)** — **aucun fichier du jeu original n'est inclus dans ce dépôt**.

---

## Où obtenir le jeu original & Installation automatique en 1 outil

> [!IMPORTANT]
> **Pas besoin d'un vieux PC, de lecteur CD ni de monter d'ISO !**
> L'exécutable **`DroidWorksHD-Installer-vX.Y.Z.exe`** fourni dans les [Releases GitHub](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) **installe le jeu complet automatiquement** en extrayant directement les fichiers de l'image CD issue du `.zip` téléchargé (fichiers du jeu, cinématiques `Movie\*.san` et pistes musicales CD-Audio `Music\track02..13.wav`), puis applique le patch HD + Co-op !

### 1. Télécharger le jeu original (légalement sur Internet Archive)
| Langue | Lien de téléchargement (Internet Archive) |
| :--- | :--- |
| **Français (FR v1.01)** | https://archive.org/details/droid-works-fr-cd/ |
| **Anglais (EN v1.0)** | https://archive.org/details/DroidWorks |

### 2. Installer & Patcher automatiquement avec `DroidWorksHD-Installer-vX.Y.Z.exe`
1. Téléchargez la dernière version de **`DroidWorksHD-Installer-vX.Y.Z.exe`** depuis la [dernière Release GitHub](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) (exécutable autonome, rien d'autre à télécharger).
2. **Si le jeu n'est pas encore installé (recommandé)** :
   - Décompressez le `.zip` téléchargé depuis Internet Archive (vous obtenez le fichier image `.bin` / `.cue` / `.iso`).
   - Lancez **`DroidWorksHD-Installer-vX.Y.Z.exe`** et cliquez sur **« I don't have the game installed yet (Install from .bin / .iso)... »** (*« Je n'ai pas encore le jeu (Installer depuis .bin / .iso)... »* en cochant `Francais`).
   - Sélectionnez le fichier `.bin`, `.cue` ou `.iso` extrait du `.zip`, puis choisissez le dossier d'installation (par défaut `C:\Program Files (x86)\Lucas Learning\Star Wars DroidWorks`).
   - L'installateur **extrait et installe tout le jeu automatiquement** (avec musiques CD-Audio + raccourcis Menu Démarrer et Bureau), puis propose immédiatement d'appliquer le patch HD !
3. **Si le jeu est déjà installé** : lancez **`DroidWorksHD-Installer-vX.Y.Z.exe`**, le dossier et la langue (**FR v1.01** ou **EN v1.0**) sont détectés automatiquement — cliquez sur **INSTALL / PATCH**.

---

## Fonctionnalités
- **Rendu Direct3D 11 natif 1920×1080 à 60 FPS** avec anti-aliasing **4× MSAA**, filtrage anisotrope 8× et compositing 3 couches sans artefacts (`dwhd_renderer.cpp`).
- **Zéro freeze audio + Volumes persistants** : remplacement complet de `DSOUND.dll` par un mixeur logiciel 44,1 kHz stéréo (`dwhd_dsound.cpp`), streaming CD-Audio WAV (`dwhd_audio.cpp`), et réglages de volume Musique / Sons sauvegardés dans le lanceur.
- **Mode Caméra Souris + Clavier (`²`)** : appuyez sur `²` en mission 3D pour passer en vue souris sans accélération (Raw Input), curseur 2D caché automatiquement, déplacement `Z`/`S`, **Clic gauche** = Bras du droïde, **Clic droit** = Option spéciale du droïde (`²` ou `Échap` pour quitter).
- **Stabilisation physique (`FixSlopes=1`)** : verrouillage 60 FPS précis + correctif pentes 15 Hz (`dwhd_hooks.cpp`).
- **Détection automatique FR / EN** (`dwhd_updater.cpp` / `dwhd_launcher.cpp`) : lit l'en-tête PE (`TimeDateStamp`) de `DroidWorks.exe` sans sélecteur de langue. Interface de l'installateur et du lanceur en anglais par défaut avec option **Français**.
- **Mise à jour automatique en 1 clic** : le lanceur vérifie les nouvelles versions sur GitHub Releases (`necrogimp/DroidWorksHD-Port`) et propose d'installer automatiquement la mise à jour.
- **Mode Multijoueur Co-op 2 joueurs (UDP + PurrNet Relay + Steam Spacewar optionnel)** (`dwhd_multiplayer.cpp`, `dwhd_purrnet.cpp`, `dwhd_steam.cpp`, `dwhd_hud.cpp`) :
  - **UDP (LAN / IP direct)** : mode par défaut, auto-découverte LAN (`F5` / `F6` / `F8`), ne touche à aucun service externe.
  - **PurrNet Relay ([purrnet.dev](https://purrnet.dev/))** : relais Internet gratuit via WebSocket sécurisé (`purrtransport.purrservers.com`, serveur France par défaut) — entrez simplement le même **nom de salon** (`PurrNetRoom`) des deux côtés, sans redirection de ports, sans VPN et sans Steam !
  - **Steam (Spacewar / AppID 480)** : optionnel (avec support Invitation / Rejoindre via la liste d'amis Steam, et détection automatique de `steam_api.dll` 32-bit à l'installation).
- **Watchdog anti-freeze intégré** (`dwhd_watchdog.cpp`) : capture automatiquement l'adresse `EIP`, les registres et la pile d'appels dans `DroidWorksHD.log` si le thread principal se bloque plus de 2 secondes.

## Arborescence
- `src/` : sources C++ de `ddraw.dll`, `DroidWorksLauncher.exe` et `DroidWorksHD-Installer.exe`
- `tests/` : tests unitaires réseau headless (`test_mp_protocol.cpp`)
- `config/` : configuration par défaut et notice utilisateur (`DroidWorksHD.ini`, `LISEZMOI_FR.txt`)
- `scripts/` :
  - `scripts\build.bat` — compile `ddraw.dll`, `DroidWorksLauncher.exe` et `DroidWorksHD-Installer.exe` (MSVC 2019 x86)
  - `scripts\test.bat` — compile et exécute les tests headless du protocole Co-op UDP
  - `scripts\package_release.bat [version]` — génère `build\DroidWorksHD-Installer-v<version>.exe` et `build\DroidWorksHD-v<version>.zip`
  - `scripts\deploy.bat` — compile et déploie dans `..\Star Wars DroidWorks HD\`

## Compilation
Prérequis : **Visual Studio 2019 Build Tools (x86)**.
```cmd
scripts\build.bat
scripts\test.bat
scripts\package_release.bat 1.5.6
```
