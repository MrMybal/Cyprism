---
id: overview
title: Cyprisme
description: Préparer, charger progressivement et réutiliser la géométrie 3D avec la bibliothèque C++20.
section: Manuel
order: 0
sourceRevision: 11
next: quickstart
---

## Ce que fournit Cyprisme {#purpose}

Cyprisme 0.8.1 est une bibliothèque de géométrie C++20 sous licence MIT pour les
développeurs de moteurs, de moteurs de rendu et d’outils. Son préparateur hors
ligne transforme des maillages triangulés en fichiers `.cyprisme` compressés.
Le runtime sélectionne les niveaux de détail des meshlets, charge les pages à
la demande et extrait la géométrie pour le rendu, les collisions et la visibilité.

La bibliothèque fournit la géométrie et des descripteurs indépendants des API.
L’application crée ses ressources GPU, lance la construction des structures de
ray tracing et exécute la physique. Cyprisme n’implémente ni moteur de rendu ni
solveur physique. Ses mathématiques viennent de CySkalyr, dont les types
(`cyskalyr::Vec3`, `Aabb`, `Sphere`, `Frustum`, `DMat4`…) apparaissent
directement dans l’API publique.

## Choisir un parcours {#workflows}

- [Compiler et utiliser l’outil en ligne de commande](doc:quickstart).
- [Lier une cible CMake dans votre application](doc:integration).
- [Préparer des maillages et des lots](doc:cooking).
- [Lire les fichiers et charger les pages du DAG](doc:streaming).
- [Extraire la géométrie et préparer le ray tracing](doc:geometry).
- [Vérifier les coordonnées, la précision et les indicateurs de surface](doc:conventions).
- [Consulter le format binaire](doc:binary-format).
- [Trouver les points d’entrée de l’API publique](doc:api).
- [Résoudre les erreurs courantes](doc:troubleshooting).
- [Capturer les temps de débogage](doc:tracing).
- [Consulter les licences](doc:licensing).

## Parcours de la géométrie {#pipeline}

```diagram
{"type":"flow","title":"Parcours de la géométrie","description":"La préparation hors ligne produit des fichiers compressés que le runtime fournit aux consommateurs du moteur.","nodes":[{"id":"input","label":"RawMesh / glTF","x":0,"y":0},{"id":"cook","label":"Nettoyer et préparer","x":240,"y":0},{"id":"file","label":"Fichier .cyprisme","x":480,"y":0},{"id":"runtime","label":"Charger et extraire","x":720,"y":0}],"edges":[{"from":"input","to":"cook"},{"from":"cook","to":"file"},{"from":"file","to":"runtime"}]}
```

## Versions et périmètre {#versions}

La bibliothèque est en version **0.8.1** ; les fichiers utilisent le format
**2.0**, dans le repère de Cyngine (+X vers l’avant, +Y vers la droite, +Z vers
le haut, main gauche) et en centimètres. Les fichiers au format 1.x (mètres,
+Y vers le haut) sont refusés : les préparer de nouveau depuis leur source. Ce manuel utilise **CyDoc 0.2.0** et
se lit directement depuis `Documentation.html`, avec recherche et deux langues.

La compilation des sources nécessite CMake, un compilateur C++20 et les paquets
installés de **CySkalyr 0.12.1** et **CySokl 0.4.0**. Windows, Linux et Android ARM64
sont compilés et testés ; macOS dispose d’une configuration CI mais n’a pas été
compilé avec CySkalyr. Ces configurations ne garantissent pas tous les
compilateurs, processeurs ou appareils. Consulter les
[prérequis](doc:quickstart#requirements) et les
[limites actuelles](doc:troubleshooting#limitations).
