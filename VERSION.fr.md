# Historique des versions de Cyprisme

## 0.9.0 (pas encore publiée)

Corrections de l’audit du 22 décembre 2026 (B1 à B16, O1, A1, A2).

- **B1, petits triangles** (`MeshCleaner`) : un triangle était dit dégénéré sous une aire absolue de
  0,5 mm² ; une sphère dense perdait 4 % de ses triangles à 5 cm de rayon, 38 % à 2 cm, et était
  refusée à 1 cm. Le test est maintenant relatif à la plus longue arête
  (`CleanSettings::degenerateRelativeEpsilon`, nouveau, `1e-12`) et `degenerateAreaEpsilon` passe de
  `1e-4` à `0` (pas de seuil absolu sauf demande). Les normales générées n’ont plus de seuil en cm
  non plus. **Les résultats changent** pour les maillages qui avaient de tels triangles : à recuire.
- **B2, trous quand une page manque** (`selectDagCut`, `CyprismeDagTraversal.slang`) : un cluster
  dont la page n’était pas en mémoire était sauté sans rien à sa place ; avec la page racine seule,
  jusqu’à l’objet entier manquait. Un groupe ne s’ouvre maintenant que si les pages de tous ses
  enfants, et des groupes au-dessus de lui, sont résidentes ; sinon ses clusters grossiers restent
  dessinés. Ni trou ni fissure, quelles que soient les pages en mémoire (`computeOpenableGroups`,
  nouveau). **Changement de comportement** : `requestedPages` contient aussi les pages manquantes
  des niveaux plus grossiers au-dessus de la coupe (il les faut pour l’atteindre) et les pages
  manquantes d’un objet sans DAG. **Hôtes GPU** : `DagTraversalResources` a un tampon de plus,
  `openableGroupBits` (le dernier), à envoyer avec `residentPageBits` ; `isDagNodeInResidentCut` est
  le prédicat à plat de la même coupe.
- **B3, pages visibles retirées** (`PageStreamer`) : le chargeur n’entendait parler que des pages
  absentes ; une page dessinée à chaque image paraissait donc vieille et partait la première
  (caméra mobile, budget = besoin + 10 % : 82 retraits sur 99 touchaient des pages à l’écran).
  `DagSelectionScratch::usedPages` (nouveau) donne les pages utiles présentes en mémoire, et
  `planFrame` ne les retire jamais. **Changement d’API** :
  `planFrame(asset, requestedPages, usedPages, frameIndex)` ; passer `scratch.usedPages`. **Hôtes
  GPU** : `requestedPageBits` devient `neededPagePriorities` (voir A1), qui donne aussi les pages
  utiles présentes en mémoire : à relire pour obtenir `usedPages`. `requestedPageSeen` disparaît.
- **B4, morceaux absents d’un niveau de détail** (`extractVisibilityGeometry`, `visitTriangles`,
  `buildBlasBuildDesc`) : une partie qu’on ne peut pas simplifier garde son niveau, en clusters
  racines, et tous les niveaux plus grossiers l’oubliaient (petite pièce absente des reflets et des
  ombres au lancer de rayons). Un niveau est maintenant la surface entière (`isNodeAtLod`, nouveau,
  dans `Asset.h`). Même famille : `visitTriangles` ramène `lodLevel` au dernier niveau comme les
  autres (il ne visitait rien), `buildDynamicBlasRefitDesc` ne compte que les clusters du LOD 0 (il
  comptait tous ceux de leurs pages) et le filtre de niveau du GLB de débogage garde des clusters,
  pas des pages entières. **Les résultats changent** ; les micromaps cuites dans l’ordre du BLAS pour
  un niveau au-dessus de 0 (`buildOpacityMicromapsForBlas`) sont à recuire.
- **B5, tangentes sur les coutures d’UV en miroir** (`cleanMesh`) : les tangentes générées des coins
  étaient additionnées par sommet ; un sommet de couture en miroir ne gardait donc la tangente et le
  signe que d’un seul côté (une ligne dans l’éclairage d’un visage ou d’une armure symétrique). Ce
  sommet est maintenant dédoublé, une copie par côté, avec tous ses flux et ses déplacements de
  morphing. **Les résultats changent** pour les maillages cuits sans tangentes fournies et aux UV en
  miroir (quelques sommets de plus) : à recuire. Les autres gardent les mêmes octets.
