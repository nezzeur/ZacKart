#include "netplay_game.h"

#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>

#include <SDL2/SDL.h>

#include "engine/World.h"
#include "engine/objects/BombKart.h"
#include "engine/TrackBrowser.h"
#include "port/Game.h"

#include "netplay_replay.h"

extern "C" {
#include "main.h"
#include "menus.h"
#include "camera.h"
#include "objects.h"
#include "code_800029B0.h"
#include "code_80005FD0.h"
#include "code_80057C60.h"
#include "buffers/random.h"
}

namespace {

// Laisse les menus finir leur initialisation. Compté en images : identique à chaque lancement.
constexpr int kFramesBeforeRace = 30;
constexpr int kNumControllers = 4;

enum class Mode { Off, Record, Replay };
enum class Phase { Waiting, Racing, Finished };

Mode sMode = Mode::Off;
Phase sPhase = Phase::Waiting;
std::string sPath;
FILE* sFile = nullptr; // enregistrement
FILE* sLog = nullptr;  // journal lisible, à côté de l'enregistrement
NetplayReplayHeader sHeader;
NetplayReplayFrame sFrame;
int sFramesInMenu = 0;
uint32_t sNumFrames = 0;
uint32_t sNumDifferentFrames = 0;
bool sHasInputs = false; // sFrame contient les touches de l'image en cours

const char* const kCategoryNames[NETPLAY_HASH_COUNT] = { "karts",   "course", "acteurs", "objets",
                                                         "cameras", "effets", "hasard" };

void Log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    char text[512];
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    printf("[netplay] %s\n", text);
    fflush(stdout);
    if (sLog != nullptr) {
        fprintf(sLog, "%s\n", text);
        fflush(sLog);
    }
}

[[noreturn]] void Fail(const std::string& message) {
    Log("ERREUR : %s", message.c_str());
    // Sous Windows, le jeu n'a pas de console : sans cette fenêtre, l'erreur serait invisible.
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Netplay", message.c_str(), nullptr);
    // _Exit et non exit : le moteur plante si on détruit ses objets avant qu'il soit démarré.
    std::_Exit(EXIT_FAILURE);
}

/* ---------- Réglages qui changent la course ---------- */

struct Option {
    const char* name;
    int defaultValue; // la même que dans le code du jeu
};

const Option kIntegerOptions[] = {
    { "gEnableCustomCC", 0 },   { "gHarderCPU", 0 },           { "gDisableRubberbanding", 0 },
    { "gNoWallColision", 0 },   { "gEnableMoonJump", 0 },      { "gShellsShootStraight", 0 },
    { "gDisableItemboxes", 0 }, { "gAllThwompsAreMarty", 0 },  { "gAllBombKartsChase", 0 },
    { "gGoFish", 0 },           { "gNumTrains", 2 },           { "gNumCarriages", 5 },
    { "gHasTender", 1 },        { "gNumBuses", 7 },            { "gNumCars", 7 },
    { "gNumTrucks", 7 },        { "gNumTankerTrucks", 7 },     { "gMultiplayerNoFeatureCuts", 0 },
    { "gLookBehind", 0 },       { "gNoCulling", 0 },
};

/** Écrit chaque réglage dans le journal, pour trouver facilement lequel diffère. */
uint64_t HashOptions() {
    uint64_t hash = NETPLAY_HASH_INIT;
    for (const Option& option : kIntegerOptions) {
        int value = CVarGetInteger(option.name, option.defaultValue);
        hash = netplay_hash_u32(hash, (uint32_t) value);
        if (value != option.defaultValue) {
            Log("reglage modifie : %s = %d", option.name, value);
        }
    }
    hash = netplay_hash_f32(hash, CVarGetFloat("gCustomCC", 150.0f));
    hash = netplay_hash_f32(hash, CVarGetFloat("gMinHeight", 0.0f));
    Log("reglages : customCC %g, minHeight %g, empreinte %016llx", CVarGetFloat("gCustomCC", 150.0f),
        CVarGetFloat("gMinHeight", 0.0f), (unsigned long long) hash);
    return hash;
}

