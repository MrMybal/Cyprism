---
id: licensing
title: License and components
description: Locate the application and dependency license texts.
section: Reference
parent: overview
order: 100
revision: 8
---

## Cyprisme license {#application}

Cyprisme is distributed under the MIT License, copyright 2026 MrMybal
CyberAlien. Keep the full `LICENSE` text supplied with the source and installed
package. The permission and warranty terms are defined by that text.

## C++ components {#cpp}

| Component | License | Use |
| --- | --- | --- |
| CySkalyr 0.12.1 | MIT | Mathematics, frames, large-world coordinates and batch kernels; installed package. |
| CySokl 0.3.1 | MIT | Foundation library of CySkalyr; installed package. |
| CyInsightLib 0.1.1 | MIT | Tracing SDK; shared runtime only with `CYPRISME_TRACE=ON`. |
| meshoptimizer 1.3 | MIT | Runtime codecs and offline geometry algorithms. |
| cgltf 1.15 | MIT | Optional glTF/GLB importer and GLB debug exporter. |

CySkalyr and CySokl are separate Cyngine libraries, by the same author, found
as installed packages; their license texts ship with them. The source includes
the other notices in `third_party/licenses/` and pins upstream
commits and file checksums in `third_party/manifest.json`. The installed package
includes the notices under `share/Cyprisme/licenses/` with default directories.
Retain upstream attributions when redistributing these components.

## Documentation components {#documentation}

The manual reader and generator use CyDoc 0.2.0 (MIT). Markdown compilation,
syntax highlighting and bundling use marked, PrismJS and esbuild (MIT) at build
time. Reader dependency notices and exact installed generator versions are
distributed alongside the manual under `DocData/licenses/`. These components
do not add a Node.js dependency to readers or to the C++ runtime.

The source [license manifest](https://github.com/MrMybal/Cyprism/blob/main/docs/Licensing.md)
provides links to the full notices. Component tables are indexes and do not
replace the license texts.
