---
id: conventions
title: Coordonnées et indicateurs de surface
description: Préserver la précision, les dispositions partagées et la sémantique d’extraction.
section: Référence
parent: overview
order: 60
sourceRevision: 1
---

## Système de coordonnées {#coordinates}

Utiliser les mètres, un repère droit avec Y vertical et des faces avant
antihoraires, comme glTF. Les matrices sont stockées par colonnes :
`m[col * 4 + row]`, avec la translation dans `m[12..14]`.

Conserver les positions locales du maillage en `Vec3` flottants. `WorldPos`
utilise trois doubles ; `SectorCoord` combine trois indices de secteur sur
64 bits et un `Vec3d` local, avec des secteurs de 1 000 000 mètres par défaut.
Employer `toCameraRelative` pour soustraire les positions en double précision
avant de convertir le décalage en flottants. Les secteurs étendent la portée
du monde, mais le décalage flottant garde une précision dépendante de la distance.

## Calcul flottant et SIMD {#simd}

Ne pas activer globalement `-march=native`, `-ffast-math` ou `/fp:fast`. La
compilation utilise `/fp:strict` avec MSVC et `-ffp-contract=off` avec GCC/Clang.
Les kernels sont compilés dans des unités distinctes et sélectionnés après
vérification des capacités du processeur et du système. Les chemins Scalar,
SSE2, AVX2, AVX-512, NEON et SVE optionnel dépendent de l’architecture cible.
Désactiver SIMD avec `CYPRISME_ENABLE_SIMD=OFF` si nécessaire.

## Structures GPU partagées {#layouts}

Les en-têtes `cyprisme/shared/` définissent les dispositions C++/Slang partagées.
Respecter leurs alignements, tailles et offsets ; plusieurs structures exigent
un alignement de 16 octets. Inclure `cyprisme/CyprismeShared.slang` depuis le
dossier de shaders installé pour intégrer Slang. Utiliser les déclarations
fournies plutôt que reconstruire des dispositions apparemment équivalentes.

## Indicateurs de surface {#flags}

| Indicateur | Signification pour le consommateur |
| --- | --- |
| `BlocksCollision` | Inclure dans l’extraction de collision sauf si `RenderOnly` est également présent. |
| `BlocksVisibility` | Inclure dans l’extraction de visibilité et les proxies. |
| `AlphaTested` / `AlphaMasked` | Alias de géométrie masquée ; demander UV0 sélectivement pour évaluer l’opacité en visibilité. |
| `RenderOnly` | Exclure la géométrie décorative des collisions. |

Préserver ces indicateurs et les matériaux lors de la fusion ou de la
simplification des maillages. La géométrie opaque n’a pas besoin des UV de test alpha.