- **B6, seuil alpha des micromaps** (`buildOpacityMicromaps`, `buildOpacityMicromapsForBlas`) : elles
  coupaient toujours à 0,5, quel que soit le `alphaCutoff` du matériau ; le feuillage différait donc
  entre rastérisation et lancer de rayons. Le seuil du matériau est maintenant suivi. **Les résultats
  changent** pour les matériaux dont le seuil n’est pas 0,5 : micromaps à recuire (mêmes octets à 0,5).
- **B7, triangles non mesurés** (`buildOpacityMicromapsForBlas`) : tout triangle sans mesure sortait
  `Opaque`, vitres et feuillage sans texture compris, et les rayons sautaient leur transparence.
  Seules les tranches d’un matériau opaque restent `Opaque` ; les autres sont `UnknownOpaque` (-4),
  et leur shader any-hit est appelé. **Les résultats changent** : micromaps à recuire pour ces
  maillages.
- **B8, parties glTF sans normales** : fusionnée avec une partie qui a des normales, une partie qui
  n’en a pas recevait « vers le haut » à chaque sommet, et rien ne le corrigeait ensuite ; de même pour
  les tangentes. Elles sont maintenant générées pour chaque partie incomplète, dans le maillage
  fusionné et dans celui de chaque nœud. Comme le demande glTF, les tangentes d’une partie sans
  normales sont ignorées. Un maillage sans squelette fusionné avec un maillage animé était accroché à
  l’os 0 : il suit maintenant l’articulation au-dessus de son nœud (une épée dans une main), sinon un
  os qui ne bouge jamais, `cyprisme_static`, ajouté à la fin du squelette. **Les résultats changent**
  pour ces fichiers : à réimporter et recuire. Nouveau fichier interne `src/cook/VertexFrames.cpp` (à
  ajouter à une compilation faite à la main).
- **B9, glTF à plusieurs squelettes** : `mergedMesh` ne gardait que le premier squelette, et les
  sommets des autres gardaient leurs numéros d’os, qui désignaient alors d’autres os. Son squelette a
  maintenant les os de toutes les « skins », et les sommets sont renumérotés. Un os est une
  articulation et sa matrice de liaison inverse : quand deux « skins » lient une articulation de deux
  façons, deux os portent son nom (à animer tous les deux). Un fichier à une seule « skin » donne les
  mêmes os qu’avant. **Les résultats changent** pour les autres : à réimporter et recuire. Un sommet
  lié à une articulation que sa « skin » n’a pas est maintenant une erreur (`CorruptData`).
- **B10, en-têtes de fichier abîmés** : `readCyprismePageFromFile` et `FilePageIoBackend::create` ne
  comparaient pas le nombre de sections à la taille du fichier et ne vérifiaient pas la version :
  quelques octets abîmés demandaient 192 Mo, ou levaient `std::bad_alloc`, et tout format était lu
  comme du 2.0. Tout ce qui ouvre un fichier passe maintenant par un seul lecteur d’en-tête, avec les
  contrôles et les codes de `inspectCyprismeHeader` (`CorruptData`, `UnsupportedVersion` ; certains
  étaient `IoError`). Une table de pages qui pointe hors des pages est refusée au chargement de
  l’objet, quelles que soient les pages demandées : le chargeur asynchrone allouait jusqu’à 4 Go pour
  une telle page.
- **B11, enregistrement d’un objet lu en partie** (`writeCyprismeToMemory`, `writeCyprismeToFile`) : la
  table des pages était refaite à partir des pages en mémoire ; un objet ouvert avec
  `loadRootPageOnly` puis enregistré perdait donc toutes ses autres pages ; de même pour son squelette,
  ses morphs, ses données de lancer de rayons, ses données utilisateur ou ses attributs d’ombrage quand
  `ReadOptions` les laissait de côté. L’écriture est maintenant refusée (`InvalidArgument`) et le fichier
  n’est pas touché. **Nouveaux champs publics** : `CyprismeAsset::hasSkippedSections` (à remettre à faux
  pour abandonner volontairement ces sections) et `MeshletPageData::skippedAttributes`, remplis par le
  lecteur.
