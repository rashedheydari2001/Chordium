#include "mpris.h"
#include <string.h>

#define OBJ_PATH "/org/mpris/MediaPlayer2"
#define IFACE_ROOT "org.mpris.MediaPlayer2"
#define IFACE_PLAYER "org.mpris.MediaPlayer2.Player"

static const char introspection_xml[] =
"<node>"
" <interface name='org.mpris.MediaPlayer2'>"
"  <method name='Raise'/><method name='Quit'/>"
"  <property name='CanQuit' type='b' access='read'/>"
"  <property name='CanRaise' type='b' access='read'/>"
"  <property name='HasTrackList' type='b' access='read'/>"
"  <property name='Identity' type='s' access='read'/>"
"  <property name='DesktopEntry' type='s' access='read'/>"
"  <property name='SupportedUriSchemes' type='as' access='read'/>"
"  <property name='SupportedMimeTypes' type='as' access='read'/>"
" </interface>"
" <interface name='org.mpris.MediaPlayer2.Player'>"
"  <method name='Next'/><method name='Previous'/><method name='Pause'/>"
"  <method name='PlayPause'/><method name='Stop'/><method name='Play'/>"
"  <method name='Seek'><arg direction='in' name='Offset' type='x'/></method>"
"  <method name='SetPosition'><arg direction='in' name='TrackId' type='o'/><arg direction='in' name='Position' type='x'/></method>"
"  <method name='OpenUri'><arg direction='in' name='Uri' type='s'/></method>"
"  <signal name='Seeked'><arg name='Position' type='x'/></signal>"
"  <property name='PlaybackStatus' type='s' access='read'/>"
"  <property name='LoopStatus' type='s' access='readwrite'/>"
"  <property name='Rate' type='d' access='readwrite'/>"
"  <property name='Shuffle' type='b' access='readwrite'/>"
"  <property name='Metadata' type='a{sv}' access='read'/>"
"  <property name='Volume' type='d' access='readwrite'/>"
"  <property name='Position' type='x' access='read'/>"
"  <property name='MinimumRate' type='d' access='read'/>"
"  <property name='MaximumRate' type='d' access='read'/>"
"  <property name='CanGoNext' type='b' access='read'/>"
"  <property name='CanGoPrevious' type='b' access='read'/>"
"  <property name='CanPlay' type='b' access='read'/>"
"  <property name='CanPause' type='b' access='read'/>"
"  <property name='CanSeek' type='b' access='read'/>"
"  <property name='CanControl' type='b' access='read'/>"
" </interface>"
"</node>";

struct _ChMpris {
  guint owner;
  char *identity;
  GDBusConnection *conn;
  GDBusNodeInfo *info;
  ChMprisHandlers h;
  gpointer ud;
  gboolean playing, has_track, can_next, can_prev, shuffle;
  char *loop, *title, *artist, *album, *art_url;
  gint64 length_us;
  double volume;
  guint track_id;
};

static GVariant *
build_metadata (ChMpris *m)
{
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  if (m->has_track) {
    char *tid = g_strdup_printf ("/org/chordium/track/%u", m->track_id);
    g_variant_builder_add (&b, "{sv}", "mpris:trackid", g_variant_new_object_path (tid));
    g_free (tid);
    g_variant_builder_add (&b, "{sv}", "mpris:length", g_variant_new_int64 (m->length_us));
    g_variant_builder_add (&b, "{sv}", "xesam:title", g_variant_new_string (m->title ? m->title : ""));
    const char *artists[] = { m->artist ? m->artist : "", NULL };
    g_variant_builder_add (&b, "{sv}", "xesam:artist", g_variant_new_strv (artists, 1));
    g_variant_builder_add (&b, "{sv}", "xesam:album", g_variant_new_string (m->album ? m->album : ""));
    if (m->art_url && *m->art_url)
      g_variant_builder_add (&b, "{sv}", "mpris:artUrl", g_variant_new_string (m->art_url));
  } else {
    g_variant_builder_add (&b, "{sv}", "mpris:trackid",
                           g_variant_new_object_path ("/org/mpris/MediaPlayer2/TrackList/NoTrack"));
  }
  return g_variant_builder_end (&b);
}

static const char *
status (ChMpris *m)
{
  if (!m->has_track) return "Stopped";
  return m->playing ? "Playing" : "Paused";
}

