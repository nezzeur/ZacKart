/**
 * Tests du module réseau, sans le jeu ni la ROM.
 * Usage : netplay_test [protocol|replay|refusal|session|network|sockets]   (sans argument : tous)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "netplay.h"
#include "netplay_replay.h"
#include "netplay_socket.h"

#define FRAMES 10000

// Contrairement à assert(), reste actif en mode Release.
#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            printf("ECHEC %s:%d : %s\n", __FILE__, __LINE__, #condition);         \
            exit(1);                                                              \
        }                                                                         \
    } while (0)

static const NetplayBuildInfo sBuild = { "1.0.0", "0123456789abcdef", 42 };

/* ---------- Hasard reproductible ---------- */

static uint32_t sRandom = 1;

static uint32_t random_u32(void) { // xorshift32
    sRandom ^= sRandom << 13;
    sRandom ^= sRandom >> 17;
    sRandom ^= sRandom << 5;
    return sRandom;
}

static uint32_t random_below(uint32_t limit) {
    return random_u32() % limit;
}

static bool chance(uint32_t percent) {
    return random_below(100) < percent;
}

static NetplayInput random_input(void) {
    NetplayInput input;
    input.buttons = (uint16_t) random_u32() & NETPLAY_BUTTON_MASK;
    input.stick_x = (int8_t) ((int) random_below(2 * NETPLAY_STICK_MAX + 1) - NETPLAY_STICK_MAX);
    input.stick_y = (int8_t) ((int) random_below(2 * NETPLAY_STICK_MAX + 1) - NETPLAY_STICK_MAX);
    return input;
}

static bool same_input(NetplayInput a, NetplayInput b) {
    return a.buttons == b.buttons && a.stick_x == b.stick_x && a.stick_y == b.stick_y;
}

/* ---------- Ce que chaque joueur a tapé et simulé ---------- */

typedef struct {
    NetplayInput typed[FRAMES + NETPLAY_MAX_DELAY + 2]; // touches locales acceptées, par image
    NetplayInput played[FRAMES][NETPLAY_NUM_PLAYERS];   // touches utilisées pour simuler
    uint32_t frames;
    uint32_t stalls;
} Record;

static Record sRecords[NETPLAY_NUM_PLAYERS];

static void check_records(uint8_t delay) {
    static const NetplayInput neutral = { 0, 0, 0 };
    for (uint32_t f = 0; f < FRAMES; f++) {
        for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
            NetplayInput expected = f < delay ? neutral : sRecords[p].typed[f];
            CHECK(same_input(sRecords[0].played[f][p], expected));
            CHECK(same_input(sRecords[1].played[f][p], expected));
        }
    }
}

/* ---------- Paquets ---------- */

static NetplayPacket input_packet(uint8_t player, uint32_t session, uint32_t first, uint32_t ack, uint8_t count) {
    NetplayPacket packet;
    memset(&packet, 0, sizeof(packet));
    packet.type = NETPLAY_PACKET_INPUT;
    packet.player = player;
    packet.session = session;
    packet.first_frame = first;
    packet.ack = ack;
    packet.input_count = count;
    return packet;
}

/** Vérifie l'aller-retour, puis que toutes les tailles sauf la bonne sont refusées. */
static void check_packet(NetplayPacket packet) {
    uint8_t data[NETPLAY_MAX_PACKET_SIZE + 1] = { 0 };
    uint8_t again[NETPLAY_MAX_PACKET_SIZE];
    NetplayPacket read;
    size_t size = netplay_packet_write(&packet, data, NETPLAY_MAX_PACKET_SIZE);

    CHECK(size > 0);
    CHECK(netplay_packet_write(&packet, again, size - 1) == 0);
    CHECK(netplay_packet_read(&read, data, size) == NETPLAY_PARSE_OK);
    CHECK(netplay_packet_write(&read, again, sizeof(again)) == size && memcmp(data, again, size) == 0);
    for (size_t wrong = 0; wrong <= sizeof(data); wrong++) {
        if (wrong != size) {
            // Copie à la taille exacte : un outil comme AddressSanitizer voit la moindre lecture en trop.
            uint8_t* copy = malloc(wrong + (wrong == 0));
            CHECK(copy != NULL);
            memcpy(copy, data, wrong);
            CHECK(netplay_packet_read(&read, copy, wrong) == NETPLAY_PARSE_INVALID);
            free(copy);
        }
    }
}

