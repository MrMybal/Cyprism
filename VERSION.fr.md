# Historique des versions de Cyprisme

## Non publiée

Version consacrée aux performances et à la correction (format `.cyprisme` 1.2 ; les fichiers 1.1
et 1.0 restent lisibles) :

- **Vitesse du runtime :** culling SIMD réécrit (AVX2/AVX-512 ~0,55 ns par meshlet), détection CPU
  mise en cache, recherche de pages en O(1), planificateur de streaming linéaire, décodage de pages
  sans copie, chargeur asynchrone multi-workers.
- **Parcours hiérarchique du DAG :** section optionnelle `DagTraversal` (ID 13) ; `selectDagCut`
  parcourt le DAG de haut en bas avec culling frustum des sous-arbres, pour la même sélection que le
  parcours plat (4M triangles : ×3,7 de près, ×81 de loin). Les plages et `parentError` de
  `GpuClusterGroup` sont maintenant renseignés.
- **Vitesse du cook :** passes linéaires, multithreading déterministe (sortie identique au bit près
  quel que soit le nombre de threads), meshlets LOD 0 en parallèle pour les gros sous-maillages,
  remap des sommets en une seule passe.
- **Morph targets :** deltas locaux aux pages (`MorphTargetPageRanges`, ID 14), appliqués avec
  `applyPageMorphTargets` ; auparavant ils visaient les mauvais sommets.
- **Opacity micromaps :** `buildOpacityMicromapsForBlas` produit les OMM dans l'ordre exact des
  triangles et des coins de la BLAS.
- **Import glTF :** `cgltf_validate`, contrôle des indices, accesseurs sparse, normales par
  l'inverse-transposée, miroirs (ordre des sommets et signe des tangentes), deltas de morph
  transformés, nœuds skinnés non transformés.
- **Culling :** les matériaux double-face ne sont jamais éliminés par le cône ; le refit peut
  recalculer des cônes de normales exacts.
- **Validation :** les tests NEON tournent sur du matériel ARM64 et ARMv7 ;
  `cyprisme_perf_guard` fait échouer la CI en cas de régression algorithmique de performance.
- **Parcours du DAG sur GPU :** `CyprismeDagTraversal.slang`, parcours de haut en bas par vagues
  (une dispatch indirecte par niveau de LOD, files de groupes en ping-pong, culling frustum des
  sous-arbres, demandes de pages).
- **Cônes au refit GPU :** `computeMeshletBoundsAndConeFromPositions` dans `CyprismeRefit.slang`.
- **Validation des shaders :** si slangc est présent, `cyprisme_gpu_shader_sim` compile les shaders
  en C++ et les compare au runtime CPU ; `validate.py` les compile en SPIR-V.
- **Tangentes en parallèle :** génération par composante indépendante (îlots UV), identique au bit
  près à un seul appel meshoptimizer (2M triangles / 2048 îlots : ×2).
- **Cônes de refit plus rapides :** plus de racine ni de division par triangle (coût -48 %).

## 0.3.0 (2026-11-28)

Version compatible avec les précédentes, consacrée au streaming, aux shaders GPU
et à la préparation par lots (format `.cyprisme` 1.1) :

- **E/S par mappage mémoire :** `MappedFilePageIoBackend`, avec `MapViewOfFile`
  sous Windows et `mmap` sur les systèmes POSIX, pour lire les pages via le cache
  du système dans `AsyncPageLoader`.
- **Shaders de calcul Slang de référence :** `CyprismeCulling.slang`,
  `CyprismeSkinning.slang` et `CyprismeRefit.slang`, installés dans le sous-dossier
  `cyprisme/` de `Cyprisme_SHADERS_DIR` pour les moteurs de rendu consommateurs.
- **Préparation multithread par lots :** `BatchCooker.h` et `cookMeshBatch`, avec
  résultats déterministes indépendants du nombre de threads.
