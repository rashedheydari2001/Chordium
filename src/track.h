#pragma once
#include <glib-object.h>

G_BEGIN_DECLS

#define CH_TYPE_TRACK (ch_track_get_type ())
G_DECLARE_FINAL_TYPE (ChTrack, ch_track, CH, TRACK, GObject)

struct _ChTrack {
  GObject parent_instance;
  char *path, *uri, *title, *artist, *album, *genre, *art_path, *search_key;
  guint track_no, year, play_count;
  gint64 duration;            /* nanoseconds */
  gint64 added;               /* unix seconds */
  gboolean favorite, playing, counted;
};

ChTrack *ch_track_new (const char *path);
void     ch_track_set_tags (ChTrack *t, const char *title, const char *artist,
                            const char *album, const char *genre);
void     ch_track_changed (ChTrack *t);

G_END_DECLS
