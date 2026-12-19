#pragma once
#include <gst/gst.h>

typedef struct _ChPlayer ChPlayer;

typedef struct {
  void (*state_changed) (ChPlayer *p, gboolean playing, gpointer ud);
  void (*eos)           (ChPlayer *p, gpointer ud);   /* ended, nothing queued for gapless */
  void (*advanced)      (ChPlayer *p, gpointer ud);   /* gapless switch to the queued uri happened */
  void (*error)         (ChPlayer *p, const char *message, gpointer ud);
} ChPlayerCallbacks;

ChPlayer *ch_player_new (const ChPlayerCallbacks *cb, gpointer ud);
void      ch_player_free (ChPlayer *p);

void      ch_player_play_uri (ChPlayer *p, const char *uri);
void      ch_player_set_next_uri (ChPlayer *p, const char *uri);   /* NULL = none */
void      ch_player_play (ChPlayer *p);
void      ch_player_pause (ChPlayer *p);
void      ch_player_stop (ChPlayer *p);
gboolean  ch_player_is_playing (ChPlayer *p);
gboolean  ch_player_is_loaded (ChPlayer *p);

gint64    ch_player_get_position (ChPlayer *p);   /* ns, -1 unknown */
gint64    ch_player_get_duration (ChPlayer *p);
void      ch_player_seek (ChPlayer *p, gint64 ns);

void      ch_player_set_volume (ChPlayer *p, double v);   /* 0..1, perceptual */
void      ch_player_set_mute (ChPlayer *p, gboolean mute);
void      ch_player_set_speed (ChPlayer *p, double speed);
void      ch_player_set_eq_band (ChPlayer *p, int band, double db);
