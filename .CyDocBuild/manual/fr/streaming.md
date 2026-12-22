---
id: streaming
title: Lecture et chargement des pages
description: Sélectionner la géométrie résidente et intégrer le chargement asynchrone.
section: Manuel
parent: overview
order: 40
sourceRevision: 4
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
`readCyprismeFromFile` ne lit alors que les sections et les pages demandées : les
pages sont vérifiées avec leur propre empreinte, pas le fichier entier.
`inspectCyprismeHeader` lit l’en-tête et le répertoire depuis la mémoire sans
décoder la géométrie.

## Sélectionner et planifier {#selection}

`selectDagCut` dans `<cyprisme/runtime/DagSelector.h>` sélectionne une coupe
selon la vue, l’erreur projetée et les pages résidentes.
`DagViewParams::cameraLocalPos` est la caméra dans l’espace local du maillage,
en centimètres : la calculer depuis des positions monde f64 avec
`cyskalyr::toCameraRelative`. Réutiliser le stockage
`DagSelectionScratch` au lieu de l’allouer à chaque image.

Là où une page manque, les clusters plus grossiers qu’elle affine sont dessinés à
sa place : avec la seule page racine 0, qui reste épinglée, toute la surface est à
l’écran. La sélection remplit trois listes pour `PageStreamer::planFrame`, qui
produit un plan de chargement et d’éviction selon le budget mémoire :

- `requestedPages` : utiles et absentes ;
- `usedPages` : utiles et en mémoire, à ne pas retirer ;
- `pagePriorities` : l’erreur, en pixels, qui reste à l’écran sans chaque page. Avec
  elle, les plus grandes erreurs se chargent d’abord, et une vue qui demande plus
  que le budget garde ce qui compte le plus.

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
4. Ajouter une `PageLoadRequest` pour chaque page de `StreamPlan::pagesToLoad`, avec sa
   valeur de `loadPriorities`. Les priorités les plus hautes passent d’abord. Chaque
   page est prévue une fois et compte dans le budget dès cet instant.
5. Appeler `applyCompletions(streamer, asset, frameIndex)` côté application.
6. Appliquer les évictions prévues au stockage et à la résidence de l’application, puis arrêter le worker avant destruction.

Avec un exécuteur, le chargeur ne possède aucun thread : `post` reçoit au plus
`n` coureurs à la fois ; chacun décode une page, puis se remet à l’exécuteur tant
que des demandes attendent. `stopWorker()` attend les coureurs déjà confiés et
les threads du chargeur. Les demandes en attente restent dans la file :
`pumpOne()` ou un nouveau démarrage les prend.

Les demandes en attente et en cours sont dédupliquées. `cancelPending` retire
celles qui n’ont pas commencé. Employer `pollCompletions` si l’hôte doit
traiter lui-même le statut de chaque résultat : il appelle alors `markPageLoaded` ou
`markPageFailed` sur le `PageStreamer`. `StreamPlan::pagesToCancel` donne les pages en
route dont la vue n’a plus besoin ; appeler `markPageLoadCancelled` pour celles que
`cancelPending` a retirées.

Une page illisible est réessayée après 32 images, puis 64, jusqu’à 4096.
`PageStreamer::failedPages()` donne la page, la raison et le nombre d’essais, pour que
l’hôte le signale.

## Respecter la durée de vie des données {#ownership}

Le backend mémoire emprunte les octets source : les conserver pendant toutes
les lectures. Le backend mappé possède un mappage système et fournit des plages
en lecture seule ; le décodage crée toujours des données de page. Un backend
`IPageIoBackend` personnalisé doit rendre `readRange` sûr entre threads lors de
l’utilisation du worker. Synchroniser les modifications de l’asset et le rendu
dans l’application hôte.
