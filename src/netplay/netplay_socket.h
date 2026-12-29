#ifndef NETPLAY_SOCKET_H
#define NETPLAY_SOCKET_H

/** Socket UDP IPv4 non bloquante. Seul fichier qui dépend de Windows ou de Linux. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uintptr_t handle;
} NetplaySocket;

/** Adresse IPv4 et port, dans l'ordre d'octets du PC. */
typedef struct {
    uint32_t ip;
    uint16_t port;
} NetplayAddress;

/** Ouvre une socket sur ce port. 0 : le système choisit un port libre. */
bool netplay_socket_open(NetplaySocket* sock, uint16_t port);
void netplay_socket_close(NetplaySocket* sock);
/** Port réellement utilisé, ou 0 en cas d'erreur. */
uint16_t netplay_socket_port(const NetplaySocket* sock);

/** Un échec d'envoi équivaut à un paquet perdu : la session le renverra. */
void netplay_socket_send(const NetplaySocket* sock, NetplayAddress to, const uint8_t* data, size_t size);
/** Renvoie false s'il n'y a plus rien à lire. Ne bloque jamais. */
bool netplay_socket_receive(const NetplaySocket* sock, NetplayAddress* from, uint8_t* buffer, size_t capacity,
                            size_t* size);

/** Lit une adresse comme "192.168.1.20". */
bool netplay_address_parse(NetplayAddress* address, const char* ip, uint16_t port);

/** Nombre aléatoire fourni par le système. À ne jamais utiliser pour le hasard du jeu. */
bool netplay_system_random(uint32_t* value);

#endif // NETPLAY_SOCKET_H
