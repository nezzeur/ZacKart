#include "netplay_session.h"

#include <string.h>

/** Première différence trouvée entre les deux jeux. Un commit inconnu (vide) est toujours refusé. */
static NetplayRefusal compare_builds(const NetplayBuildInfo* a, const NetplayBuildInfo* b) {
    if (strcmp(a->game_version, b->game_version) != 0) {
        return NETPLAY_REFUSED_GAME_VERSION;
    }
    if (a->commit[0] == '\0' || strcmp(a->commit, b->commit) != 0) {
        return NETPLAY_REFUSED_COMMIT;
    }
    if (a->options_hash != b->options_hash) {
        return NETPLAY_REFUSED_OPTIONS;
    }
    return NETPLAY_REFUSED_NONE;
}

/** Copie un texte en remplissant la fin de zéros. Renvoie false s'il n'est pas terminé. */
static bool copy_text(char* dest, const char* src, size_t size) {
    const char* end = memchr(src, '\0', size);
    if (end == NULL) {
        return false;
    }
    memcpy(dest, src, (size_t) (end - src));
    return true;
}

static bool init_common(NetplaySession* session, const NetplayBuildInfo* build) {
    memset(session, 0, sizeof(*session));
    session->build.options_hash = build->options_hash;
    return copy_text(session->build.game_version, build->game_version, sizeof(build->game_version)) &&
           copy_text(session->build.commit, build->commit, sizeof(build->commit));
}

/** Personne n'a pu appuyer avant le début : les `delay` premières images sont neutres des deux côtés. */
static void start_frames(NetplaySession* session, uint8_t delay) {
    session->delay = delay;
    session->local_next = delay;
    session->remote_next = delay;
    session->remote_ack = delay;
}

bool netplay_session_init_host(NetplaySession* session, const NetplayBuildInfo* build, uint8_t delay) {
    if (!init_common(session, build) || delay < NETPLAY_MIN_DELAY || delay > NETPLAY_MAX_DELAY) {
        return false;
    }
    session->state = NETPLAY_STATE_WAITING;
    session->player = 0;
    start_frames(session, delay);
    return true;
}

bool netplay_session_init_client(NetplaySession* session, const NetplayBuildInfo* build, uint32_t id) {
    if (!init_common(session, build)) {
        return false;
    }
    session->state = NETPLAY_STATE_JOINING;
    session->player = 1;
    session->id = id;
    return true;
}

static NetplayReceiveResult receive_hello(NetplaySession* session, const NetplayPacket* packet, bool other_version) {
    NetplayRefusal refusal;

    // Tant que la course n'a pas commencé, le client peut redémarrer et revenir avec une autre session.
    if (session->state != NETPLAY_STATE_WAITING && session->state != NETPLAY_STATE_WELCOMING) {
        return NETPLAY_RECEIVED_IGNORED;
    }
    refusal = other_version ? NETPLAY_REFUSED_PROTOCOL : compare_builds(&session->build, &packet->build);
    if (refusal != NETPLAY_REFUSED_NONE) {
        session->refusal = refusal;
        session->refused_id = packet->session;
        return NETPLAY_RECEIVED_REFUSED;
    }
    session->state = NETPLAY_STATE_WELCOMING;
    session->id = packet->session;
    return NETPLAY_RECEIVED_NEW_PEER;
}

static NetplayReceiveResult receive_input(NetplaySession* session, const NetplayPacket* packet) {
    uint8_t remote = 1 - session->player;
    uint64_t end = (uint64_t) packet->first_frame + packet->input_count;

    // L'autre repart toujours de la dernière image confirmée : un trou est donc une erreur.
    if (packet->first_frame > session->remote_next) {
        return NETPLAY_RECEIVED_IGNORED;
    }
    // Il ne peut pas confirmer des images que nous n'avons pas envoyées...
    if (packet->ack > session->local_next) {
        return NETPLAY_RECEIVED_IGNORED;
    }
    // ... ni être en avance de plus que ce que nos touches lui permettent de simuler.
    if (end > (uint64_t) session->local_next + session->delay + 1) {
        return NETPLAY_RECEIVED_IGNORED;
    }

    session->state = NETPLAY_STATE_RUNNING;
    if (packet->ack > session->remote_ack) {
        session->remote_ack = packet->ack;
    }
    // On ne garde que les images nouvelles : une touche déjà reçue n'est jamais remplacée.
    while (session->remote_next < end) {
        session->inputs[remote][session->remote_next % NETPLAY_INPUT_RING] =
            packet->inputs[session->remote_next - packet->first_frame];
        session->remote_next++;
    }
    return NETPLAY_RECEIVED_OK;
}

