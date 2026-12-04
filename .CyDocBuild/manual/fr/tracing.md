---
id: tracing
title: Mesurer et déboguer avec CyInsightLib
description: Capturer les opérations et workers de Cyprisme dans la session commune de l’application.
section: Manuel
parent: overview
order: 85
sourceRevision: 3
---

## Activer l’instrumentation {#enable}

`CYPRISME_TRACE` vaut OFF par défaut et ne dépend ni de l’optimisation ni du choix
Debug/Release. ON instrumente les implémentations Runtime, Cook et Gltf de
Cyprisme. CySkalyr, CySokl et les composants tiers ne sont pas instrumentés.

```sh
cmake -S . -B build/trace -DCMAKE_BUILD_TYPE=Release -DCYPRISME_TRACE=ON -DCYPRISME_BUILD_EXAMPLES=ON
cmake --build build/trace --config Release
```

Avec le traçage OFF, le réglage par défaut, Cyprisme retire les macros avec son
propre en-tête : CMake ne cherche pas CyInsightLib et ne télécharge rien.

Avec le traçage ON, CMake réutilise une cible `CyInsightLib::Headers` existante
ou un paquet CyInsightLib 0.1.1 installé. Sinon, il récupère le dépôt GitHub
privé à la révision `bc844721f2c1be0d037cc506be4f7d0d921329a4`, ce qui nécessite
l’accès GitHub via le gestionnaire d’identifiants Git habituel. Garder les
identifiants hors de CMake et des URL. Pour une compilation tracée hors ligne,
renseigner `FETCHCONTENT_SOURCE_DIR_CYINSIGHTLIB` avec une copie des sources à
cette révision.

## Capturer une commande ou un exemple {#capture}

Dans une compilation ON, renseigner `CYPRISME_TRACE_FILE` avec un chemin de
capture accessible en écriture. La CLI, les quatre exemples, les mesures et le
contrôle de performance possèdent leurs sessions. Sans cette variable, ils ne
démarrent pas de capture. Un fichier existant au chemin choisi est remplacé ;
utiliser des chemins différents pour des processus simultanés.

PowerShell, depuis le dossier du projet :

```powershell
$env:CYPRISME_TRACE_FILE = "$PWD/build/trace/cook.cytrace"
& ./build/trace/Release/cyprisme_example_CookAndInspect.exe
Remove-Item Env:\CYPRISME_TRACE_FILE
```

Avec une compilation Unix à configuration unique :

```sh
CYPRISME_TRACE_FILE=build/trace/cook.cytrace ./build/trace/cyprisme_example_CookAndInspect
```

Utiliser la même variable avec `cyprisme_cli cook`, `inspect`, `validate` ou
`dump-debug`. Un échec de démarrage de capture est signalé sur stderr et
n’empêche pas l’opération de géométrie demandée. Une compilation OFF ignore
la variable, ne crée aucune capture et ne dépend pas du runtime CyInsightLib.

## Lire les mesures {#measurements}

Les noms commencent par `Cyprisme.`. Les durées couvrent préparation, nettoyage,
meshlets, construction du DAG, pages, sérialisation, import/export glTF,
lecture, tâches de streaming, sélection du DAG, culling par lots, refit et
extraction. L’exemple de streaming émet une frame par étape de caméra ; la CLI
identifie sa commande comme frame 0. Les workers de streaming et de proxies
possèdent leurs noms de thread.

Les jauges indiquent les triangles d’entrée, les meshlets et pages produits,
la taille des lots, les pages demandées et les octets résidents au moment de la
planification. Les compteurs suivent les chargements de pages réussis ou échoués.
Les échecs de nettoyage et de chargement émettent des logs d’avertissement.
Les portées entourent les opérations, pas chaque sommet ou triangle.

## Laisser l’application posséder la session {#host}

Les bibliothèques Cyprisme ne démarrent jamais de session, ne choisissent pas
de fichier et n’arrêtent pas la session de l’hôte. Lier un runtime partagé
commun et le démarrer dans l’exécutable :

```cmake
set(CYPRISME_TRACE ON CACHE BOOL "Enable Cyprisme tracing")
add_subdirectory(external/Cyprism)
add_executable(MyApp main.cpp)
target_link_libraries(MyApp PRIVATE Cyprisme::Cook CyInsightLib::CyInsightLib)
```

Inclure `<CyInsightLib/CyInsight.hpp>` dans l’hôte, créer une `cyi::Session` et
appeler `Start(config, error)` avant d’utiliser Cyprisme. Une chaîne vide dans
`config.file` conserve uniquement le direct. Lire les temps avec `session.Read()`
hors du travail mesuré. Fermer les portées et rejoindre les producteurs,
notamment avec `AsyncPageLoader::stopWorker()`, avant `Stop()` ou le déchargement
des modules. Un échec de capture ne doit pas arrêter l’application. Ne pas gérer
la session dans `DllMain` ni dans un destructeur statique de bibliothèque.

Toutes les DLL et plugins instrumentés doivent résoudre le même runtime partagé.
Sous Windows, les exécutables fournis le copient à côté de leurs binaires. Si
vous intégrez Cyprisme, votre exécutable doit déployer cette unique DLL. Pour un
paquet instrumenté installé, `find_package(Cyprisme ...)` trouve aussi
CyInsightLib ; le paquet du SDK récupéré est installé avec Cyprisme. Un SDK déjà
installé séparément doit rester accessible via `CMAKE_PREFIX_PATH`. Faire
correspondre compilateur, architecture et ABI du runtime C/C++.

Recompiler avec `CYPRISME_TRACE=OFF` pour retirer l’instrumentation des binaires.
Le paquet installé OFF ne nécessite pas CyInsightLib.