- **B12, noms des glTF sous Windows** (`importGltfFromFile`) : cgltf ouvrait le fichier et ses `.bin`
  avec `fopen`, qui lit le nom dans la page de codes de la machine : un chemin avec un accent n’était
  pas trouvé. Les noms y sont maintenant en UTF-8, comme dans le reste de la bibliothèque.
  `cyprisme_cli` donnait ses arguments dans la page de codes de la machine : il les donne en UTF-8. Un
  nom qui n’est pas de l’UTF-8 est un fichier introuvable (`IoError`) ; toutes les fonctions qui ouvrent
  un fichier levaient une exception.
- **O1, lectures partielles** (`readCyprismeFromFile`) : tout le fichier était lu et son empreinte
  calculée, même pour la seule page racine. Sans toutes les pages, seuls l’en-tête, les sections et les
  pages demandées sont lus (page racine d’un fichier de 30 Mo : 42 ms avant, 6 ms maintenant, dans le
  cache du système). **Changement de comportement** : l’empreinte du fichier entier ne peut alors pas
  être vérifiée ; les pages lues le sont, avec leur propre empreinte. Lire toutes les pages la vérifie
  comme avant.
- **A1, pages selon l’erreur visible** (`selectDagCut`, `PageStreamer`) : les pages absentes venaient
  dans l’ordre du parcours, et une vue qui demandait plus que le budget gardait les premières
  arrivées, où que la caméra aille. `DagSelectionScratch::pagePriorities` (nouveau) est l’erreur, en
  pixels, qui reste à l’écran sans chaque page ; `requestedPages` est trié selon elle, pages grossières
  d’abord. Donnée à `planFrame` (nouveau dernier argument, facultatif), elle permet aussi à une page
  absente de prendre la place d’une page utile qui compte 1,25 fois moins (moitié du budget
  nécessaire, caméra traversant un sol de 200 m : 57 000 px d’erreur avant, 56 px maintenant, 55 px en
  partant d’une mémoire vide). `StreamPlan::loadPriorities` (nouveau) va dans
  `PageLoadRequest::priority`. **Hôtes GPU** : `neededPagePriorities`, un `uint` par page, contient les
  mêmes valeurs sous forme de bits de float.
- **A2, tests sur le résultat visible** (`cyprisme_visible_result_regression`, nouveau) : ce qui est
  dessiné à chaque niveau, avec toutes les pages, quelques pages ou la page racine seule, est comparé à
  la forme d’origine : sphères de 0,2 mm à 500 m, texture en miroir, cinq matériaux (dont un de
  quelques triangles), caméra qui tourne avec un budget de 0, 3 et 20 pages. Surface, fissures,
  distance à la forme face à l’erreur annoncée par la librairie, coordonnées de texture, repères
  tangents, matériaux. Échoue à 3 488 endroits sur la version 0.8.1.
- **B13, page illisible** (`PageStreamer`, `AsyncPageLoader`) : son échec était ignoré, et elle était
  relue à chaque image (600 fois en 600 images). Elle est maintenant réessayée après 32 images, puis
  64, jusqu’à 4096, et `PageStreamer::failedPages()` (nouveau) donne à l’hôte la page, la raison et le
  nombre d’essais. `applyCompletions` s’en charge ; un hôte qui traite lui-même les arrivées appelle
  `markPageFailed` (nouveau). **Changement de comportement** : `applyPlanFromMemory` charge les autres
  pages du plan avant de rendre l’erreur.
- **B14, écriture directe dans le fichier final** (`writeCyprismeToFile`, `exportDebugGlbToFile`) : le
  fichier était vidé puis écrit, et une erreur à la fermeture passait inaperçue. Un disque plein ou
  une cuisson interrompue perdait le précédent. Les octets vont maintenant dans un fichier `.tmp`
  voisin, qui prend ensuite son nom : le fichier est toujours l’ancien ou le nouveau, entier. Il faut
  un moment la place des deux. `cyprisme_cli` signale aussi une exportation OBJ qui n’a pas pu être
  écrite jusqu’au bout.