static NetplayParseResult read_changed(const uint8_t* data, size_t size, size_t offset, uint8_t value) {
    uint8_t copy[NETPLAY_MAX_PACKET_SIZE];
    NetplayPacket packet;
    memcpy(copy, data, size);
    copy[offset] = value;
    return netplay_packet_read(&packet, copy, size);
}

static void test_protocol(void) {
    static const uint8_t expected[] = {
        'S', 'K', 'N', 'P', 0, 1, 4, 1, 0x11, 0x22, 0x33, 0x44, // en-tête
        0, 0, 1, 2, 0, 0, 1, 0, 1,                              // image 258, accusé 256, 1 entrée
        0x80, 0x10, 0xAB, 85,                                   // A + R, stick (-85, 85)
    };
    NetplayPacket packet = input_packet(1, 0x11223344, 258, 256, 1);
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    uint32_t accepted = 0;
    NetplayInput extreme = { 0xFFFF, -128, 127 };
    size_t size;

    // Octets exacts : ils doivent être les mêmes sous Linux et Windows.
    packet.inputs[0].buttons = 0x8010;
    packet.inputs[0].stick_x = -85;
    packet.inputs[0].stick_y = 85;
    size = netplay_packet_write(&packet, data, sizeof(data));
    CHECK(size == sizeof(expected) && memcmp(data, expected, size) == 0);

    // Une seule valeur fausse suffit à refuser le paquet.
    CHECK(read_changed(data, size, 0, 'X') == NETPLAY_PARSE_INVALID);       // signature
    CHECK(read_changed(data, size, 5, 2) == NETPLAY_PARSE_OTHER_VERSION);   // version
    CHECK(read_changed(data, size, 6, 0) == NETPLAY_PARSE_INVALID);         // type
    CHECK(read_changed(data, size, 6, 9) == NETPLAY_PARSE_INVALID);         // type
    CHECK(read_changed(data, size, 7, 2) == NETPLAY_PARSE_INVALID);         // joueur
    CHECK(read_changed(data, size, 20, 2) == NETPLAY_PARSE_INVALID);        // nombre d'entrées
    CHECK(read_changed(data, size, 20, 255) == NETPLAY_PARSE_INVALID);      // nombre d'entrées
    CHECK(read_changed(data, size, 22, 0x40) == NETPLAY_PARSE_INVALID);     // bouton inconnu
    CHECK(read_changed(data, size, 23, 86) == NETPLAY_PARSE_INVALID);       // stick
    CHECK(read_changed(data, size, 24, 0x80) == NETPLAY_PARSE_INVALID);     // stick

    for (uint8_t count = 0; count <= NETPLAY_MAX_INPUTS; count++) {
        packet = input_packet(count % 2, random_u32(), random_u32(), random_u32(), count);
        for (int i = 0; i < count; i++) {
            packet.inputs[i] = random_input();
        }
        check_packet(packet);
    }
    packet.input_count = NETPLAY_MAX_INPUTS + 1;
    CHECK(netplay_packet_write(&packet, data, sizeof(data)) == 0);

    memset(&packet, 0, sizeof(packet));
    packet.type = NETPLAY_PACKET_HELLO;
    packet.player = 1;
    packet.build = sBuild;
    check_packet(packet);
    size = netplay_packet_write(&packet, data, sizeof(data));
    CHECK(read_changed(data, size, 12, '\n') == NETPLAY_PARSE_INVALID);     // caractère de contrôle
    CHECK(read_changed(data, size, 12 + 15, 'x') == NETPLAY_PARSE_INVALID); // texte non terminé
    packet.type = NETPLAY_PACKET_WELCOME;
    packet.player = 0;
    for (int delay = 0; delay <= 7; delay++) {
        packet.delay = (uint8_t) delay;
        if (delay >= 1 && delay <= 6) {
            check_packet(packet);
        } else {
            CHECK(netplay_packet_write(&packet, data, sizeof(data)) == 0);
        }
    }
    packet.type = NETPLAY_PACKET_REJECT;
    packet.refusal = NETPLAY_REFUSED_COMMIT;
    check_packet(packet);
    packet.refusal = NETPLAY_REFUSED_NONE;
    CHECK(netplay_packet_write(&packet, data, sizeof(data)) == 0);

    // Un million de paquets aléatoires avec un en-tête plausible : ce qui passe doit être valide.
    for (int i = 0; i < 1000000; i++) {
        NetplayPacket read;
        size = random_below(sizeof(data) + 1);
        for (size_t j = 0; j < size; j++) {
            data[j] = (uint8_t) random_u32();
        }
        if (size >= 21) {
            memcpy(data, "SKNP\0\1", 6);
            data[6] = (uint8_t) random_below(6);
            data[7] = (uint8_t) random_below(3);
            if (chance(50)) {
                data[20] = (uint8_t) ((size - 21) / 4);
            }
        }
        if (netplay_packet_read(&read, data, size) == NETPLAY_PARSE_OK) {
            uint8_t again[NETPLAY_MAX_PACKET_SIZE];
            CHECK(netplay_packet_write(&read, again, sizeof(again)) == size && memcmp(data, again, size) == 0);
            accepted++;
        }
    }
    CHECK(accepted > 0);
    extreme = netplay_input_sanitize(extreme);
    CHECK(extreme.buttons == 0xFF3F && extreme.stick_x == -85 && extreme.stick_y == 85);
    printf("protocol : octets exacts, tailles et valeurs fausses, 1000000 paquets aleatoires : OK\n");
}

