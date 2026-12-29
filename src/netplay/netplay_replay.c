#include "netplay_replay.h"

#define MAGIC "SKNR"
#define FILE_VERSION 1

#define HEADER_SIZE (4 + 2 + 2 + NETPLAY_NUM_PLAYERS + 2 + 8)
#define FRAME_SIZE (NETPLAY_NUM_PLAYERS * 4 + NETPLAY_HASH_COUNT * 8)

// Comme les paquets, les nombres sont en gros-boutiste : un fichier fait sous Linux se relit sous Windows.

static uint8_t* put(uint8_t* p, uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; i--) {
        *p++ = (uint8_t) (value >> (8 * i));
    }
    return p;
}

static uint64_t get(const uint8_t** p, int bytes) {
    uint64_t value = 0;
    for (int i = 0; i < bytes; i++) {
        value = value << 8 | *(*p)++;
    }
    return value;
}

static int8_t get_s8(const uint8_t** p) {
    int value = (int) get(p, 1);
    return (int8_t) (value < 128 ? value : value - 256);
}

bool netplay_replay_write_header(FILE* file, const NetplayReplayHeader* header) {
    uint8_t data[HEADER_SIZE];
    uint8_t* p = data + 4;

    memcpy(data, MAGIC, 4);
    p = put(p, FILE_VERSION, 2);
    p = put(p, header->track, 1);
    p = put(p, header->cc, 1);
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        p = put(p, header->characters[i], 1);
    }
    p = put(p, header->seed, 2);
    put(p, header->options_hash, 8);
    return fwrite(data, sizeof(data), 1, file) == 1;
}

bool netplay_replay_write_frame(FILE* file, const NetplayReplayFrame* frame) {
    uint8_t data[FRAME_SIZE];
    uint8_t* p = data;

    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        p = put(p, frame->inputs[i].buttons, 2);
        p = put(p, (uint8_t) frame->inputs[i].stick_x, 1);
        p = put(p, (uint8_t) frame->inputs[i].stick_y, 1);
    }
    for (int i = 0; i < NETPLAY_HASH_COUNT; i++) {
        p = put(p, frame->hashes[i], 8);
    }
    return fwrite(data, sizeof(data), 1, file) == 1;
}

NetplayReplayResult netplay_replay_read_header(FILE* file, NetplayReplayHeader* header) {
    uint8_t data[HEADER_SIZE];
    const uint8_t* p = data + 4;

    if (fread(data, sizeof(data), 1, file) != 1 || memcmp(data, MAGIC, 4) != 0 || get(&p, 2) != FILE_VERSION) {
        return NETPLAY_REPLAY_INVALID;
    }
    header->track = (uint8_t) get(&p, 1);
    header->cc = (uint8_t) get(&p, 1);
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        header->characters[i] = (uint8_t) get(&p, 1);
    }
    header->seed = (uint16_t) get(&p, 2);
    header->options_hash = get(&p, 8);
    return NETPLAY_REPLAY_OK;
}

NetplayReplayResult netplay_replay_read_frame(FILE* file, NetplayReplayFrame* frame) {
    uint8_t data[FRAME_SIZE];
    const uint8_t* p = data;
    size_t size = fread(data, 1, sizeof(data), file);

    if (size != sizeof(data)) {
        if (ferror(file)) {
            return NETPLAY_REPLAY_INVALID;
        }
        return size == 0 ? NETPLAY_REPLAY_END : NETPLAY_REPLAY_TRUNCATED;
    }
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        NetplayInput input, checked;
        input.buttons = (uint16_t) get(&p, 2);
        input.stick_x = get_s8(&p);
        input.stick_y = get_s8(&p);
        checked = netplay_input_sanitize(input);
        if (checked.buttons != input.buttons || checked.stick_x != input.stick_x ||
            checked.stick_y != input.stick_y) {
            return NETPLAY_REPLAY_INVALID;
        }
        frame->inputs[i] = input;
    }
    for (int i = 0; i < NETPLAY_HASH_COUNT; i++) {
        frame->hashes[i] = get(&p, 8);
    }
    return NETPLAY_REPLAY_OK;
}
