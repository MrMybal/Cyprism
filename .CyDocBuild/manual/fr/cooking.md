---
id: cooking
title: Préparer des maillages et des lots
description: Transformer les entrées RawMesh en fichiers compressés déterministes.
section: Manuel
parent: overview
order: 30
sourceRevision: 5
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

Un maillage sans normales en reçoit : une arête plus vive que
`CleanSettings::normalCreaseAngleRadians` (60 degrés par défaut) reste vive, et ses
sommets sont séparés. Pi garde toutes les arêtes lisses.

## Importer les maillages glTF partagés {#instances}

Si 500 nœuds placent le même arbre, régler `GltfImportOptions::eachMeshOnce` sur
`true` et lire les transformations des nœuds dans l’application. L’importeur
renvoie une entrée dans `meshes` par maillage, dans l’ordre du fichier, y
compris les maillages sans référence. Les coordonnées restent en centimètres
dans le repère de Cyngine. L’importeur n’applique ni transformation de nœud
ni squelette. Si `mergeMeshes` est actif, `mergedMesh` réunit ces maillages
locaux une seule fois chacun.

Conserver la valeur par défaut `eachMeshOnce = false` pour l’import par nœud
ou pour l’animation par squelette.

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
du pipeline déterministe pris en charge. Un fichier est remplacé en entier : si
l’écriture échoue ou est interrompue, le précédent reste. Un asset lu en partie est
refusé, car son fichier perdrait le reste.

## Configurer la sortie {#settings}

`CookSettings` contrôle le nettoyage, les limites des meshlets, la quantification
des positions, les positions dynamiques et la taille des pages. La taille cible
est de 128 Kio par défaut. `buildClusterDag`, `buildCollisionProxy` et
`buildVisibilityProxy` valent false par défaut ; les activer selon le parcours
visé. Les métadonnées de ray tracing sont activées par défaut. La préparation
squelettique et les micromaps d’opacité disposent de constructeurs publics
dédiés ; la CLI n’expose pas tous leurs réglages.

## Simplifier les proxies denses {#proxies}

Pour la collision, activer `buildCollisionProxy` et définir
`collisionProxyTargetRatio` dans `CookSettings`. Pour la visibilité, utiliser
`buildVisibilityProxy` et `visibilityProxyTargetRatio`. Un ratio de `0.001`
vise 1 000 triangles par million de triangles admissibles.

Le générateur borne le ratio à `[0.00001, 1]`. Il peut conserver davantage
de triangles pour respecter `collisionProxyTargetError` ou
`visibilityProxyTargetError`, deux limites relatives à la taille du maillage.
Régénérer les proxies pour lesquels le ratio demandé était inférieur à
`0.05` pour profiter de la nouvelle limite.

## Traiter des fichiers indépendants {#batches}

Inclure `<cyprisme/cook/BatchCooker.h>` et appeler `cookMeshBatch(inputs,
settings, batchOptions)`. `BatchCookOptions::workerThreads` vaut 0 pour le
choix automatique ou 1 pour une exécution séquentielle. Les résultats conservent
l’ordre des entrées ; vérifier le `status` de chaque élément avant d’utiliser
son champ `cooked`. Le nombre de threads ne change pas la sortie sérialisée visée.

## Cuire sur le système de tâches de l’hôte {#jobs}

Les boucles parallèles d’une cuisson (nettoyage, découpage en meshlets, niveaux
du DAG, encodage des pages, maillages de remplacement) passent par un
`ICookJobs` de `<cyprisme/cook/CookJobs.h>`. Un moteur doté de son propre
système de tâches l’implémente et renseigne `CookSettings::jobs` (et
`WriteOptions::jobs` pour l’écriture ; un lot transmet les tâches de ses réglages
à chaque élément) : Cyprisme ne crée alors aucun thread. `laneCount()` indique
combien de tranches il vaut la peine de demander ; `run(slots, body)` appelle
`body(slot)` une fois par tranche et revient quand toutes sont finies. `run` est
aussi appelé depuis un `body` (les maillages de remplacement sont construits à
côté des meshlets, un lot exécute les boucles de chaque maillage dans la sienne) :
une implémentation doit alors progresser, par exemple en laissant le thread
appelant prendre lui-même des tranches.

Sans tâches, une cuisson ou un lot crée un seul `CookThreadPool` pour sa durée.
Garder un `CookThreadPool` en vie et le passer comme `jobs` réutilise ses threads
d’une cuisson à l’autre. `workerThreadCount` limite les tranches de chaque boucle
(0 : toutes les voies). Les octets cuits sont les mêmes avec et sans tâches,
quel que soit le nombre de voies.

Le fichier `examples/CookAndInspect.cpp` du dépôt contient un exemple complet
de maillage procédural. Continuer avec la [lecture et le streaming](doc:streaming).
