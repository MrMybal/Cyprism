<table width="100%">
  <tr>
    <td width="300" align="left" valign="top">
      <a href="Documentation/Documentation.html#/fr/overview">Manuel hors ligne</a><br>
      <a href="https://github.com/MrMybal/Cyprism">Dépôt</a><br>
      <a href="https://github.com/MrMybal/Cyprism/issues">Problèmes</a><br><br>
      <sub>README</sub><br>
      <a href="README.md">English</a> · <a href="README.fr.md">Français</a>
    </td>
    <td width="400" align="center" valign="middle">
      <strong>Cyprisme</strong><br><sub>C++20 · Géométrie 3D</sub>
    </td>
    <td width="300" align="right" valign="top">
      <p><sub>Licence de la bibliothèque</sub><br><a href="LICENSE"><strong>MIT</strong></a></p>
      <p><sub>Version</sub><br><a href="VERSION.fr.md"><strong>0.9.0</strong></a><br><strong>Distribution des sources</strong></p>
      <p><a href="https://github.com/MrMybal/Cyprism/archive/refs/heads/main.zip"><strong>Télécharger les sources</strong></a><br><sub>CMake · C++20</sub></p>
    </td>
  </tr>
</table>

<h1 align="center">Cyprisme</h1>

Une bibliothèque de géométrie C++20 autonome pour les développeurs de moteurs
de rendu, de moteurs et d’outils. Préparer des fichiers compressés depuis des
maillages triangulés, charger les LOD des meshlets à la demande et extraire la
géométrie pour le rendu, les collisions et la visibilité.

