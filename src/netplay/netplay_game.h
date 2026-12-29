#ifndef NETPLAY_GAME_H
#define NETPLAY_GAME_H

/**
 * Pont entre le jeu et le module réseau. Compilé uniquement avec ENABLE_NETPLAY.
 *
 * Étape 2 : enregistre une course (--record FICHIER) ou la rejoue (--replay FICHIER) et compare les
 * empreintes. Sans ces options, aucune de ces fonctions n'a d'effet.
 */

#include <stdbool.h>
#include <libultraship.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Lit la ligne de commande, avant la création de la fenêtre. Quitte le programme si elle est invalide. */
void netplay_game_parse_args(int argc, char** argv);
/** Vrai si --record ou --replay a été demandé. */
bool netplay_game_is_active(void);

/** Au début de chaque image : lance la course sans passer par les menus. */
void netplay_game_begin_frame(void);
/** Juste avant setup_race() : fixe le hasard. */
void netplay_game_before_race(void);
/** Après la lecture des manettes : enregistre les touches, ou les remplace. */
void netplay_game_update_pads(OSContPad* pads);
/** Après la simulation et le dessin : calcule les empreintes, puis les enregistre ou les compare. */
void netplay_game_end_frame(void);

#ifdef __cplusplus
}
#endif

#endif // NETPLAY_GAME_H