/** Ces outils avancent au rythme de l'affichage ou modifient la simulation. */
void CheckForbiddenOptions() {
    const char* const names[] = { "gFreecam", "gIsEditorEnabled", "gEnableDebugMode" };
    for (const char* name : names) {
        if (CVarGetInteger(name, 0) != 0) {
            Fail(std::string("desactive ce reglage avant de continuer : ") + name);
        }
    }
    if (gTickLogic != 2) {
        Fail("remets la vitesse du jeu a 2");
    }
}

/* ---------- Empreintes ---------- */

/** Ajoute les octets de `object` compris entre deux positions. Les bornes sont choisies sans pointeur. */
uint64_t HashRange(uint64_t hash, const void* object, size_t begin, size_t end) {
    return netplay_hash_bytes(hash, static_cast<const char*>(object) + begin, end - begin);
}

template <typename T, size_t N> uint64_t HashArray(uint64_t hash, const T (&values)[N]) {
    return netplay_hash_bytes(hash, values, sizeof(values));
}

// Si l'une de ces structures change, les plages ci-dessous sont à revoir.
static_assert(offsetof(Player, particlePool0) == 0x258);
static_assert(offsetof(Player, unk_D98) == 0x258 + 4 * 10 * sizeof(UnkPlayerStruct258));
static_assert(offsetof(Object, activeTLUT) == 0x60);
static_assert(offsetof(Object, unk_0DF) - offsetof(Object, unk_084) == 0x5B);
static_assert(sizeof(struct Collision) == 0x40);

void HashPlayers(uint64_t* hashes) {
    for (int i = 0; i < NUM_PLAYERS; i++) {
        const Player* player = &gPlayers[i];
        uint64_t& hash = hashes[NETPLAY_HASH_PLAYERS];
        hash = HashRange(hash, player, 0, offsetof(Player, particlePool0));
        hash = HashRange(hash, player, offsetof(Player, unk_D98), offsetof(Player, nControlFlags));
        hashes[NETPLAY_HASH_EFFECTS] = HashRange(hashes[NETPLAY_HASH_EFFECTS], player,
                                                 offsetof(Player, particlePool0), offsetof(Player, unk_D98));
    }
}

uint64_t HashRace(uint64_t hash) {
    hash = netplay_hash_u32(hash, (uint32_t) gRaceState);
    hash = netplay_hash_u32(hash, (uint32_t) gIsGamePaused);
    hash = netplay_hash_f32(hash, gCourseTimer);
    for (int i = 0; i < NUM_PLAYERS; i++) {
        hash = netplay_hash_u32(hash, (uint32_t) gLapCountByPlayerId[i]);
        hash = netplay_hash_u32(hash, (uint32_t) gGPCurrentRaceRankByPlayerId[i]);
        hash = netplay_hash_f32(hash, gLapCompletionPercentByPlayerId[i]);
        hash = netplay_hash_f32(hash, gCourseCompletionPercentByPlayerId[i]);
    }
    return hash;
}

uint64_t HashCollision(uint64_t hash, const struct Collision& collision) {
    return netplay_hash_bytes(hash, &collision, sizeof(collision));
}

uint64_t HashActors(uint64_t hash) {
    hash = netplay_hash_u32(hash, (uint32_t) GetWorld()->Actors.size());
    for (const auto& actor : GetWorld()->Actors) {
        hash = netplay_hash_u32(hash, (uint16_t) actor->Type);
        hash = netplay_hash_u32(hash, (uint16_t) actor->Flags);
        hash = netplay_hash_u32(hash, (uint16_t) actor->Unk_04);
        hash = netplay_hash_u32(hash, (uint16_t) actor->State);
        hash = netplay_hash_f32(hash, actor->Unk_08);
        hash = netplay_hash_f32(hash, actor->BoundingBoxSize);
        hash = HashArray(hash, actor->Rot);
        hash = netplay_hash_u32(hash, (uint16_t) actor->Unk_16);
        hash = HashArray(hash, actor->Pos);
        hash = HashArray(hash, actor->Velocity);
        hash = HashCollision(hash, actor->Unk30);
    }
    return hash;
}