/* ---------- Enregistrement d'une course ---------- */

/** Copie les `size` premiers octets de `source` dans un nouveau fichier, avec un octet modifié si offset >= 0. */
static FILE* copy_file(FILE* source, long size, long offset, int value) {
    FILE* copy = tmpfile();
    CHECK(copy != NULL);
    rewind(source);
    for (long i = 0; i < size; i++) {
        int byte = fgetc(source);
        CHECK(byte != EOF);
        fputc(i == offset ? value : byte, copy);
    }
    rewind(copy);
    return copy;
}

static void test_replay(void) {
    static NetplayReplayFrame frames[FRAMES];
    static const uint8_t expected[] = {
        'S', 'K', 'N', 'R', 0, 1, 8, 1, 0, 7, 0xAB, 0xCD, 1, 2, 3, 4, 5, 6, 7, 8, // en-tête
        0x80, 0x10, 0xAB, 85,                                                    // joueur 1
    };
    const NetplayReplayHeader header = { 8, 1, { 0, 7 }, 0xABCD, 0x0102030405060708ull };
    const long header_size = 20, frame_size = NETPLAY_NUM_PLAYERS * 4 + NETPLAY_HASH_COUNT * 8;
    NetplayReplayHeader read_header;
    NetplayReplayFrame read;
    uint8_t start[sizeof(expected)];
    FILE* file = tmpfile();
    FILE* copy;

    // Valeurs de référence de FNV-1a 64 bits.
    CHECK(netplay_hash_bytes(NETPLAY_HASH_INIT, "", 0) == 0xcbf29ce484222325ull);
    CHECK(netplay_hash_bytes(NETPLAY_HASH_INIT, "foobar", 6) == 0x85944171f73967e8ull);
    CHECK(netplay_hash_f32(NETPLAY_HASH_INIT, 1.0f) != netplay_hash_f32(NETPLAY_HASH_INIT, 1.0f + 1.1920929e-7f));

    CHECK(file != NULL);
    CHECK(netplay_replay_write_header(file, &header));
    for (int f = 0; f < FRAMES; f++) {
        for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
            frames[f].inputs[p] = random_input();
        }
        for (int i = 0; i < NETPLAY_HASH_COUNT; i++) {
            frames[f].hashes[i] = (uint64_t) random_u32() << 32 | random_u32();
        }
        if (f == 0) {
            frames[f].inputs[0].buttons = 0x8010;
            frames[f].inputs[0].stick_x = -85;
            frames[f].inputs[0].stick_y = 85;
        }
        CHECK(netplay_replay_write_frame(file, &frames[f]));
    }
    CHECK(ftell(file) == header_size + FRAMES * frame_size);

    // Mêmes octets sous Linux et Windows, puis relecture complète.
    rewind(file);
    CHECK(fread(start, sizeof(start), 1, file) == 1 && memcmp(start, expected, sizeof(expected)) == 0);
    rewind(file);
    CHECK(netplay_replay_read_header(file, &read_header) == NETPLAY_REPLAY_OK);
    CHECK(read_header.track == 8 && read_header.cc == 1 && read_header.characters[0] == 0 &&
          read_header.characters[1] == 7 && read_header.seed == 0xABCD &&
          read_header.options_hash == header.options_hash);
    for (int f = 0; f < FRAMES; f++) {
        CHECK(netplay_replay_read_frame(file, &read) == NETPLAY_REPLAY_OK);
        for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
            CHECK(same_input(read.inputs[p], frames[f].inputs[p]));
        }
        CHECK(memcmp(read.hashes, frames[f].hashes, sizeof(read.hashes)) == 0);
    }
    CHECK(netplay_replay_read_frame(file, &read) == NETPLAY_REPLAY_END);

    // Fichier coupé à chaque octet possible des deux premières images.
    for (long size = 0; size < header_size + 2 * frame_size; size++) {
        long rest = size - header_size;
        copy = copy_file(file, size, -1, 0);
        if (rest < 0) {
            CHECK(netplay_replay_read_header(copy, &read_header) == NETPLAY_REPLAY_INVALID);
        } else {
            CHECK(netplay_replay_read_header(copy, &read_header) == NETPLAY_REPLAY_OK);
            for (; rest >= frame_size; rest -= frame_size) {
                CHECK(netplay_replay_read_frame(copy, &read) == NETPLAY_REPLAY_OK);
            }
            CHECK(netplay_replay_read_frame(copy, &read) ==
                  (rest == 0 ? NETPLAY_REPLAY_END : NETPLAY_REPLAY_TRUNCATED));
        }
        fclose(copy);
    }

    copy = copy_file(file, header_size, 0, 'X'); // signature
    CHECK(netplay_replay_read_header(copy, &read_header) == NETPLAY_REPLAY_INVALID);
    fclose(copy);
    copy = copy_file(file, header_size, 5, 2); // version
    CHECK(netplay_replay_read_header(copy, &read_header) == NETPLAY_REPLAY_INVALID);
    fclose(copy);
    copy = copy_file(file, header_size + frame_size, header_size + 2, 86); // stick impossible
    CHECK(netplay_replay_read_header(copy, &read_header) == NETPLAY_REPLAY_OK);
    CHECK(netplay_replay_read_frame(copy, &read) == NETPLAY_REPLAY_INVALID);
    fclose(copy);
    fclose(file);
    printf("replay : %d images relues a l'identique, fichiers coupes ou abimes : OK\n", FRAMES);
}

