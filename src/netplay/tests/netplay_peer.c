/**
 * Un joueur avec de fausses touches, à lancer deux fois (deux terminaux ou deux PC) :
 *     netplay_peer --host 7777
 *     netplay_peer --join 127.0.0.1:7777
 * Options : --delay N (hôte), --frames N (identique des deux côtés), --commit TEXTE.
 * À la fin, les deux programmes doivent afficher la même empreinte.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "netplay.h"
#include "netplay_socket.h"

#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
static void sleep_ms(long ms) {
    struct timespec duration = { ms / 1000, ms % 1000 * 1000000 };
    nanosleep(&duration, NULL);
}
#endif

#define TIMEOUT_SECONDS 30

static int usage(void) {
    printf("Usage : netplay_peer --host PORT | --join IP:PORT [--delay N] [--frames N] [--commit TEXTE]\n");
    return 2;
}

/** Lit un entier entre min et max. */
static bool parse_number(const char* text, long min, long max, long* value) {
    char* end;
    *value = strtol(text, &end, 10);
    return end != text && *end == '\0' && *value >= min && *value <= max;
}

static uint32_t hash_byte(uint32_t hash, uint8_t byte) { // FNV-1a
    return (hash ^ byte) * 16777619u;
}

int main(int argc, char** argv) {
    static const char* const refusals[] = { "", "protocole", "version du jeu", "commit", "options" };
    NetplayBuildInfo build = { "test", "test", 0 };
    long port = 0, delay = NETPLAY_DEFAULT_DELAY, frames = 10000;
    char ip[16] = "";
    bool is_host = false;
    uint32_t random, frame = 0, hash = 2166136261u;
    time_t last_progress;
    Netplay* netplay;

    for (int i = 1; i < argc; i += 2) {
        const char* value = i + 1 < argc ? argv[i + 1] : "";
        bool ok = false;
        if (strcmp(argv[i], "--host") == 0) {
            is_host = true;
            ok = parse_number(value, 1, 65535, &port);
        } else if (strcmp(argv[i], "--join") == 0) {
            const char* colon = strchr(value, ':');
            if (colon != NULL && (size_t) (colon - value) < sizeof(ip)) {
                memcpy(ip, value, (size_t) (colon - value));
                ok = parse_number(colon + 1, 1, 65535, &port);
            }
        } else if (strcmp(argv[i], "--delay") == 0) {
            ok = parse_number(value, NETPLAY_MIN_DELAY, NETPLAY_MAX_DELAY, &delay);
        } else if (strcmp(argv[i], "--frames") == 0) {
            ok = parse_number(value, 1, 10000000, &frames);
        } else if (strcmp(argv[i], "--commit") == 0 && strlen(value) < sizeof(build.commit)) {
            strcpy(build.commit, value);
            ok = true;
        }
        if (!ok) {
            return usage();
        }
    }
    if (port == 0 || is_host == (ip[0] != '\0')) {
        return usage();
    }

    netplay = is_host ? netplay_host((uint16_t) port, (uint8_t) delay, &build)
                      : netplay_join(ip, (uint16_t) port, &build);
    if (netplay == NULL || !netplay_system_random(&random)) {
        printf("Impossible d'ouvrir la connexion (port deja pris ou adresse invalide ?)\n");
        return 1;
    }
    printf("%s\n", is_host ? "En attente d'un joueur..." : "Connexion...");
    fflush(stdout);

    last_progress = time(NULL);
    while (frame < (uint32_t) frames) {
        NetplayInput local, inputs[NETPLAY_NUM_PLAYERS];
        random = random * 1664525u + 1013904223u;
        local.buttons = (uint16_t) (random >> 16);
        local.stick_x = (int8_t) (random >> 8);
        local.stick_y = (int8_t) (random >> 20);

        if (netplay_update(netplay, local, inputs)) {
            for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
                hash = hash_byte(hash, (uint8_t) (inputs[p].buttons >> 8));
                hash = hash_byte(hash, (uint8_t) inputs[p].buttons);
                hash = hash_byte(hash, (uint8_t) inputs[p].stick_x);
                hash = hash_byte(hash, (uint8_t) inputs[p].stick_y);
            }
            frame++;
            last_progress = time(NULL);
        } else if (netplay_session(netplay)->state == NETPLAY_STATE_REFUSED) {
            printf("Partie refusee : %s different(e)\n", refusals[netplay_session(netplay)->refusal]);
            netplay_close(netplay);
            return 1;
        } else if (time(NULL) - last_progress > TIMEOUT_SECONDS) {
            printf("Plus de nouvelles de l'autre joueur (image %u)\n", (unsigned) frame);
            netplay_close(netplay);
            return 1;
        }
        sleep_ms(1);
    }
    printf("%u images, delai %u, empreinte %08x\n", (unsigned) frame, (unsigned) netplay_session(netplay)->delay,
           (unsigned) hash);
    fflush(stdout);

    // Les dernières touches envoyées ont pu se perdre : on les répète encore une seconde.
    for (int i = 0; i < 100; i++) {
        static const NetplayInput neutral = { 0, 0, 0 };
        NetplayInput inputs[NETPLAY_NUM_PLAYERS];
        netplay_update(netplay, neutral, inputs);
        sleep_ms(10);
    }
    netplay_close(netplay);
    return 0;
}