uint64_t HashObjects(uint64_t hash) {
    for (int i = 0; i < OBJECT_LIST_SIZE; i++) {
        const Object* object = &gObjectList[i];
        hash = HashRange(hash, object, 0, offsetof(Object, activeTLUT));
        hash = HashRange(hash, object, offsetof(Object, unk_078), offsetof(Object, unk_078) + 4);
        hash = HashRange(hash, object, offsetof(Object, unk_084), offsetof(Object, unk_0DF) + 1);
    }
    hash = netplay_hash_u32(hash, (uint32_t) GetWorld()->Objects.size());
    for (const auto& object : GetWorld()->Objects) {
        // Les karts-bombes gardent leur position hors de gObjectList.
        const OBombKart* bomb = dynamic_cast<const OBombKart*>(object.get());
        if (bomb != nullptr) {
            hash = HashArray(hash, bomb->Pos);
            hash = netplay_hash_u32(hash, bomb->WaypointIndex);
            hash = netplay_hash_u32(hash, bomb->State);
            hash = netplay_hash_u32(hash, bomb->Behaviour);
            hash = netplay_hash_u32(hash, bomb->BounceTimer);
            hash = netplay_hash_u32(hash, bomb->CircleTimer);
        }
    }
    return hash;
}

uint64_t HashCameras(uint64_t hash) {
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        const Camera& camera = cameras[i];
        hash = HashArray(hash, camera.pos);
        hash = HashArray(hash, camera.lookAt);
        hash = HashArray(hash, camera.up);
        hash = HashArray(hash, camera.rot);
        hash = netplay_hash_f32(hash, camera.unk_B4);
    }
    return hash;
}

void ComputeHashes(uint64_t* hashes) {
    for (int i = 0; i < NETPLAY_HASH_COUNT; i++) {
        hashes[i] = NETPLAY_HASH_INIT;
    }
    HashPlayers(hashes); // karts et effets
    hashes[NETPLAY_HASH_RACE] = HashRace(hashes[NETPLAY_HASH_RACE]);
    hashes[NETPLAY_HASH_ACTORS] = HashActors(hashes[NETPLAY_HASH_ACTORS]);
    hashes[NETPLAY_HASH_OBJECTS] = HashObjects(hashes[NETPLAY_HASH_OBJECTS]);
    hashes[NETPLAY_HASH_CAMERAS] = HashCameras(hashes[NETPLAY_HASH_CAMERAS]);
    hashes[NETPLAY_HASH_RANDOM] = netplay_hash_u32(hashes[NETPLAY_HASH_RANDOM], gRandomSeed16);
}

/* ---------- Fin ---------- */

void Finish(const char* reason) {
    std::string result;
    sPhase = Phase::Finished;
    sHasInputs = false;
    fclose(sFile);
    sFile = nullptr;

    if (sMode == Mode::Record) {
        result = "Enregistrement termine : " + std::to_string(sNumFrames) + " images.";
    } else if (sNumFrames == 0) {
        result = "Aucune image comparee.";
    } else if (sNumDifferentFrames == 0) {
        result = "Replay IDENTIQUE a l'enregistrement : " + std::to_string(sNumFrames) + " images.";
    } else {
        result = "Replay DIFFERENT : " + std::to_string(sNumDifferentFrames) + " images sur " +
                 std::to_string(sNumFrames) + ". Voir le journal.";
    }
    Log("%s (%s)", result.c_str(), reason);
    Log("tours : joueur 1 = %d, joueur 2 = %d", gLapCountByPlayerId[0], gLapCountByPlayerId[1]);
    if (sMode == Mode::Replay) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Netplay", result.c_str(), nullptr);
        Ship::Context::GetRawInstance()->GetWindow()->Close();
    }
}

