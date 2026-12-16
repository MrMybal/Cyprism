---
id: api
title: Repères de l’API publique
description: Trouver les en-têtes, signatures, valeurs de retour et règles de propriété.
section: Référence
parent: overview
order: 80
sourceRevision: 4
kind: api
---

## Préparation et sérialisation {#cooking}

Les symboles suivants appartiennent à `namespace cyprisme`. Vecteurs, matrices
et volumes englobants sont les types de CySkalyr (`cyskalyr::Vec3`, `Mat4`,
`DMat4`, `DVec3`, `Aabb`, `Sphere`, `Frustum`, `NormalCone`), utilisés sans
alias. Lier `Cyprisme::Cook` pour préparer et écrire ; les types publics d’entrée et de
sortie sont déclarés dans les en-têtes correspondants.

```cpp
// <cyprisme/cook/Cooker.h>
Result<CookedResult> cookMesh(const RawMesh& input,
                              const CookSettings& settings = {});
// <cyprisme/cook/BatchCooker.h>
std::vector<BatchCookItemResult> cookMeshBatch(
    std::span<const RawMesh> inputs, const CookSettings& settings = {},
    const BatchCookOptions& batchOptions = {});
// <cyprisme/cook/CookJobs.h> : le système de tâches de l’hôte (CookSettings::jobs)
class ICookJobs {
public:
    virtual u32 laneCount() const noexcept = 0;
    virtual void run(u32 slots, const std::function<void(u32 slot)>& body) = 0;
};
class CookThreadPool final : public ICookJobs { explicit CookThreadPool(u32 lanes = 0); };
// <cyprisme/cook/Writer.h>
Result<std::vector<u8>> writeCyprismeToMemory(const CyprismeAsset& asset,
                                            const WriteOptions& options = {});
Status writeCyprismeToFile(const CyprismeAsset& asset, std::string_view filePath,
                          const WriteOptions& options = {});
```

`cookMesh` renvoie l’asset et les statistiques de nettoyage. Chaque résultat
de lot conserve son indice d’entrée et son propre statut. Les fonctions
d’écriture sérialisent l’asset fourni vers des octets possédés ou un fichier.
Une cuisson qui reçoit un `ICookJobs` ne crée aucun thread ; consulter
[le système de tâches de l’hôte](doc:cooking#jobs) et le
[guide de préparation](doc:cooking).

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

Un nom de fichier est en UTF-8 sur toutes les plateformes, Windows compris, pour les
lecteurs, les écrivains, les backends de pages et l’exportateur glTF de débogage.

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
en-têtes de ray tracing.

## Refit dynamique et culling {#dynamic}

Inclure `<cyprisme/runtime/DynamicRefit.h>` :

```cpp
void refitMeshletBounds(const MeshletPageData& page,
                        std::span<const cyskalyr::Vec3> deformedPositions,
                        std::span<gpu::GpuMeshletBounds> outBounds,
                        std::span<cyskalyr::Aabb> outAabbs,
                        DynamicRefitScratch& scratch,
                        bool recomputeNormalCones = false) noexcept;
void cullMeshletsBatch(std::span<const gpu::GpuMeshletBounds> bounds,
                       const cyskalyr::Frustum& frustum,
                       const cyskalyr::Vec3& cameraLocalPos, bool enableConeCull,
                       std::span<u8> outVisibleMask,
                       CpuBackend backend = CpuBackend::automatic) noexcept;
```

`refitMeshletBounds` ne prend plus de `CpuBackend` depuis la 0.5.0 : CySkalyr
choisit le jeu d’instructions. `cullMeshletsBatchCompact` écrit les indices
des meshlets visibles au lieu d’un masque.

## Résultats et erreurs {#errors}

`Status` contient un `StatusCode` et un message. `Result<T>` contient une valeur
ou une erreur ; vérifier sa conversion booléenne avant d’accéder à `value()`.
`takeValue()` déplace une valeur réussie. `statusCodeName` fournit un nom de
code affichable. Les erreurs courantes incluent `InvalidArgument`, `EmptyInput`,
`IoError`, `CorruptData`, `ChecksumMismatch` et `UnsupportedVersion` (un fichier
au format 1.x, à préparer de nouveau).

Un fichier endommagé ou hostile finit en `CorruptData`, même sans contrôle de l’empreinte du
contenu : aucun compte lu dans un fichier ne dimensionne quoi que ce soit avant d’être comparé
aux octets qui restent dans sa section, une page ne peut annoncer plus de sommets que ses
meshlets n’en adressent (256 chacun), et chaque référence de sommet et chaque coin de triangle
des meshlets est vérifié après le décodage d’une page.

Ces repères couvrent les points d’entrée usuels. Les en-têtes installés font
référence pour toutes les déclarations publiques et leurs arguments par défaut.
