---
id: streaming
title: Lecture et chargement des pages
description: Sélectionner la géométrie résidente et intégrer le chargement asynchrone.
section: Manuel
parent: overview
order: 40
sourceRevision: 3
---

## Lire un fichier {#read}

```cpp
#include <cyprisme/runtime/Reader.h>

auto loaded = cyprisme::readCyprismeFromFile("model.cyprisme");
if (!loaded) {
    // Examiner loaded.status().message avant de rendre la main.
    return 1;
}
auto& asset = loaded.value();
```

La lecture par défaut vérifie le hash du contenu et charge toutes les pages.
Utiliser `ReadOptions::loadRootPageOnly = true` pour le streaming,
`skipShadingAttributes` pour ne lire que les positions ou `loadProxiesOnly`
pour un serveur qui utilise uniquement les proxies et certaines métadonnées.
`inspectCyprismeHeader` lit l’en-tête et le répertoire depuis la mémoire sans
décoder la géométrie.

## Sélectionner et planifier {#selection}

`selectDagCut` dans `<cyprisme/runtime/DagSelector.h>` sélectionne une coupe
selon la vue, l’erreur projetée et les pages résidentes.
`DagViewParams::cameraLocalPos` est la caméra dans l’espace local du maillage,
en centimètres : la calculer depuis des positions monde f64 avec
`cyskalyr::toCameraRelative`. Réutiliser le stockage
`DagSelectionScratch` au lieu de l’allouer à chaque image.
`PageStreamer::planFrame` produit un plan de chargement et d’éviction pour les
pages demandées selon le budget mémoire. La page racine 0 reste épinglée.

Pour un chargement synchrone depuis la mémoire,
`PageStreamer::applyPlanFromMemory` applique le plan. L’exemple
`examples/StreamingDagSimulation.cpp` montre la sélection et la résidence
des pages pour plusieurs positions successives de caméra.

## Charger de façon asynchrone {#async}

1. Créer un `MemoryPageIoBackend`, `FilePageIoBackend` ou `MappedFilePageIoBackend`.
2. Appeler `AsyncPageLoader::initialize(backend, asset)` avec les métadonnées.
3. Confier le décodage à l’`IPageExecutor` de l’hôte avec `startWorker(executor)` ou
   `startWorkers(executor, n)`, lancer les threads du chargeur avec `startWorker()` ou
   `startWorkers(n)`, ou appeler `pumpOne()` pour avancer de façon synchrone.
4. Ajouter des `PageLoadRequest` pour les identifiants demandés. Les priorités les plus hautes passent d’abord.
5. Appeler `applyCompletions(streamer, asset, frameIndex)` côté application.
6. Appliquer les évictions prévues au stockage et à la résidence de l’application, puis arrêter le worker avant destruction.

Avec un exécuteur, le chargeur ne possède aucun thread : `post` reçoit au plus
`n` coureurs à la fois ; chacun décode une page, puis se remet à l’exécuteur tant
que des demandes attendent. `stopWorker()` attend les coureurs déjà confiés et
les threads du chargeur. Les demandes en attente restent dans la file :
`pumpOne()` ou un nouveau démarrage les prend.

Les demandes en attente et en cours sont dédupliquées. `cancelPending` retire
celles qui n’ont pas commencé. Employer `pollCompletions` si l’hôte doit
traiter lui-même le statut de chaque résultat.

## Respecter la durée de vie des données {#ownership}

Le backend mémoire emprunte les octets source : les conserver pendant toutes
les lectures. Le backend mappé possède un mappage système et fournit des plages
en lecture seule ; le décodage crée toujours des données de page. Un backend
`IPageIoBackend` personnalisé doit rendre `readRange` sûr entre threads lors de
l’utilisation du worker. Synchroniser les modifications de l’asset et le rendu
dans l’application hôte.
