---
id: troubleshooting
title: Dépannage et limites
description: Diagnostiquer les échecs de compilation, lecture, streaming et intégration.
section: Manuel
parent: overview
order: 90
sourceRevision: 6
---

## Compilation ou paquet introuvable {#build}

Si un script ne trouve pas CMake, installer CMake 3.24+ et ajouter son dossier
bin à `PATH`. Le script Windows vérifie aussi les emplacements habituels de
Visual Studio 2022 et de CMake. Pour les presets Ninja, rendre Ninja disponible.

Si `find_package` ne trouve pas Cyprisme ou CySkalyr, exécuter d’abord
`cmake --install`, puis renseigner dans `CMAKE_PREFIX_PATH` du consommateur les
préfixes d’installation de Cyprisme, CySkalyr 0.11.1 et CySokl 0.3.1, dans la
variante (statique ou partagée) utilisée pour compiler Cyprisme. Faire
correspondre les bibliothèques runtime Debug et Release avec MSVC : les
compilations Debug et ASan demandent les variantes que construit
`scripts/build_deps.py`. Consulter l’[intégration du paquet](doc:integration#package).

## Échec de préparation ou de lecture {#files}

Examiner le `StatusCode` et le message avant d’accéder au résultat. Pour
`IoError`, vérifier chemins, permissions et buffers glTF externes. Pour
`EmptyInput`, vérifier la présence de triangles utilisables. Pour
`ChecksumMismatch` ou `CorruptData`, régénérer ou recopier le fichier puis lancer
`cyprisme_cli validate`. `UnsupportedVersion` sur un fichier au format 1.x
signifie qu’il a été préparé par Cyprisme 0.3 ou antérieur, en mètres avec +Y
vers le haut : le préparer de nouveau depuis sa source.

Si la CLI indique que glTF est désactivé, recompiler avec
`CYPRISME_BUILD_GLTF=ON`. L’export de diagnostic GLB exige la même option ;
l’export OBJ est disponible sans elle.

## Les détails n’arrivent pas {#streaming}

Vérifier que la préparation active le DAG, que la page 0 est résidente et que le
budget permet le raffinement. Ajouter les demandes de pages manquantes, faire
avancer le worker ou `pumpOne()`, puis appliquer les résultats réussis. Conserver
les octets empruntés et synchroniser les modifications de l’asset. Examiner les
statuts des résultats si certaines pages ne se chargent toujours pas.

## Géométrie 100 fois trop petite ou couchée {#frame}

Cyprisme travaille en centimètres avec +Z vers le haut. Un `RawMesh` rempli
depuis des mètres ou depuis une source à +Y vers le haut doit d’abord être
converti, par exemple avec `cyskalyr::pointFromFrame` et
`cyskalyr::matrixFromFrame` ; l’importeur glTF le fait lui-même. Les longueurs
des réglages (erreurs géométriques, tolérances de soudure) sont aussi en
centimètres.

## Surfaces absentes en collision ou visibilité {#surfaces}

Examiner les indicateurs des matériaux. La collision exige `BlocksCollision`
sans `RenderOnly` ; la visibilité exige `BlocksVisibility`. Si le proxy n’a pas
été préparé, activer le repli adapté ou le construire explicitement. Demander
les UV de test alpha si le consommateur doit évaluer les surfaces masquées.

## Périmètre actuel et limites {#limitations}

- Les ressources GPU, les commandes des API graphiques et la simulation physique relèvent de l’hôte.
- Les shaders de référence nécessitent une chaîne Slang compatible et une intégration au moteur de rendu.
- ARM64EC est explicitement indisponible. SVE optionnel dépend d’une chaîne ARM64 et d’un système adaptés.
- Les configurations CI et scripts Android ne prouvent pas la compatibilité avec chaque appareil.
- La quantification et les décalages flottants relatifs à la caméra ont une précision finie ; adapter les réglages à l’échelle des données.
- Le workflow GitHub Actions n’installe pas encore CySkalyr ni CySokl.

Signaler un problème reproductible dans le
[suivi des problèmes](https://github.com/MrMybal/Cyprism/issues), avec la version,
le compilateur, l’architecture cible, les réglages et une petite entrée non privée.
