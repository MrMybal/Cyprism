---
id: api
title: Repères de l’API publique
description: Trouver les en-têtes, signatures, valeurs de retour et règles de propriété.
section: Référence
parent: overview
order: 80
sourceRevision: 1
kind: api
---

## Préparation et sérialisation {#cooking}

Les symboles suivants appartiennent à `namespace cyprisme`. Lier
`Cyprisme::Cook` pour préparer et écrire ; les types publics d’entrée et de
sortie sont déclarés dans les en-têtes correspondants.

```cpp
// <cyprisme/cook/Cooker.h>
Result<CookedResult> cookMesh(const RawMesh& input,
                              const CookSettings& settings = {});
// <cyprisme/cook/BatchCooker.h>
std::vector<BatchCookItemResult> cookMeshBatch(
    std::span<const RawMesh> inputs, const CookSettings& settings = {},
    const BatchCookOptions& batchOptions = {});
// <cyprisme/cook/Writer.h>
Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                            const WriteOptions& options = {});
Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                          const WriteOptions& options = {});
```

`cookMesh` renvoie l’asset et les statistiques de nettoyage. Chaque résultat
de lot conserve son indice d’entrée et son propre statut. Les fonctions
d’écriture sérialisent l’asset fourni vers des octets possédés ou un fichier.
Consulter le [guide de préparation](doc:cooking).

## Lecture {#reading}

Lier `Cyprisme::Runtime` et inclure `<cyprisme/runtime/Reader.h>` :

```cpp
Result<FileHeaderInfo> inspectCyprismeHeader(ByteSpan bytes);
Result<CyprismeAsset> readCyprismeFromMemory(ByteSpan bytes,
                                           const ReadOptions& options = {});
Result<CyprismeAsset> readCyprismeFromFile(std::string_view filePath,
                                         const ReadOptions& options = {});
```

Les lecteurs mémoire et fichier renvoient un asset qui possède les sections
demandées et les pages décodées. L’inspection d’en-tête renvoie les métadonnées
du répertoire. Le backend d’E/S mémoire asynchrone emprunte au contraire les
octets fournis ; consulter les [durées de vie du streaming](doc:streaming#ownership).

## Extraction {#extraction}

Inclure `<cyprisme/runtime/GeometryExtract.h>` :

```cpp
Result<ExtractedGeometry> extractCollisionSource(
    const CyprismeAsset& asset, const CollisionExtractOptions& options = {});
Result<ExtractedVisibilityGeometry> extractVisibilityGeometry(
    const CyprismeAsset& asset, const VisibilityExtractOptions& options = {});
```

Les options choisissent la source, le filtrage et la soudure. Les résultats
possèdent leurs tableaux extraits. `visitTriangles` offre une solution par
callback. Consulter les [consommateurs de géométrie](doc:geometry) pour les
en-têtes de ray tracing et de recalcul dynamique.

## Résultats et erreurs {#errors}

`Status` contient un `StatusCode` et un message. `Result<T>` contient une valeur
ou une erreur ; vérifier sa conversion booléenne avant d’accéder à `value()`.
`takeValue()` déplace une valeur réussie. `statusCodeName` fournit un nom de
code affichable. Les erreurs courantes incluent `InvalidArgument`, `EmptyInput`,
`IoError`, `CorruptData`, `ChecksumMismatch` et `UnsupportedVersion`.

Ces repères couvrent les points d’entrée usuels. Les en-têtes installés font
référence pour toutes les déclarations publiques et leurs arguments par défaut.
