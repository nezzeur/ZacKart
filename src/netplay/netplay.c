#include "netplay.h"

#include <stdlib.h>

#include "netplay_socket.h"

// Limite le travail par appel, pour qu'un flot de paquets ne puisse pas figer le jeu.
#define MAX_PACKETS_PER_UPDATE 64

struct Netplay {
    NetplaySocket socket;
    NetplaySession session;
    NetplayAddress peer;
    bool has_peer;
};

static bool same_address(NetplayAddress a, NetplayAddress b) {
    return a.ip == b.ip && a.port == b.port;
}

/** Ouvre la socket d'une session déjà initialisée. En cas d'échec, libère tout et renvoie NULL. */
static Netplay* open_or_free(Netplay* netplay, uint16_t port) {
    if (!netplay_socket_open(&netplay->socket, port)) {
        free(netplay);
        return NULL;
    }
    return netplay;
}

Netplay* netplay_host(uint16_t port, uint8_t delay, const NetplayBuildInfo* build) {
    Netplay* netplay = calloc(1, sizeof(*netplay));
    if (netplay == NULL) {
        return NULL;
    }
    if (!netplay_session_init_host(&netplay->session, build, delay)) {
        free(netplay);
        return NULL;
    }
    return open_or_free(netplay, port);
}

Netplay* netplay_join(const char* ip, uint16_t port, const NetplayBuildInfo* build) {
    uint32_t id;
    Netplay* netplay = calloc(1, sizeof(*netplay));
    if (netplay == NULL) {
        return NULL;
    }
    if (!netplay_address_parse(&netplay->peer, ip, port) || !netplay_system_random(&id) ||
        !netplay_session_init_client(&netplay->session, build, id)) {
        free(netplay);
        return NULL;
    }
    netplay->has_peer = true;
    return open_or_free(netplay, 0);
}

void netplay_close(Netplay* netplay) {
    if (netplay != NULL) {
        netplay_socket_close(&netplay->socket);
        free(netplay);
    }
}

static void receive_packets(Netplay* netplay) {
    // Un octet de plus que le maximum : un paquet trop grand est ainsi reconnu, pas tronqué en silence.
    uint8_t buffer[NETPLAY_MAX_PACKET_SIZE + 1];
    NetplayAddress from;
    size_t size;

    for (int i = 0; i < MAX_PACKETS_PER_UPDATE; i++) {
        bool from_peer;
        if (!netplay_socket_receive(&netplay->socket, &from, buffer, sizeof(buffer), &size)) {
            return;
        }
        from_peer = netplay->has_peer && same_address(from, netplay->peer);
        switch (netplay_session_receive(&netplay->session, buffer, size, from_peer)) {
            case NETPLAY_RECEIVED_NEW_PEER:
                netplay->peer = from;
                netplay->has_peer = true;
                break;
            case NETPLAY_RECEIVED_REFUSED:
                size = netplay_session_write_reject(&netplay->session, buffer, sizeof(buffer));
                netplay_socket_send(&netplay->socket, from, buffer, size);
                break;
            case NETPLAY_RECEIVED_OK:
            case NETPLAY_RECEIVED_IGNORED:
                break;
        }
    }
}

bool netplay_update(Netplay* netplay, NetplayInput local, NetplayInput inputs[NETPLAY_NUM_PLAYERS]) {
    uint8_t buffer[NETPLAY_MAX_PACKET_SIZE];
    size_t size;

    receive_packets(netplay);
    netplay_session_submit(&netplay->session, local);
    size = netplay_session_write(&netplay->session, buffer, sizeof(buffer));
    if (size > 0 && netplay->has_peer) {
        netplay_socket_send(&netplay->socket, netplay->peer, buffer, size);
    }
    return netplay_session_advance(&netplay->session, inputs);
}

const NetplaySession* netplay_session(const Netplay* netplay) {
    return &netplay->session;
}

uint16_t netplay_port(const Netplay* netplay) {
    return netplay_socket_port(&netplay->socket);
}