static void
method_call (GDBusConnection *c, const char *sender, const char *path, const char *iface,
             const char *method, GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
  ChMpris *m = data;
  (void) c; (void) sender; (void) path;
  const ChMprisHandlers *h = &m->h;

  if (!strcmp (iface, IFACE_ROOT)) {
    if (!strcmp (method, "Raise") && h->raise) h->raise (m->ud);
    else if (!strcmp (method, "Quit") && h->quit) h->quit (m->ud);
  } else {
    if (!strcmp (method, "Next") && h->next) h->next (m->ud);
    else if (!strcmp (method, "Previous") && h->previous) h->previous (m->ud);
    else if (!strcmp (method, "Play") && h->play) h->play (m->ud);
    else if (!strcmp (method, "Pause") && h->pause) h->pause (m->ud);
    else if (!strcmp (method, "PlayPause") && h->play_pause) h->play_pause (m->ud);
    else if (!strcmp (method, "Stop") && h->stop) h->stop (m->ud);
    else if (!strcmp (method, "Seek") && h->seek) {
      gint64 off; g_variant_get (params, "(x)", &off); h->seek (m->ud, off);
    } else if (!strcmp (method, "SetPosition") && h->set_position) {
      const char *tid; gint64 pos; g_variant_get (params, "(&ox)", &tid, &pos); h->set_position (m->ud, pos);
    }
  }
  g_dbus_method_invocation_return_value (inv, NULL);
}

static GVariant *
get_property (GDBusConnection *c, const char *sender, const char *path, const char *iface,
              const char *prop, GError **error, gpointer data)
{
  ChMpris *m = data;
  (void) c; (void) sender; (void) path; (void) error;

  if (!strcmp (iface, IFACE_ROOT)) {
    if (!strcmp (prop, "CanQuit") || !strcmp (prop, "CanRaise")) return g_variant_new_boolean (TRUE);
    if (!strcmp (prop, "HasTrackList")) return g_variant_new_boolean (FALSE);
    if (!strcmp (prop, "Identity")) return g_variant_new_string (m->identity);
    if (!strcmp (prop, "DesktopEntry")) return g_variant_new_string ("org.example.Chordium");
    if (!strcmp (prop, "SupportedUriSchemes")) { const char *s[] = { "file", NULL }; return g_variant_new_strv (s, -1); }
    if (!strcmp (prop, "SupportedMimeTypes")) { const char *s[] = { "audio/mpeg", "audio/flac", "audio/ogg", "audio/opus", "audio/mp4", "audio/aac", "audio/x-wav", "audio/x-ms-wma", "audio/x-aiff", "audio/x-ape", "audio/x-wavpack", "audio/midi", "audio/webm", NULL }; return g_variant_new_strv (s, -1); }
    return NULL;
  }
  if (!strcmp (prop, "PlaybackStatus")) return g_variant_new_string (status (m));
  if (!strcmp (prop, "LoopStatus")) return g_variant_new_string (m->loop ? m->loop : "None");
  if (!strcmp (prop, "Rate") || !strcmp (prop, "MinimumRate") || !strcmp (prop, "MaximumRate")) return g_variant_new_double (1.0);
  if (!strcmp (prop, "Shuffle")) return g_variant_new_boolean (m->shuffle);
  if (!strcmp (prop, "Metadata")) return build_metadata (m);
  if (!strcmp (prop, "Volume")) return g_variant_new_double (m->volume);
  if (!strcmp (prop, "Position"))
    return g_variant_new_int64 (m->h.get_position ? m->h.get_position (m->ud) : 0);
  if (!strcmp (prop, "CanGoNext")) return g_variant_new_boolean (m->can_next);
  if (!strcmp (prop, "CanGoPrevious")) return g_variant_new_boolean (m->can_prev);
  if (!strcmp (prop, "CanPlay") || !strcmp (prop, "CanPause") || !strcmp (prop, "CanSeek") ||
      !strcmp (prop, "CanControl")) return g_variant_new_boolean (TRUE);
  return NULL;
}

static gboolean
set_property (GDBusConnection *c, const char *sender, const char *path, const char *iface,
              const char *prop, GVariant *value, GError **error, gpointer data)
{
  ChMpris *m = data;
  (void) c; (void) sender; (void) path; (void) iface; (void) error;
  if (!strcmp (prop, "Volume") && m->h.set_volume) m->h.set_volume (m->ud, g_variant_get_double (value));
  else if (!strcmp (prop, "Shuffle") && m->h.set_shuffle) m->h.set_shuffle (m->ud, g_variant_get_boolean (value));
  else if (!strcmp (prop, "LoopStatus") && m->h.set_loop) m->h.set_loop (m->ud, g_variant_get_string (value, NULL));
  return TRUE;
}

