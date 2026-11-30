---
id: conventions
title: Coordonnées et indicateurs de surface
description: Préserver la précision, les dispositions partagées et la sémantique d’extraction.
section: Référence
parent: overview
order: 60
sourceRevision: 2
---

## Système de coordonnées {#coordinates}

Utiliser le repère de Cyngine, commun à toutes ses bibliothèques : +X vers
l’avant, +Y vers la droite, +Z vers le haut, main gauche, et des **centimètres**.
Une face avant vérifie que `cross(b - a, c - a)` sort de la surface (sens
horaire vu de face, comme Direct3D). Les matrices sont des `cyskalyr::Mat4` et
`cyskalyr::DMat4`, stockées par colonnes, avec la translation dans la dernière
colonne.

Toutes les longueurs de l’API sont en centimètres : positions, volumes
englobants, erreurs géométriques, tolérances de soudure et étendues de
quantification. Les tolérances relatives, comme les erreurs cibles des proxies,
n’ont pas d’unité. Les données glTF sont converties une seule fois, à l’import,
avec `cyskalyr::kGltfFrame` ; un `RawMesh` construit à la main doit déjà être
dans le repère de Cyngine.

## Grands mondes {#large-worlds}

Conserver les positions locales du maillage en `cyskalyr::Vec3` flottants. Les
positions et transformations monde sont en f64 (`cyskalyr::DVec3`,
`cyskalyr::DMat4`). Employer `cyskalyr::toCameraRelative` pour soustraire les
positions en f64 avant d’arrondir une seule fois le décalage en f32.
`cyskalyr::SectorCoord` désigne des secteurs de 65 536 cm par trois entiers de
64 bits, pour le streaming et les cartes spatiales. Le décalage f32 garde une
précision qui dépend de la distance : garder l’origine près de la caméra.

## Calcul flottant et SIMD {#simd}

Ne pas activer globalement `-march=native`, `-ffast-math` ou `/fp:fast`. La
compilation utilise `/fp:strict` avec MSVC et `-ffp-contract=off` avec GCC/Clang.
Les calculs utilisent les fonctions exactes de CySkalyr : les résultats sont
identiques au bit près sur toutes les machines prises en charge. Le refit
dynamique utilise les kernels par lots de CySkalyr, qui choisit leur jeu
d’instructions (`cysokl::setMaxCpuBackend` le plafonne). Le culling des
meshlets garde les kernels de Cyprisme, compilés dans des unités distinctes et
sélectionnés après vérification des capacités du processeur et du système :
Scalar, SSE2, AVX2, AVX-512, NEON et SVE optionnel, selon la cible. Les
désactiver avec `CYPRISME_ENABLE_SIMD=OFF` si nécessaire.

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
