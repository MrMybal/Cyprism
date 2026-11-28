---
id: licensing
title: Licence et composants
description: Retrouver les textes de licence du logiciel et des dépendances.
section: Référence
parent: overview
order: 100
sourceRevision: 1
---

## Licence de Cyprisme {#application}

Cyprisme est distribué sous licence MIT, copyright 2026 MrMybal CyberAlien.
Conserver le texte `LICENSE` complet fourni avec les sources et le paquet
installé. Ce texte définit les autorisations et l’absence de garantie.

## Composants C++ {#cpp}

| Composant | Licence | Utilisation |
| --- | --- | --- |
| meshoptimizer 1.3 | MIT | Codecs du runtime et algorithmes de géométrie hors ligne. |
| cgltf 1.15 | MIT | Importeur glTF/GLB et exporteur de diagnostic GLB optionnels. |

Les sources incluent les notices dans `third_party/licenses/` et fixent les
commits amont et checksums des fichiers dans `third_party/manifest.json`.
Le paquet installé inclut ces notices dans `share/Cyprisme/licenses/` avec les
dossiers par défaut. Conserver les attributions amont lors de la redistribution.

## Composants de documentation {#documentation}

Le lecteur et le générateur utilisent CyDoc 0.2.0 (MIT). La compilation Markdown,
la coloration syntaxique et l’assemblage utilisent marked, PrismJS et esbuild
(MIT) lors de la génération. Les notices des dépendances du lecteur et les
versions exactes des outils installés accompagnent le manuel dans
`DocData/licenses/`. Ces composants n’ajoutent aucune dépendance Node.js pour
les lecteurs ou le runtime C++.

Le [manifeste des licences](https://github.com/MrMybal/Cyprism/blob/main/docs/Licensing.md)
des sources donne accès aux notices complètes. Les tableaux sont des index et
ne remplacent pas les textes de licence.