> **0.9.0 · Distribution des sources**
>
> Les fichiers actuels utilisent le format `.cyprisme` 2.0 (centimètres, +Z vers le haut) ;
> les fichiers au format 1.x doivent être préparés de nouveau depuis leur source. Consulter les
> [notes de version et limites documentées](VERSION.fr.md) et le
> [suivi des problèmes](https://github.com/MrMybal/Cyprism/issues) pour les erreurs
> reproductibles. Le lecteur du manuel utilise **CyDoc 0.2.0**.

## À propos de Cyprisme

Cyprisme sépare la préparation hors ligne de l’accès à la géométrie à l’exécution.
`Cyprisme::Cook` nettoie les maillages, crée les meshlets et les DAG de clusters
optionnels, construit les proxies et écrit des fichiers déterministes.
`Cyprisme::Runtime` les lit, sélectionne les coupes de LOD, charge les pages et
fournit la géométrie aux moteurs externes.

La bibliothèque appartient à l’écosystème Cyngine et s’intègre aussi de façon
autonome. Elle fournit des descripteurs de ray tracing indépendants des API et
des dispositions C++/Slang partagées ; l’hôte gère les ressources GPU et la
simulation physique.

## Fonctionnalités

- **DAG de clusters et streaming :** frontières de groupes verrouillées, sélection
  selon l’erreur projetée, pages compressées indépendamment et page racine 0 épinglée.
- **E/S asynchrones :** backends mémoire, fichier et mappage système, avec un worker
  ou une progression synchrone déterministe.
- **Préparation déterministe :** nettoyage, quantification, meshlets, données
  squelettiques, morphs, proxies et lots parallèles avec résultats ordonnés.
- **Repère de Cyngine et types de CySkalyr :** +X vers l’avant, +Y vers la droite,
  +Z vers le haut, main gauche, centimètres ; l’API utilise `cyskalyr::Vec3`, `Aabb`,
  `Sphere`, `Frustum`, `DMat4`.
- **Grands mondes :** transformations et positions monde en f64, avec la conversion
  relative à la caméra de CySkalyr et des secteurs de 65 536 cm.
- **Mêmes résultats partout :** calcul exact par défaut ; le refit utilise les kernels
  par lots de CySkalyr, le culling des kernels scalar, SSE2, AVX2, AVX-512, NEON ou SVE.
- **Consommateurs de géométrie :** extraction collision/visibilité, parcours de
  triangles, descripteurs BLAS/CLAS, micromaps d’opacité et recalcul des volumes animés.
- **glTF optionnel :** import glTF 2.0/GLB et export GLB de diagnostic colorisé.
  Activez `GltfImportOptions::eachMeshOnce` si votre application place les instances elle-même.
- **Maillages denses** — Les proxies de collision et de visibilité acceptent
  des ratios cibles jusqu’à `0.00001`. La limite d’erreur peut conserver davantage
  de triangles que prévu. Voir les [réglages des proxies](Documentation/Documentation.html#/fr/cooking/proxies).

---

## Installation

Compiler les sources avec **CMake 3.24+**, un **compilateur C++20** et **Python 3**
pour les scripts. Les presets Windows ciblent Visual Studio 2022 x64 ; les presets
portables utilisent Ninja. Les configurations CI couvrent Windows, Linux et macOS.
Un script Android ARM64 est fourni ; ARM64EC n’est pas pris en charge. Ces
configurations ne garantissent pas tous les compilateurs ou appareils.

Cyprisme repose sur deux bibliothèques Cyngine : **CySkalyr 0.12.1** (maths) et
**CySokl 0.4.0** (fondations), trouvées comme paquets CMake installés. Sans
`CMAKE_PREFIX_PATH`, la compilation utilise les préfixes d’installation des
dépôts voisins `CySkalyr/` et `CySokl/` (`build/install`, `build/install-linux`,
leurs variantes `-shared` avec `CYPRISME_CYSKALYR_SHARED=ON`). Ces préfixes
contiennent des bibliothèques Release : les compilations MSVC Debug et ASan
utilisent des variantes que `scripts/build_deps.py` construit dans `build/deps/`
(les scripts d’aide l’appellent eux-mêmes). meshoptimizer et cgltf sont
inclus et ne demandent aucun téléchargement. Le SDK de traçage est trouvé ou
récupéré comme décrit ci-dessous.
Télécharger ou cloner les sources, puis compiler la bibliothèque et la CLI
optionnelle.

Pour lire le manuel, extraire l’archive complète des sources et ouvrir
[`Documentation/Documentation.html`](Documentation/Documentation.html#/fr/overview).
Conserver `DocData/` à côté. La lecture ne nécessite ni serveur ni Node.js ; la
vue de fichiers GitHub affiche le code HTML sans exécuter le lecteur.

Le [traçage CyInsightLib](Documentation/Documentation.html#/fr/tracing) est contrôlé par `CYPRISME_TRACE` (OFF par défaut). En mode OFF, aucun SDK n’est nécessaire et rien n’est téléchargé. En mode ON, la configuration trouve un SDK installé ou récupère sa révision figée depuis le dépôt GitHub privé, ce qui nécessite votre accès Git habituel ou un SDK local/en cache. En mode ON, renseigner `CYPRISME_TRACE_FILE` pour capturer une commande CLI ou un exemple. Seul Cyprisme est instrumenté ; CySkalyr, CySokl et le code tiers restent inchangés.

## Sources, compilation et bibliothèques nécessaires

```sh
git clone https://github.com/MrMybal/Cyprism.git
cd Cyprism
python scripts/build.py --tests --examples
```

Le script compile dans `build/default`. Visual Studio place les exécutables dans
`build/default/Release/` ; les générateurs à configuration unique utilisent
`build/default/`.

<details>
<summary>Presets Windows, validation et installation</summary>

```sh
cmake --preset windows-x64-tests
cmake --build --preset windows-x64-tests
ctest --test-dir build/windows-x64-tests -C Release --output-on-failure

python scripts/validate.py --run-measurements
python scripts/verify_simd.py
cmake --install build/windows-x64-tests --config Release --prefix build/install
```

La validation compile les tests et exemples, vérifie les checksums des dépendances
et appelle `slangc` si disponible. La vérification SIMD compile les variantes SIMD
et scalar. Consulter les [instructions de validation](docs/Validation.md).

</details>

### Intégration CMake

```cmake
find_package(Cyprisme 0.9 CONFIG REQUIRED COMPONENTS Runtime)
target_link_libraries(MyApplication PRIVATE Cyprisme::Runtime)
```

Renseigner dans `CMAKE_PREFIX_PATH` les préfixes d’installation de Cyprisme,
CySkalyr et CySokl (dans la variante statique ou partagée utilisée pour compiler
Cyprisme), ou utiliser `add_subdirectory(external/Cyprism)` pour intégrer les
sources.

| Cible | Rôle |
| --- | --- |
| `Cyprisme::Runtime` | Lecture, décompression, sélection du DAG, streaming, refit, extraction et descripteurs de ray tracing ; lie CySkalyr publiquement. |
| `Cyprisme::Cook` | Préparation hors ligne, meshlets, DAG, données squelettiques, proxies, lots et sérialisation. |
| `Cyprisme::Gltf` | Import glTF/GLB et export de diagnostic GLB optionnels ; activés par défaut. |
| `Cyprisme::Cyprisme` | Interface globale combinant Runtime, Cook et Gltf lorsque ce dernier est activé. |
| `cyprisme_cli` | `cook`, `inspect`, `validate` et `dump-debug`. |

### Exemple en ligne de commande

Avec le dossier de la CLI dans `PATH` :

```sh
cyprisme_cli cook model.glb model.cyprisme --dag --proxies --quant 16
cyprisme_cli inspect model.cyprisme
cyprisme_cli validate model.cyprisme
cyprisme_cli dump-debug model.cyprisme meshlets.glb --mode meshlets
```

---

## Licence

Cyprisme utilise la [licence MIT](LICENSE), copyright © 2026 MrMybal CyberAlien.
Conserver les textes complets lors de la redistribution des composants.

| Bibliothèque · source | Licence · conditions | Utilisation / périmètre |
| --- | --- | --- |
| CySkalyr 0.12.1 | MIT | Mathématiques, repères, coordonnées des grands mondes et kernels par lots (paquet installé, non inclus). |
| CySokl 0.4.0 | MIT | Bibliothèque de fondations de CySkalyr (paquet installé, non incluse). |
| [CyInsightLib 0.1.1](https://github.com/MrMybal/CyInsightLib) | [MIT](third_party/licenses/CyInsightLib.LICENSE.txt) | Runtime partagé de traçage optionnel ; inutilisé en mode OFF. |
| [meshoptimizer 1.3](https://github.com/zeux/meshoptimizer) | [MIT](third_party/licenses/meshoptimizer.LICENSE.md) | Codecs du runtime et algorithmes de géométrie hors ligne. |
| [cgltf 1.15](https://github.com/jkuhlmann/cgltf) | [MIT](third_party/licenses/cgltf.LICENSE.txt) | Import glTF/GLB et export GLB optionnels. |
| [CyDoc 0.2.0](https://github.com/MrMybal/CyDoc) | [MIT](Documentation/DocData/licenses/cydoc.LICENSE.txt) | Lecteur hors ligne et génération du manuel. |
| [marked](https://github.com/markedjs/marked) | [MIT](Documentation/DocData/licenses/marked.LICENSE.txt) | Génération du manuel : compilation Markdown. |
| [PrismJS](https://github.com/PrismJS/prism) | [MIT](Documentation/DocData/licenses/prismjs.LICENSE.txt) | Génération du manuel : coloration syntaxique. |
| [esbuild](https://github.com/evanw/esbuild) | [MIT](Documentation/DocData/licenses/esbuild.LICENSE.txt) | Génération du manuel : assemblage. |

## Références et liens

- [Manuel français hors ligne](Documentation/Documentation.html#/fr/overview) · [English manual](Documentation/Documentation.html#/en/overview)
- [Architecture](docs/Architecture.md) · [Intégration des consommateurs](docs/ConsumerHandoff.md)
- [Format binaire 2.0](docs/BinaryFormat.md) · [Coordonnées et conventions](docs/Conventions.md)
- [Manifeste des licences](docs/Licensing.md) · [Versions des composants du manuel](Documentation/DocData/licenses/README.md)
- [Historique des versions](VERSION.fr.md) · [Feuille de route](docs/Roadmap.md)
- [Dépôt source](https://github.com/MrMybal/Cyprism) · [Suivi des problèmes](https://github.com/MrMybal/Cyprism/issues)