- **B15, angle des normales générées** (`CleanSettings::normalCreaseAngleRadians`) : le réglage n’était
  lu nulle part, et un cube sans normales, dont les faces partagent leurs sommets, sortait avec des
  arêtes arrondies. Une arête plus vive que l’angle (60 degrés par défaut) sépare maintenant ses
  sommets, chaque côté avec sa normale. **Changement de résultat** : les maillages importés sans
  normales qui ont de telles arêtes ont des faces planes et plus de sommets (cube : 24 au lieu de 8) ;
  un maillage lisse est identique au bit près. Pi redonne le résultat précédent. L’importeur glTF fait
  de même pour une partie sans normales (`GltfImportOptions::normalCreaseAngleRadians`, nouveau).
- **B16, pages en cours de lecture** (`PageStreamer`) : seules les pages en mémoire comptaient ; les
  demandes de plusieurs images dépassaient donc ensemble le budget avec un disque lent (684 Ko pour un
  budget de 614). Une page prévue a maintenant sa place tout de suite (`loadingBytes()`, nouveau).
  **Changement de comportement** : une page est dans `pagesToLoad` une fois, et non à chaque image
  jusqu’à son arrivée ; elle compte jusqu’à `markPageLoaded`, `markPageFailed` ou
  `markPageLoadCancelled` (nouveau), ou pendant `PageStreamerConfig::loadTimeoutFrames` (nouveau, 600).
  `StreamPlan::pagesToCancel` (nouveau) donne les pages en route dont la vue n’a plus besoin.
- **Jusqu’à 8 os par sommet** (`RawMesh::skinBoneIndicesMore`, `skinBoneWeightsMore`,
  `MeshletPageData::skinWeightsMore`, nouveaux) : l’importeur glTF ne lisait que le premier jeu
  (`JOINTS_0`) ; un sommet perdait ses autres os sans que rien ne le dise, même le plus lourd. Tous les
  jeux sont lus ; les 8 poids les plus grands sont gardés et prennent le poids des autres.
  `GltfImportResult::verticesOfMoreBones` et `largestWeightLeftOut` (nouveaux) disent ce qui est laissé.
  Les os après le quatrième ont leur propre flux, écrit seulement dans les pages qui en ont besoin : les
  autres fichiers gardent leurs octets. **Une page qui l’a ne peut pas être lue par une construction
  d’avant.** Un hôte qui anime sur le GPU ajoute ce second flux ; `GpuSkinWeights` (16 octets) ne change
  pas. Maillages concernés à réimporter et à recuire.
- **Chaque maillage une fois** (`GltfImportOptions::eachMeshOnce`, nouveau, éteint par défaut) : `meshes`
  contient chaque maillage du fichier glTF une seule fois, sans la transformation des nœuds et sans
  squelette, même si mille nœuds le placent. Pour un hôte qui lit les nœuds lui-même.
- **Formes simplifiées des maillages très denses** (`buildCollisionProxy`, `buildVisibilityProxy`) : la
  proportion demandée s’arrêtait à un triangle sur vingt ; elle descend maintenant à un sur cent mille, et
  `targetError` borne toujours ce que la forme perd. **Les résultats changent** pour les maillages cuits
  avec une proportion sous 0,05. Les bords ouverts restent tels quels, comme avant.
- **CMake :** `find_package(Cyprisme 0.9)` ; CySkalyr 0.12.1 et CySokl 0.4.0, comme avant. Le format
  reste 2.0. **Maillages à recuire** pour B1, B4 (micromaps d’opacité au-dessus du LOD 0), B5 à B9 et
  B15 : les fichiers existants gardent ces défauts. Sources compilées à la main :
  `src/cook/VertexFrames.cpp` est nouveau.

## 0.8.1 (pas encore publiée)

Corrections du deuxième envoi de Cyngine (format `.cyprisme` 2.0, inchangé). Pas de changement
d’API ; les octets cuits et les empreintes sont les mêmes. **Changement de comportement** :
certains fichiers endommagés qui étaient lus sont maintenant refusés.

