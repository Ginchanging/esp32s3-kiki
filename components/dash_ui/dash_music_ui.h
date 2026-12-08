/* Tools > Music: the Now Playing pushed over kikimusic. Allocated only while open; a tap on the
 * stage (the upper half) opens a full-screen player with the cover, or a big vinyl without one. */
#pragma once

#include "dash_ui.h"

void dash_music_ui_create(lv_obj_t *pane);
/* p (optional, kept by pointer: pass the UI's long-lived copy) = Kiki's records: the list and
 * the speaker's transport. */
void dash_music_ui_update(const dash_music_t *m, const dash_player_t *p, int64_t now);
void dash_music_ui_destroy(void);
/* Knob click: closes the full screen; in the list plays the selected song; on the speaker's song
 * pauses / resumes; else opens the full screen while a song shows. False = not handled. */
bool dash_music_ui_click(void);
/* Knob turn: moves through the list, or skips the speaker's song. False = not handled. */
bool dash_music_ui_turn(int steps);
/* A request for the speaker (dash_ui_set_player_cb), for the control center too. */
void dash_music_ui_player(dash_player_action_t action, int track);
bool dash_music_ui_expanded(void);
/* Takes ownership of a DASH_COVER_W x DASH_COVER_H RGB565 buffer (NULL clears); the previous
 * one goes to its release function. The cover outlives the tool. demo = shown for any song. */
void dash_music_ui_set_cover(const char *id, uint16_t *px, void (*release)(void *), bool demo);
void dash_music_ui_demo_cover(bool on);
