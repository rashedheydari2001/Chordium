#include "player.h"
#include <gst/audio/streamvolume.h>
#include <stdio.h>
#include <string.h>

#define FLAG_AUDIO       0x02
#define FLAG_SOFT_VOLUME 0x10

struct _ChPlayer {
  GstElement *playbin, *eq;
  guint bus_watch;
  ChPlayerCallbacks cb;
  gpointer ud;
  gboolean playing, loaded, advancing, apply_speed;
  double speed;
  GMutex lock;
  char *next_uri;
};

static void
set_playing (ChPlayer *p, gboolean v)
{
  if (p->playing == v) return;
  p->playing = v;
  if (p->cb.state_changed) p->cb.state_changed (p, v, p->ud);
}

static void
apply_rate (ChPlayer *p)
{
  gint64 pos = 0;
  if (!gst_element_query_position (p->playbin, GST_FORMAT_TIME, &pos)) pos = 0;
  gst_element_seek (p->playbin, p->speed, GST_FORMAT_TIME,
                    GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
                    GST_SEEK_TYPE_SET, pos, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE);
}

static gboolean
bus_cb (GstBus *bus, GstMessage *msg, gpointer data)
{
  ChPlayer *p = data;
  (void) bus;

  switch (GST_MESSAGE_TYPE (msg)) {
  case GST_MESSAGE_EOS:
    p->loaded = FALSE;
    gst_element_set_state (p->playbin, GST_STATE_READY);
    set_playing (p, FALSE);
    if (p->cb.eos) p->cb.eos (p, p->ud);
    break;

  case GST_MESSAGE_ERROR: {
    GError *err = NULL; char *dbg = NULL;
    gst_message_parse_error (msg, &err, &dbg);
    p->loaded = FALSE;
    gst_element_set_state (p->playbin, GST_STATE_READY);
    set_playing (p, FALSE);
    if (p->cb.error) p->cb.error (p, err ? err->message : "unknown error", p->ud);
    g_clear_error (&err); g_free (dbg);
    break;
  }

  case GST_MESSAGE_STATE_CHANGED:
    if (GST_MESSAGE_SRC (msg) == GST_OBJECT (p->playbin)) {
      GstState old, cur, pending;
      gst_message_parse_state_changed (msg, &old, &cur, &pending);
      if (cur == GST_STATE_PLAYING) {
        if (p->apply_speed) {
          p->apply_speed = FALSE;
          if (p->speed != 1.0) apply_rate (p);
        }
        set_playing (p, TRUE);
      } else if (cur == GST_STATE_PAUSED && pending == GST_STATE_VOID_PENDING) {
        set_playing (p, FALSE);
      }
    }
    break;

  case GST_MESSAGE_STREAM_START:
    if (p->advancing) {
      p->advancing = FALSE;
      if (p->speed != 1.0) apply_rate (p);
      if (p->cb.advanced) p->cb.advanced (p, p->ud);
    }
    break;

  default:
    break;
  }
  return G_SOURCE_CONTINUE;
}

static void
about_to_finish (GstElement *playbin, gpointer data)
{
  ChPlayer *p = data;
  g_mutex_lock (&p->lock);
  if (p->next_uri) {
    g_object_set (playbin, "uri", p->next_uri, NULL);
    p->advancing = TRUE;
    g_free (p->next_uri);
    p->next_uri = NULL;
  }
  g_mutex_unlock (&p->lock);
}

/* audioconvert ! rgvolume ! scaletempo ! audioconvert ! equalizer-10bands ! audioconvert */
static GstElement *
build_filter (ChPlayer *p)
{
  const char *names[] = { "audioconvert", "rgvolume", "scaletempo", "audioconvert",
                          "equalizer-10bands", "audioconvert", NULL };
  GstElement *bin = gst_bin_new ("chordium-filter");
  GstElement *prev = NULL, *first = NULL;

  for (int i = 0; names[i]; i++) {
    GstElement *e = gst_element_factory_make (names[i], NULL);
    if (!e) { g_warning ("Chordium: GStreamer element '%s' is missing", names[i]); continue; }
    gst_bin_add (GST_BIN (bin), e);
    if (prev) gst_element_link (prev, e); else first = e;
    prev = e;
    if (!strcmp (names[i], "equalizer-10bands")) p->eq = e;
  }
  if (!first) { gst_object_unref (bin); return NULL; }

  GstPad *sink = gst_element_get_static_pad (first, "sink");
  GstPad *src = gst_element_get_static_pad (prev, "src");
  gst_element_add_pad (bin, gst_ghost_pad_new ("sink", sink));
  gst_element_add_pad (bin, gst_ghost_pad_new ("src", src));
  gst_object_unref (sink); gst_object_unref (src);
  return bin;
}

