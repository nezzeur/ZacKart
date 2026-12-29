#ifndef NETPLAY_H
#define NETPLAY_H

/**
 * API du mode réseau, utilisable depuis le C et le C++ du jeu. Voir docs/netplay.md.
 *
 *     Netplay* netplay = netplay_host(7777, NETPLAY_DEFAULT_DELAY, &build);
 *     à chaque image de logique :
 *         if (netplay_update(netplay, touches_locales, touches)) {
 *             simuler l'image avec touches[0] et touches[1];
 *         } else {
 *             réafficher l'image précédente et réessayer;
 *         }
 *     netplay_close(netplay);
 */

#include "netplay_protocol.h"
#include "netplay_session.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Netplay Netplay;

/** Attend un joueur sur ce port UDP. Renvoie NULL en cas d'erreur (délai invalide, port déjà pris...). */
Netplay* netplay_host(uint16_t port, uint8_t delay, const NetplayBuildInfo* build);
/** Rejoint l'hôte. `ip` est une adresse IPv4. Le délai est celui choisi par l'hôte. */
Netplay* netplay_join(const char* ip, uint16_t port, const NetplayBuildInfo* build);
void netplay_close(Netplay* netplay);

/**
 * Reçoit et envoie les paquets, sans jamais bloquer.
 * Renvoie true si l'image peut être simulée avec `inputs` : [0] = hôte, [1] = client.
 */
bool netplay_update(Netplay* netplay, NetplayInput local, NetplayInput inputs[NETPLAY_NUM_PLAYERS]);

/** État de la partie, en lecture seule. */
const NetplaySession* netplay_session(const Netplay* netplay);
/** Port UDP local. */
uint16_t netplay_port(const Netplay* netplay);

#ifdef __cplusplus
}
#endif

#endif // NETPLAY_H
