# Star Wars: DroidWorks HD — Surcouche Moderne PC (1080p 60 FPS + Co-op)

Surcouche moderne via proxy `ddraw.dll` Direct3D 11 pour **Star Wars: DroidWorks** (1998, Lucas Learning, moteur Sith).
Compatible automatiquement avec les installations originales **Française (`v1.01`, avril 1999)** et **Anglaise (`v1.0`, juillet 1998)** — **aucun fichier du jeu original n'est inclus**.

## Installation (Patcher)
1. Installez **Star Wars: DroidWorks** de manière classique (version FR ou EN).
2. Téléchargez la dernière archive `DroidWorksHD-v*.zip` depuis les [Releases GitHub](https://github.com/necrogimp/DroidWorksHD-Port/releases/latest) et extrayez-la.
3. Lancez `DroidWorksHD-Installer.exe` (en administrateur si le jeu est dans `C:\Program Files (x86)\...`).
4. L'installateur détecte automatiquement le dossier d'installation et la version (**FR v1.01** ou **EN v1.0**), applique la surcouche (`ddraw.dll`, `DroidWorksLauncher.exe`, `DroidWorksHD.ini` si absent), et crée un raccourci Bureau.

## Fonctionnalités
- **Rendu Direct3D 11 natif 1920×1080 à 60 FPS** avec anti-aliasing **4× MSAA**, filtrage anisotrope 8× et compositing 3 couches sans artefacts (`dwhd_renderer.cpp`).
- **Zéro freeze audio** : remplacement complet de `DSOUND.dll` par un mixeur logiciel 44,1 kHz stéréo (`dwhd_dsound.cpp`) + streaming CD-Audio WAV (`dwhd_audio.cpp`).
- **Stabilisation physique (`FixSlopes=1`)** : verrouillage 60 FPS précis + plafonnement de `sithTime_deltaMs <= 50 ms` (`dwhd_hooks.cpp`).
- **Détection automatique FR / EN** (`dwhd_updater.cpp` / `dwhd_launcher.cpp`) : lit l'en-tête PE (`TimeDateStamp`) de `DroidWorks.exe` sans sélecteur de langue.
- **Vérification de mises à jour GitHub** : l'installateur et le lanceur interrogent automatiquement l'API GitHub Releases (`necrogimp/DroidWorksHD-Port`) en arrière-plan et affichent un bouton de téléchargement lorsqu'une nouvelle version est publiée.
- **Mode Multijoueur Co-op 2 joueurs (UDP + PurrNet Relay + Steam Spacewar optionnel)** (`dwhd_multiplayer.cpp`, `dwhd_purrnet.cpp`, `dwhd_steam.cpp`, `dwhd_hud.cpp`) :
  - **UDP (LAN / IP direct)** : mode par défaut, auto-découverte LAN (`F5` / `F6` / `F8`), ne touche à aucun service externe.
  - **PurrNet Relay ([purrnet.dev](https://purrnet.dev/))** : relais Internet gratuit via WebSocket sécurisé (`purrtransport.purrservers.com`, serveur France par défaut) — entrez simplement le même **nom de salon** (`PurrNetRoom`) des deux côtés, sans redirection de ports, sans VPN et sans Steam !
  - **Steam (Spacewar / AppID 480)** : optionnel (case dédiée dans le lanceur ou boîte de dialogue au lancement direct de `DroidWorks.exe` avec **Non** par défaut pour ne jamais polluer Steam). Nécessite `steam_api.dll` (32-bit) dans le dossier du jeu.
- **Watchdog anti-freeze intégré** (`dwhd_watchdog.cpp`) : capture automatiquement l'adresse `EIP`, les registres et la pile d'appels dans `DroidWorksHD.log` si le thread principal se bloque plus de 2 secondes.

## Arborescence
- `src/` : sources C++ de `ddraw.dll`, `DroidWorksLauncher.exe` et `DroidWorksHD-Installer.exe`
- `tests/` : tests unitaires réseau headless (`test_mp_protocol.cpp`)
- `config/` : configuration par défaut et notice utilisateur (`DroidWorksHD.ini`, `LISEZMOI_FR.txt`)
- `scripts/` :
  - `scripts\build.bat` — compile `ddraw.dll`, `DroidWorksLauncher.exe` et `DroidWorksHD-Installer.exe` (MSVC 2019 x86)
  - `scripts\test.bat` — compile et exécute les tests headless du protocole Co-op UDP
  - `scripts\package_release.bat [version]` — génère `build\DroidWorksHD-v<version>.zip`
  - `scripts\deploy.bat` — compile et déploie dans `..\Star Wars DroidWorks HD\`

## Compilation
Prérequis : **Visual Studio 2019 Build Tools (x86)**.
```cmd
scripts\build.bat
scripts\test.bat
scripts\package_release.bat 1.0.0
```
