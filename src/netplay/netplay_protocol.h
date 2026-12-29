#ifndef NETPLAY_PROTOCOL_H
#define NETPLAY_PROTOCOL_H

/**
 * Format des paquets : écriture, lecture et vérification.
 * Ce fichier ne connaît ni les sockets, ni le jeu. Voir docs/netplay.md.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NETPLAY_PROTOCOL_VERSION 1
#define NETPLAY_NUM_PLAYERS 2

#define NETPLAY_MIN_DELAY 1
#define NETPLAY_DEFAULT_DELAY 2
#define NETPLAY_MAX_DELAY 6

#define NETPLAY_MAX_INPUTS 16
#define NETPLAY_MAX_PACKET_SIZE 96

// Les 14 boutons de la manette N64 et les limites du stick dans libultraship.
#define NETPLAY_BUTTON_MASK 0xFF3F
#define NETPLAY_STICK_MAX 85

#define NETPLAY_GAME_VERSION_SIZE 16
#define NETPLAY_COMMIT_SIZE 48

/** Touches d'un joueur pour une image de logique. */
typedef struct {
    uint16_t buttons;
    int8_t stick_x;
    int8_t stick_y;
} NetplayInput;

/** Ce qui doit être identique sur les deux PC. Les textes finissent par '\0'. */
typedef struct {
    char game_version[NETPLAY_GAME_VERSION_SIZE];
    char commit[NETPLAY_COMMIT_SIZE];
    uint64_t options_hash;
} NetplayBuildInfo;

typedef enum {
    NETPLAY_PACKET_HELLO = 1,   // client -> hôte : demande de connexion
    NETPLAY_PACKET_WELCOME = 2, // hôte -> client : connexion acceptée
    NETPLAY_PACKET_REJECT = 3,  // hôte -> client : connexion refusée
    NETPLAY_PACKET_INPUT = 4,   // dans les deux sens : touches et accusé de réception
} NetplayPacketType;

typedef enum {
    NETPLAY_REFUSED_NONE = 0,
    NETPLAY_REFUSED_PROTOCOL = 1,
    NETPLAY_REFUSED_GAME_VERSION = 2,
    NETPLAY_REFUSED_COMMIT = 3,
    NETPLAY_REFUSED_OPTIONS = 4,
} NetplayRefusal;

/** Contenu d'un paquet. Seuls les champs utiles à son type sont remplis. */
typedef struct {
    uint16_t version;
    NetplayPacketType type;
    uint8_t player;
    uint32_t session;

    // HELLO et WELCOME
    NetplayBuildInfo build;
    // WELCOME
    uint8_t delay;
    // REJECT
    NetplayRefusal refusal;
    // INPUT
    uint32_t first_frame;
    uint32_t ack; // prochaine image attendue de l'autre joueur
    uint8_t input_count;
    NetplayInput inputs[NETPLAY_MAX_INPUTS];
} NetplayPacket;

typedef enum {
    NETPLAY_PARSE_OK,
    NETPLAY_PARSE_INVALID,
    // Bonne signature, mais autre version du protocole : seul l'en-tête est rempli.
    NETPLAY_PARSE_OTHER_VERSION,
} NetplayParseResult;

/** Écrit le paquet. Renvoie sa taille, ou 0 si le tampon est trop petit ou le contenu invalide. */
size_t netplay_packet_write(const NetplayPacket* packet, uint8_t* buffer, size_t capacity);

/** Lit et vérifie un paquet reçu. `size` est la taille exacte reçue. */
NetplayParseResult netplay_packet_read(NetplayPacket* packet, const uint8_t* data, size_t size);

/** Ramène des touches locales dans les limites acceptées par le protocole. */
NetplayInput netplay_input_sanitize(NetplayInput input);

#ifdef __cplusplus
}
#endif

#endif // NETPLAY_PROTOCOL_H
