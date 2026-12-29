# Mode réseau : analyse et plan

État : **étapes 0 et 1 faites, étape 2 en cours** : code écrit et compilé, déterminisme pas encore testé avec la ROM.

Analyse faite sur le commit `ce0f935`. Les numéros de ligne correspondent à ce commit.
Sauf mention « mesuré », les conclusions viennent de la lecture du code, pas d'une partie jouée.

## 1. Fonctionnement actuel

### Boucle de jeu

```text
main()                          src/port/Game.cpp:1081
└─ push_frame()                 src/port/Game.cpp:986
   └─ thread5_iteration()       src/main.c
      ├─ changement d'écran éventuel (menu, course…) → setup_race()
      ├─ read_controllers()     1 lecture des manettes
      ├─ game_state_handler()
      │  └─ race_logic_loop()
      │     ├─ process_game_tick() × 2   (gTickLogic = 2)
      │     ├─ objets et particules × 1
      │     └─ render_screens()          prépare la liste de dessin
      └─ display_and_vsync()    dessine la liste, puis attend
```

Un tour de boucle, une « image logique », dure 1/30 s, soit **33 ms**. Il contient une lecture
des manettes et deux pas de physique. C'est cette image logique que le réseau doit numéroter.

### Lien avec l'affichage

- `GameEngine::ProcessGfxCommands()` (`src/port/Engine.cpp:434`) redessine la même liste
  plusieurs fois avec des matrices interpolées : 4 dessins par image logique à 120 FPS.
- Le C du jeu, code de dessin compris, tourne donc toujours une fois par image logique.
  La logique ne dépend pas du nombre de FPS choisi.
- Il n'y a pas d'horloge logique séparée : c'est l'attente d'affichage qui donne le rythme.
  Un PC trop lent ralentit le jeu, sans sauter d'image.
- `gDeltaTime` (temps réel) ne sert qu'à la caméra libre.

### Lecture des manettes

`read_controllers()` (`src/main.c:392`) remplit `gControllerPads[4]`, puis `update_controller()`
en déduit les touches tenues, pressées et relâchées.

**Point d'injection : entre les lignes 397 et 398.** Si on y remplace `gControllerPads`, tout le
reste du jeu traite les touches distantes comme une vraie manette 2. La pause passe par le même
chemin, donc elle sera synchronisée elle aussi.

Le jeu n'a aucun code réseau. SDL2_net figure dans les paquets de la doc de compilation, mais
aucun fichier CMake du projet ne l'utilise.

## 2. Sources de désynchronisation

### Bloquantes

| Source | Constat | Réponse proposée |
|---|---|---|
| Flottants | `cmake/SetFlags.cmake` active `-ffast-math` (GCC/Clang) et `/fp:fast` (MSVC). Mesuré : voir ci-dessous. | Calcul strict dans une option CMake dédiée |
| Hasard jamais initialisé par course | `gRandomSeed16` est unique et continue depuis les menus, qui tirent aussi au hasard (`src/menu_items.c`) | Fixer la graine juste avant `setup_race()` (`src/main.c:1116`) |
| Réglages locaux | Certains changent la physique ou les objets (liste ci-dessous) | Les comparer à la connexion, refuser si différents |
| Mods et données | Un circuit ou une collision différente change la course | Comparer une empreinte des fichiers chargés |
| État laissé par les menus ou une course précédente | Beaucoup de variables globales et `static` | Lancer la course directement depuis un jeu neuf (étape 3) |

**Mesure sur les flottants.** J'ai compilé 10 fichiers de logique avec GCC 13, avec les options du
projet (sans LTO), puis en mode strict. Avec `-ffast-math`, le code contient 35 instructions
`rsqrtss`/`rsqrtps`, dont 23 dans `src/code_80005FD0.c` et 2 dans `src/racing/collision.c`.
En mode strict : 0. Ces instructions donnent une racine inverse *approchée*, dont la valeur exacte
peut changer entre Intel et AMD. **Même deux PC avec le même exécutable peuvent donc diverger.**