/* ---------- Connexion refusée ---------- */

static NetplayRefusal connect_with(const NetplayBuildInfo* host_build, const NetplayBuildInfo* client_build) {
    static const NetplayInput neutral = { 0, 0, 0 };
    NetplaySession host, client;
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    NetplayReceiveResult result;
    size_t size;

    CHECK(netplay_session_init_host(&host, host_build, 3));
    CHECK(netplay_session_init_client(&client, client_build, 77));
    size = netplay_session_write(&client, data, sizeof(data));
    result = netplay_session_receive(&host, data, size, false);
    if (result == NETPLAY_RECEIVED_REFUSED) {
        NetplayInput inputs[NETPLAY_NUM_PLAYERS];
        CHECK(host.state == NETPLAY_STATE_WAITING); // l'hôte peut encore accueillir quelqu'un d'autre
        size = netplay_session_write_reject(&host, data, sizeof(data));
        CHECK(netplay_session_receive(&client, data, size, true) == NETPLAY_RECEIVED_OK);
        CHECK(client.state == NETPLAY_STATE_REFUSED);
        netplay_session_submit(&client, neutral);
        CHECK(!netplay_session_advance(&client, inputs));
        CHECK(netplay_session_write(&client, data, sizeof(data)) == 0);
        return client.refusal;
    }
    CHECK(result == NETPLAY_RECEIVED_NEW_PEER);
    size = netplay_session_write(&host, data, sizeof(data));
    CHECK(netplay_session_receive(&client, data, size, true) == NETPLAY_RECEIVED_OK);
    CHECK(client.state == NETPLAY_STATE_RUNNING && client.delay == 3); // délai de l'hôte
    return NETPLAY_REFUSED_NONE;
}

