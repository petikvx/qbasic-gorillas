# QBasic Gorillas — Linux (SDL2) & Windows XP / 64-bit (Win32 pur)

Recréation fidèle au pixel près de `Gorillas_DOS_EN/GORILLA.EXE` (mode EGA `SCREEN 9`, 640×350, palette et police IBM 8×14 d'époque, sons PC Speaker reproduits depuis les chaînes `PLAY` extraites de l'exécutable).

## Exécutables compilés

| Fichier | Plateforme | Dépendances externes |
| --- | --- | --- |
| `./gorillas` | Linux x86-64 (ELF) | `SDL2` |
| `gorillas-win32-xp.exe` | Windows **PE32** 32-bit (**XP SP1/SP2/SP3**, Vista, 7, 10, 11) | **Aucune** (GDI + WinMM intégrés, sous-système `5.01`) |
| `gorillas-win64.exe` | Windows **PE32+** 64-bit (XP x64, Vista, 7, 10, 11) | **Aucune** (GDI + WinMM intégrés, sous-système `5.02`) |

> Les binaires Windows n'utilisent **aucune DLL tierce** (ni `SDL2.dll`, ni `libgcc`, ni `ucrtbase`). Il suffit de copier le `.exe` seul sur un PC Windows XP et de double-cliquer dessus.

## Lancer le jeu

```bash
./gorillas
```

Options disponibles (sur Linux et Windows) :
- `--43` : démarre avec le ratio **4:3 CRT** d'origine (960×720).
- `--mute` : démarre sans le son.

## Raccourcis clavier

- **Clavier + `Entrée`** : saisir les noms, points, gravité, puis `Angle` et `Velocity` (laisser vide + `Entrée` pour les valeurs par défaut).
- **`F2`** : activer / couper le son PC Speaker.
- **`F10`** : basculer entre pixels carrés **1:1** (1280×700) et ratio **4:3 CRT** (960×720).
- **`F11`** : plein écran.
- **`Échap`** : quitter.

## Recompiler

```bash
make all    # Linux + PE32 (Windows XP) + PE32+ (Windows 64-bit)
make linux  # Linux uniquement (gcc + libsdl2-dev)
make win32  # PE32 Windows XP (i686-w64-mingw32-gcc)
make win64  # PE32+ Windows 64-bit (x86_64-w64-mingw32-gcc)
```

## Ce qui a été repris directement de `GORILLA.EXE` et des captures

- Palette EGA exacte (`#0000A8`, `#00A8A8`, `#A80000`, `#A8A8A8`, `#545454`, `#FCFC54`, `#FCA854`, `#FC0054`, `#FCFCFC`).
- Les 4 sprites de banane décodés depuis les instructions `DATA` embarquées dans `GORILLA.EXE`.
- Le gorille 28×29, le soleil 41×31 (souriant et surpris) et les glyphes IBM 8×14 extraits des captures d'origine (`gorillas_5.png` et `gorillas_7.png`), complétés par la police système `Lat15-VGA14`.
- Tous les textes et mélodies MML (`PLAY`) extraits de `GORILLA.EXE`, synthétisés en onde carrée PC Speaker (SDL2 sur Linux, `waveOut` natif sur Windows).
- L'explosion moirée elliptique à anneaux concentriques, la danse de victoire des gorilles, la physique avec vent et gravité, la flèche de vent et les bâtiments destructibles.
