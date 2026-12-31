# Star Wars: DroidWorks HD — Windows 11 / Windows 10 Modern Patch (1080p 60 FPS + Online Co-op Multiplayer)

**Modern Direct3D 11 (`ddraw.dll`) HD patch, Windows 11 / Windows 10 compatibility fix, built-in CD installer, and 2-Player Online Co-op Multiplayer mod for *Star Wars: DroidWorks* (1998, Lucas Learning, Sith Engine).**

Automatically supports both **English (`v1.0`, July 1998)** and **French (`v1.01`, April 1999)** versions — **no copyrighted game files are included in this repository**.

> *[Version française plus bas / French guide below](#version-française--star-wars-droidworks-hd-windows-11--multijoueur)*

---

## Quick Install on Windows 11 / Windows 10 (All-in-One Installer)

> [!IMPORTANT]
> **No old PC, CD drive, or ISO mounting required!**
> The standalone **`DroidWorksHD-Installer-vX.Y.Z.exe`** from [GitHub Releases](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) **installs the full game automatically** by extracting all files from the CD image inside the downloaded `.zip` (game data, `Movie\*.san` cutscenes, and Red Book CD-Audio music tracks `Music\track02..13.wav`), creates Start Menu & Desktop shortcuts, and applies the **Windows 11 HD + Co-op Multiplayer patch**!

### 1. Download the Original Game (Legally on Internet Archive)
| Language | Download Link (Internet Archive) |
| :--- | :--- |
| **English (EN v1.0)** | https://archive.org/details/DroidWorks |
| **French (FR v1.01)** | https://archive.org/details/droid-works-fr-cd/ |

### 2. Install & Patch Automatically with `DroidWorksHD-Installer-vX.Y.Z.exe`
1. Download the latest **`DroidWorksHD-Installer-vX.Y.Z.exe`** from the [latest GitHub Release](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) (single standalone executable).
2. **If the game is not installed yet (recommended on Windows 11 / 10)**:
   - Run **`DroidWorksHD-Installer-vX.Y.Z.exe`** and click **"I don't have the game yet (Install from .zip / .bin / .iso)..."**.
   - Select the downloaded **`.zip`** archive directly (or an extracted `.bin`, `.cue`, or `.iso` file) and choose the install folder (defaults to `C:\Program Files (x86)\Lucas Learning\Star Wars DroidWorks`).
   - The installer extracts and installs the entire game + CD music automatically, then offers to apply the HD + Multiplayer patch right away.
3. **If the game is already installed**: Run **`DroidWorksHD-Installer-vX.Y.Z.exe`** — it auto-detects your installation and language (**EN v1.0** or **FR v1.01**) — and click **INSTALL / PATCH**.

### Key Features (Windows 11 / 10 & Multiplayer)
- **Full Windows 11 & Windows 10 Compatibility (No-CD)**: Runs natively in borderless **1920×1080 @ 60 FPS** via Direct3D 11 (`dwhd_renderer.cpp`) with 4× MSAA, 8× anisotropic filtering, and zero color/palette glitches.
- **2-Player Online & LAN Co-op Multiplayer** (`dwhd_multiplayer.cpp`, `dwhd_purrnet.cpp`, `dwhd_steam.cpp`):
  - **PurrNet Relay ([purrnet.dev](https://purrnet.dev/))**: Free online multiplayer with no port forwarding, no VPN, and no Steam — just enter the same room name on both PCs!
  - **Steam Spacewar (AppID 480, optional)**: Play online via Steam Friends **Invite to Game / Join Game** (disabled by default so Steam is never touched unless you opt in; auto-detects 32-bit `steam_api.dll` if installed).
  - **UDP LAN / Direct IP**: Classic local co-op (`F5` Host / `F6` Join / `F8` Teleport to peer).
  - Syncs droid blueprints, walking & tool-arm animations, doors/elevators, puzzle triggers, and droid-to-droid pushing.
- **Modern Mouse + Keyboard Look Mode (`²` / `` ` ``)**: Press `` ` `` / `²` in 3D missions for acceleration-free Raw Input mouse camera look, hidden 2D cursor, full `WASD` / `ZQSD` movement + strafing, **Left Click** = Droid Arm, **Right Click** = Special Head Function.
- **Zero-Freeze Audio + Bidirectional Volume Persistence**: Custom 44.1 kHz stereo DirectSound software mixer (`dwhd_dsound.cpp`) with linear resampling + CD-Audio WAV music streaming (`dwhd_audio.cpp`), syncing volume sliders bidirectionally between the Launcher, in-game Options menu, and player `.plr` profiles.
- **60 FPS Slope Physics Fix (`FixSlopes=1`)**: Fixes the classic high-FPS slope-climbing bug so droids climb ramps properly at 60 FPS.
- **1-Click Auto-Updater**: The launcher checks GitHub Releases and updates your installation automatically in one click (English UI by default with live French toggle).

---

## Version Française — Star Wars: DroidWorks HD (Windows 11 + Multijoueur)

Surcouche moderne via proxy `ddraw.dll` Direct3D 11 rendant **Star Wars: DroidWorks** (1998, Lucas Learning, moteur Sith) **100 % compatible Windows 11 / Windows 10 en 1080p 60 FPS** avec un **mode Multijoueur Co-op en ligne**.
Compatible automatiquement avec les versions **Française (`v1.01`, avril 1999)** et **Anglaise (`v1.0`, juillet 1998)** — **aucun fichier du jeu original n'est inclus**.

> [!IMPORTANT]
> **Pas besoin d'un vieux PC, de lecteur CD ni de monter d'ISO !**
> L'exécutable **`DroidWorksHD-Installer-vX.Y.Z.exe`** fourni dans les [Releases GitHub](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) **installe le jeu complet automatiquement** en extrayant directement les fichiers de l'image CD issue du `.zip` téléchargé (fichiers du jeu, cinématiques `Movie\*.san` et pistes musicales CD-Audio `Music\track02..13.wav`), puis applique le patch HD + Multijoueur !

### 1. Télécharger le jeu original (légalement sur Internet Archive)
| Langue | Lien de téléchargement (Internet Archive) |
| :--- | :--- |
| **Français (FR v1.01)** | https://archive.org/details/droid-works-fr-cd/ |
| **Anglais (EN v1.0)** | https://archive.org/details/DroidWorks |

### 2. Installer & Patcher automatiquement avec `DroidWorksHD-Installer-vX.Y.Z.exe`
1. Téléchargez la dernière version de **`DroidWorksHD-Installer-vX.Y.Z.exe`** depuis la [dernière Release GitHub](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) (exécutable autonome, rien d'autre à télécharger).
2. **Si le jeu n'est pas encore installé (recommandé)** :
   - Lancez **`DroidWorksHD-Installer-vX.Y.Z.exe`** (cochez `Francais` si souhaité) et cliquez sur **« Je n'ai pas encore le jeu (Installer depuis .zip / .bin / .iso)... »**.
   - Sélectionnez directement le fichier **`.zip`** téléchargé depuis Internet Archive (ou le `.bin` / `.cue` / `.iso`), puis choisissez le dossier d'installation (par défaut `C:\Program Files (x86)\Lucas Learning\Star Wars DroidWorks`).
   - L'installateur **extrait et installe tout le jeu automatiquement** (avec musiques CD-Audio + raccourcis Menu Démarrer et Bureau), puis propose immédiatement d'appliquer le patch HD !
3. **Si le jeu est déjà installé** : lancez **`DroidWorksHD-Installer-vX.Y.Z.exe`**, le dossier et la langue (**FR v1.01** ou **EN v1.0**) sont détectés automatiquement — cliquez sur **INSTALLER / PATCHER**.

### Fonctionnalités principales
- **Compatible Windows 11 & Windows 10 (No-CD)** : rendu Direct3D 11 natif **1920×1080 à 60 FPS** avec anti-aliasing **4× MSAA** et filtrage anisotrope 8× (`dwhd_renderer.cpp`).
- **Multijoueur Co-op 2 joueurs (UDP LAN + PurrNet Relay + Steam Spacewar optionnel)** :
  - **PurrNet Relay ([purrnet.dev](https://purrnet.dev/))** : multijoueur en ligne gratuit sans ouvrir de ports, sans VPN et sans Steam (entrez simplement le même nom de salon des deux côtés).
  - **Steam (Spacewar / AppID 480)** : optionnel, avec **Inviter / Rejoindre** depuis la liste d'amis Steam et détection automatique de `steam_api.dll` 32-bit à l'installation.
  - **UDP (LAN / IP direct)** : auto-découverte LAN (`F5` Hôte / `F6` Rejoindre / `F8` Téléportation vers l'ami).
- **Mode Caméra Souris + Clavier (`²`)** : vue souris sans accélération (Raw Input), curseur 2D masqué automatiquement, déplacement complet `ZQSD`, **Clic gauche** = Bras du droïde, **Clic droit** = Option spéciale de la tête du droïde (`²` ou `Échap` pour quitter).
- **Audio sans freeze + Sauvegarde bidirectionnelle des volumes** : mixeur logiciel DirectSound 44,1 kHz stéréo interpolé (`dwhd_dsound.cpp`) + streaming CD-Audio WAV (`dwhd_audio.cpp`), synchronisant automatiquement les curseurs de volume du menu Configuration en jeu, du profil `.plr` et du lanceur.
- **Stabilisation physique (`FixSlopes=1`)** : verrouillage 60 FPS précis + correctif pentes 15 Hz (`dwhd_hooks.cpp`).
- **Mise à jour automatique en 1 clic** depuis le lanceur + **Watchdog anti-freeze** (`dwhd_watchdog.cpp`).

---

## Project Structure & Building from Source / Compilation
- `src/` : C++ sources for `ddraw.dll`, `DroidWorksLauncher.exe`, and `DroidWorksHD-Installer.exe`
- `tests/` : Headless UDP Co-op protocol tests (`test_mp_protocol.cpp`)
- `config/` : Default config & user guide (`DroidWorksHD.ini`, `LISEZMOI_FR.txt`)
- `scripts/` : `build.bat`, `test.bat`, `package_release.bat [version]`, `deploy.bat`

**Requirements:** Visual Studio 2019 Build Tools (x86).
```cmd
scripts\build.bat
scripts\test.bat
scripts\package_release.bat 1.6.0
```
