#include "netplay_protocol.h"

#include <string.h>

#define MAGIC 0x534B4E50u // "SKNP"

#define HEADER_SIZE 12
#define BUILD_INFO_SIZE (NETPLAY_GAME_VERSION_SIZE + NETPLAY_COMMIT_SIZE + 8)
#define HELLO_SIZE (HEADER_SIZE + BUILD_INFO_SIZE)
#define WELCOME_SIZE (HELLO_SIZE + 1)
#define REJECT_SIZE (HEADER_SIZE + 1)
#define INPUT_BASE_SIZE (HEADER_SIZE + 9)
#define INPUT_ENTRY_SIZE 4

_Static_assert(WELCOME_SIZE <= NETPLAY_MAX_PACKET_SIZE, "NETPLAY_MAX_PACKET_SIZE est trop petit");
_Static_assert(INPUT_BASE_SIZE + NETPLAY_MAX_INPUTS * INPUT_ENTRY_SIZE <= NETPLAY_MAX_PACKET_SIZE,
               "NETPLAY_MAX_PACKET_SIZE est trop petit");

// Les nombres sont écrits octet par octet : le résultat ne dépend ni du processeur, ni du compilateur.

static uint8_t* put_u8(uint8_t* p, uint8_t v) {
    p[0] = v;
    return p + 1;
}

static uint8_t* put_u16(uint8_t* p, uint16_t v) {
    p = put_u8(p, (uint8_t) (v >> 8));
    return put_u8(p, (uint8_t) v);
}

static uint8_t* put_u32(uint8_t* p, uint32_t v) {
    p = put_u16(p, (uint16_t) (v >> 16));
    return put_u16(p, (uint16_t) v);
}

static uint8_t* put_u64(uint8_t* p, uint64_t v) {
    p = put_u32(p, (uint32_t) (v >> 32));
    return put_u32(p, (uint32_t) v);
}

static uint16_t get_u16(const uint8_t* p) {
    return (uint16_t) ((p[0] << 8) | p[1]);
}

static uint32_t get_u32(const uint8_t* p) {
    return ((uint32_t) get_u16(p) << 16) | get_u16(p + 2);
}

static uint64_t get_u64(const uint8_t* p) {
    return ((uint64_t) get_u32(p) << 32) | get_u32(p + 4);
}

static int8_t get_s8(const uint8_t* p) {
    return (int8_t) (p[0] < 128 ? p[0] : p[0] - 256);
}

/** Un texte valide contient des caractères ASCII affichables, puis uniquement des zéros. */
static bool text_is_valid(const char* text, size_t size) {
    size_t length = 0;
    while (length < size && text[length] != '\0') {
        if (text[length] < 0x20 || text[length] > 0x7E) {
            return false;
        }
        length++;
    }
    if (length == size) {
        return false;
    }
    for (size_t i = length; i < size; i++) {
        if (text[i] != '\0') {
            return false;
        }
    }
    return true;
}

static bool stick_is_valid(int8_t value) {
    return value >= -NETPLAY_STICK_MAX && value <= NETPLAY_STICK_MAX;
}

static bool input_is_valid(NetplayInput input) {
    return (input.buttons & ~NETPLAY_BUTTON_MASK) == 0 && stick_is_valid(input.stick_x) &&
           stick_is_valid(input.stick_y);
}

static bool build_is_valid(const NetplayBuildInfo* build) {
    return text_is_valid(build->game_version, sizeof(build->game_version)) &&
           text_is_valid(build->commit, sizeof(build->commit));
}

/** Vérifie les valeurs. Sert à la lecture comme à l'écriture : on n'envoie jamais un paquet refusé en face. */
static bool packet_is_valid(const NetplayPacket* packet) {
    // Joueur 0 = hôte, joueur 1 = client.
    switch (packet->type) {
        case NETPLAY_PACKET_HELLO:
            return packet->player == 1 && build_is_valid(&packet->build);
        case NETPLAY_PACKET_WELCOME:
            return packet->player == 0 && build_is_valid(&packet->build) && packet->delay >= NETPLAY_MIN_DELAY &&
                   packet->delay <= NETPLAY_MAX_DELAY;
        case NETPLAY_PACKET_REJECT:
            return packet->player == 0 && packet->refusal >= NETPLAY_REFUSED_PROTOCOL &&
                   packet->refusal <= NETPLAY_REFUSED_OPTIONS;
        case NETPLAY_PACKET_INPUT:
            if (packet->player >= NETPLAY_NUM_PLAYERS || packet->input_count > NETPLAY_MAX_INPUTS) {
                return false;
            }
            for (size_t i = 0; i < packet->input_count; i++) {
                if (!input_is_valid(packet->inputs[i])) {
                    return false;
                }
            }
            return true;
    }
    return false;
}

/** Taille exacte attendue pour ce paquet, ou 0 si le type est inconnu. */
static size_t packet_size(NetplayPacketType type, uint8_t input_count) {
    switch (type) {
        case NETPLAY_PACKET_HELLO:
            return HELLO_SIZE;
        case NETPLAY_PACKET_WELCOME:
            return WELCOME_SIZE;
        case NETPLAY_PACKET_REJECT:
            return REJECT_SIZE;
        case NETPLAY_PACKET_INPUT:
            return INPUT_BASE_SIZE + (size_t) input_count * INPUT_ENTRY_SIZE;
    }
    return 0;
}