static void test_refusal(void) {
    NetplayBuildInfo other = sBuild;
    NetplaySession host, client;
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    size_t size;

    CHECK(connect_with(&sBuild, &sBuild) == NETPLAY_REFUSED_NONE);
    strcpy(other.game_version, "1.0.1");
    CHECK(connect_with(&sBuild, &other) == NETPLAY_REFUSED_GAME_VERSION);
    other = sBuild;
    strcat(other.commit, "-dirty");
    CHECK(connect_with(&sBuild, &other) == NETPLAY_REFUSED_COMMIT);
    other = sBuild;
    other.options_hash ^= (uint64_t) 1 << 63;
    CHECK(connect_with(&sBuild, &other) == NETPLAY_REFUSED_OPTIONS);
    other = sBuild;
    other.commit[0] = '\0'; // commit inconnu des deux côtés : refusé quand même
    CHECK(connect_with(&other, &other) == NETPLAY_REFUSED_COMMIT);

    // Autre version du protocole.
    CHECK(netplay_session_init_host(&host, &sBuild, 2));
    CHECK(netplay_session_init_client(&client, &sBuild, 5));
    size = netplay_session_write(&client, data, sizeof(data));
    data[5]++;
    CHECK(netplay_session_receive(&host, data, size, false) == NETPLAY_RECEIVED_REFUSED);
    size = netplay_session_write_reject(&host, data, sizeof(data));
    CHECK(netplay_session_receive(&client, data, size, true) == NETPLAY_RECEIVED_OK);
    CHECK(client.refusal == NETPLAY_REFUSED_PROTOCOL);

    CHECK(!netplay_session_init_host(&host, &sBuild, 0));
    CHECK(!netplay_session_init_host(&host, &sBuild, 7));
    memset(other.commit, 'a', sizeof(other.commit)); // texte non terminé
    CHECK(!netplay_session_init_host(&host, &other, 2));
    printf("refusal : protocole, version du jeu, commit, options, commit inconnu : OK\n");
}

/* ---------- Paquets bien formés mais mensongers ---------- */

static NetplayReceiveResult give(NetplaySession* session, NetplayPacket packet, bool from_peer) {
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    size_t size = netplay_packet_write(&packet, data, sizeof(data));
    CHECK(size > 0);
    return netplay_session_receive(session, data, size, from_peer);
}

static void test_session(void) {
    NetplaySession host, client, before;
    NetplayInput inputs[NETPLAY_NUM_PLAYERS];
    NetplayInput first = { 0x8000, 10, -10 }, second = { 0x4000, 20, -20 };
    NetplayPacket packet;
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    size_t size;

    CHECK(netplay_session_init_host(&host, &sBuild, 2));
    CHECK(netplay_session_init_client(&client, &sBuild, 9));
    size = netplay_session_write(&client, data, sizeof(data));
    CHECK(netplay_session_receive(&host, data, size, false) == NETPLAY_RECEIVED_NEW_PEER);
    CHECK(give(&host, input_packet(1, 9, 2, 2, 0), true) == NETPLAY_RECEIVED_OK);
    CHECK(host.state == NETPLAY_STATE_RUNNING);

    // Aucun de ces paquets ne doit changer quoi que ce soit.
    before = host;
    CHECK(give(&host, input_packet(1, 9, 2, 2, 1), false) == NETPLAY_RECEIVED_IGNORED);         // autre adresse
    CHECK(give(&host, input_packet(1, 8, 2, 2, 1), true) == NETPLAY_RECEIVED_IGNORED);          // autre session
    CHECK(give(&host, input_packet(0, 9, 2, 2, 1), true) == NETPLAY_RECEIVED_IGNORED);          // notre numéro
    CHECK(give(&host, input_packet(1, 9, 3, 2, 1), true) == NETPLAY_RECEIVED_IGNORED);          // trou
    CHECK(give(&host, input_packet(1, 9, 2, 3, 1), true) == NETPLAY_RECEIVED_IGNORED);          // accusé impossible
    CHECK(give(&host, input_packet(1, 9, 2, 2, 4), true) == NETPLAY_RECEIVED_IGNORED);          // trop en avance
    CHECK(give(&host, input_packet(1, 9, UINT32_MAX, 2, 16), true) == NETPLAY_RECEIVED_IGNORED); // débordement
    CHECK(netplay_session_receive(&host, data, size, true) == NETPLAY_RECEIVED_IGNORED);        // HELLO en retard
    CHECK(memcmp(&before, &host, sizeof(host)) == 0);

    // Une touche déjà reçue n'est pas remplacée ; un rappel pendant l'attente ne change pas les nôtres.
    packet = input_packet(1, 9, 2, 2, 1);
    packet.inputs[0] = first;
    CHECK(give(&host, packet, true) == NETPLAY_RECEIVED_OK);
    packet.inputs[0] = second;
    CHECK(give(&host, packet, true) == NETPLAY_RECEIVED_OK);
    for (int i = 0; i < 3; i++) {
        netplay_session_submit(&host, first);
        netplay_session_submit(&host, second);
        CHECK(netplay_session_advance(&host, inputs));
    }
    CHECK(same_input(inputs[0], first) && same_input(inputs[1], first));
    netplay_session_submit(&host, first);
    CHECK(!netplay_session_advance(&host, inputs) && host.frame == 3); // attend l'autre joueur
    printf("session : paquets mensongers sans effet, touches jamais remplacees, attente : OK\n");
}