**Fonctions mathématiques du système.** Le mode strict ne suffit pas pour tout. `sinf`, `cosf`,
`atan2f`, `powf`, etc. viennent de la bibliothèque du système : glibc sur Arch, celle de Microsoft
sur Windows. Le dernier bit du résultat peut différer, y compris entre deux versions de glibc ou
deux processeurs. Une différence d'un bit suffit à désynchroniser une course.

| Fonctions | Garantie avec des flottants stricts | Règle |
|---|---|---|
| `+ - * /`, `sqrtf`, `sqrt` | Résultat exact imposé par la norme IEEE 754 | Autorisées, à vérifier par les empreintes |
| `sinf`, `cosf`, `tanf`, `atan2f`, `powf`, `expf`, `logf` et versions `double` | Aucune | **Interdites dans la logique de course** |
| `sins()`, `coss()`, `atan2s()` du jeu | Tables incluses dans le code | À utiliser à la place |

État des lieux dans les fichiers de logique examinés :

- `sqrtf` est très utilisée (88 lignes). Elle n'est exacte **que** sans `-ffast-math` ni `/fp:fast`.
- `sinf`/`cosf` n'apparaissent que dans une matrice de projection (`src/racing/math_util.c:238`),
  l'intro, des textes, le trophée et deux vaisseaux décoratifs. Rien d'utile à une course VS sur
  Luigi Raceway d'après la lecture du code.
- Le stick est aussi calculé avec `cos`/`sin` dans libultraship, mais sur le PC du joueur, avant
  l'envoi. On transmet l'entier obtenu, donc c'est sans danger.

Le test `forbidden_math` refuse tout nouvel appel interdit dans ces fichiers.
Arch contre Windows paraît donc faisable, à prouver par les empreintes.

**Réglages à comparer** (liste de départ) : `gEnableCustomCC`, `gCustomCC`, `gHarderCPU`,
`gDisableRubberbanding`, `gNoWallColision`, `gMinHeight`, `gEnableMoonJump`,
`gShellsShootStraight`, `gDisableItemboxes`, `gAllThwompsAreMarty`, `gAllBombKartsChase`,
`gGoFish`, `gNumTrains`, `gNumCarriages`, `gHasTender`, `gNumBuses`, `gNumCars`,
`gNumTrucks`, `gNumTankerTrucks`, `gMultiplayerNoFeatureCuts`, `gLookBehind`, `gNoCulling`.
`gFreecam`, l'éditeur, le mode debug et la vitesse du jeu (`gTickLogic`) seront interdits en réseau.

### Caméra et nombre d'écrans

La caméra fait partie de la simulation :

- En Grand Prix, un kart de l'ordinateur hors du champ d'une caméra utilise un déplacement
  simplifié (`src/player_controller.c:304` et suivantes).
- Une taupe percutée part selon l'angle de la caméra (`src/engine/objects/Mole.cpp:222`).
- L'IA, l'apparition des objets et la caméra testent `gActiveScreenMode` ou `gPlayerCount`.

Le dessin modifie aussi l'état du jeu :

- `init_render_player()` remet `slopeAccel` à zéro si le kart est visible au départ
  (`src/render_player.c:203`), or la physique lit cette valeur.
- `ABus::Draw()` et les autres véhicules écrivent dans l'état de l'IA
  (`src/engine/vehicles/Bus.cpp:110`).

**Conséquences :**

1. Les deux PC simulent un vrai mode 2 joueurs, avec les mêmes caméras et le même mode d'écran.
2. Pour l'étape 5, sauter simplement le dessin de l'autre joueur serait risqué. Piste : exécuter
   le code de dessin des deux vues sur chaque PC, mais n'afficher que la vue locale.
3. On commence par le mode **VS à 2** : pas de karts de l'ordinateur, donc pas de déplacement
   simplifié. Le Grand Prix à 2 viendra après.

### Hasard et particules

Les particules partagent bien le générateur du gameplay : `src/code_80057C60.c` contient à lui seul
74 des lignes qui l'appellent. Si les deux PC exécutent exactement le même code, cela ne
désynchronise rien. Mais la moindre différence visuelle décale alors les objets tirés.
La séparation reste donc utile, avec une règle : **dans le doute, un appel reste côté gameplay.**

Classement proposé, **à valider avant de modifier le code** :

