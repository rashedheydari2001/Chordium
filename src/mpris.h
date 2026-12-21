#pragma once
#include <gio/gio.h>

typedef struct _ChMpris ChMpris;

typedef struct {
  void (*raise) (gpointer ud);
  void (*quit) (gpointer ud);
  void (*play) (gpointer ud);
  void (*pause) (gpointer ud);
  void (*play_pause) (gpointer ud);
  void (*stop) (gpointer ud);
  void (*next) (gpointer ud);
  void (*previous) (gpointer ud);
  void (*seek) (gpointer ud, gint64 offset_us);
  void (*set_position) (gpointer ud, gint64 position_us);
  void (*set_volume) (gpointer ud, double volume);
  void (*set_shuffle) (gpointer ud, gboolean shuffle);
  void (*set_loop) (gpointer ud, const char *loop);   /* "None" | "Track" | "Playlist" */
  gint64 (*get_position) (gpointer ud);               /* microseconds */
} ChMprisHandlers;

typedef struct {
  gboolean playing, has_track, can_next, can_prev, shuffle;
  const char *loop, *title, *artist, *album, *art_url;
  gint64 length_us;
  double volume;
  guint track_id;
} ChMprisState;

/* bus_suffix: "chordium" -> org.mpris.MediaPlayer2.chordium ; identity: shown by the desktop */
ChMpris *ch_mpris_new (const ChMprisHandlers *h, gpointer ud, const char *bus_suffix, const char *identity);
void     ch_mpris_update (ChMpris *m, const ChMprisState *s);
void     ch_mpris_free (ChMpris *m);
