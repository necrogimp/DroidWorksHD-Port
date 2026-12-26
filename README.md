# Star Wars: DroidWorks HD — Portage Moderne PC (1080p 60 FPS + Bilingue FR/EN + Co-op)

Portage moderne via proxy `ddraw.dll` Direct3D 11 pour **Star Wars: DroidWorks** (1998, Lucas Learning, moteur Sith).
Compatible avec les versions **Anglaise (`v1.0`, juillet 1998)** et **Française (`v1.01`, avril 1999)** dans le même dossier portable.

## Fonctionnalités
- **Rendu Direct3D 11 natif 1920×1080 à 60 FPS** avec anti-aliasing **4× MSAA**, filtrage anisotrope 8× et compositing 3 couches sans artefacts (`dwhd_renderer.cpp`).
- **Zéro freeze audio** : remplacement complet de `DSOUND.dll` par un mixeur logiciel 44,1 kHz stéréo (`dwhd_dsound.cpp`) + streaming CD-Audio WAV (`dwhd_audio.cpp`).
- **Stabilisation physique (`FixSlopes=1`)** : verrouillage 60 FPS précis + plafonnement de `sithTime_deltaMs <= 50 ms` (`dwhd_hooks.cpp`).
- **Lanceur bilingue FR / EN + Co-op** (`dwhd_launcher.cpp` → `DroidWorksLauncher.exe`) avec redirection de fichiers à la volée vers `Lang\FR\` ou `Lang\EN\` (`CreateFileA` IAT hook) tout en partageant `Player\` et `Music\`.
- **Mode Multijoueur Co-op 2 joueurs (UDP)** (`dwhd_multiplayer.cpp` + bandeau HUD D3D11 `dwhd_hud.cpp`) : auto-découverte LAN (`F5` / `F6`), interpolation 60 FPS du droïde distant, synchronisation des objets dynamiques (caisses, portes, plateformes), téléportation (`F8`).
- **Watchdog anti-freeze intégré** (`dwhd_watchdog.cpp`) : capture automatiquement l'adresse `EIP`, les registres et la pile d'appels dans `DroidWorksHD.log` si le thread principal se bloque plus de 2 secondes.

## Arborescence
- `src/` : sources C++ de `ddraw.dll` et `DroidWorksLauncher.exe`
- `tests/` : tests unitaires réseau headless (`test_mp_protocol.cpp`)
- `config/` : fichiers de configuration et documentation utilisateur (`DroidWorksHD.ini`, `Lancer DroidWorks HD.bat`, `LISEZMOI_FR.txt`)
- `scripts/` :
  - `scripts\build.bat` — compile `build\ddraw.dll` et `build\DroidWorksLauncher.exe` (MSVC 2019 x86)
  - `scripts\test.bat` — compile et exécute les tests headless du protocole Co-op UDP
  - `scripts\deploy.bat` — compile et déploie dans `D:\Star Wars DroidWorks HD\`

## Compilation & Déploiement
Prérequis : **Visual Studio 2019 Build Tools (x86)**.
```cmd
scripts\build.bat
scripts\test.bat
scripts\deploy.bat
```