| Côté visuel ou sonore | Fonctions |
|---|---|
| Particules des karts | Tous les tirages de `src/code_80057C60.c`, `generate_player_smoke()` |
| Fumée, feuilles, neige, glace | `func_800750D8()`, `init_train_smoke()`, `init_object_leaf_particle()`, `func_80078288()`, `func_80083FD0()`, `SkySnow` |
| Débris | `OMole::func_8008153C()` (terre), `OSnowman::func_80083538()` (neige) |
| Décor et cérémonie | `OGrandPrixBalloons`, `OTrophy`, `StarEmitter`, cascade de `KoopaTroopaBeach::Tick()` |
| Sons des trains et bateaux | `update_vehicle_trains()`, `update_vehicle_paddle_boats()`, `ATrain::Tick60fps()`, `ABoat::Tick60fps()` |
| Menus | `src/menu_items.c` |

| Côté gameplay | Fonctions |
|---|---|
| Objets | `RandomItemTable::Roll()`, `func_8007B040()` (Boo), `func_802B039C()` (bananes) |
| Karts et IA | `update_cpu_path_completion()`, `cpu_use_item_strategy()`, `func_8000F124()`, positions de départ |
| Véhicules | Constructeurs, `VehicleCollision()`, `handle_vehicle_interactions()` |
| Obstacles | `OMoleGroup`, `OThwomp`, `OPenguin`, `OSnowman::func_80083868()`, `OBoos`, crabes |
| **Dans le doute** | Petits sauts du kart (`update_player_kart_hop()`), rotation des boîtes (`src/racing/actors.c`), mouettes, caméras (`func_80016C3C()` et suivantes), `func_8007D070()`, `func_8007D360()` |

- Hors mode réseau, les deux côtés utiliseront le même générateur, pour ne rien changer au jeu.

### Risques plus faibles

- **Mémoire non initialisée :** `AActor` ne met pas à zéro `Flags`, `State`, `Pos` et d'autres
  champs (`src/engine/Actor.h:17`). Avec `ENABLE_NETPLAY`, son constructeur les met à zéro. Les
  classes dérivées peuvent en avoir d'autres : les empreintes serviront à les repérer.
  GCC signale aussi quelques variables locales douteuses, à trier.
- **Temps réel :** `osGetTime()`/`osGetCount()` servent au profilage, au son et à la caméra libre.
  Je n'ai pas trouvé d'usage dans la logique de course.
- **`gGlobalTimer` :** compte aussi le temps passé dans les menus. Il anime surtout des textes et
  des trophées, à remettre à zéro au départ.
- **Conversions flottant → entier hors limites :** leur résultat n'est pas défini par le langage C.
  GCC et MSVC peuvent différer. Les empreintes serviront à les repérer.

## 3. Choix de l'architecture

| | Lockstep | Rollback | Serveur qui fait autorité |
|---|---|---|---|
| Principe | On échange les touches, chacun attend celles de l'autre | On prédit, puis on revient en arrière et on resimule | Un serveur simule et envoie l'état |
| Ressenti | Petit délai constant | Très réactif | Réactif, avec corrections visibles |
| Exige | Un jeu déterministe | Déterminisme **et** sauvegarde/restauration complète de l'état | Sérialiser tous les objets |
| Modifs du jeu | Faibles | Très lourdes ici : variables globales partout et objets C++ alloués | Lourdes |

**Recommandation : lockstep**, comme tu le proposes. Il s'insère en un seul point du jeu, et le
rollback aurait de toute façon besoin du même déterminisme.

### Délai des touches

Le délai se compte en **images de logique** (30 par seconde), jamais en images affichées. Il dure
donc le même temps à 30, 60 ou 120 FPS.

| Images de logique | 1 | **2 (défaut)** | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| Durée | 33 ms | **67 ms** | 100 ms | 133 ms | 167 ms | 200 ms |

- L'hôte choisit le délai avant la course et l'envoie à la connexion.
- Il est identique pour les deux joueurs et ne change plus jusqu'à la fin de la partie.
- Le jeu attend si les touches de l'autre arrivent après ce délai.

## 4. Protocole proposé