- **Configuration CI :** `.github/workflows/ci.yml` pour Windows MSVC, Linux GCC
  avec ASan/UBSan et macOS ARM64.
- **Manuel bilingue :** documentation HTML hors ligne générée avec CyDoc 0.2.0,
  guides anglais/français, repères de l’API publique et installation avec le paquet CMake.

### Distribution et limites

Ce dépôt distribue les sources et le manuel généré. Compiler la bibliothèque C++
et la CLI avec CMake ; consulter [README.fr.md](README.fr.md). Les configurations
CI couvrent Windows, Linux et macOS ; Android ARM64 dispose d’un script.
Ces configurations ne prouvent pas la compatibilité avec tous les compilateurs
ou appareils. ARM64EC n’est explicitement pas pris en charge.

La création des ressources GPU, les commandes des API graphiques et la simulation
physique relèvent de l’hôte. Les shaders Slang de référence nécessitent un
compilateur adapté et une intégration au moteur de rendu. La quantification et
les coordonnées flottantes relatives à la caméra ont une précision finie.

Consulter le [suivi des problèmes](https://github.com/MrMybal/Cyprism/issues) et
le [guide de dépannage](Documentation/Documentation.html#/fr/troubleshooting).
Cet historique ne maintient pas de liste détaillée de tickets de bugs.

## 0.2.0 (2026-11-27)

Version fonctionnelle compatible avec les précédentes (format `.cyprisme` 1.1) :

- **Micromaps d’opacité :** `OmmBuilder.h` dans `Cyprisme::Cook`, avec
  meshoptimizer, et `OpacityMicromap.h` dans `Cyprisme::Runtime` pour les
  descripteurs indépendants des API. Section optionnelle `OpacityMicromaps`, ID 12.
- **Chargement asynchrone :** `AsyncPageLoader.h`, interface `IPageIoBackend`,
  backends mémoire et fichier, worker et progression déterministe `pumpOne()`,
  déduplication, annulation et intégration à `PageStreamer`.
- **Export GLB de diagnostic :** `GltfDebugExporter.h` avec `cgltf_write.h`,
  attributs `POSITION` et `COLOR_0`, intégré à `cyprisme_cli dump-debug`.
- **Kernels ARM64 SVE :** `Sve.cpp`, opérations vectorielles de volumes et de
  culling, activées par `CYPRISME_ENABLE_SVE`.

## 0.1.0 (2026-11-27)

Première implémentation de l’architecture Cyprisme v1 :

- **Cœur et SIMD :** cibles statiques C++20 `Runtime`, `Cook`, `Gltf` et interface
  globale, hash XXH64 déterministe, `Status`/`Result<T>`, `LinearArena`, dispatch
  scalar/SSE2/AVX2/AVX-512/NEON, meshoptimizer 1.3 et cgltf 1.15 inclus.
- **Mathématiques et quantification :** coordonnées LWC et par secteurs, volumes
  englobants, frustums, positions sur 16/21 bits, normales et tangentes
  octaédriques SNORM16, UV FP16/UNORM16, poids de skinning à somme préservée,
  structures partagées C++20/Slang alignées sur 16 octets.
- **Meshlets, format et glTF :** nettoyage, construction des meshlets, format
  little-endian déterministe, extensions `UserChunks`, lectures partielles des
  sections et pages, import glTF et CLI.
- **DAG de clusters et streaming :** frontières verrouillées, erreur monotone,
  sélection du DAG sans allocation et gestion LRU avec page racine 0 épinglée.
- **Squelettes et recalcul dynamique :** préparation squelettique, morph targets,
  skinning CPU, recalcul des volumes et culling SIMD avec parité scalar.
- **Ray tracing et extraction :** descripteurs BLAS, groupes de clusters, CLAS
  et mises à jour dynamiques, proxies, extraction collision/visibilité et
  parcours de triangles sans maillage intermédiaire.
