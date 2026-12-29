#ifndef NETPLAY_REPLAY_H
#define NETPLAY_REPLAY_H

/**
 * Fichier d'enregistrement d'une course : réglages, puis touches et empreintes de chaque image.
 * Ne connaît pas le jeu. Contient seulement des touches et des nombres, aucune donnée du jeu.
 */

#include <stdio.h>

#include "netplay_hash.h"
#include "netplay_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Réglages de la course enregistrée. */
typedef struct {
    uint8_t track;
    uint8_t cc;
    uint8_t characters[NETPLAY_NUM_PLAYERS];
    uint16_t seed;
    uint64_t options_hash;
} NetplayReplayHeader;

/** Une image de logique : touches des joueurs, puis empreintes obtenues après la simulation. */
typedef struct {
    NetplayInput inputs[NETPLAY_NUM_PLAYERS];
    uint64_t hashes[NETPLAY_HASH_COUNT];
} NetplayReplayFrame;

typedef enum {
    NETPLAY_REPLAY_OK,
    NETPLAY_REPLAY_END,       // fin normale du fichier
    NETPLAY_REPLAY_TRUNCATED, // dernière image incomplète (jeu fermé brutalement)
    NETPLAY_REPLAY_INVALID,   // mauvais format, autre version ou erreur de lecture
} NetplayReplayResult;

/** Ces fonctions attendent un fichier ouvert en binaire. */
bool netplay_replay_write_header(FILE* file, const NetplayReplayHeader* header);
bool netplay_replay_write_frame(FILE* file, const NetplayReplayFrame* frame);
NetplayReplayResult netplay_replay_read_header(FILE* file, NetplayReplayHeader* header);
NetplayReplayResult netplay_replay_read_frame(FILE* file, NetplayReplayFrame* frame);

#ifdef __cplusplus
}
#endif

#endif // NETPLAY_REPLAY_H