```text
image N : lire la manette locale → la ranger pour l'image N + délai
          envoyer mes touches pas encore confirmées
          recevoir les paquets
          touches des 2 joueurs connues pour N ?
             oui → remplir gControllerPads, simuler N
             non → ne pas simuler, réafficher la dernière image, réessayer
```

L'attente ne doit jamais bloquer la fenêtre. Le jeu sait déjà réafficher une image sans avancer la
logique : c'est ce que fait le débogueur graphique (`src/main.c:1166`).

### Connexion

1. Le client choisit un numéro de session au hasard et envoie `HELLO` avec sa version du jeu, son
   commit et l'empreinte de ses options.
2. L'hôte compare avec les siens. **Au moindre écart, il répond `REJECT` avec la raison** et la
   partie ne démarre pas. Un commit inconnu est aussi refusé.
3. Sinon, il répond `WELCOME` avec le délai choisi. Le client refait la même comparaison.
4. Chaque message est répété jusqu'à la réponse, car UDP peut le perdre.

« Options » regroupe les options de compilation, les réglages du jeu listés plus haut et les
données chargées. Leur calcul viendra à l'étape 3, tout comme l'ajout de « -dirty » au commit si le code
a des modifications non commitées. Le module réseau, lui, ne fait que comparer.

### Paquets

Les nombres sont écrits octet par octet en gros-boutiste, sans copier de `struct`.

En-tête commun, 12 octets :

| Champ | Taille | Rôle |
|---|---|---|
| Signature `SKNP` | 4 | Ignorer les paquets étrangers |
| Version du protocole | 2 | |
| Type | 1 | `HELLO`, `WELCOME`, `REJECT`, `INPUT` |
| Joueur | 1 | 0 = hôte, 1 = client |
| Session | 4 | Ignorer les restes d'une ancienne partie |

Suite d'un paquet `INPUT` :

| Champ | Taille | Rôle |
|---|---|---|
| Première image | 4 | Numéro d'image de la première entrée |
| Accusé de réception | 4 | Prochaine image attendue de l'autre joueur |
| Nombre d'entrées | 1 | 0 à 16 (0 : simple accusé) |
| Entrées | 4 chacune | Boutons (2), stick X (1), stick Y (1) |

Signature, session et accusé de réception complètent la liste de départ. Chaque paquet répète
toutes les touches que l'autre n'a pas confirmées. Sans accusé, une rafale de pertes plus longue
que l'historique bloquerait la partie définitivement.

Un paquet est rejeté si l'adresse, la taille exacte, la signature, la version, la session, le joueur
ou le nombre d'entrées est faux, si l'image laisse un trou ou est trop loin, si un bouton est
inconnu ou si le stick sort de -85 à +85 (limite de libultraship). Une touche déjà reçue n'est
jamais remplacée.

Il n'y a ni chiffrement ni mot de passe : à réserver au réseau local.

## 5. Plan par étape

| Étape | Fichiers | ROM |
|---|---|---|
| 1. Réseau seul | Nouveau dossier `src/netplay/` avec son propre `CMakeLists.txt`, tests compris | Non |
| 2. Déterminisme | `src/main.c` (injection, graine, empreinte), `cmake/SetFlags.cmake` (option), appels visuels à `random_int()` | Oui pour les courses ; non pour l'empreinte et le format de fichier |
| 3. Deux jeux, un PC | `src/port/Game.cpp` (arguments, lancement direct), `src/main.c`, `CMakeLists.txt` | Oui |
| 4. Réseau local | `src/netplay/` surtout | Oui |
| 5. Confort | `src/racing/skybox_and_splitscreen.c`, menus | Oui |

### Étape 1 en détail

- `netplay_protocol` : écrire, lire et vérifier un paquet.
- `netplay_session` : connexion, délai, tampons, accusés. Ne connaît ni les sockets ni le jeu.
- `netplay_socket` : UDP non bloquant, seul fichier avec du code propre à Windows ou Linux.
- `netplay` : l'API que le jeu appellera.
- Sockets du système plutôt que SDL2_net : aucune dépendance en plus.
- Tests : un faux réseau à graine fixe (latence, pertes, doublons, désordre), puis de vrais sockets
  sur `127.0.0.1`. Réussite : 10 000 images identiques des deux côtés. S'y ajoutent des paquets
  invalides ou tronqués.

