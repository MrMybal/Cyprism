---
id: binary-format
title: Format binaire 1.1
description: Comprendre l’en-tête, le répertoire des sections et les lectures partielles.
section: Référence
parent: overview
order: 70
sourceRevision: 1
---

## En-tête et répertoire {#header}

`.cyprisme` stocke les entiers multi-octets et flottants IEEE-754 en little-endian.
L’en-tête occupe 64 octets ; les sections et blocs de pages sont alignés sur
16 octets. Le remplissage est nul et l’ordre de sortie est canonique.

| Offset | Octets | Champ |
| --- | --- | --- |
| 0 | 8 | Signature `CYPRISME`. |
| 8 | 2 | Version majeure du format, 1. |
| 10 | 2 | Version mineure, 1 actuellement ; 0 pour le format 1.0. |
| 12 | 4 | Indicateurs du maillage. |
| 16 | 8 | XXH64 des octets de l’offset 64 à la fin du fichier. |
| 24 | 4 | Nombre de sections. |
| 28 | 4 | Offset du répertoire des sections, 64. |
| 32 | 8 | Taille totale du fichier. |
| 40 | 24 | Octets réservés nuls. |

Chaque entrée du répertoire occupe 24 octets : `u32 sectionType`, `u32 flags`,
`u64 offset`, `u64 size`. Préférer le lecteur public à une conversion directe
de la mémoire du fichier en structures natives.

## Sections {#sections}

| ID | Section | Rôle |
| --- | --- | --- |
| 1 | `MeshHeader` | Volumes englobants, quantification, limites des meshlets et sous-maillages. |
| 2 | `MaterialsAndSurfaceFlags` | Noms des matériaux, indicateurs, seuil alpha et tags. |
| 3 | `DagHierarchy` | Groupes de clusters et nœuds du DAG. |
| 4 | `StreamingPageTable` | Offsets, tailles, bornes de LOD et hashes des pages. |
| 5 | `StreamingPagesBlob` | Pages compressées indépendamment. |
| 6 | `SkeletalData` | Os, matrices de pose inverse et enveloppes. |
| 7 | `MorphTargets` | Deltas épars de positions et de normales. |
| 8 | `RtMetadata` | Repli ray tracing et plages de clusters. |
| 9 | `CollisionProxy` | Proxy de collision filtré optionnel. |
| 10 | `VisibilityProxy` | Proxy de visibilité optionnel et UV0 sélectifs. |
| 11 | `UserChunks` | Extensions opaques identifiées par FourCC. |
| 12 | `OpacityMicromaps` | États OMM et indices par triangle optionnels, ajoutés en 1.1. |

## Lectures partielles {#partial}

`ReadOptions` permet de lire seulement la page racine, les positions ou les
proxies. `readCyprismePageFromMemory` et `readCyprismePageFromFile` décodent
une page donnée. Le format 1.1 conserve la structure 1.0 et ajoute la section
OMM optionnelle. Le lecteur refuse une version majeure non prise en charge et
signale les erreurs de corruption et de checksum avec `Result<T>` ; les traiter
avant d’accéder à l’asset.
