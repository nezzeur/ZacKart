#ifndef NETPLAY_HASH_H
#define NETPLAY_HASH_H

/**
 * Empreinte de l'état du jeu, pour repérer la première image où deux simulations diffèrent.
 * Une empreinte par catégorie : on sait ainsi où chercher.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum {
    NETPLAY_HASH_PLAYERS, // karts : positions, vitesses, objets tenus, tours...
    NETPLAY_HASH_RACE,    // chronomètre, tours, classement, état de la course
    NETPLAY_HASH_ACTORS,  // bananes, carapaces, boîtes...
    NETPLAY_HASH_OBJECTS, // karts-bombes, Lakitu, tirage des objets, une partie du décor
    NETPLAY_HASH_CAMERAS,
    NETPLAY_HASH_EFFECTS, // particules des karts
    NETPLAY_HASH_RANDOM,  // générateur de hasard
    NETPLAY_HASH_COUNT,
} NetplayHashCategory;

/** Valeur de départ (FNV-1a 64 bits). */
#define NETPLAY_HASH_INIT 14695981039346656037ull

/** À n'utiliser que sur des données sans pointeur ni octet de remplissage. */
static inline uint64_t netplay_hash_bytes(uint64_t hash, const void* data, size_t size) {
    const uint8_t* bytes = (const uint8_t*) data;
    for (size_t i = 0; i < size; i++) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

static inline uint64_t netplay_hash_u32(uint64_t hash, uint32_t value) {
    return netplay_hash_bytes(hash, &value, sizeof(value));
}

/** Compare les bits du nombre : la moindre différence d'arrondi est donc visible. */
static inline uint64_t netplay_hash_f32(uint64_t hash, float value) {
    return netplay_hash_bytes(hash, &value, sizeof(value));
}

#endif // NETPLAY_HASH_H
