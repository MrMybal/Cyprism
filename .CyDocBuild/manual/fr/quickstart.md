---
id: quickstart
title: Compilation et premier fichier
description: Compiler la bibliothèque et convertir un maillage glTF avec la CLI.
section: Manuel
parent: overview
order: 10
sourceRevision: 7
previous: overview
next: integration
---

## Prérequis {#requirements}

- CMake 3.24 ou ultérieur et un compilateur compatible C++20.
- Python 3 pour les scripts. Les presets Windows ciblent Visual Studio 2022 x64.
- Ninja pour les presets `portable`, ou un générateur CMake adapté à la plateforme.
- **CySkalyr 0.11.1** et **CySokl 0.3.1**, installés comme paquets CMake. Sans
  `CMAKE_PREFIX_PATH`, la compilation cherche dans les préfixes d’installation
  des dépôts voisins `CySkalyr/` et `CySokl/` (`build/install`,
  `build/install-linux`, ou leurs variantes `-shared` avec
  `CYPRISME_CYSKALYR_SHARED=ON`).

meshoptimizer et cgltf sont inclus dans `third_party/`. Le SDK de traçage est
trouvé ou récupéré pendant la configuration ; consulter les [prérequis du traçage](doc:tracing#enable). Avec MSVC, les
compilations Debug et AddressSanitizer demandent des variantes Debug ou ASan de
CySkalyr et CySokl : les scripts d’aide les construisent dans `build/deps/` avec
`scripts/build_deps.py`. Node.js n’est nécessaire ni
pour utiliser la bibliothèque ni pour lire ce manuel. La configuration refuse
la cible ARM64EC.

## Compiler les sources {#build}

```sh
git clone https://github.com/MrMybal/Cyprism.git
cd Cyprism
python scripts/build.py --tests --examples
```

Le script utilise `build/default`. Avec le générateur Visual Studio, les
exécutables sont dans `build/default/Release/` ; les générateurs à configuration
unique les placent directement dans `build/default/`.

Pour employer les presets Windows explicitement :

```sh
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --test-dir build/windows-x64-tests -C Release --output-on-failure
```

## Convertir un maillage {#convert}

Utiliser un fichier glTF 2.0 ou GLB avec ses éventuels buffers externes.
L’importeur le convertit une seule fois du repère glTF (mètres, +Y vers le haut)
vers celui de Cyngine (centimètres, +Z vers le haut). Les commandes suivantes supposent que le dossier de la CLI est dans `PATH` ; sinon,
indiquer le chemin complet de l’exécutable.

```sh
cyprisme_cli cook model.glb model.cyprisme --dag --proxies --quant 16
cyprisme_cli inspect model.cyprisme
cyprisme_cli validate model.cyprisme
cyprisme_cli dump-debug model.cyprisme meshlets.glb --mode meshlets
```

La préparation indique les nombres de meshlets, triangles et pages. L’inspection
affiche la version du format, les volumes englobants, les matériaux et le DAG.
La validation affiche `VALID` lorsque le hash du contenu et la géométrie décodée
passent ses contrôles. Le GLB de diagnostic est reconverti dans le repère glTF :
l’ouvrir dans un lecteur compatible pour examiner la géométrie colorisée.

## Choisir les options {#options}

| Option | Signification |
| --- | --- |
| `--max-verts N` | Nombre maximal de sommets par meshlet ; 64 par défaut. |
| `--max-tris N` | Nombre maximal de triangles par meshlet ; 64 par défaut. |
| `--quant 16\|21\|32` | Positions UNORM16, UNORM21 ou flottantes ; 16 par défaut. |
| `--dag` | Construire le DAG de clusters virtualisé. |
| `--proxies` | Construire les proxies de collision et de visibilité. |
| `dump-debug --mode meshlets\|lod\|collision\|visibility` | Choisir la géométrie à examiner ; sortie OBJ ou GLB. |

La compilation active glTF par défaut. Avec `CYPRISME_BUILD_GLTF=OFF`, la
préparation par CLI et l’export de diagnostic GLB sont indisponibles. Consulter
le [dépannage](doc:troubleshooting).