/* ---------- Faux réseau, en temps simulé ---------- */

typedef struct {
    const char* name;
    uint32_t latency_min, latency_max; // aller simple, en ms ; un écart mélange l'ordre
    uint32_t loss, duplicate, garbage; // en %
} Network;

typedef struct {
    uint8_t data[NETPLAY_MAX_PACKET_SIZE];
    size_t size;
    uint64_t arrival;
    uint32_t number;
    bool used, from_peer;
} Flying;

#define MAX_FLYING 512

typedef struct {
    Flying packets[MAX_FLYING];
    uint32_t sent, lost, duplicated, reordered, garbage;
    uint32_t last_number;
} Link;

static Link sLinks[NETPLAY_NUM_PLAYERS]; // sLinks[p] : paquets en route vers p

static void link_add(Link* link, const Network* net, const uint8_t* data, size_t size, uint64_t now, bool from_peer) {
    for (int i = 0; i < MAX_FLYING; i++) {
        Flying* f = &link->packets[i];
        if (!f->used) {
            memcpy(f->data, data, size);
            f->size = size;
            f->arrival = now + net->latency_min + random_below(net->latency_max - net->latency_min + 1);
            f->number = link->sent;
            f->used = true;
            f->from_peer = from_peer;
            return;
        }
    }
    CHECK(!"trop de paquets en route");
}

static void link_send(Link* link, const Network* net, const uint8_t* data, size_t size, uint64_t now) {
    link->sent++;
    if (chance(net->garbage)) {
        uint8_t fake[NETPLAY_MAX_PACKET_SIZE];
        memcpy(fake, data, size);
        link->garbage++;
        if (chance(50)) {
            link_add(link, net, fake, random_below((uint32_t) size), now, true); // tronqué
        } else {
            fake[size - 1] ^= 1; // valeur modifiée, envoyée par un inconnu
            link_add(link, net, fake, size, now, false);
        }
    }
    if (chance(net->loss)) {
        link->lost++;
        return;
    }
    link_add(link, net, data, size, now, true);
    if (chance(net->duplicate)) {
        link->duplicated++;
        link_add(link, net, data, size, now, true);
    }
}

