---
id: cooking
title: Préparer des maillages et des lots
description: Transformer les entrées RawMesh en fichiers compressés déterministes.
section: Manuel
parent: overview
order: 30
sourceRevision: 2
---

## Préparer les entrées {#input}

Utiliser `RawMesh` de `<cyprisme/cook/MeshCleaner.h>` ou importer glTF avec
`<cyprisme/io/GltfImporter.h>`. Fournir les indices des triangles et les
positions locales au maillage, dans le repère de Cyngine et en centimètres ;
l’importeur glTF convertit lui-même depuis le repère glTF. Une face avant
vérifie : `cross(b - a, c - a)` sort de la surface. Conserver les affectations de matériaux et les
indicateurs de surface pour la géométrie de collision ou de visibilité.

Le préparateur nettoie les entrées invalides et dégénérées, construit les
meshlets et peut construire le DAG de clusters, les proxies et les métadonnées
de ray tracing. Les positions utilisent UNORM16 par défaut ; choisir UNORM21
pour davantage de précision ou Float32 si nécessaire.

## Préparer et écrire {#write}

Cet exemple crée un triangle et l’enregistre sur disque :

```cpp
#include <cyprisme/cook/Cooker.h>
#include <cyprisme/cook/Writer.h>

int main() {
    cyprisme::RawMesh raw{};
    raw.positions = {{0, 0, 0}, {100, 0, 0}, {0, 100, 0}}; // cm, face vers +Z
    raw.indices = {0, 1, 2};
    cyprisme::CookSettings settings{};
    settings.buildClusterDag = true;
    auto cooked = cyprisme::cookMesh(raw, settings);
    if (!cooked) return 1;
    auto status = cyprisme::writeCyprismeToFile(cooked.value().asset, "triangle.cyprisme");
    return status ? 0 : 2;
}
```

Lier `Cyprisme::Cook`. Vérifier chaque `Result<T>` avant d’appeler `value()` ;
consulter `status().message` et `code()` en cas d’échec. Utiliser
`writeCyprismeToMemory` si le consommateur gère le stockage. Des entrées et
réglages identiques produisent une sortie sérialisée identique dans le périmètre
du pipeline déterministe pris en charge.

## Configurer la sortie {#settings}

`CookSettings` contrôle le nettoyage, les limites des meshlets, la quantification
des positions, les positions dynamiques et la taille des pages. La taille cible
est de 128 Kio par défaut. `buildClusterDag`, `buildCollisionProxy` et
`buildVisibilityProxy` valent false par défaut ; les activer selon le parcours
visé. Les métadonnées de ray tracing sont activées par défaut. La préparation
squelettique et les micromaps d’opacité disposent de constructeurs publics
dédiés ; la CLI n’expose pas tous leurs réglages.

## Traiter des fichiers indépendants {#batches}

Inclure `<cyprisme/cook/BatchCooker.h>` et appeler `cookMeshBatch(inputs,
settings, batchOptions)`. `BatchCookOptions::workerThreads` vaut 0 pour le
choix automatique ou 1 pour une exécution séquentielle. Les résultats conservent
l’ordre des entrées ; vérifier le `status` de chaque élément avant d’utiliser
son champ `cooked`. Le nombre de threads ne change pas la sortie sérialisée visée.

Le fichier `examples/CookAndInspect.cpp` du dépôt contient un exemple complet
de maillage procédural. Continuer avec la [lecture et le streaming](doc:streaming).