Lancer les tests, sans ROM :

```bash
cmake -S src/netplay -B build/netplay
cmake --build build/netplay --config Release
ctest --test-dir build/netplay -C Release --output-on-failure
```

Essai à la main, dans deux terminaux ou sur deux PC (sous Windows avec Visual Studio, le programme
est dans `build/netplay/Release/`). Les deux empreintes affichées à la fin doivent être identiques :

```bash
./build/netplay/netplay_peer --host 7777
./build/netplay/netplay_peer --join 127.0.0.1:7777
```

Pas encore géré : si l'autre joueur disparaît en pleine partie, le module attend sans limite (étape 4).

### Étape 2 en détail

- `netplay_replay` : fichier d'enregistrement (réglages, touches, empreintes de chaque image).
- `netplay_hash` : empreinte par catégorie : karts, course, acteurs, objets, caméras, effets, hasard.
- `netplay_game.cpp` : pont avec le jeu, appelé depuis `src/main.c` et `src/port/Game.cpp`.
- Une course enregistrée ou rejouée démarre toujours d'un jeu neuf, sans passer par les menus : VS à 2,
  100 cc, Mario et Luigi, Luigi Raceway. La graine du hasard est fixée juste avant le départ.
- Le replay refuse de démarrer si les réglages du jeu ont changé depuis l'enregistrement.
- Le fichier contient les réglages, les touches et les empreintes, mais aucune donnée du jeu.

Compiler avec le mode réseau, dans un dossier séparé :

```bash
cmake -S . -B build-netplay -GNinja -DCMAKE_BUILD_TYPE=Release -DENABLE_NETPLAY=ON
cmake --build build-netplay
```

**Test à faire avec la ROM**, depuis le dossier qui contient `mk64.o2r` :

```bash
./Spaghettify --record course1.skr
```

Faire 3 tours avec le joueur 1, bouger aussi le joueur 2 si possible, puis fermer le jeu après l'arrivée. Ensuite, deux fois :

```bash
./Spaghettify --replay course1.skr
```

Chaque replay doit afficher « Replay IDENTIQUE ». Sinon, `course1.skr.replay.log` donne la première image
différente de chaque catégorie, et la première ligne indique où chercher. Ce journal est réécrit à
chaque replay.

### Compiler le jeu sans ROM

La CI du dépôt (`.github/workflows/linux-compile.yml`) compile l'exécutable sans ROM. La ROM ne
sert qu'à créer `mk64.o2r`, nécessaire pour jouer.
La compilation complète réussit sous Linux (GCC 13), avec et sans `ENABLE_NETPLAY`. Si elle échoue sur
`stbi_uc`, c'est que le téléchargement de `stb_image.h` a donné un fichier vide : copier
`tools/stb/stb_image.h` dans `<dossier de compilation>/_deps/stb/`.

### Points à prévoir ensuite

- **Étape 2 :** les replays existants (`src/replays.c`) ne suffisent pas. Ils sont limités au contre-la-montre
  et à A, B, Z, R et au stick. Il faut un format à part, qui utilise le même point d'injection.
- **Étape 3 :** le jeu sait déjà lancer une course VS à 2 sans passer par les menus, pour ses démos
  (`src/menu_items.c:5247`). On peut s'en inspirer.
- **Étape 3 :** deux jeux sur un PC partagent leur configuration et leurs sauvegardes. Il faudra
  deux dossiers, sans doute avec `SHIP_HOME`.
- **Étape 4 :** refaire le test de déterminisme entre Arch et Windows avant de jouer.

## 6. Décisions prises

1. **Flottants stricts :** option CMake `ENABLE_NETPLAY`, désactivée par défaut. Sans elle, la
   compilation reste identique à aujourd'hui.
2. **Connexion refusée** si la version, le commit ou les options diffèrent.
3. **Premier mode :** VS à 2 sur Luigi Raceway, puis Grand Prix à 2.
4. **Délai :** 2 images de logique (67 ms) par défaut, réglable de 1 à 6.
5. **Processeurs :** PC Arch et PC Windows, à compléter.