/** Joue FRAMES images et vérifie les deux côtés. */
static void run_network(const Network* net, uint8_t delay, uint32_t seed, bool print) {
    NetplaySession sessions[NETPLAY_NUM_PLAYERS];
    uint64_t next_update[NETPLAY_NUM_PLAYERS] = { 0, 500 }; // le client arrive 500 ms après l'hôte
    uint64_t now, started = 0;

    sRandom = seed;
    memset(sRecords, 0, sizeof(sRecords));
    memset(sLinks, 0, sizeof(sLinks));
    CHECK(netplay_session_init_host(&sessions[0], &sBuild, delay));
    CHECK(netplay_session_init_client(&sessions[1], &sBuild, random_u32()));

    for (now = 0; sRecords[0].frames < FRAMES || sRecords[1].frames < FRAMES; now++) {
        CHECK(now < 3600 * 1000); // une heure simulée : la partie est bloquée
        for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
            NetplaySession* session = &sessions[p];
            Record* record = &sRecords[p];
            NetplayInput typed, inputs[NETPLAY_NUM_PLAYERS];
            uint8_t data[NETPLAY_MAX_PACKET_SIZE];
            uint32_t local_next;
            size_t size;

            if (now < next_update[p]) {
                continue;
            }
            for (int i = 0; i < MAX_FLYING; i++) {
                Flying* f = &sLinks[p].packets[i];
                if (f->used && f->arrival <= now) {
                    f->used = false;
                    if (f->number < sLinks[p].last_number) {
                        sLinks[p].reordered++;
                    }
                    sLinks[p].last_number = f->number;
                    netplay_session_receive(session, f->data, f->size, f->from_peer);
                }
            }
            typed = random_input();
            local_next = session->local_next;
            if (record->frames < FRAMES) {
                netplay_session_submit(session, typed);
            }
            if (session->local_next != local_next) {
                record->typed[local_next] = typed;
            }
            size = netplay_session_write(session, data, sizeof(data));
            if (size > 0) {
                link_send(&sLinks[1 - p], net, data, size, now);
            }
            if (record->frames < FRAMES && netplay_session_advance(session, inputs)) {
                if (started == 0) {
                    started = now;
                }
                memcpy(record->played[record->frames++], inputs, sizeof(inputs));
                next_update[p] = now + 33;
            } else {
                record->stalls += session->state == NETPLAY_STATE_RUNNING && record->frames < FRAMES;
                next_update[p] = now + 8; // en attente : on réessaie plus vite
            }
        }
    }
    check_records(sessions[1].delay);
    CHECK(sessions[0].delay == delay && sessions[1].delay == delay);
    // Le scénario doit vraiment avoir eu lieu.
    CHECK((net->loss > 0) == (sLinks[0].lost > 0));
    CHECK((net->duplicate > 0) == (sLinks[0].duplicated > 0));
    CHECK((net->garbage > 0) == (sLinks[0].garbage > 0));
    CHECK(net->latency_max < net->latency_min + 60 || sLinks[0].reordered > 0);
    if (print) {
        printf("%-21s| %4u | %5u | %6u | %7u | %8u | %7u | %5.1f img/s\n", net->name, delay,
               sLinks[0].sent + sLinks[1].sent, sLinks[0].lost + sLinks[1].lost,
               sLinks[0].duplicated + sLinks[1].duplicated, sLinks[0].reordered + sLinks[1].reordered,
               sLinks[0].garbage + sLinks[1].garbage, FRAMES * 1000.0 / (double) (now - started));
    }
}

static void test_network(void) {
    static const Network networks[] = {
        { "parfait", 0, 0, 0, 0, 0 },
        { "latence 20 ms", 20, 20, 0, 0, 0 },
        { "latence 100 ms", 100, 100, 0, 0, 0 },
        { "pertes 20 %", 5, 5, 20, 0, 0 },
        { "doublons 30 %", 5, 5, 0, 30, 0 },
        { "desordre 5-100 ms", 5, 100, 0, 0, 0 },
        { "paquets faux 30 %", 5, 5, 0, 0, 30 },
        { "tout a la fois", 5, 100, 30, 20, 20 },
        { "pertes 80 %", 5, 100, 80, 20, 20 },
    };
    int runs = 0;

    printf("scenario             | delai | envoyes | perdus | doubles | desordre | faux | vitesse\n");
    for (size_t i = 0; i < sizeof(networks) / sizeof(networks[0]); i++) {
        run_network(&networks[i], NETPLAY_DEFAULT_DELAY, 1234, true);
    }
    // Tous les délais, avec plusieurs graines, sur les deux pires réseaux.
    for (uint8_t delay = NETPLAY_MIN_DELAY; delay <= NETPLAY_MAX_DELAY; delay++) {
        for (uint32_t seed = 1; seed <= 5; seed++) {
            run_network(&networks[7], delay, seed, false);
            run_network(&networks[8], delay, seed, false);
            runs += 2;
        }
    }
    printf("network : %d images identiques dans chaque scenario, + %d parties (delais 1 a 6) : OK\n", FRAMES, runs);
}