void CompareWithRecording(const uint64_t* hashes) {
    bool different = false;
    for (int i = 0; i < NETPLAY_HASH_COUNT; i++) {
        // Chaque catégorie n'est signalée qu'une fois : l'ordre des lignes montre où l'écart a commencé.
        static bool sReported[NETPLAY_HASH_COUNT];
        if (hashes[i] == sFrame.hashes[i]) {
            continue;
        }
        different = true;
        if (!sReported[i]) {
            sReported[i] = true;
            Log("DIFFERENCE image %u, %s : enregistre %016llx, rejoue %016llx", sNumFrames, kCategoryNames[i],
                (unsigned long long) sFrame.hashes[i], (unsigned long long) hashes[i]);
            for (int p = 0; p < NETPLAY_NUM_PLAYERS; p++) {
                Log("  joueur %d : position %.9g %.9g %.9g, vitesse %.9g", p + 1, gPlayers[p].pos[0],
                    gPlayers[p].pos[1], gPlayers[p].pos[2], gPlayers[p].speed);
            }
        }
    }
    sNumDifferentFrames += different;
}

} // namespace

void netplay_game_parse_args(int argc, char** argv) {
    if (argc < 2) {
        return;
    }
    bool isRecord = strcmp(argv[1], "--record") == 0;
    if (!isRecord && strcmp(argv[1], "--replay") != 0) {
        return; // argument inconnu : ignoré, comme avant
    }
    if (argc != 3) {
        Fail("usage : --record FICHIER ou --replay FICHIER");
    }

    sPath = argv[2];
    sFile = fopen(sPath.c_str(), "rb");
    if (isRecord && sFile != nullptr) {
        Fail("ce fichier existe deja, choisis un autre nom : " + sPath);
    }
    if (!isRecord && sFile == nullptr) {
        Fail("impossible d'ouvrir le fichier : " + sPath);
    }

    if (isRecord) {
        sHeader.track = TRACK_LUIGI_RACEWAY;
        sHeader.cc = CC_100;
        sHeader.characters[0] = MARIO;
        sHeader.characters[1] = LUIGI;
        sHeader.seed = (uint16_t) std::random_device()();
    } else {
        if (netplay_replay_read_header(sFile, &sHeader) != NETPLAY_REPLAY_OK) {
            Fail("ce fichier n'est pas un enregistrement valide : " + sPath);
        }
        if (sHeader.track != TRACK_LUIGI_RACEWAY || sHeader.cc > CC_EXTRA || sHeader.characters[0] >= NUM_PLAYERS ||
            sHeader.characters[1] >= NUM_PLAYERS) {
            Fail("reglages de course non pris en charge");
        }
    }
    sMode = isRecord ? Mode::Record : Mode::Replay;
}

bool netplay_game_is_active(void) {
    return sMode != Mode::Off;
}