- **Lecture bornée** (`Reader.cpp`) : vingt tableaux étaient dimensionnés par un compte lu dans
  le fichier avant que ses octets soient contrôlés ; douze octets pouvaient demander plusieurs
  gigaoctets. Chaque compte est maintenant comparé d’abord aux octets qui restent dans sa
  section. Une page ne peut annoncer plus de sommets que ses meshlets n’en adressent (256
  chacun), et après le décodage d’une page chaque référence de sommet et chaque coin de triangle
  des meshlets est vérifié : avant, un mauvais index faisait lire hors de la page à tous les
  consommateurs (extraction CPU, BLAS, GPU). Ces fichiers finissent en `CorruptData`, même avec
  `verifyContentHash` coupé (`testReaderRefusesHostileCounts` dans
  `cyprisme_meshlet_regression`).
- **Noms de fichiers UTF-8 sous Windows** : les flux des lecteurs, de l’écrivain, du backend de
  pages et de l’exportateur glTF de débogage recevaient le nom en `std::string`, lu dans la page
  de codes de la machine, et les deux backends de pages passaient par `CreateFileA`. Un dossier
  accentué ou non latin n’était pas trouvé, ou le fichier était écrit sous un autre nom. Les
  flux ouvrent maintenant un `std::filesystem::path` construit depuis l’UTF-8
  (`src/detail/FilePath.h`, nouveau) et les backends passent par `CreateFileW`
  (`testFileNamesAreUtf8` dans `cyprisme_v03_features_regression`).
- **Android sous l’API 28** : `alignedAlloc` passe par `posix_memalign` quand
  `__ANDROID_API__ < 28` (Bionic n’a `aligned_alloc` qu’à partir de l’API 28) ; toujours libéré
  par `std::free`.
- **Version** : `libraryVersion()` disait 0.6.1 depuis la 0.7.0 ; les nombres suivent maintenant
  `versionString()` (vérifié par `cyprisme_contracts`).
- **Manifeste de construction** : `src/trace` est cité parmi les dossiers d’inclusion privés.
- **CMake :** `find_package(Cyprisme 0.8)` ; exige CySkalyr 0.12.1 (la 0.8.0 exigeait 0.12.0), qui
  suit CySokl 0.4.0 : même interface et mêmes résultats, le CySokl partagé a le SOVERSION 0.4.

## 0.8.0 (pas encore publiée)

Passage à CySkalyr 0.12.0 (format `.cyprisme` 2.0, inchangé). Pas de changement d’API ; les
octets cuits et les empreintes sont les mêmes.

- **CMake :** `find_package(Cyprisme 0.8)` ; exige CySkalyr 0.12.0 (la 0.7.0 exigeait 0.11.1), dont
  la bibliothèque partagée a le SOVERSION 0.12, avec CySokl 0.3.1 comme avant. CySkalyr 0.12 donne
  les mêmes bits que 0.11.1 pour chaque fonction ; ses nouveaux types (`Vec3A`, `Vec3Wide`) ne
  sont pas encore utilisés.

## 0.7.0 (pas encore publiée)

Intégration à Cyngine : le système de tâches de l’hôte et les conditions de construction du
moteur (format `.cyprisme` 2.0, inchangé). Les octets cuits et les empreintes sont les mêmes.
**Changement de comportement** pour `AsyncPageLoader::stopWorker()`.

- **Tâches de cuisson :** `ICookJobs` (`<cyprisme/cook/CookJobs.h>`) exécute les boucles
  parallèles d’une cuisson. Un hôte passe la sienne dans `CookSettings::jobs` (aussi
  `CleanSettings`, `MeshletBuildSettings`, `DagBuildSettings`, `WriteOptions`, et un lot par ses
  réglages) : Cyprisme ne crée alors aucun fil. Sans elle, une cuisson ou un lot crée un seul
  `CookThreadPool` pour sa durée (fils créés quand une boucle en a besoin pour la première fois)
  au lieu de fils pour chaque boucle. Les maillages de remplacement (collision, visibilité) sont
  construits à côté des meshlets, sur les mêmes tâches (plus de `std::async`). Mêmes octets avec
  et sans tâches, quel que soit le nombre de fils (`cyprisme_cook_jobs_regression`).
- **Chargeur de pages sur un exécuteur de l’hôte :** `IPageExecutor`,
  `AsyncPageLoader::startWorker(executor)` et `startWorkers(executor, n)` : au plus `n`
  coureurs sont confiés à l’hôte ; chacun décode des pages et se remet à l’exécuteur tant qu’il en
  reste ; aucun fil n’est créé. `startWorker()` et le nouveau `startWorkers(n)` gardent les fils
  du chargeur. Le tampon de lecture d’une page n’est plus `thread_local` : rien ne survit au travail.
