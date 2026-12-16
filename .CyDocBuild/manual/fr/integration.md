---
id: integration
title: Intégration avec CMake
description: Choisir les cibles et installer un paquet déplaçable pour une autre application.
section: Manuel
parent: overview
order: 20
sourceRevision: 11
---

## Choisir une cible {#targets}

| Cible | Rôle |
| --- | --- |
| `Cyprisme::Runtime` | Lecture, décompression, sélection du DAG, chargement des pages, volumes englobants, extraction et descripteurs de ray tracing ; lie CySkalyr publiquement. |
| `Cyprisme::Cook` | Nettoyage hors ligne, construction des meshlets et du DAG, proxies et écriture ; lie Runtime. |
| `Cyprisme::Gltf` | Import glTF/GLB et export de diagnostic optionnels ; lie Cook. |
| `Cyprisme::Cyprisme` | Interface globale combinant Runtime, Cook et Gltf lorsque ce dernier est activé. |

Runtime utilise CySkalyr et les codecs légers de meshoptimizer, et ne lie ni
les algorithmes de préparation ni cgltf. CySkalyr est une dépendance publique :
ses en-têtes et ses types font partie de l’API de Cyprisme. Le choisir pour un moteur de rendu à
l’exécution, un consommateur physique ou un serveur. Toutes les cibles exigent C++20.

## Intégrer les sources {#source}

```cmake
add_subdirectory(external/Cyprism)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

Inclure les en-têtes publics depuis `cyprisme/`, par exemple
`#include <cyprisme/runtime/Reader.h>`. Lier la cible globale pour utiliser
`<cyprisme/Cyprisme.h>` avec l’importeur optionnel.

## Installer et utiliser le paquet {#package}

Après compilation, choisir un préfixe d’installation :

```sh
cmake --install build/default --config Release --prefix build/install
```

Configurer le consommateur avec, dans `CMAKE_PREFIX_PATH`, les préfixes
d’installation absolus de Cyprisme, CySkalyr 0.12.1 et CySokl 0.4.0, dans la
variante (statique ou partagée) utilisée pour compiler Cyprisme, puis :

```cmake
find_package(Cyprisme 0.8 CONFIG REQUIRED COMPONENTS Runtime)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

Le paquet exporte `Cyprisme_INCLUDE_DIR`, `Cyprisme_SHARED_HEADERS_DIR` et
`Cyprisme_SHADERS_DIR`. Les shaders installés sont dans le sous-dossier
`cyprisme/` de ce dernier. Avec MSVC, installer Debug séparément si le
consommateur utilise `/MDd` ; les bibliothèques correspondantes ont le suffixe `d`.

L’installation copie aussi le manuel généré dans
`share/Cyprisme/Documentation/` avec le dossier de données par défaut.
Distribuer ce dossier complet pour conserver la lecture locale.

## Configurer les fonctions {#features}

| Option CMake | Défaut | Effet |
| --- | --- | --- |
| `CYPRISME_TRACE` | OFF | [Instrumentation CyInsightLib](doc:tracing) ; un runtime partagé en mode ON. |
| `CYPRISME_BUILD_GLTF` | ON | Importeur et exporteur GLB. |
| `CYPRISME_BUILD_CLI` | ON | Exécutable en ligne de commande. |
| `CYPRISME_BUILD_TESTS` | OFF | Exécutables de contrats et de régression. |
| `CYPRISME_BUILD_EXAMPLES` | OFF | Quatre exemples d’intégration. |
| `CYPRISME_BUILD_MEASUREMENTS` | OFF | Exécutable de mesure sur données procédurales. |
| `CYPRISME_CYSKALYR_SHARED` | OFF | Lier CySkalyr et CySokl partagés au lieu des bibliothèques statiques. |
| `CYPRISME_CYSKALYR_PREFIX` | vide | Un préfixe d’installation contenant à la fois CySkalyr et CySokl. |
| `CYPRISME_ENABLE_SIMD` | ON | Kernels de culling selon l’architecture et dispatch au runtime. |
| `CYPRISME_ENABLE_AVX512` | ON | Kernels x64 AVX-512 optionnels. |
| `CYPRISME_ENABLE_SVE` | ON | Kernels SVE ARM64 Linux/Android optionnels. |
| `CYPRISME_SANITIZE_ADDRESS` | OFF | Sanitizer d’adresses ; également UBSan avec GCC/Clang. |

L’intégration GPU et la compilation Slang relèvent du consommateur.
La bibliothèque fournit les dispositions partagées et les shaders de calcul
de référence, sans lier d’API graphique.