NetplayReceiveResult netplay_session_receive(NetplaySession* session, const uint8_t* data, size_t size,
                                             bool from_peer) {
    NetplayPacket packet;
    NetplayParseResult parsed = netplay_packet_read(&packet, data, size);
    bool is_host = session->player == 0;

    if (parsed == NETPLAY_PARSE_INVALID) {
        return NETPLAY_RECEIVED_IGNORED;
    }
    if (is_host && packet.type == NETPLAY_PACKET_HELLO) {
        return receive_hello(session, &packet, parsed == NETPLAY_PARSE_OTHER_VERSION);
    }
    if (parsed != NETPLAY_PARSE_OK || !from_peer || packet.session != session->id ||
        packet.player == session->player) {
        return NETPLAY_RECEIVED_IGNORED;
    }

    switch (packet.type) {
        case NETPLAY_PACKET_HELLO:
            break;
        case NETPLAY_PACKET_WELCOME:
            if (session->state == NETPLAY_STATE_JOINING) {
                session->refusal = compare_builds(&session->build, &packet.build);
                if (session->refusal != NETPLAY_REFUSED_NONE) {
                    session->state = NETPLAY_STATE_REFUSED;
                } else {
                    start_frames(session, packet.delay);
                    session->state = NETPLAY_STATE_RUNNING;
                }
                return NETPLAY_RECEIVED_OK;
            }
            break;
        case NETPLAY_PACKET_REJECT:
            if (session->state == NETPLAY_STATE_JOINING) {
                session->refusal = packet.refusal;
                session->state = NETPLAY_STATE_REFUSED;
                return NETPLAY_RECEIVED_OK;
            }
            break;
        case NETPLAY_PACKET_INPUT:
            if (session->state == NETPLAY_STATE_WELCOMING || session->state == NETPLAY_STATE_RUNNING) {
                return receive_input(session, &packet);
            }
            break;
    }
    return NETPLAY_RECEIVED_IGNORED;
}

size_t netplay_session_write(const NetplaySession* session, uint8_t* buffer, size_t capacity) {
    NetplayPacket packet;

    memset(&packet, 0, sizeof(packet));
    packet.player = session->player;
    packet.session = session->id;

    switch (session->state) {
        case NETPLAY_STATE_WAITING:
        case NETPLAY_STATE_REFUSED:
            return 0;
        case NETPLAY_STATE_JOINING:
            packet.type = NETPLAY_PACKET_HELLO;
            packet.build = session->build;
            break;
        case NETPLAY_STATE_WELCOMING:
            packet.type = NETPLAY_PACKET_WELCOME;
            packet.build = session->build;
            packet.delay = session->delay;
            break;
        case NETPLAY_STATE_RUNNING:
            // Toutes les touches non confirmées sont répétées : un paquet perdu est rattrapé par le suivant.
            packet.type = NETPLAY_PACKET_INPUT;
            packet.first_frame = session->remote_ack;
            packet.ack = session->remote_next;
            packet.input_count = (uint8_t) (session->local_next - session->remote_ack);
            for (uint32_t i = 0; i < packet.input_count; i++) {
                packet.inputs[i] =
                    session->inputs[session->player][(session->remote_ack + i) % NETPLAY_INPUT_RING];
            }
            break;
    }
    return netplay_packet_write(&packet, buffer, capacity);
}

size_t netplay_session_write_reject(const NetplaySession* session, uint8_t* buffer, size_t capacity) {
    NetplayPacket packet;

    memset(&packet, 0, sizeof(packet));
    packet.type = NETPLAY_PACKET_REJECT;
    packet.player = session->player;
    packet.session = session->refused_id;
    packet.refusal = session->refusal;
    return netplay_packet_write(&packet, buffer, capacity);
}

void netplay_session_submit(NetplaySession* session, NetplayInput input) {
    if (session->state != NETPLAY_STATE_RUNNING || session->local_next > session->frame + session->delay) {
        return;
    }
    // Au plus 2 * delay + 2 = 14 touches attendent une confirmation. Cette limite n'est donc jamais
    // atteinte, mais elle garantit que netplay_session_write() ne déborde pas.
    if (session->local_next - session->remote_ack >= NETPLAY_MAX_INPUTS) {
        return;
    }
    session->inputs[session->player][session->local_next % NETPLAY_INPUT_RING] = netplay_input_sanitize(input);
    session->local_next++;
}

bool netplay_session_advance(NetplaySession* session, NetplayInput inputs[NETPLAY_NUM_PLAYERS]) {
    if (session->state != NETPLAY_STATE_RUNNING || session->frame >= session->remote_next ||
        session->local_next <= session->frame + session->delay) {
        return false;
    }
    for (size_t i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        inputs[i] = session->inputs[i][session->frame % NETPLAY_INPUT_RING];
    }
    session->frame++;
    return true;
}