size_t netplay_packet_write(const NetplayPacket* packet, uint8_t* buffer, size_t capacity) {
    size_t size = packet_size(packet->type, packet->input_count);
    uint8_t* p = buffer;

    if (!packet_is_valid(packet) || size > capacity) {
        return 0;
    }

    p = put_u32(p, MAGIC);
    p = put_u16(p, NETPLAY_PROTOCOL_VERSION);
    p = put_u8(p, (uint8_t) packet->type);
    p = put_u8(p, packet->player);
    p = put_u32(p, packet->session);

    switch (packet->type) {
        case NETPLAY_PACKET_HELLO:
        case NETPLAY_PACKET_WELCOME:
            memcpy(p, packet->build.game_version, NETPLAY_GAME_VERSION_SIZE);
            p += NETPLAY_GAME_VERSION_SIZE;
            memcpy(p, packet->build.commit, NETPLAY_COMMIT_SIZE);
            p += NETPLAY_COMMIT_SIZE;
            p = put_u64(p, packet->build.options_hash);
            if (packet->type == NETPLAY_PACKET_WELCOME) {
                put_u8(p, packet->delay);
            }
            break;
        case NETPLAY_PACKET_REJECT:
            put_u8(p, (uint8_t) packet->refusal);
            break;
        case NETPLAY_PACKET_INPUT:
            p = put_u32(p, packet->first_frame);
            p = put_u32(p, packet->ack);
            p = put_u8(p, packet->input_count);
            for (size_t i = 0; i < packet->input_count; i++) {
                p = put_u16(p, packet->inputs[i].buttons);
                p = put_u8(p, (uint8_t) packet->inputs[i].stick_x);
                p = put_u8(p, (uint8_t) packet->inputs[i].stick_y);
            }
            break;
    }
    return size;
}

NetplayParseResult netplay_packet_read(NetplayPacket* packet, const uint8_t* data, size_t size) {
    const uint8_t* p = data + HEADER_SIZE;
    uint8_t input_count = 0;

    memset(packet, 0, sizeof(*packet));
    if (size < HEADER_SIZE || size > NETPLAY_MAX_PACKET_SIZE || get_u32(data) != MAGIC) {
        return NETPLAY_PARSE_INVALID;
    }
    packet->version = get_u16(data + 4);
    packet->type = (NetplayPacketType) data[6];
    packet->player = data[7];
    packet->session = get_u32(data + 8);

    // L'en-tête et REJECT ne changeront jamais de format : deux versions différentes peuvent ainsi se
    // dire qu'elles sont incompatibles.
    if (packet->version != NETPLAY_PROTOCOL_VERSION && packet->type != NETPLAY_PACKET_REJECT) {
        return NETPLAY_PARSE_OTHER_VERSION;
    }

    if (packet->type == NETPLAY_PACKET_INPUT) {
        if (size < INPUT_BASE_SIZE) {
            return NETPLAY_PARSE_INVALID;
        }
        input_count = data[INPUT_BASE_SIZE - 1];
        if (input_count > NETPLAY_MAX_INPUTS) {
            return NETPLAY_PARSE_INVALID;
        }
    }
    if (size != packet_size(packet->type, input_count)) { // vaut 0 si le type est inconnu
        return NETPLAY_PARSE_INVALID;
    }

    // À partir d'ici, la taille est vérifiée : aucune lecture ne peut sortir de `data`.
    switch (packet->type) {
        case NETPLAY_PACKET_HELLO:
        case NETPLAY_PACKET_WELCOME:
            memcpy(packet->build.game_version, p, NETPLAY_GAME_VERSION_SIZE);
            p += NETPLAY_GAME_VERSION_SIZE;
            memcpy(packet->build.commit, p, NETPLAY_COMMIT_SIZE);
            p += NETPLAY_COMMIT_SIZE;
            packet->build.options_hash = get_u64(p);
            p += 8;
            if (packet->type == NETPLAY_PACKET_WELCOME) {
                packet->delay = p[0];
            }
            break;
        case NETPLAY_PACKET_REJECT:
            packet->refusal = (NetplayRefusal) p[0];
            break;
        case NETPLAY_PACKET_INPUT:
            packet->first_frame = get_u32(p);
            packet->ack = get_u32(p + 4);
            packet->input_count = input_count;
            p += 9;
            for (size_t i = 0; i < input_count; i++, p += INPUT_ENTRY_SIZE) {
                packet->inputs[i].buttons = get_u16(p);
                packet->inputs[i].stick_x = get_s8(p + 2);
                packet->inputs[i].stick_y = get_s8(p + 3);
            }
            break;
    }
    return packet_is_valid(packet) ? NETPLAY_PARSE_OK : NETPLAY_PARSE_INVALID;
}

static int8_t clamp_stick(int8_t value) {
    if (value > NETPLAY_STICK_MAX) {
        return NETPLAY_STICK_MAX;
    }
    if (value < -NETPLAY_STICK_MAX) {
        return -NETPLAY_STICK_MAX;
    }
    return value;
}

NetplayInput netplay_input_sanitize(NetplayInput input) {
    input.buttons &= NETPLAY_BUTTON_MASK;
    input.stick_x = clamp_stick(input.stick_x);
    input.stick_y = clamp_stick(input.stick_y);
    return input;
}