ChPlayer *
ch_player_new (const ChPlayerCallbacks *cb, gpointer ud)
{
  ChPlayer *p = g_new0 (ChPlayer, 1);
  p->cb = *cb; p->ud = ud; p->speed = 1.0;
  g_mutex_init (&p->lock);

  p->playbin = gst_element_factory_make ("playbin", "chordium-playbin");
  if (!p->playbin) { g_critical ("GStreamer 'playbin' not available"); g_free (p); return NULL; }

  guint flags = 0;
  g_object_get (p->playbin, "flags", &flags, NULL);
  flags = (flags & ~0x0Du) | FLAG_AUDIO | FLAG_SOFT_VOLUME;   /* no video/text/vis */
  g_object_set (p->playbin, "flags", flags, NULL);

  GstElement *filter = build_filter (p);
  if (filter) g_object_set (p->playbin, "audio-filter", filter, NULL);

  g_signal_connect (p->playbin, "about-to-finish", G_CALLBACK (about_to_finish), p);
  GstBus *bus = gst_element_get_bus (p->playbin);
  p->bus_watch = gst_bus_add_watch (bus, bus_cb, p);
  gst_object_unref (bus);
  return p;
}

void
ch_player_free (ChPlayer *p)
{
  if (!p) return;
  if (p->bus_watch) g_source_remove (p->bus_watch);
  gst_element_set_state (p->playbin, GST_STATE_NULL);
  gst_object_unref (p->playbin);
  g_free (p->next_uri);
  g_mutex_clear (&p->lock);
  g_free (p);
}

void
ch_player_play_uri (ChPlayer *p, const char *uri)
{
  g_mutex_lock (&p->lock);
  g_clear_pointer (&p->next_uri, g_free);
  p->advancing = FALSE;
  g_mutex_unlock (&p->lock);

  gst_element_set_state (p->playbin, GST_STATE_READY);
  g_object_set (p->playbin, "uri", uri, NULL);
  p->loaded = TRUE;
  p->apply_speed = (p->speed != 1.0);
  gst_element_set_state (p->playbin, GST_STATE_PLAYING);
  set_playing (p, TRUE);
}

void
ch_player_set_next_uri (ChPlayer *p, const char *uri)
{
  g_mutex_lock (&p->lock);
  g_free (p->next_uri);
  p->next_uri = g_strdup (uri);
  g_mutex_unlock (&p->lock);
}

void ch_player_play (ChPlayer *p)  { if (p->loaded) { gst_element_set_state (p->playbin, GST_STATE_PLAYING); set_playing (p, TRUE); } }
void ch_player_pause (ChPlayer *p) { if (p->loaded) { gst_element_set_state (p->playbin, GST_STATE_PAUSED);  set_playing (p, FALSE); } }

void
ch_player_stop (ChPlayer *p)
{
  p->loaded = FALSE;
  gst_element_set_state (p->playbin, GST_STATE_READY);
  set_playing (p, FALSE);
}

gboolean ch_player_is_playing (ChPlayer *p) { return p->playing; }
gboolean ch_player_is_loaded (ChPlayer *p)  { return p->loaded; }

gint64
ch_player_get_position (ChPlayer *p)
{
  gint64 pos;
  if (!p->loaded || !gst_element_query_position (p->playbin, GST_FORMAT_TIME, &pos)) return -1;
  return pos;
}

gint64
ch_player_get_duration (ChPlayer *p)
{
  gint64 dur;
  if (!p->loaded || !gst_element_query_duration (p->playbin, GST_FORMAT_TIME, &dur)) return -1;
  return dur;
}

void
ch_player_seek (ChPlayer *p, gint64 ns)
{
  if (!p->loaded) return;
  if (ns < 0) ns = 0;
  gst_element_seek (p->playbin, p->speed, GST_FORMAT_TIME,
                    GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT,
                    GST_SEEK_TYPE_SET, ns, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE);
}

void
ch_player_set_volume (ChPlayer *p, double v)
{
  gst_stream_volume_set_volume (GST_STREAM_VOLUME (p->playbin),
                                GST_STREAM_VOLUME_FORMAT_CUBIC, CLAMP (v, 0.0, 1.0));
}

void ch_player_set_mute (ChPlayer *p, gboolean mute) { g_object_set (p->playbin, "mute", mute, NULL); }

void
ch_player_set_speed (ChPlayer *p, double speed)
{
  p->speed = CLAMP (speed, 0.25, 4.0);
  if (p->loaded) apply_rate (p);
}

void
ch_player_set_eq_band (ChPlayer *p, int band, double db)
{
  if (!p->eq || band < 0 || band > 9) return;
  char name[16];
  snprintf (name, sizeof name, "band%d", band);
  g_object_set (p->eq, name, CLAMP (db, -24.0, 12.0), NULL);
}
