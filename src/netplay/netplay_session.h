#ifndef NETPLAY_SESSION_H
#define NETPLAY_SESSION_H

/**
 * Cœur du lockstep : connexion, délai des touches, pertes de paquets.
 * Ne connaît ni les sockets, ni le jeu, ni l'heure : tout se teste donc avec un faux réseau.
 */

#include "netplay_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NETPLAY_INPUT_RING 32

typedef enum {
    NETPLAY_STATE_WAITING,   // hôte : personne ne s'est connecté
    NETPLAY_STATE_WELCOMING, // hôte : WELCOME envoyé, pas encore de touches reçues
    NETPLAY_STATE_JOINING,   // client : HELLO envoyé, pas encore de réponse
    NETPLAY_STATE_RUNNING,   // les deux joueurs échangent leurs touches
    NETPLAY_STATE_REFUSED,   // client : l'hôte a refusé, voir `refusal`
} NetplayState;

typedef enum {
    NETPLAY_RECEIVED_OK,
    NETPLAY_RECEIVED_NEW_PEER, // hôte : l'expéditeur devient l'autre joueur
    NETPLAY_RECEIVED_REFUSED,  // hôte : envoyer netplay_session_write_reject() à l'expéditeur
    NETPLAY_RECEIVED_IGNORED,  // paquet invalide, en double ou d'une autre partie
} NetplayReceiveResult;

/**
 * Les numéros d'image comptent les images de logique (30 par seconde).
 * Les tableaux `inputs` sont des tampons circulaires : l'image N est rangée à N % NETPLAY_INPUT_RING.
 */
typedef struct {
    NetplayState state;
    NetplayBuildInfo build;
    uint32_t id;
    uint8_t player; // 0 = hôte, 1 = client
    uint8_t delay;  // choisi par l'hôte, identique des deux côtés, fixe pendant la partie
    NetplayRefusal refusal;
    uint32_t refused_id; // hôte : session du dernier HELLO refusé

    uint32_t frame;       // prochaine image à simuler
    uint32_t local_next;  // prochaine image dont il faut lire la manette locale
    uint32_t remote_next; // prochaine image attendue de l'autre joueur
    uint32_t remote_ack;  // l'autre joueur a reçu toutes nos images avant celle-ci
    NetplayInput inputs[NETPLAY_NUM_PLAYERS][NETPLAY_INPUT_RING];
} NetplaySession;

/** Renvoie false si le délai ou les informations de version sont invalides. */
bool netplay_session_init_host(NetplaySession* session, const NetplayBuildInfo* build, uint8_t delay);
/** `id` doit être tiré au hasard à chaque connexion. */
bool netplay_session_init_client(NetplaySession* session, const NetplayBuildInfo* build, uint32_t id);

/** Traite un paquet reçu. `from_peer` : l'expéditeur a l'adresse de l'autre joueur déjà connu. */
NetplayReceiveResult netplay_session_receive(NetplaySession* session, const uint8_t* data, size_t size,
                                             bool from_peer);

/** Écrit le paquet à envoyer maintenant. Renvoie 0 s'il n'y a rien à envoyer. */
size_t netplay_session_write(const NetplaySession* session, uint8_t* buffer, size_t capacity);
size_t netplay_session_write_reject(const NetplaySession* session, uint8_t* buffer, size_t capacity);

/**
 * Range les touches locales pour l'image `frame + delay`.
 * Sans effet si elles l'ont déjà été : on peut donc rappeler la fonction pendant une attente.
 */
void netplay_session_submit(NetplaySession* session, NetplayInput input);

/**
 * Si les touches des deux joueurs sont connues, les copie dans `inputs`, passe à l'image suivante et
 * renvoie true. Sinon renvoie false : il ne faut pas simuler et réessayer plus tard.
 */
bool netplay_session_advance(NetplaySession* session, NetplayInput inputs[NETPLAY_NUM_PLAYERS]);

#ifdef __cplusplus
}
#endif

#endif // NETPLAY_SESSION_H
