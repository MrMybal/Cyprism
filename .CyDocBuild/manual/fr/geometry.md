---
id: geometry
title: Extraction et ray tracing
description: Alimenter les consommateurs de collision, visibilité et ray tracing sans coupler leurs API.
section: Manuel
parent: overview
order: 50
sourceRevision: 2
---

## Extraire la géométrie de collision {#collision}

Inclure `<cyprisme/runtime/GeometryExtract.h>` et appeler
`extractCollisionSource(asset, options)`. Le mode par défaut utilise le LOD0 ;
`CollisionSourceMode` permet aussi une erreur cible du DAG, un budget de
triangles ou un proxy de collision préparé. Les options contrôlent la soudure
des coutures, le repli si le proxy manque et les positions monde optionnelles
en f64 (`cyskalyr::DVec3`) avec une transformation `cyskalyr::DMat4`. Les
longueurs des options (erreur géométrique, tolérance de soudure) sont en
centimètres.

Le résultat contient positions, indices, matériaux par triangle, indicateurs de
surface et plages de sous-maillages. Le fournir au constructeur de maillage de
collision ou de BVH de l’hôte. Cyprisme n’effectue ni simulation physique ni
préparation d’enveloppes convexes.

## Extraire la géométrie de visibilité {#visibility}

`extractVisibilityGeometry` sélectionne le LOD0 exact du rendu, un niveau du DAG
ou un proxy de visibilité. UV0 est fourni sélectivement pour les triangles
alpha-testés lorsque demandé. Le consommateur évalue l’opacité et effectue la
requête de visibilité. Utiliser les matériaux et indicateurs pour distinguer
surfaces opaques et masquées.

`visitTriangles(asset, options, callback)` parcourt les triangles sans assembler
un maillage intermédiaire. L’exemple complet se trouve dans
`examples/ExtractForCollisionAndVisibility.cpp`.

## Préparer les descripteurs de ray tracing {#ray-tracing}

`<cyprisme/rt/AccelerationDesc.h>` expose `buildBlasBuildDesc`,
`buildClusterGroupBlasDescs`, `buildClusterAccelerationDescs` et
`buildDynamicBlasRefitDesc`. Ils décrivent la géométrie et les besoins de mise
à jour ; le moteur de rendu les traduit vers son API graphique et construit les
structures d’accélération GPU.

`<cyprisme/cook/OmmBuilder.h>` construit les micromaps d’opacité depuis la
géométrie nettoyée et les vues des textures alpha des matériaux.
`<cyprisme/rt/OpacityMicromap.h>` expose `buildOmmBuildDesc` pour les fichiers
contenant la section OMM optionnelle. Conserver les textures alpha pendant la
préparation. La prise en charge de l’API et le transfert GPU relèvent de l’hôte.

## Actualiser les volumes animés {#dynamic}

Utiliser le préparateur squelettique pour les influences des os et les enveloppes
conservatrices, puis `refitMeshletBounds` et `cullMeshletsBatch` au runtime sur
la géométrie modifiée. Le refit utilise le kernel par lots de CySkalyr, un appel
par page, avec les mêmes résultats sur toutes les machines ; l’appeler sans
`CpuBackend` (l’ancienne surcharge est dépréciée et disparaît en 0.5.0).
Réserver le scratch une fois avec `DynamicRefitScratch::reserveForPage` pour la
plus grande page afin d’éviter les allocations.
`examples/SkeletalBoundsRefit.cpp` montre le recalcul CPU.
Les shaders Slang de référence couvrent culling, skinning et refit ; le moteur
de rendu intègre leur lancement et leurs liaisons de ressources.
