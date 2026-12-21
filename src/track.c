#include "track.h"
#include <string.h>

G_DEFINE_FINAL_TYPE (ChTrack, ch_track, G_TYPE_OBJECT)

enum { SIGNAL_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
ch_track_finalize (GObject *o)
{
  ChTrack *t = CH_TRACK (o);
  g_free (t->path); g_free (t->uri); g_free (t->title); g_free (t->artist);
  g_free (t->album); g_free (t->genre); g_free (t->art_path); g_free (t->search_key);
  G_OBJECT_CLASS (ch_track_parent_class)->finalize (o);
}

static void
ch_track_class_init (ChTrackClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = ch_track_finalize;
  signals[SIGNAL_CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass),
                                          G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                          G_TYPE_NONE, 0);
}

static void ch_track_init (ChTrack *t) { (void) t; }

static void
rebuild_key (ChTrack *t)
{
  char *joined = g_strjoin (" ", t->title, t->artist, t->album, t->genre, NULL);
  g_free (t->search_key);
  t->search_key = g_utf8_casefold (joined, -1);
  g_free (joined);
}

ChTrack *
ch_track_new (const char *path)
{
  ChTrack *t = g_object_new (CH_TYPE_TRACK, NULL);
  t->path = g_strdup (path);
  t->uri = g_filename_to_uri (path, NULL, NULL);
  char *raw = g_path_get_basename (path);
  char *base = g_filename_display_name (raw);   /* always valid UTF-8 */
  g_free (raw);
  char *dot = strrchr (base, '.');
  if (dot && dot != base) *dot = '\0';
  t->title = base;
  t->artist = g_strdup ("Unknown Artist");
  t->album = g_strdup ("Unknown Album");
  t->genre = g_strdup ("");
  rebuild_key (t);
  return t;
}

static void
replace (char **dst, const char *src)
{
  if (src && *src) { g_free (*dst); *dst = g_strdup (src); }
}

void
ch_track_set_tags (ChTrack *t, const char *title, const char *artist,
                   const char *album, const char *genre)
{
  replace (&t->title, title);
  replace (&t->artist, artist);
  replace (&t->album, album);
  replace (&t->genre, genre);
  rebuild_key (t);
}

void
ch_track_changed (ChTrack *t)
{
  g_signal_emit (t, signals[SIGNAL_CHANGED], 0);
}
