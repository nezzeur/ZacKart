# Refuse les fonctions dont le résultat dépend du système dans la logique de course (voir docs/netplay.md).
#   cmake -DROOT=<racine du dépôt> -P check_math.cmake
cmake_policy(SET CMP0057 NEW)

# Usages connus et sans effet sur la course. Format : fichier=nombre d'appels.
set(ALLOWED
    src/racing/math_util.c=2                # matrice de projection
    src/engine/HM_Intro.cpp=6               # intro
    src/engine/actors/Text.cpp=3            # couleur de texte
    src/engine/actors/Starship.cpp=2        # décor
    src/engine/actors/SpaghettiShip.cpp=2   # décor
    src/engine/objects/Trophy.cpp=3)        # cérémonie

set(FUNCTIONS "a?(sin|cos|tan)h?f?|atan2f?|powf?|expf?|exp2f?|logf?|log2f?|log10f?|fmodf?|hypotf?|cbrtf?")
set(RANDOM "s?rand|random_device|mt19937")

file(GLOB FILES RELATIVE ${ROOT} ${ROOT}/src/*.c)
file(GLOB_RECURSE MORE RELATIVE ${ROOT} ${ROOT}/src/racing/*.c ${ROOT}/src/actors/*.c ${ROOT}/src/engine/*.c
     ${ROOT}/src/engine/*.cpp ${ROOT}/src/engine/*.h)
list(APPEND FILES ${MORE})
list(FILTER FILES EXCLUDE REGEX "^src/engine/editor/")
list(LENGTH FILES NUM_FILES)
if(NUM_FILES LESS 100)
    message(FATAL_ERROR "Seulement ${NUM_FILES} fichiers trouvés dans ${ROOT}")
endif()

set(ERRORS "")
foreach(FILE ${FILES})
    file(READ ${ROOT}/${FILE} TEXT)
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" "" TEXT "${TEXT}")
    string(REGEX REPLACE "//[^\n]*" "" TEXT "${TEXT}")
    string(REGEX MATCHALL "(^|[^A-Za-z0-9_])(${FUNCTIONS}|${RANDOM})[ ]*\\(" CALLS "${TEXT}")
    list(LENGTH CALLS COUNT)
    if(COUNT GREATER 0 AND NOT "${FILE}=${COUNT}" IN_LIST ALLOWED)
        string(APPEND ERRORS "  ${FILE} : ${COUNT} appel(s)\n")
    endif()
endforeach()
if(ERRORS)
    message(FATAL_ERROR "Fonctions interdites, ou nombre d'appels différent de la liste :\n${ERRORS}")
endif()
message(STATUS "${NUM_FILES} fichiers vérifiés")