/* ---------- Vraies sockets sur 127.0.0.1 ---------- */

static void update_recorded(Netplay* netplay, Record* record) {
    NetplayInput typed = random_input(), inputs[NETPLAY_NUM_PLAYERS];
    uint32_t local_next = netplay_session(netplay)->local_next;
    bool ready;

    // Le client apprend le délai pendant netplay_update() : ses touches commencent alors à cette image.
    if (netplay_session(netplay)->state == NETPLAY_STATE_JOINING) {
        local_next = NETPLAY_DEFAULT_DELAY;
    }
    ready = netplay_update(netplay, typed, inputs);
    if (netplay_session(netplay)->local_next == local_next + 1 && local_next < FRAMES) {
        record->typed[local_next] = typed;
    }
    if (ready && record->frames < FRAMES) {
        memcpy(record->played[record->frames++], inputs, sizeof(inputs));
    }
}

static void test_sockets(void) {
    static const NetplayInput neutral = { 0, 0, 0 };
    NetplayBuildInfo other = sBuild;
    NetplayInput inputs[NETPLAY_NUM_PLAYERS];
    Netplay *host, *client, *intruder;
    NetplaySocket stranger;
    NetplayAddress address, from;
    uint8_t junk[2000] = { 'S', 'K', 'N', 'P', 0, 1, 4 };
    size_t size;
    time_t limit = time(NULL) + 50;

    memset(sRecords, 0, sizeof(sRecords));
    CHECK(netplay_join("pas une adresse", 7777, &sBuild) == NULL);
    CHECK(netplay_join("127.0.0.1", 0, &sBuild) == NULL);
    CHECK(netplay_host(0, 7, &sBuild) == NULL);
    host = netplay_host(0, NETPLAY_DEFAULT_DELAY, &sBuild);
    CHECK(host != NULL && netplay_port(host) != 0);
    CHECK(netplay_host(netplay_port(host), 2, &sBuild) == NULL); // port déjà pris

    // Un jeu différent est refusé, puis l'hôte accepte quand même le bon joueur.
    other.options_hash++;
    intruder = netplay_join("127.0.0.1", netplay_port(host), &other);
    CHECK(intruder != NULL);
    while (netplay_session(intruder)->state != NETPLAY_STATE_REFUSED) {
        CHECK(time(NULL) < limit);
        netplay_update(intruder, neutral, inputs);
        netplay_update(host, neutral, inputs);
    }
    CHECK(netplay_session(intruder)->refusal == NETPLAY_REFUSED_OPTIONS);
    netplay_close(intruder);

    CHECK(netplay_socket_open(&stranger, 0));
    CHECK(!netplay_socket_receive(&stranger, &from, junk, sizeof(junk), &size)); // ne bloque pas
    CHECK(netplay_address_parse(&address, "127.0.0.1", netplay_port(host)));

    client = netplay_join("127.0.0.1", netplay_port(host), &sBuild);
    CHECK(client != NULL);
    while (sRecords[0].frames < FRAMES || sRecords[1].frames < FRAMES) {
        CHECK(time(NULL) < limit);
        if (chance(10)) { // un inconnu envoie n'importe quoi, y compris des paquets vides ou trop grands
            netplay_socket_send(&stranger, address, junk, random_below(sizeof(junk)));
        }
        update_recorded(host, &sRecords[0]);
        update_recorded(client, &sRecords[1]);
    }
    check_records(NETPLAY_DEFAULT_DELAY);
    netplay_socket_close(&stranger);
    netplay_close(client);
    netplay_close(host);
    printf("sockets : %d images identiques sur 127.0.0.1, intrus refuse : OK\n", FRAMES);
}

int main(int argc, char** argv) {
    static const struct {
        const char* name;
        void (*run)(void);
    } tests[] = {
        { "protocol", test_protocol }, { "replay", test_replay },   { "refusal", test_refusal },
        { "session", test_session },   { "network", test_network }, { "sockets", test_sockets },
    };
    bool found = false;

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (argc < 2 || strcmp(argv[1], tests[i].name) == 0) {
            tests[i].run();
            found = true;
        }
    }
    if (!found) {
        printf("Test inconnu : %s\n", argv[1]);
    }
    return found ? 0 : 1;
}