static const GDBusInterfaceVTable vtable = { method_call, get_property, set_property, { 0 } };

static void
on_bus_acquired (GDBusConnection *conn, const char *name, gpointer data)
{
  ChMpris *m = data;
  (void) name;
  m->conn = conn;
  g_dbus_connection_register_object (conn, OBJ_PATH, m->info->interfaces[0], &vtable, m, NULL, NULL);
  g_dbus_connection_register_object (conn, OBJ_PATH, m->info->interfaces[1], &vtable, m, NULL, NULL);
}

ChMpris *
ch_mpris_new (const ChMprisHandlers *h, gpointer ud, const char *bus_suffix, const char *identity)
{
  ChMpris *m = g_new0 (ChMpris, 1);
  m->identity = g_strdup (identity); m->h = *h; m->ud = ud; m->volume = 1.0; m->loop = g_strdup ("None");
  m->info = g_dbus_node_info_new_for_xml (introspection_xml, NULL);
  char *busname = g_strdup_printf ("org.mpris.MediaPlayer2.%s", bus_suffix);
  m->owner = g_bus_own_name (G_BUS_TYPE_SESSION, busname,
                             G_BUS_NAME_OWNER_FLAGS_NONE, on_bus_acquired, NULL, NULL, m, NULL);
  g_free (busname);
  return m;
}

static gboolean
differs (const char *a, const char *b)
{
  return g_strcmp0 (a, b) != 0;
}

void
ch_mpris_update (ChMpris *m, const ChMprisState *s)
{
  gboolean meta = m->has_track != s->has_track || differs (m->title, s->title) ||
                  differs (m->artist, s->artist) || differs (m->album, s->album) ||
                  differs (m->art_url, s->art_url) || m->length_us != s->length_us ||
                  m->track_id != s->track_id;
  gboolean stat = m->playing != s->playing || m->has_track != s->has_track;
  gboolean loop = differs (m->loop, s->loop);
  gboolean shuf = m->shuffle != s->shuffle;
  gboolean vol = m->volume != s->volume;
  gboolean nav = m->can_next != s->can_next || m->can_prev != s->can_prev;

  m->playing = s->playing; m->has_track = s->has_track; m->can_next = s->can_next;
  m->can_prev = s->can_prev; m->shuffle = s->shuffle; m->length_us = s->length_us;
  m->volume = s->volume; m->track_id = s->track_id;
  g_free (m->loop); m->loop = g_strdup (s->loop);
  g_free (m->title); m->title = g_strdup (s->title);
  g_free (m->artist); m->artist = g_strdup (s->artist);
  g_free (m->album); m->album = g_strdup (s->album);
  g_free (m->art_url); m->art_url = g_strdup (s->art_url);

  if (!m->conn) return;
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  gboolean any = FALSE;
  if (stat) { g_variant_builder_add (&b, "{sv}", "PlaybackStatus", g_variant_new_string (status (m))); any = TRUE; }
  if (meta) { g_variant_builder_add (&b, "{sv}", "Metadata", build_metadata (m)); any = TRUE; }
  if (loop) { g_variant_builder_add (&b, "{sv}", "LoopStatus", g_variant_new_string (m->loop)); any = TRUE; }
  if (shuf) { g_variant_builder_add (&b, "{sv}", "Shuffle", g_variant_new_boolean (m->shuffle)); any = TRUE; }
  if (vol)  { g_variant_builder_add (&b, "{sv}", "Volume", g_variant_new_double (m->volume)); any = TRUE; }
  if (nav) {
    g_variant_builder_add (&b, "{sv}", "CanGoNext", g_variant_new_boolean (m->can_next));
    g_variant_builder_add (&b, "{sv}", "CanGoPrevious", g_variant_new_boolean (m->can_prev));
    any = TRUE;
  }
  if (!any) { g_variant_builder_clear (&b); return; }

  GVariantBuilder inv;
  g_variant_builder_init (&inv, G_VARIANT_TYPE ("as"));
  g_dbus_connection_emit_signal (m->conn, NULL, OBJ_PATH, "org.freedesktop.DBus.Properties",
                                 "PropertiesChanged",
                                 g_variant_new ("(sa{sv}as)", IFACE_PLAYER, &b, &inv), NULL);
}

void
ch_mpris_free (ChMpris *m)
{
  if (!m) return;
  if (m->owner) g_bus_unown_name (m->owner);
  g_dbus_node_info_unref (m->info);
  g_free (m->identity); g_free (m->loop); g_free (m->title); g_free (m->artist); g_free (m->album); g_free (m->art_url);
  g_free (m);
}