- **Changement de comportement :** `stopWorker()` attend les coureurs confiés et **laisse les
  demandes en attente dans la file** (il les décodait toutes avant) : appeler `pumpOne()` ou
  relancer pour les terminer.
- **Construction pour Cyngine** ([manifeste de construction](docs/BuildManifest.md)) :
  `CYPRISME_CYNGINE_STRICT` et `CYPRISME_CYNGINE_TIER` reproduisent les options et les paliers du
  moteur ; `scripts/validate_cyngine.py` construit et teste les quatre paliers avec le Clang 23.1.7
  du moteur sous Windows et Linux. clang-cl reçoit `/clang:-ffp-contract=off
  /clang:-fno-fast-math` au lieu de `/fp:strict` ; les en-têtes tiers sont inclus entre
  `push`/`pop` de pragmas ; `CYPRISME_TRACE_ENABLED` suit `CYINSIGHTLIB_ENABLED` quand il n’est
  pas défini ; les sources peuvent être regroupées (unity build).
- **CMake :** `find_package(Cyprisme 0.7)` ; mêmes dépendances (CySkalyr 0.11.1, CySokl 0.3.1,
  CyInsightLib 0.1.1 avec le traçage).

## 0.6.1 (pas encore publiée)

Versions correctives des dépendances (format `.cyprisme` 2.0, inchangé). Pas de changement
d’API ; les empreintes sont les mêmes.

- **CMake :** `find_package(Cyprisme 0.6)` ; exige CySkalyr 0.11.1 et CySokl 0.3.1 (la 0.6.0
  acceptait 0.11.0 et 0.3.0). CySokl 0.3.1 corrige la croissance de `String` sous GCC.
- **Traçage :** `CYPRISME_TRACE` utilise CyInsightLib 0.1.1 (étiquette `v0.1.1`, commit
  `bc84472`), depuis un paquet installé ou récupéré sur GitHub. Avec le traçage OFF (par
  défaut), CMake ne cherche plus CyInsightLib et ne télécharge rien : Cyprisme retire les macros
  avec son propre en-tête.

## 0.6.0 (pas encore publiée)

Dernières dépendances Cyngine et traçage optionnel (format `.cyprisme` 2.0, inchangé). Pas de
changement d’API ; les empreintes sont les mêmes sous Windows, Linux et Android ARM64.

- **CMake :** `find_package(Cyprisme 0.6)` ; exige CySkalyr 0.11 et CySokl 0.3 (la 0.5.0
  exigeait 0.10 et 0.2). CySkalyr 0.11 donne les mêmes bits que la 0.10 pour toutes les
  fonctions exactes.
- Instrumentation CyInsightLib optionnelle (`CYPRISME_TRACE`) : durées des
  opérations, métriques de streaming et diagnostics dans la session commune de l’hôte.
- La CLI, les exemples et les outils de mesure peuvent écrire des captures
  `.cytrace` via `CYPRISME_TRACE_FILE`. Les compilations OFF retirent les événements
  et ne nécessitent aucun runtime de traçage.