void netplay_game_begin_frame(void) {
    if (sMode == Mode::Off || sPhase != Phase::Waiting || gGamestate != START_MENU_FROM_QUIT) {
        return;
    }
    if (++sFramesInMenu != kFramesBeforeRace) {
        return;
    }

    sLog = fopen((sPath + (sMode == Mode::Record ? ".record.log" : ".replay.log")).c_str(), "w");
    CheckForbiddenOptions();
    uint64_t options = HashOptions();
    if (sMode == Mode::Record) {
        sHeader.options_hash = options;
        sFile = fopen(sPath.c_str(), "wbx"); // "x" : n'écrase jamais un fichier existant
        if (sFile == nullptr || !netplay_replay_write_header(sFile, &sHeader)) {
            Fail("impossible d'ecrire l'enregistrement");
        }
    } else if (sHeader.options_hash != options) {
        Fail("les reglages du jeu ne sont pas ceux de l'enregistrement. Compare les fichiers .log.");
    }

    // Même méthode que la démo VS à 2 du jeu (src/menu_items.c), sans son mode démo.
    SelectLuigiRaceway();
    CM_SetCup(GetMushroomCup());
    SetCupCursorPosition(TRACK_ONE);
    TrackBrowser_SetTrackFromCup();
    D_800DC540 = (s32) GetCupIndex();
    gCourseIndexInCup = GetCupCursorPosition();
    gCurrentCourseId = sHeader.track;
    gScreenModeSelection = SCREEN_MODE_2P_SPLITSCREEN_HORIZONTAL;
    gPlayerCountSelection1 = NETPLAY_NUM_PLAYERS;
    gPlayerCount = NETPLAY_NUM_PLAYERS;
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        gCharacterSelections[i] = (s8) sHeader.characters[i];
    }
    gCCSelection = sHeader.cc;
    gModeSelection = VERSUS;
    gDemoMode = DEMO_MODE_INACTIVE;
    set_mirror_mode(0);
    gGamestateNext = RACING;
}

void netplay_game_before_race(void) {
    if (sMode == Mode::Off) {
        return;
    }
    if (sPhase == Phase::Racing) {
        Finish("nouvelle course");
        return;
    }
    if (sPhase == Phase::Waiting && sFramesInMenu >= kFramesBeforeRace) {
        gRandomSeed16 = sHeader.seed;
        sPhase = Phase::Racing;
        Log("depart, hasard = %u", sHeader.seed);
    }
}

void netplay_game_update_pads(OSContPad* pads) {
    if (sMode == Mode::Off || sPhase != Phase::Racing) {
        return;
    }
    if (gGamestate != RACING) {
        Finish("course quittee");
        return;
    }

    if (sMode == Mode::Record) {
        for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
            NetplayInput input;
            input.buttons = (uint16_t) pads[i].button;
            input.stick_x = pads[i].stick_x;
            input.stick_y = pads[i].stick_y;
            sFrame.inputs[i] = netplay_input_sanitize(input);
        }
    } else {
        switch (netplay_replay_read_frame(sFile, &sFrame)) {
            case NETPLAY_REPLAY_OK:
                break;
            case NETPLAY_REPLAY_END:
                Finish("fin de l'enregistrement");
                return;
            case NETPLAY_REPLAY_TRUNCATED:
                Finish("derniere image incomplete, ignoree");
                return;
            case NETPLAY_REPLAY_INVALID:
                Fail("enregistrement abime");
        }
    }

    // Dans les deux cas, le jeu ne voit que ce qui est dans le fichier.
    memset(pads, 0, sizeof(*pads) * kNumControllers);
    for (int i = 0; i < NETPLAY_NUM_PLAYERS; i++) {
        pads[i].button = sFrame.inputs[i].buttons;
        pads[i].stick_x = sFrame.inputs[i].stick_x;
        pads[i].stick_y = sFrame.inputs[i].stick_y;
    }
    sHasInputs = true;
}

void netplay_game_end_frame(void) {
    uint64_t hashes[NETPLAY_HASH_COUNT];

    if (!sHasInputs) {
        return;
    }
    sHasInputs = false;
    ComputeHashes(hashes);
    if (sMode == Mode::Record) {
        memcpy(sFrame.hashes, hashes, sizeof(hashes));
        // Écrit tout de suite : l'enregistrement reste utilisable si le jeu est fermé en pleine course.
        if (!netplay_replay_write_frame(sFile, &sFrame) || fflush(sFile) != 0) {
            Fail("impossible d'ecrire l'enregistrement (disque plein ?)");
        }
    } else {
        CompareWithRecording(hashes);
    }
    sNumFrames++;
}