- [Guide de traçage](Documentation/Documentation.html#/fr/tracing).

## 0.5.0 (pas encore publiée)

Suppression de l’API dépréciée en 0.4.0 (format `.cyprisme` 2.0, inchangé). **Rupture de
compatibilité** pour le code qui passe encore un `CpuBackend` à `refitMeshletBounds`.

- **Refit :** la surcharge de `refitMeshletBounds` qui prenait un `CpuBackend` est supprimée.
  Retirer l’argument : CySkalyr choisit le jeu d’instructions (`cysokl::setMaxCpuBackend` le
  plafonne). Les fonctions de culling gardent leur paramètre `CpuBackend` : elles utilisent les
  kernels propres à Cyprisme.
- **CMake :** `find_package(Cyprisme 0.5)` ; CySkalyr 0.10 (la 0.4.0 exigeait la 0.8) et CySokl 0.2.
  CySkalyr 0.9 et 0.10 ajoutent des poses rigides que Cyprisme n’utilise pas ; ses résultats ne
  changent pas.
- **Commentaires :** les en-têtes installés et le shader de parcours du DAG ne parlent plus des
  formats 1.x.
- Mêmes résultats qu’en 0.4.0 : les empreintes sont inchangées sous Windows, Linux et Android ARM64.

## 0.4.0 (pas encore publiée)

Passage à CySkalyr et au repère de Cyngine (format `.cyprisme` 2.0). **Rupture de compatibilité** :
l’API publique, les unités et le format de fichier changent ; les fichiers au format 1.x sont
refusés.

### Migrer depuis la 0.3

- **Repère et unité :** +X vers l’avant, +Y vers la droite, +Z vers le haut, main gauche,
  centimètres, comme toutes les bibliothèques Cyngine. Le glTF est converti une seule fois, à
  l’import (`cyskalyr::kGltfFrame`) ; un `RawMesh` construit à la main doit être dans le repère de
  Cyngine. Toutes les longueurs des réglages sont en cm (`CollisionExtractOptions::
  maxGeometricError` 5 cm, `weldEpsilon` 0,01 cm…) ; les erreurs relatives gardent leurs valeurs.
- **Format 2.0 :** préparer de nouveau chaque fichier depuis sa source. Les lecteurs refusent le
  format 1.x avec `StatusCode::UnsupportedVersion` et un message qui l’explique ; il n’y a pas de
  lecteur de compatibilité.
- **Types de CySkalyr :** `Vec2/3/4`, `Quat`, `Mat4` -> types `cyskalyr::` du même nom ;
  `Mat4d` -> `cyskalyr::DMat4` ; `WorldPos` -> `cyskalyr::DVec3` ; `Aabb3f` -> `cyskalyr::Aabb`
  (`lower` / `upper`, boîte vide à ±infini) ; `BoundingSphere` -> `cyskalyr::Sphere` ;
  `FrustumPlanes` -> `cyskalyr::Frustum` ; `NormalCone` -> `cyskalyr::NormalCone`. Les grands
  mondes utilisent `toCameraRelative` et `SectorCoord` de CySkalyr (secteurs de 65 536 cm). Les
  en-têtes `cyprisme/math/` sont supprimés.
- **CMake :** `find_package(Cyprisme 0.4)` ; `CMAKE_PREFIX_PATH` doit aussi contenir CySkalyr 0.8
  et CySokl 0.2, dans la variante (statique ou partagée) utilisée pour compiler Cyprisme.
- **Refit :** appeler `refitMeshletBounds` sans `CpuBackend` ; l’ancienne surcharge est dépréciée
  et disparaît en 0.5.0. Dimensionner le scratch avec `DynamicRefitScratch::reserveForPage`.

### Changements

- **CySkalyr partout :** tous les calculs internes utilisent les fonctions exactes de CySkalyr ;
  les résultats sont identiques au bit près sous Windows, Linux (GCC, Clang, ASan) et Android ARM64.
- **Refit sur le kernel par lots de CySkalyr** (`boundsOfPointRanges`, un appel par page) : environ
  -20 % par meshlet sur x86-64 AVX-512, +4 % sur ARM64 NEON (Quest 3) avec CySkalyr 0.8. Le culling
  garde les kernels de Cyprisme : mêmes masques que `cullSpheresAndCones` de CySkalyr 0.8 sur des
  enregistrements, un peu plus rapides pour le masque d’octets (0,9 contre 1,1 ns par meshlet en
  AVX-512, 5,6 contre 5,9 en NEON).
- **Validation :** `cyprisme_cyskalyr_link` vérifie CySkalyr et CySokl liés ;
  `scripts/build_deps.py` construit leurs variantes Debug et ASan depuis leur dernier commit.
- **Soudure sur `roundToI64` de CySkalyr 0.7** (une seule conversion, définie pour toute entrée) :
  `extractCollisionSource` est plus rapide qu’avant le passage, de 20 à 33 % sur x86-64 et de 13 à 21 % sur
  ARM64 (Quest 3), avec les mêmes résultats.

### Limites

- Le workflow GitHub Actions ne fournit pas encore CySkalyr ni CySokl : il ne peut pas configurer
  le projet tant que ce n’est pas fait.

### Performances et correction (depuis la 0.3.0, avant le passage à CySkalyr)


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
