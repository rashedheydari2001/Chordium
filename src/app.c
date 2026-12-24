#include <adwaita.h>
#include <gst/gst.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>

#include "app.h"
#include "track.h"
#include "player.h"
#include "library.h"
#include "lyrics.h"
#include "mpris.h"

typedef enum { M_ALL, M_FAV, M_RECENT, M_PLAYED, M_ARTIST, M_ALBUM, M_PLAYLIST, M_NEWPL } Mode;
typedef enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE } Repeat;
typedef enum { COL_STATE, COL_NO, COL_TITLE, COL_ARTIST, COL_ALBUM, COL_TIME, COL_PLAYS, COL_NOTE } Col;
typedef struct { Mode mode; char *value; } RowInfo;
typedef struct { GtkWidget *root, *pic; int size; } Cover;

#define SEEK_STEP (10 * GST_SECOND)
#define N_BANDS 10

static const char *eq_freq[N_BANDS] = { "29", "59", "119", "237", "474", "947", "1.9k", "3.8k", "7.5k", "15k" };
static const double eq_presets[][N_BANDS] = {
  {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 },   /* Flat */
  {  6,  5,  4,  2,  0,  0,  0,  0,  0,  0 },   /* Bass Boost */
  { -6, -5, -4, -2,  0,  0,  0,  0,  0,  0 },   /* Bass Reducer */
  {  0,  0,  0,  0,  0,  1,  2,  4,  5,  6 },   /* Treble Boost */
  { -2, -3, -3,  1,  3,  3,  3,  1,  0, -1 },   /* Vocal */
  {  5,  4,  3,  1, -1, -1,  1,  3,  4,  5 },   /* Rock */
  { -1,  2,  4,  5,  3,  0, -1, -1, -1, -1 },   /* Pop */
  {  4,  3,  1,  2, -2, -2,  0,  1,  3,  4 },   /* Jazz */
  {  5,  4,  3,  3, -1, -1,  0,  2,  3,  4 },   /* Classical */
  {  5,  4,  1,  0, -2,  2,  1,  1,  4,  5 },   /* Electronic */
};
static const char *eq_names[] = { "Flat", "Bass Boost", "Bass Reducer", "Treble Boost", "Vocal",
                                  "Rock", "Pop", "Jazz", "Classical", "Electronic", "Custom", NULL };
#define N_PRESETS 10

static struct {
  AdwApplication *app;
  AdwApplicationWindow *window;
  ChPlayer *player;
  ChMpris *mpris;
  GKeyFile *settings, *playlists;
  char *settings_file, *playlists_file, *library_file;

  GListStore *store;
  GtkFilterListModel *filtered;
  GtkSortListModel *sorted;
  GtkSingleSelection *selection;
  GtkCustomFilter *filter;
  GtkColumnView *view;
  GtkColumnViewColumn *col_no;

  Mode mode; char *mode_value; GHashTable *mode_paths; char **tokens;
  GQueue *queue, *history;
  ChTrack *current, *next_track; gboolean next_from_queue; guint track_serial;
  gboolean shuffle; Repeat repeat; double volume, speed; gboolean muted;

  gboolean scanning, scan_silent; guint scan_found; char *play_after_scan;
  guint tick_id, save_id, refresh_id, sleep_id, fade_id;
  gboolean sleep_eot; int fade_step; double fade_from;

  double eq_gain[N_BANDS]; gboolean eq_enabled, eq_updating;

  ChLyrics *lyrics; GPtrArray *lyric_labels; int lyric_idx;
  gboolean rebuilding;

  AdwToastOverlay *toasts; AdwWindowTitle *title;
  AdwOverlaySplitView *split_left, *split_right;
  GtkWidget *sidebar_list, *search_bar, *search_entry, *stack;
  GtkWidget *seek, *lbl_pos, *lbl_dur, *btn_play, *btn_shuffle, *btn_repeat, *btn_mute, *btn_fav;
  GtkWidget *btn_speed, *btn_sleep, *btn_eq, *scale_vol, *scale_speed;
  GtkWidget *lbl_title, *lbl_artist, *np_title, *np_artist, *np_album;
  GtkWidget *lyric_box, *lyric_scroll;
  Cover cover_mini, cover_big;
  GtkWidget *eq_win, *eq_scales[N_BANDS], *eq_drop, *eq_switch;
} A;

/* ------------------------------------------------------------------ forward decls */
static void play_track (ChTrack *t, gboolean push_history);
static void refresh_next (void);
static void schedule_refresh_next (void);
static void set_mode (Mode m, const char *value);
static void rebuild_sidebar (void);
static void settings_save (void);
static void scan_paths (GPtrArray *paths, gboolean silent);
static void do_toggle (void);
static void do_next (void);
static void do_prev (void);
static void ask_new_playlist (const char *add_path);
static void update_subtitle (void);

/* ------------------------------------------------------------------ utils */
static void toast (const char *fmt, ...) G_GNUC_PRINTF (1, 2);
static void
toast (const char *fmt, ...)
{
  va_list ap; va_start (ap, fmt);
  char *m = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  if (A.toasts) adw_toast_overlay_add_toast (A.toasts, adw_toast_new (m));
  g_free (m);
}

static char *
fmt_time (gint64 ns)
{
  if (ns < 0) ns = 0;
  gint64 s = ns / GST_SECOND;
  if (s >= 3600) return g_strdup_printf ("%d:%02d:%02d", (int) (s / 3600), (int) ((s / 60) % 60), (int) (s % 60));
  return g_strdup_printf ("%d:%02d", (int) (s / 60), (int) (s % 60));
}

static double
kf_double (const char *g, const char *k, double def)
{
  GError *e = NULL; double v = g_key_file_get_double (A.settings, g, k, &e);
  if (e) { g_error_free (e); return def; }
  return v;
}
static gboolean
kf_bool (const char *g, const char *k, gboolean def)
{
  GError *e = NULL; gboolean v = g_key_file_get_boolean (A.settings, g, k, &e);
  if (e) { g_error_free (e); return def; }
  return v;
}
static int
kf_int (const char *g, const char *k, int def)
{
  GError *e = NULL; int v = g_key_file_get_integer (A.settings, g, k, &e);
  if (e) { g_error_free (e); return def; }
  return v;
}

static ChTrack *
model_item (guint i)   /* transfer none: the store keeps the reference */
{
  ChTrack *t = g_list_model_get_item (G_LIST_MODEL (A.sorted), i);
  if (t) g_object_unref (t);
  return t;
}

static guint
find_index (ChTrack *t)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  for (guint i = 0; t && i < n; i++) if (model_item (i) == t) return i;
  return n;
}

static ChTrack *
find_by_path (const char *path)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.store));
  for (guint i = 0; i < n; i++) {
    ChTrack *t = g_list_model_get_item (G_LIST_MODEL (A.store), i);
    g_object_unref (t);
    if (!strcmp (t->path, path)) return t;
  }
  return NULL;
}

/* ------------------------------------------------------------------ persistence */
static void
settings_load (void)
{
  A.settings = g_key_file_new ();
  g_key_file_load_from_file (A.settings, A.settings_file, G_KEY_FILE_NONE, NULL);
  A.volume = kf_double ("player", "volume", 0.8);
  A.muted = kf_bool ("player", "muted", FALSE);
  A.shuffle = kf_bool ("player", "shuffle", FALSE);
  A.repeat = CLAMP (kf_int ("player", "repeat-mode", REPEAT_ALL), 0, 2);
  A.speed = kf_double ("player", "speed", 1.0);
  A.eq_enabled = kf_bool ("eq", "enabled", TRUE);
  gsize len = 0;
  double *g = g_key_file_get_double_list (A.settings, "eq", "gains", &len, NULL);
  if (g && len == N_BANDS) for (int i = 0; i < N_BANDS; i++) A.eq_gain[i] = g[i];
  g_free (g);

  A.playlists = g_key_file_new ();
  g_key_file_load_from_file (A.playlists, A.playlists_file, G_KEY_FILE_NONE, NULL);
}

static void
write_keyfile (GKeyFile *kf, const char *file)
{
  char *dir = g_path_get_dirname (file);
  g_mkdir_with_parents (dir, 0755);
  g_key_file_save_to_file (kf, file, NULL);
  g_free (dir);
}

static void
settings_save (void)
{
  g_key_file_set_double (A.settings, "player", "volume", A.volume);
  g_key_file_set_boolean (A.settings, "player", "muted", A.muted);
  g_key_file_set_boolean (A.settings, "player", "shuffle", A.shuffle);
  g_key_file_set_integer (A.settings, "player", "repeat-mode", A.repeat);
  g_key_file_set_double (A.settings, "player", "speed", A.speed);
  g_key_file_set_boolean (A.settings, "eq", "enabled", A.eq_enabled);
  g_key_file_set_double_list (A.settings, "eq", "gains", A.eq_gain, N_BANDS);
  write_keyfile (A.settings, A.settings_file);
}

static void playlists_save (void) { write_keyfile (A.playlists, A.playlists_file); }
static void save_library_now (void) { ch_library_save (G_LIST_MODEL (A.store), A.library_file); }

static gboolean
save_timeout (gpointer d)
{
  (void) d;
  A.save_id = 0;
  save_library_now ();
  return G_SOURCE_REMOVE;
}

static void
save_soon (void)
{
  if (!A.save_id) A.save_id = g_timeout_add_seconds (3, save_timeout, NULL);
}

/* ------------------------------------------------------------------ playlists */
static char *
sanitize_name (const char *in)
{
  GString *s = g_string_new (NULL);
  for (const char *p = in; *p; p = g_utf8_next_char (p)) {
    gunichar c = g_utf8_get_char (p);
    if (c == '[' || c == ']' || g_unichar_iscntrl (c)) continue;
    g_string_append_unichar (s, c);
  }
  char *out = g_strstrip (g_string_free (s, FALSE));
  return out;
}

static GHashTable *
playlist_set (const char *name)
{
  GHashTable *h = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  gsize n = 0;
  char **l = g_key_file_get_string_list (A.playlists, name, "tracks", &n, NULL);
  for (gsize i = 0; i < n; i++) g_hash_table_add (h, g_strdup (l[i]));
  g_strfreev (l);
  return h;
}

static gboolean
playlist_add (const char *name, const char *path)
{
  gsize n = 0;
  char **l = g_key_file_get_string_list (A.playlists, name, "tracks", &n, NULL);
  for (gsize i = 0; i < n; i++) if (!strcmp (l[i], path)) { g_strfreev (l); return FALSE; }
  const char **nl = g_new0 (const char *, n + 2);
  for (gsize i = 0; i < n; i++) nl[i] = l[i];
  nl[n] = path;
  g_key_file_set_string_list (A.playlists, name, "tracks", nl, n + 1);
  g_free (nl); g_strfreev (l);
  playlists_save ();
  return TRUE;
}

static void
playlist_remove_track (const char *name, const char *path)
{
  gsize n = 0;
  char **l = g_key_file_get_string_list (A.playlists, name, "tracks", &n, NULL);
  const char **nl = g_new0 (const char *, n + 1);
  gsize m = 0;
  for (gsize i = 0; i < n; i++) if (strcmp (l[i], path)) nl[m++] = l[i];
  g_key_file_set_string_list (A.playlists, name, "tracks", nl, m);
  g_free (nl); g_strfreev (l);
  playlists_save ();
}

static void
refresh_playlist_view (void)
{
  if (A.mode != M_PLAYLIST) return;
  g_clear_pointer (&A.mode_paths, g_hash_table_unref);
  A.mode_paths = playlist_set (A.mode_value);
  gtk_filter_changed (GTK_FILTER (A.filter), GTK_FILTER_CHANGE_DIFFERENT);
}

/* ------------------------------------------------------------------ cover art */
/* The music-note glyph used for every "no cover" placeholder (same colour as the symbolic icons). */
static GtkWidget *
make_note (int px)
{
  GtkWidget *l = gtk_label_new ("♪");
  gtk_widget_add_css_class (l, "ch-note");
  PangoAttrList *al = pango_attr_list_new ();
  pango_attr_list_insert (al, pango_attr_size_new_absolute (px * PANGO_SCALE));
  gtk_label_set_attributes (GTK_LABEL (l), al);
  pango_attr_list_unref (al);
  gtk_widget_set_halign (l, GTK_ALIGN_CENTER); gtk_widget_set_valign (l, GTK_ALIGN_CENTER);
  return l;
}

static Cover
make_cover (int size)
{
  Cover c;
  c.size = size;
  c.root = gtk_stack_new ();
  gtk_widget_set_size_request (c.root, size, size);
  gtk_widget_set_halign (c.root, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (c.root, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (c.root, "cover");
  gtk_widget_set_overflow (c.root, GTK_OVERFLOW_HIDDEN);
  c.pic = gtk_picture_new ();
  gtk_picture_set_content_fit (GTK_PICTURE (c.pic), GTK_CONTENT_FIT_COVER);
  GtkWidget *ph = make_note (size * 6 / 10);
  gtk_stack_add_named (GTK_STACK (c.root), c.pic, "art");
  gtk_stack_add_named (GTK_STACK (c.root), ph, "none");
  gtk_stack_set_visible_child_name (GTK_STACK (c.root), "none");
  return c;
}

/* Scale an image so it covers size x size, then crop the centre. Safe to call from a thread. */
static GdkPixbuf *
cover_pixbuf (const char *path, int size)
{
  int w = 0, h = 0;
  if (!gdk_pixbuf_get_file_info (path, &w, &h) || w <= 0 || h <= 0) return NULL;
  double sc = MAX ((double) size / w, (double) size / h);
  int sw = MAX (size, (int) ceil (w * sc)), sh = MAX (size, (int) ceil (h * sc));
  GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale (path, sw, sh, FALSE, NULL);
  if (!pb) return NULL;
  int pw = gdk_pixbuf_get_width (pb), ph = gdk_pixbuf_get_height (pb);
  int x = MAX (0, (pw - size) / 2), y = MAX (0, (ph - size) / 2);
  GdkPixbuf *sub = gdk_pixbuf_new_subpixbuf (pb, x, y, MIN (size, pw - x), MIN (size, ph - y));
  GdkPixbuf *out = gdk_pixbuf_copy (sub);
  g_object_unref (sub); g_object_unref (pb);
  return out;
}

static GdkTexture *
cover_texture (const char *path, int size)
{
  GdkPixbuf *pb = cover_pixbuf (path, size);
  if (!pb) return NULL;
  GdkTexture *t = gdk_texture_new_for_pixbuf (pb);
  g_object_unref (pb);
  return t;
}

static void
cover_set (Cover *c, GdkTexture *tex)
{
  gtk_picture_set_paintable (GTK_PICTURE (c->pic), tex ? GDK_PAINTABLE (tex) : NULL);
  gtk_stack_set_visible_child_name (GTK_STACK (c->root), tex ? "art" : "none");
}

/* ------------------------------------------------------------------ lyrics UI */
static void
clear_children (GtkWidget *box)
{
  GtkWidget *c;
  while ((c = gtk_widget_get_first_child (box))) gtk_box_remove (GTK_BOX (box), c);
}

static void
load_lyrics (void)
{
  clear_children (A.lyric_box);
  g_ptr_array_set_size (A.lyric_labels, 0);
  ch_lyrics_free (A.lyrics);
  A.lyrics = A.current ? ch_lyrics_load (A.current->path) : NULL;
  A.lyric_idx = -2;

  if (!A.lyrics) {
    GtkWidget *l = gtk_label_new (A.current ? "No lyrics found.\nPut a .lrc file next to the song." : "");
    gtk_label_set_justify (GTK_LABEL (l), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class (l, "dim-label");
    gtk_widget_set_margin_top (l, 24);
    gtk_box_append (GTK_BOX (A.lyric_box), l);
    return;
  }
  for (guint i = 0; i < A.lyrics->lines->len; i++) {
    ChLyricLine *ln = &g_array_index (A.lyrics->lines, ChLyricLine, i);
    GtkWidget *l = gtk_label_new (ln->text);
    gtk_label_set_wrap (GTK_LABEL (l), TRUE);
    gtk_label_set_xalign (GTK_LABEL (l), 0);
    gtk_label_set_selectable (GTK_LABEL (l), FALSE);
    if (A.lyrics->synced) gtk_widget_add_css_class (l, "lyric");
    gtk_box_append (GTK_BOX (A.lyric_box), l);
    g_ptr_array_add (A.lyric_labels, l);
  }
}

static void
update_lyrics (gint64 pos_ns)
{
  if (!A.lyrics || !A.lyrics->synced) return;
  int idx = ch_lyrics_index_at (A.lyrics, pos_ns / GST_MSECOND);
  if (idx == A.lyric_idx) return;
  if (A.lyric_idx >= 0 && (guint) A.lyric_idx < A.lyric_labels->len)
    gtk_widget_remove_css_class (g_ptr_array_index (A.lyric_labels, A.lyric_idx), "current");
  A.lyric_idx = idx;
  if (idx < 0 || (guint) idx >= A.lyric_labels->len) return;

  GtkWidget *l = g_ptr_array_index (A.lyric_labels, idx);
  gtk_widget_add_css_class (l, "current");
  if (gtk_widget_get_mapped (A.lyric_scroll)) {
    graphene_rect_t b;
    if (gtk_widget_compute_bounds (l, A.lyric_box, &b)) {
      GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (A.lyric_scroll));
      double target = b.origin.y + b.size.height / 2 - gtk_adjustment_get_page_size (adj) / 2;
      gtk_adjustment_set_value (adj, CLAMP (target, 0, MAX (0, gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj))));
    }
  }
}

/* ------------------------------------------------------------------ MPRIS glue */
static void
mpris_push (void)
{
  if (!A.mpris) return;
  ChMprisState s = { 0 };
  char *art = NULL;
  s.playing = A.player && ch_player_is_playing (A.player);
  s.has_track = A.current != NULL;
  s.can_next = s.can_prev = A.current != NULL;
  s.shuffle = A.shuffle;
  s.loop = A.repeat == REPEAT_ONE ? "Track" : A.repeat == REPEAT_ALL ? "Playlist" : "None";
  s.volume = A.muted ? 0.0 : A.volume;
  s.track_id = A.track_serial;
  if (A.current) {
    s.title = A.current->title; s.artist = A.current->artist; s.album = A.current->album;
    s.length_us = A.current->duration / 1000;
    if (A.current->art_path) { art = g_filename_to_uri (A.current->art_path, NULL, NULL); s.art_url = art; }
  }
  ch_mpris_update (A.mpris, &s);
  g_free (art);
}

/* ------------------------------------------------------------------ playback logic */
static void
update_play_button (void)
{
  gboolean playing = A.player && ch_player_is_playing (A.player);
  gtk_button_set_icon_name (GTK_BUTTON (A.btn_play), playing ? "media-playback-pause-symbolic" : "media-playback-start-symbolic");
  gtk_widget_set_tooltip_text (A.btn_play, playing ? "Pause (Ctrl+Space)" : "Play (Ctrl+Space)");
}

static void
set_accent (GtkWidget *w, gboolean on)
{
  if (on) gtk_widget_add_css_class (w, "ch-on"); else gtk_widget_remove_css_class (w, "ch-on");
}

/* Speed, sleep timer and equalizer buttons use the same icon style; they turn accent-coloured when active. */
static void
update_feature_icons (void)
{
  if (!A.btn_speed) return;
  char *tip = g_strdup_printf ("Playback speed: %.2g×", A.speed);
  gtk_widget_set_tooltip_text (A.btn_speed, tip);
  g_free (tip);
  set_accent (A.btn_speed, fabs (A.speed - 1.0) > 0.001);
  set_accent (A.btn_sleep, A.sleep_id != 0 || A.sleep_eot);
  gboolean flat = TRUE;
  for (int i = 0; i < N_BANDS; i++) if (fabs (A.eq_gain[i]) > 0.01) flat = FALSE;
  set_accent (A.btn_eq, A.eq_enabled && !flat);
}

static void
update_mode_buttons (void)
{
  set_accent (A.btn_shuffle, A.shuffle);
  gtk_button_set_icon_name (GTK_BUTTON (A.btn_repeat),
                            A.repeat == REPEAT_ONE ? "media-playlist-repeat-song-symbolic" : "media-playlist-repeat-symbolic");
  set_accent (A.btn_repeat, A.repeat != REPEAT_OFF);
  gtk_widget_set_tooltip_text (A.btn_repeat, A.repeat == REPEAT_OFF ? "Repeat: stop at the end of the list" : A.repeat == REPEAT_ALL ? "Repeat: loop the list" : "Repeat: this song");
}

static void
update_volume_ui (void)
{
  double v = A.muted ? 0 : A.volume;
  gtk_button_set_icon_name (GTK_BUTTON (A.btn_mute), v <= 0 ? "audio-volume-muted-symbolic" : v < 0.34 ? "audio-volume-low-symbolic" : v < 0.67 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic");
}

static void
on_current_changed (void)
{
  ChTrack *t = A.current;
  gtk_label_set_text (GTK_LABEL (A.lbl_title), t ? t->title : "Not playing");
  gtk_label_set_text (GTK_LABEL (A.lbl_artist), t ? t->artist : "");
  gtk_label_set_text (GTK_LABEL (A.np_title), t ? t->title : "Nothing playing");
  gtk_label_set_text (GTK_LABEL (A.np_artist), t ? t->artist : "");
  gtk_label_set_text (GTK_LABEL (A.np_album), t ? t->album : "");

  char *wt = t ? g_strdup_printf ("%s — %s", t->artist, t->title) : g_strdup ("Chordium");
  gtk_window_set_title (GTK_WINDOW (A.window), wt);
  g_free (wt);

  GdkTexture *tex_small = (t && t->art_path) ? cover_texture (t->art_path, A.cover_mini.size) : NULL;
  GdkTexture *tex_big = (t && t->art_path) ? cover_texture (t->art_path, A.cover_big.size) : NULL;
  cover_set (&A.cover_mini, tex_small);
  cover_set (&A.cover_big, tex_big);
  g_clear_object (&tex_small); g_clear_object (&tex_big);

  gint64 dur = t ? t->duration : 0;
  gtk_range_set_range (GTK_RANGE (A.seek), 0, MAX (1.0, (double) dur / GST_SECOND));
  gtk_range_set_value (GTK_RANGE (A.seek), 0);
  gtk_label_set_text (GTK_LABEL (A.lbl_pos), "0:00");
  char *d = fmt_time (dur);
  gtk_label_set_text (GTK_LABEL (A.lbl_dur), d);
  g_free (d);

  gtk_widget_set_sensitive (A.btn_fav, t != NULL);
  gtk_button_set_icon_name (GTK_BUTTON (A.btn_fav), t && t->favorite ? "starred-symbolic" : "non-starred-symbolic");

  load_lyrics ();
  refresh_next ();
  update_play_button ();
  mpris_push ();
}

static void
set_current (ChTrack *t, gboolean push_history)
{
  ChTrack *old = A.current;
  A.current = g_object_ref (t);
  A.track_serial++;
  if (old) {
    if (push_history && old != t) {
      g_queue_push_head (A.history, g_object_ref (old));
      if (A.history->length > 200) g_object_unref (g_queue_pop_tail (A.history));
    }
    old->playing = FALSE;
    ch_track_changed (old);
    g_object_unref (old);
  }
  t->playing = TRUE;
  t->counted = FALSE;
  ch_track_changed (t);
  on_current_changed ();
}

static void
play_track (ChTrack *t, gboolean push_history)
{
  g_object_ref (t);
  set_current (t, push_history);
  ch_player_play_uri (A.player, t->uri);
  g_object_unref (t);
}

static ChTrack *
pick_next (gboolean manual, gboolean *from_queue)
{
  *from_queue = FALSE;
  if (!g_queue_is_empty (A.queue)) { *from_queue = TRUE; return g_queue_peek_head (A.queue); }
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  if (n == 0) return NULL;
  if (A.repeat == REPEAT_ONE && !manual && A.current) return A.current;

  guint idx = find_index (A.current);
  if (A.shuffle) {
    if (n == 1) return (A.repeat != REPEAT_OFF || !A.current || idx >= n) ? model_item (0) : NULL;
    guint r = (idx < n) ? (guint) g_random_int_range (0, (gint) n - 1) : (guint) g_random_int_range (0, (gint) n);
    if (idx < n && r >= idx) r++;
    return model_item (r);
  }
  if (idx >= n) return model_item (0);
  if (idx + 1 < n) return model_item (idx + 1);
  /* end of the list: start again from the beginning (always for Next; for automatic playback unless repeat is off) */
  return (manual || A.repeat != REPEAT_OFF) ? model_item (0) : NULL;
}

static ChTrack *
take_next (gboolean manual)    /* returns a new reference or NULL */
{
  gboolean fq;
  ChTrack *n = pick_next (manual, &fq);
  if (!n) return NULL;
  g_object_ref (n);
  if (fq) g_object_unref (g_queue_pop_head (A.queue));
  return n;
}

static void
refresh_next (void)
{
  if (!A.player) return;
  A.next_track = pick_next (FALSE, &A.next_from_queue);
  ch_player_set_next_uri (A.player, (A.next_track && !A.sleep_eot) ? A.next_track->uri : NULL);
}

static gboolean
refresh_idle (gpointer d)
{
  (void) d;
  A.refresh_id = 0;
  refresh_next ();
  return G_SOURCE_REMOVE;
}

static void
schedule_refresh_next (void)
{
  if (!A.refresh_id) A.refresh_id = g_idle_add (refresh_idle, NULL);
}

static void
do_next (void)
{
  ChTrack *n = take_next (TRUE);
  if (!n) { ch_player_stop (A.player); toast ("End of list"); return; }
  play_track (n, TRUE);
  g_object_unref (n);
}

static void
do_prev (void)
{
  gint64 pos = ch_player_get_position (A.player);
  if (pos > 3 * GST_SECOND || !A.current) {
    if (A.current && !ch_player_is_loaded (A.player)) play_track (A.current, FALSE);
    else ch_player_seek (A.player, 0);
    return;
  }
  if (!g_queue_is_empty (A.history)) {
    ChTrack *t = g_queue_pop_head (A.history);
    play_track (t, FALSE);
    g_object_unref (t);
    return;
  }
  guint idx = find_index (A.current);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  if (idx > 0 && idx < n) play_track (model_item (idx - 1), FALSE);
  else if (idx == 0 && n > 1) play_track (model_item (n - 1), FALSE);   /* before the first song: jump to the last */
  else ch_player_seek (A.player, 0);
}

static void
do_toggle (void)
{
  if (ch_player_is_loaded (A.player)) {
    if (ch_player_is_playing (A.player)) ch_player_pause (A.player); else ch_player_play (A.player);
    return;
  }
  if (A.current) { play_track (A.current, FALSE); return; }
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  if (!n) { toast ("Add some music first"); return; }
  guint sel = gtk_single_selection_get_selected (A.selection);
  play_track (model_item (sel == GTK_INVALID_LIST_POSITION ? 0 : sel), FALSE);
}

static void on_pl_state (ChPlayer *p, gboolean playing, gpointer ud) { (void) p; (void) playing; (void) ud; update_play_button (); mpris_push (); }

static void
on_pl_eos (ChPlayer *p, gpointer ud)
{
  (void) p; (void) ud;
  if (A.sleep_eot) {
    A.sleep_eot = FALSE;
    toast ("Sleep timer: playback stopped");
    refresh_next ();
  } else {
    ChTrack *n = take_next (FALSE);
    if (n) { play_track (n, n != A.current); g_object_unref (n); return; }
  }
  gtk_range_set_value (GTK_RANGE (A.seek), 0);
  gtk_label_set_text (GTK_LABEL (A.lbl_pos), "0:00");
  update_play_button ();
  mpris_push ();
}

static void
on_pl_advanced (ChPlayer *p, gpointer ud)
{
  (void) p; (void) ud;
  ChTrack *n = A.next_track;
  if (!n) return;
  g_object_ref (n);
  if (A.next_from_queue && g_queue_peek_head (A.queue) == n) g_object_unref (g_queue_pop_head (A.queue));
  set_current (n, n != A.current);
  g_object_unref (n);
}

static void
on_pl_error (ChPlayer *p, const char *msg, gpointer ud)
{
  (void) p; (void) ud;
  toast ("Playback error: %s", msg);
  update_play_button ();
}

static gboolean
tick (gpointer d)
{
  (void) d;
  if (!A.current || !ch_player_is_loaded (A.player)) return G_SOURCE_CONTINUE;
  gint64 pos = ch_player_get_position (A.player);
  gint64 dur = ch_player_get_duration (A.player);
  if (pos < 0) return G_SOURCE_CONTINUE;
  if (dur <= 0) dur = A.current->duration;

  if (dur > 0) {
    double up = (double) dur / GST_SECOND;
    GtkAdjustment *adj = gtk_range_get_adjustment (GTK_RANGE (A.seek));
    if (fabs (gtk_adjustment_get_upper (adj) - up) > 0.5) {
      gtk_range_set_range (GTK_RANGE (A.seek), 0, up);
      char *s = fmt_time (dur); gtk_label_set_text (GTK_LABEL (A.lbl_dur), s); g_free (s);
      if (A.current->duration <= 0) A.current->duration = dur;
    }
  }
  gtk_range_set_value (GTK_RANGE (A.seek), (double) pos / GST_SECOND);
  char *s = fmt_time (pos); gtk_label_set_text (GTK_LABEL (A.lbl_pos), s); g_free (s);

  if (!A.current->counted && pos > MIN (30 * GST_SECOND, dur > 0 ? dur / 2 : 30 * GST_SECOND)) {
    A.current->counted = TRUE;
    A.current->play_count++;
    ch_track_changed (A.current);
    save_soon ();
  }
  update_lyrics (pos);
  return G_SOURCE_CONTINUE;
}

static gboolean
on_seek_change (GtkRange *r, GtkScrollType st, double value, gpointer d)
{
  (void) r; (void) st; (void) d;
  if (!ch_player_is_loaded (A.player)) return TRUE;
  double up = gtk_adjustment_get_upper (gtk_range_get_adjustment (GTK_RANGE (A.seek)));
  value = CLAMP (value, 0, up);
  ch_player_seek (A.player, (gint64) (value * GST_SECOND));
  char *s = fmt_time ((gint64) (value * GST_SECOND)); gtk_label_set_text (GTK_LABEL (A.lbl_pos), s); g_free (s);
  return FALSE;
}

static void
set_volume_ui (double v)
{
  A.volume = CLAMP (v, 0.0, 1.0);
  if (A.volume > 0) A.muted = FALSE;
  ch_player_set_mute (A.player, A.muted);
  ch_player_set_volume (A.player, A.volume);
  if (fabs (gtk_range_get_value (GTK_RANGE (A.scale_vol)) - A.volume) > 0.001)
    gtk_range_set_value (GTK_RANGE (A.scale_vol), A.volume);
  update_volume_ui ();
  mpris_push ();
}

static void on_volume_changed (GtkRange *r, gpointer d) { (void) d; set_volume_ui (gtk_range_get_value (r)); }

/* ------------------------------------------------------------------ sleep timer & fade */
static gboolean
fade_step (gpointer d)
{
  (void) d;
  A.fade_step++;
  ch_player_set_volume (A.player, A.fade_from * (1.0 - A.fade_step / 30.0));
  if (A.fade_step >= 30) {
    A.fade_id = 0;
    ch_player_pause (A.player);
    ch_player_set_volume (A.player, A.volume);
    toast ("Sleep timer: playback paused");
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static gboolean
sleep_fire (gpointer d)
{
  (void) d;
  A.sleep_id = 0;
  update_feature_icons ();
  if (ch_player_is_playing (A.player)) {
    A.fade_step = 0; A.fade_from = A.volume;
    A.fade_id = g_timeout_add (100, fade_step, NULL);
  }
  return G_SOURCE_REMOVE;
}

static void
set_sleep (int minutes)   /* 0 off, -1 end of track */
{
  if (A.sleep_id) { g_source_remove (A.sleep_id); A.sleep_id = 0; }
  gboolean was_eot = A.sleep_eot;
  A.sleep_eot = FALSE;
  if (minutes > 0) {
    A.sleep_id = g_timeout_add_seconds (minutes * 60, sleep_fire, NULL);
    toast ("Sleep timer set for %d minutes", minutes);
  } else if (minutes < 0) {
    A.sleep_eot = TRUE;
    toast ("Playback will stop after this track");
  } else {
    toast ("Sleep timer off");
  }
  if (was_eot != A.sleep_eot) refresh_next ();
  update_feature_icons ();
}

static void
on_sleep_btn (GtkButton *b, gpointer d)
{
  set_sleep (GPOINTER_TO_INT (d));
  GtkWidget *pop = gtk_widget_get_ancestor (GTK_WIDGET (b), GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown (GTK_POPOVER (pop));
}

/* ------------------------------------------------------------------ speed */
static void
on_speed_changed (GtkRange *r, gpointer d)
{
  (void) d;
  A.speed = round (gtk_range_get_value (r) / 0.05) * 0.05;
  ch_player_set_speed (A.player, A.speed);
  update_feature_icons ();
}

static void on_speed_reset (GtkButton *b, gpointer d) { (void) b; (void) d; gtk_range_set_value (GTK_RANGE (A.scale_speed), 1.0); }

/* ------------------------------------------------------------------ equalizer */
static void
eq_apply (void)
{
  for (int i = 0; i < N_BANDS; i++) ch_player_set_eq_band (A.player, i, A.eq_enabled ? A.eq_gain[i] : 0.0);
  update_feature_icons ();
}

static void
on_eq_scale (GtkRange *r, gpointer d)
{
  A.eq_gain[GPOINTER_TO_INT (d)] = gtk_range_get_value (r);
  eq_apply ();
  if (!A.eq_updating) {
    A.eq_updating = TRUE;
    gtk_drop_down_set_selected (GTK_DROP_DOWN (A.eq_drop), N_PRESETS);
    A.eq_updating = FALSE;
  }
}

static void
on_eq_preset (GObject *o, GParamSpec *p, gpointer d)
{
  (void) p; (void) d;
  if (A.eq_updating) return;
  guint s = gtk_drop_down_get_selected (GTK_DROP_DOWN (o));
  if (s >= N_PRESETS) return;
  A.eq_updating = TRUE;
  for (int i = 0; i < N_BANDS; i++) gtk_range_set_value (GTK_RANGE (A.eq_scales[i]), eq_presets[s][i]);
  A.eq_updating = FALSE;
}

static void
on_eq_switch (GObject *o, GParamSpec *p, gpointer d)
{
  (void) p; (void) d;
  A.eq_enabled = gtk_switch_get_active (GTK_SWITCH (o));
  eq_apply ();
}

static void
open_equalizer (void)
{
  if (A.eq_win) { gtk_window_present (GTK_WINDOW (A.eq_win)); return; }
  A.eq_win = gtk_window_new ();
  gtk_window_set_title (GTK_WINDOW (A.eq_win), "Equalizer");
  gtk_window_set_transient_for (GTK_WINDOW (A.eq_win), GTK_WINDOW (A.window));
  gtk_window_set_default_size (GTK_WINDOW (A.eq_win), 560, 380);
  gtk_window_set_hide_on_close (GTK_WINDOW (A.eq_win), TRUE);
  gtk_window_set_titlebar (GTK_WINDOW (A.eq_win), adw_header_bar_new ());

  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_margin_top (root, 16); gtk_widget_set_margin_bottom (root, 16);
  gtk_widget_set_margin_start (root, 16); gtk_widget_set_margin_end (root, 16);

  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  A.eq_switch = gtk_switch_new ();
  gtk_switch_set_active (GTK_SWITCH (A.eq_switch), A.eq_enabled);
  gtk_widget_set_valign (A.eq_switch, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (top), gtk_label_new ("Enabled"));
  gtk_box_append (GTK_BOX (top), A.eq_switch);
  GtkWidget *sp = gtk_label_new (NULL); gtk_widget_set_hexpand (sp, TRUE);
  gtk_box_append (GTK_BOX (top), sp);
  gtk_box_append (GTK_BOX (top), gtk_label_new ("Preset"));
  A.eq_drop = gtk_drop_down_new_from_strings (eq_names);
  gtk_box_append (GTK_BOX (top), A.eq_drop);
  gtk_box_append (GTK_BOX (root), top);

  GtkWidget *bands = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_set_homogeneous (GTK_BOX (bands), TRUE);
  gtk_widget_set_vexpand (bands, TRUE);
  for (int i = 0; i < N_BANDS; i++) {
    GtkWidget *col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *s = gtk_scale_new_with_range (GTK_ORIENTATION_VERTICAL, -12, 12, 0.5);
    gtk_range_set_inverted (GTK_RANGE (s), TRUE);
    gtk_scale_set_draw_value (GTK_SCALE (s), FALSE);
    gtk_scale_add_mark (GTK_SCALE (s), 0, GTK_POS_RIGHT, NULL);
    gtk_range_set_value (GTK_RANGE (s), A.eq_gain[i]);
    gtk_widget_set_vexpand (s, TRUE);
    gtk_widget_set_tooltip_text (s, "Double-click to reset");
    g_signal_connect (s, "value-changed", G_CALLBACK (on_eq_scale), GINT_TO_POINTER (i));
    A.eq_scales[i] = s;
    GtkWidget *lab = gtk_label_new (eq_freq[i]);
    gtk_widget_add_css_class (lab, "caption");
    gtk_box_append (GTK_BOX (col), s);
    gtk_box_append (GTK_BOX (col), lab);
    gtk_box_append (GTK_BOX (bands), col);
  }
  gtk_box_append (GTK_BOX (root), bands);
  GtkWidget *hint = gtk_label_new ("Frequencies in Hz · range ±12 dB");
  gtk_widget_add_css_class (hint, "dim-label"); gtk_widget_add_css_class (hint, "caption");
  gtk_box_append (GTK_BOX (root), hint);
  gtk_window_set_child (GTK_WINDOW (A.eq_win), root);

  /* work out whether the stored gains match a preset */
  guint sel = N_PRESETS;
  for (guint p = 0; p < N_PRESETS; p++) {
    gboolean same = TRUE;
    for (int i = 0; i < N_BANDS; i++) if (fabs (eq_presets[p][i] - A.eq_gain[i]) > 0.01) same = FALSE;
    if (same) { sel = p; break; }
  }
  gtk_drop_down_set_selected (GTK_DROP_DOWN (A.eq_drop), sel);
  g_signal_connect (A.eq_drop, "notify::selected", G_CALLBACK (on_eq_preset), NULL);
  g_signal_connect (A.eq_switch, "notify::active", G_CALLBACK (on_eq_switch), NULL);
  gtk_window_present (GTK_WINDOW (A.eq_win));
}

/* ------------------------------------------------------------------ library view */
static gboolean
filter_func (gpointer item, gpointer ud)
{
  (void) ud;
  ChTrack *t = item;
  switch (A.mode) {
  case M_FAV: if (!t->favorite) return FALSE; break;
  case M_RECENT: if (t->added < g_get_real_time () / G_USEC_PER_SEC - 30 * 86400) return FALSE; break;
  case M_PLAYED: if (!t->play_count) return FALSE; break;
  case M_ARTIST: if (g_strcmp0 (t->artist, A.mode_value)) return FALSE; break;
  case M_ALBUM: if (g_strcmp0 (t->album, A.mode_value)) return FALSE; break;
  case M_PLAYLIST: if (!A.mode_paths || !g_hash_table_contains (A.mode_paths, t->path)) return FALSE; break;
  default: break;
  }
  if (A.tokens)
    for (int i = 0; A.tokens[i]; i++)
      if (*A.tokens[i] && !strstr (t->search_key, A.tokens[i])) return FALSE;
  return TRUE;
}

static int cmp_str (const char *a, const char *b) { return g_utf8_collate (a ? a : "", b ? b : ""); }
#define CMP(a, b) (((a) > (b)) - ((a) < (b)))

static int
compare_tracks (gconstpointer pa, gconstpointer pb, gpointer ud)
{
  const ChTrack *a = pa, *b = pb;
  int c = 0;
  switch (GPOINTER_TO_INT (ud)) {
  case COL_NO: c = CMP (a->track_no, b->track_no); break;
  case COL_TITLE: c = cmp_str (a->title, b->title); break;
  case COL_ARTIST: c = cmp_str (a->artist, b->artist); if (!c) c = cmp_str (a->album, b->album); if (!c) c = CMP (a->track_no, b->track_no); break;
  case COL_ALBUM: c = cmp_str (a->album, b->album); if (!c) c = CMP (a->track_no, b->track_no); break;
  case COL_TIME: c = CMP (a->duration, b->duration); break;
  case COL_PLAYS: c = CMP (a->play_count, b->play_count); break;
  default: break;
  }
  return c < 0 ? -1 : c > 0 ? 1 : 0;
}

static void
update_cell (GtkWidget *w, ChTrack *t, int col)
{
  char buf[32];
  switch (col) {
  case COL_STATE:
    if (t->playing) gtk_image_set_from_icon_name (GTK_IMAGE (w), "audio-volume-high-symbolic");
    else if (t->favorite) gtk_image_set_from_icon_name (GTK_IMAGE (w), "starred-symbolic");
    else gtk_image_clear (GTK_IMAGE (w));
    break;
  case COL_NO: if (t->track_no) { g_snprintf (buf, sizeof buf, "%u", t->track_no); gtk_label_set_text (GTK_LABEL (w), buf); } else gtk_label_set_text (GTK_LABEL (w), ""); break;
  case COL_TITLE:
    gtk_label_set_text (GTK_LABEL (w), t->title);
    if (t->playing) gtk_widget_add_css_class (w, "accent"); else gtk_widget_remove_css_class (w, "accent");
    break;
  case COL_ARTIST: gtk_label_set_text (GTK_LABEL (w), t->artist); break;
  case COL_ALBUM: gtk_label_set_text (GTK_LABEL (w), t->album); break;
  case COL_TIME: { char *s = fmt_time (t->duration); gtk_label_set_text (GTK_LABEL (w), s); g_free (s); break; }
  case COL_PLAYS: if (t->play_count) { g_snprintf (buf, sizeof buf, "%u", t->play_count); gtk_label_set_text (GTK_LABEL (w), buf); } else gtk_label_set_text (GTK_LABEL (w), ""); break;
  }
}

static void
popup_menu_at (GtkWidget *parent, double x, double y, GMenu *menu)
{
  GtkWidget *pop = gtk_popover_menu_new_from_model (G_MENU_MODEL (menu));
  gtk_widget_set_parent (pop, parent);
  gtk_popover_set_has_arrow (GTK_POPOVER (pop), FALSE);
  GdkRectangle r = { (int) x, (int) y, 1, 1 };
  gtk_popover_set_pointing_to (GTK_POPOVER (pop), &r);
  gtk_widget_set_halign (pop, GTK_ALIGN_START);
  g_signal_connect_swapped (pop, "closed", G_CALLBACK (gtk_widget_unparent), pop);
  gtk_popover_popup (GTK_POPOVER (pop));
  g_object_unref (menu);
}

static gchar **playlist_names (gsize *n) { return g_key_file_get_groups (A.playlists, n); }

static void
show_track_menu (GtkWidget *w, double x, double y)
{
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  GMenu *menu = g_menu_new ();
  GMenu *s1 = g_menu_new ();
  g_menu_append (s1, "Play", "win.track-play");
  g_menu_append (s1, "Play Next", "win.track-next");
  g_menu_append (s1, "Add to Queue", "win.track-queue");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (s1)); g_object_unref (s1);

  GMenu *s2 = g_menu_new ();
  g_menu_append (s2, t->favorite ? "Remove from Favorites" : "Add to Favorites", "win.track-fav");
  GMenu *pls = g_menu_new ();
  gsize n = 0; char **names = playlist_names (&n);
  for (gsize i = 0; i < n; i++) {
    GMenuItem *it = g_menu_item_new (names[i], NULL);
    g_menu_item_set_action_and_target_value (it, "win.track-to-playlist", g_variant_new_string (names[i]));
    g_menu_append_item (pls, it); g_object_unref (it);
  }
  g_strfreev (names);
  g_menu_append (pls, "New Playlist…", "win.track-to-new-playlist");
  g_menu_append_submenu (s2, "Add to Playlist", G_MENU_MODEL (pls)); g_object_unref (pls);
  if (A.mode == M_PLAYLIST) g_menu_append (s2, "Remove from this Playlist", "win.track-from-playlist");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (s2)); g_object_unref (s2);

  GMenu *s3 = g_menu_new ();
  g_menu_append (s3, "Show in Files", "win.track-show");
  g_menu_append (s3, "Track Info", "win.track-info");
  g_menu_append (s3, "Remove from Library", "win.track-remove");
  g_menu_append_section (menu, NULL, G_MENU_MODEL (s3)); g_object_unref (s3);

  popup_menu_at (w, x, y, menu);
}

static void
on_cell_rclick (GtkGestureClick *g, int n, double x, double y, gpointer ud)
{
  (void) n; (void) ud;
  GtkWidget *w = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (g));
  GtkListItem *li = g_object_get_data (G_OBJECT (w), "ch-li");
  if (!li) return;
  gtk_gesture_set_state (GTK_GESTURE (g), GTK_EVENT_SEQUENCE_CLAIMED);
  gtk_single_selection_set_selected (A.selection, gtk_list_item_get_position (li));
  show_track_menu (w, x, y);
}

/* Row symbols (all from the same music font), repeated for as long as the list goes on. */
static const char *const note_seq[] = { "♩", "♪", "♫", "♬" };
#define NOTE_FONT_PX 30
#define NOTE_FIT_PX 20       /* every symbol is scaled to fit the same 20x20 square */
#define NOTE_BOX_W 40
#define NOTE_BOX_H 30
#define NOTE_FONTS "Noto Music, Noto Sans Symbols 2, Segoe UI Symbol, Apple Symbols, DejaVu Sans"

static PangoLayout *
note_layout (GtkWidget *w, const char *glyph)
{
  PangoLayout *lay = gtk_widget_create_pango_layout (w, glyph);
  PangoFontDescription *fd = pango_font_description_from_string (NOTE_FONTS);
  pango_font_description_set_absolute_size (fd, NOTE_FONT_PX * PANGO_SCALE);
  pango_layout_set_font_description (lay, fd);
  pango_font_description_free (fd);
  return lay;
}

/* Only symbols the installed fonts can really draw are used; a missing one would show as an empty box. */
static const char *note_ok[G_N_ELEMENTS (note_seq)];
static guint note_ok_n;

static void
note_init (GtkWidget *w)
{
  if (note_ok_n) return;
  for (guint i = 0; i < G_N_ELEMENTS (note_seq); i++) {
    PangoLayout *lay = note_layout (w, note_seq[i]);
    if (pango_layout_get_unknown_glyphs_count (lay) == 0) note_ok[note_ok_n++] = note_seq[i];
    g_object_unref (lay);
  }
  if (!note_ok_n) note_ok[note_ok_n++] = "♪";
}

/* Draw one symbol scaled to a common size and centred by its real ink box, so every symbol has the
   same size and sits on the same line. */
static void
note_draw (GtkDrawingArea *da, cairo_t *cr, int w, int h, gpointer ud)
{
  (void) ud;
  const char *g = g_object_get_data (G_OBJECT (da), "glyph");
  if (!g) return;
  PangoLayout *lay = note_layout (GTK_WIDGET (da), g);
  PangoRectangle ink;
  pango_layout_get_extents (lay, &ink, NULL);
  double iw = (double) ink.width / PANGO_SCALE, ih = (double) ink.height / PANGO_SCALE;
  double ix = (double) ink.x / PANGO_SCALE, iy = (double) ink.y / PANGO_SCALE;
  if (iw > 0 && ih > 0) {
    double scale = MIN (NOTE_FIT_PX / iw, NOTE_FIT_PX / ih);
    GdkRGBA col;
    gtk_widget_get_color (GTK_WIDGET (da), &col);
    gdk_cairo_set_source_rgba (cr, &col);
    cairo_translate (cr, w / 2.0, h / 2.0);
    cairo_scale (cr, scale, scale);
    cairo_move_to (cr, -iw / 2.0 - ix, -ih / 2.0 - iy);
    pango_cairo_show_layout (cr, lay);
  }
  g_object_unref (lay);
}

static const char *note_for_row (guint pos) { return note_ok[pos % note_ok_n]; }

static void
cell_setup (GtkSignalListItemFactory *f, GtkListItem *li, gpointer ud)
{
  (void) f;
  int col = GPOINTER_TO_INT (ud);
  GtkWidget *w;
  if (col == COL_NOTE) {
    w = gtk_drawing_area_new ();
    note_init (w);
    gtk_drawing_area_set_content_width (GTK_DRAWING_AREA (w), NOTE_BOX_W);
    gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (w), NOTE_BOX_H);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (w), note_draw, NULL, NULL);
  } else if (col == COL_STATE) {
    w = gtk_image_new ();
    gtk_widget_set_halign (w, GTK_ALIGN_CENTER);
  } else {
    w = gtk_label_new (NULL);
    gtk_label_set_xalign (GTK_LABEL (w), (col == COL_NO || col == COL_TIME || col == COL_PLAYS) ? 1.0 : 0.0);
    gtk_label_set_ellipsize (GTK_LABEL (w), PANGO_ELLIPSIZE_END);
    if (col == COL_NO || col == COL_TIME || col == COL_PLAYS) gtk_widget_add_css_class (w, "numeric");
    if (col != COL_TITLE) gtk_widget_add_css_class (w, "dim-label");
  }
  gtk_widget_set_hexpand (w, TRUE);
  gtk_widget_set_vexpand (w, TRUE);
  GtkGesture *g = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (g), GDK_BUTTON_SECONDARY);
  g_signal_connect (g, "pressed", G_CALLBACK (on_cell_rclick), NULL);
  gtk_widget_add_controller (w, GTK_EVENT_CONTROLLER (g));
  gtk_list_item_set_child (li, w);
}

static void
on_track_signal (ChTrack *t, gpointer w)
{
  update_cell (w, t, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (w), "ch-col")));
}

static void
cell_bind (GtkSignalListItemFactory *f, GtkListItem *li, gpointer ud)
{
  (void) f;
  ChTrack *t = gtk_list_item_get_item (li);
  GtkWidget *w = gtk_list_item_get_child (li);
  g_object_set_data (G_OBJECT (w), "ch-li", li);
  g_object_set_data (G_OBJECT (w), "ch-col", ud);
  if (GPOINTER_TO_INT (ud) == COL_NOTE) {
    g_object_set_data (G_OBJECT (w), "glyph", (gpointer) note_for_row (gtk_list_item_get_position (li)));
    gtk_widget_queue_draw (w);
  }
  update_cell (w, t, GPOINTER_TO_INT (ud));
  gulong id = g_signal_connect (t, "changed", G_CALLBACK (on_track_signal), w);
  g_object_set_data (G_OBJECT (w), "ch-hid", GSIZE_TO_POINTER (id));
}

static void
cell_unbind (GtkSignalListItemFactory *f, GtkListItem *li, gpointer ud)
{
  (void) f; (void) ud;
  ChTrack *t = gtk_list_item_get_item (li);
  GtkWidget *w = gtk_list_item_get_child (li);
  gulong id = GPOINTER_TO_SIZE (g_object_get_data (G_OBJECT (w), "ch-hid"));
  if (id && t) g_signal_handler_disconnect (t, id);
  g_object_set_data (G_OBJECT (w), "ch-hid", NULL);
  g_object_set_data (G_OBJECT (w), "ch-li", NULL);
}

static void
add_column (const char *title, int col, gboolean expand, int fixed)
{
  GtkListItemFactory *f = gtk_signal_list_item_factory_new ();
  g_signal_connect (f, "setup", G_CALLBACK (cell_setup), GINT_TO_POINTER (col));
  g_signal_connect (f, "bind", G_CALLBACK (cell_bind), GINT_TO_POINTER (col));
  g_signal_connect (f, "unbind", G_CALLBACK (cell_unbind), GINT_TO_POINTER (col));
  GtkColumnViewColumn *c = gtk_column_view_column_new (title, f);
  gtk_column_view_column_set_expand (c, expand);
  gtk_column_view_column_set_resizable (c, TRUE);
  if (fixed > 0) gtk_column_view_column_set_fixed_width (c, fixed);
  if (col != COL_STATE && col != COL_NOTE) {
    GtkSorter *s = GTK_SORTER (gtk_custom_sorter_new (compare_tracks, GINT_TO_POINTER (col), NULL));
    gtk_column_view_column_set_sorter (c, s);
    g_object_unref (s);
  }
  gtk_column_view_append_column (A.view, c);
  g_object_unref (c);
}

static void on_row_activate (GtkColumnView *v, guint pos, gpointer d) { (void) v; (void) d; ChTrack *t = model_item (pos); if (t) play_track (t, TRUE); }

static void
update_no_column (void)
{
  if (!A.col_no) return;
  gboolean any = FALSE;
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  for (guint i = 0; i < n && !any; i++) { ChTrack *t = model_item (i); if (t && t->track_no) any = TRUE; }
  gtk_column_view_column_set_visible (A.col_no, any);
}

static void
on_model_items_changed (GListModel *m, guint p, guint r, guint a, gpointer d)
{
  (void) m; (void) p; (void) r; (void) a; (void) d;
  update_no_column ();
  update_subtitle ();
  schedule_refresh_next ();
}

static void
on_store_items_changed (GListModel *m, guint p, guint r, guint a, gpointer d)
{
  (void) p; (void) r; (void) a; (void) d;
  gtk_stack_set_visible_child_name (GTK_STACK (A.stack), g_list_model_get_n_items (m) ? "list" : "empty");
}

static void
update_subtitle (void)
{
  if (!A.title) return;
  if (A.scanning && !A.scan_silent) {
    char *s = g_strdup_printf ("Scanning… %u found", A.scan_found);
    adw_window_title_set_subtitle (A.title, s); g_free (s);
    return;
  }
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.sorted));
  char *s = g_strdup_printf (n == 1 ? "%u song" : "%u songs", n);
  adw_window_title_set_subtitle (A.title, s); g_free (s);
}

static void
set_mode (Mode m, const char *value)
{
  A.mode = m;
  g_free (A.mode_value); A.mode_value = g_strdup (value);
  g_clear_pointer (&A.mode_paths, g_hash_table_unref);
  if (m == M_PLAYLIST) A.mode_paths = playlist_set (value);
  gtk_filter_changed (GTK_FILTER (A.filter), GTK_FILTER_CHANGE_DIFFERENT);
}

static void
on_search_changed (GtkSearchEntry *e, gpointer d)
{
  (void) d;
  g_strfreev (A.tokens);
  char *cf = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (e)), -1);
  A.tokens = g_strsplit_set (cf, " \t", -1);
  g_free (cf);
  gtk_filter_changed (GTK_FILTER (A.filter), GTK_FILTER_CHANGE_DIFFERENT);
}

/* ------------------------------------------------------------------ sidebar */
static void free_row_info (gpointer p) { RowInfo *ri = p; g_free (ri->value); g_free (ri); }

static GtkWidget *
sidebar_row (const char *icon, const char *text, Mode m, const char *value)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  gtk_widget_set_margin_top (box, 6); gtk_widget_set_margin_bottom (box, 6);
  if (icon) gtk_box_append (GTK_BOX (box), gtk_image_new_from_icon_name (icon));
  GtkWidget *l = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (l), 0); gtk_label_set_ellipsize (GTK_LABEL (l), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (l, TRUE);
  gtk_box_append (GTK_BOX (box), l);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
  RowInfo *ri = g_new0 (RowInfo, 1); ri->mode = m; ri->value = g_strdup (value);
  g_object_set_data_full (G_OBJECT (row), "ri", ri, free_row_info);
  if (m == M_NEWPL) gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
  return row;
}

static GtkWidget *
sidebar_heading (const char *text)
{
  GtkWidget *row = gtk_list_box_row_new ();
  GtkWidget *l = gtk_label_new (text);
  gtk_label_set_xalign (GTK_LABEL (l), 0);
  gtk_widget_add_css_class (l, "caption-heading"); gtk_widget_add_css_class (l, "dim-label");
  gtk_widget_set_margin_top (l, 14); gtk_widget_set_margin_bottom (l, 2);
  gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), l);
  gtk_list_box_row_set_selectable (GTK_LIST_BOX_ROW (row), FALSE);
  gtk_list_box_row_set_activatable (GTK_LIST_BOX_ROW (row), FALSE);
  return row;
}

static void
add_unique_rows (GtkWidget *list, gboolean artists, const char *icon)
{
  GHashTable *h = g_hash_table_new (g_str_hash, g_str_equal);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.store));
  for (guint i = 0; i < n; i++) {
    ChTrack *t = g_list_model_get_item (G_LIST_MODEL (A.store), i);
    g_hash_table_add (h, artists ? t->artist : t->album);
    g_object_unref (t);
  }
  GList *keys = g_list_sort (g_hash_table_get_keys (h), (GCompareFunc) g_utf8_collate);
  for (GList *l = keys; l; l = l->next)
    gtk_list_box_append (GTK_LIST_BOX (list), sidebar_row (icon, l->data, artists ? M_ARTIST : M_ALBUM, l->data));
  g_list_free (keys);
  g_hash_table_unref (h);
}

static void
rebuild_sidebar (void)
{
  A.rebuilding = TRUE;
  GtkWidget *c;
  while ((c = gtk_widget_get_first_child (A.sidebar_list))) gtk_list_box_remove (GTK_LIST_BOX (A.sidebar_list), c);

  GtkListBox *lb = GTK_LIST_BOX (A.sidebar_list);
  gtk_list_box_append (lb, sidebar_row ("audio-x-generic-symbolic", "Songs", M_ALL, NULL));
  gtk_list_box_append (lb, sidebar_row ("starred-symbolic", "Favorites", M_FAV, NULL));
  gtk_list_box_append (lb, sidebar_row ("document-open-recent-symbolic", "Recently Added", M_RECENT, NULL));
  gtk_list_box_append (lb, sidebar_row ("media-playlist-consecutive-symbolic", "Most Played", M_PLAYED, NULL));

  gtk_list_box_append (lb, sidebar_heading ("PLAYLISTS"));
  gsize n = 0; char **names = playlist_names (&n);
  for (gsize i = 0; i < n; i++) gtk_list_box_append (lb, sidebar_row ("view-list-symbolic", names[i], M_PLAYLIST, names[i]));
  g_strfreev (names);
  gtk_list_box_append (lb, sidebar_row ("list-add-symbolic", "New Playlist…", M_NEWPL, NULL));

  gtk_list_box_append (lb, sidebar_heading ("ARTISTS"));
  add_unique_rows (A.sidebar_list, TRUE, "avatar-default-symbolic");
  gtk_list_box_append (lb, sidebar_heading ("ALBUMS"));
  add_unique_rows (A.sidebar_list, FALSE, "media-optical-symbolic");

  gboolean found = FALSE;
  for (int i = 0; (c = GTK_WIDGET (gtk_list_box_get_row_at_index (lb, i))); i++) {
    RowInfo *ri = g_object_get_data (G_OBJECT (c), "ri");
    if (ri && ri->mode == A.mode && !g_strcmp0 (ri->value, A.mode_value)) {
      gtk_list_box_select_row (lb, GTK_LIST_BOX_ROW (c));
      found = TRUE;
      break;
    }
  }
  if (!found) {
    gtk_list_box_select_row (lb, gtk_list_box_get_row_at_index (lb, 0));
    set_mode (M_ALL, NULL);
  }
  A.rebuilding = FALSE;
}

static void
on_sidebar_selected (GtkListBox *lb, GtkListBoxRow *row, gpointer d)
{
  (void) lb; (void) d;
  if (A.rebuilding || !row) return;
  RowInfo *ri = g_object_get_data (G_OBJECT (row), "ri");
  if (!ri || ri->mode == M_NEWPL) return;
  set_mode (ri->mode, ri->value);
}

static void
on_sidebar_activated (GtkListBox *lb, GtkListBoxRow *row, gpointer d)
{
  (void) lb; (void) d;
  RowInfo *ri = g_object_get_data (G_OBJECT (row), "ri");
  if (ri && ri->mode == M_NEWPL) ask_new_playlist (NULL);
}

static void
on_sidebar_rclick (GtkGestureClick *g, int n, double x, double y, gpointer d)
{
  (void) n; (void) d;
  GtkListBoxRow *row = gtk_list_box_get_row_at_y (GTK_LIST_BOX (A.sidebar_list), (int) y);
  if (!row) return;
  RowInfo *ri = g_object_get_data (G_OBJECT (row), "ri");
  if (!ri || ri->mode != M_PLAYLIST) return;
  gtk_gesture_set_state (GTK_GESTURE (g), GTK_EVENT_SEQUENCE_CLAIMED);
  GMenu *m = g_menu_new ();
  GMenuItem *it = g_menu_item_new ("Delete Playlist", NULL);
  g_menu_item_set_action_and_target_value (it, "win.playlist-delete", g_variant_new_string (ri->value));
  g_menu_append_item (m, it); g_object_unref (it);
  popup_menu_at (A.sidebar_list, x, y, m);
}

/* ------------------------------------------------------------------ dialogs */
static void
on_newpl_response (AdwMessageDialog *d, const char *resp, gpointer entry)
{
  if (strcmp (resp, "create")) return;
  char *name = sanitize_name (gtk_editable_get_text (GTK_EDITABLE (entry)));
  if (!*name) { g_free (name); return; }
  if (g_key_file_has_group (A.playlists, name)) {
    toast ("A playlist named “%s” already exists", name);
  } else {
    const char *none[] = { NULL };
    g_key_file_set_string_list (A.playlists, name, "tracks", none, 0);
    const char *path = g_object_get_data (G_OBJECT (d), "path");
    if (path) { playlist_add (name, path); toast ("Added to “%s”", name); }
    playlists_save ();
    rebuild_sidebar ();
  }
  g_free (name);
}

static void
ask_new_playlist (const char *add_path)
{
  AdwMessageDialog *d = ADW_MESSAGE_DIALOG (adw_message_dialog_new (GTK_WINDOW (A.window), "New Playlist", NULL));
  GtkWidget *entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), "Playlist name");
  gtk_entry_set_activates_default (GTK_ENTRY (entry), TRUE);
  adw_message_dialog_set_extra_child (d, entry);
  adw_message_dialog_add_responses (d, "cancel", "Cancel", "create", "Create", NULL);
  adw_message_dialog_set_response_appearance (d, "create", ADW_RESPONSE_SUGGESTED);
  adw_message_dialog_set_default_response (d, "create");
  adw_message_dialog_set_close_response (d, "cancel");
  g_object_set_data_full (G_OBJECT (d), "path", g_strdup (add_path), g_free);
  g_signal_connect (d, "response", G_CALLBACK (on_newpl_response), entry);
  gtk_window_present (GTK_WINDOW (d));
}

static void
on_files_chosen (GObject *src, GAsyncResult *res, gpointer ud)
{
  (void) ud;
  GListModel *m = gtk_file_dialog_open_multiple_finish (GTK_FILE_DIALOG (src), res, NULL);
  if (!m) return;
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < g_list_model_get_n_items (m); i++) {
    GFile *f = g_list_model_get_item (m, i);
    char *p = g_file_get_path (f);
    if (p) g_ptr_array_add (paths, p);
    g_object_unref (f);
  }
  g_object_unref (m);
  scan_paths (paths, FALSE);
}

static void
on_folders_chosen (GObject *src, GAsyncResult *res, gpointer ud)
{
  (void) ud;
  GListModel *m = gtk_file_dialog_select_multiple_folders_finish (GTK_FILE_DIALOG (src), res, NULL);
  if (!m) return;
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < g_list_model_get_n_items (m); i++) {
    GFile *f = g_list_model_get_item (m, i);
    char *p = g_file_get_path (f);
    if (p) g_ptr_array_add (paths, p);
    g_object_unref (f);
  }
  g_object_unref (m);
  scan_paths (paths, FALSE);
}

/* ------------------------------------------------------------------ scanning */
/* ---- M3U / M3U8 / PLS import (local files only; network URLs are skipped) ---- */
typedef struct { char *name; GPtrArray *paths; } PendingPlaylist;
static GPtrArray *pending_playlists;   /* PendingPlaylist* */

static void
free_pending (gpointer p)
{
  PendingPlaylist *pp = p;
  g_free (pp->name); g_ptr_array_unref (pp->paths); g_free (pp);
}

static char *
resolve_entry (const char *dir, const char *entry)
{
  char *e = g_strstrip (g_strdup (entry));
  if (!*e || g_str_has_prefix (e, "http://") || g_str_has_prefix (e, "https://") ||
      g_str_has_prefix (e, "mms://") || g_str_has_prefix (e, "rtsp://")) { g_free (e); return NULL; }
  char *path;
  if (g_str_has_prefix (e, "file://")) path = g_filename_from_uri (e, NULL, NULL);
  else {
    for (char *c = e; *c; c++) if (*c == '\\') *c = '/';
    path = g_path_is_absolute (e) ? g_strdup (e) : g_build_filename (dir, e, NULL);
  }
  g_free (e);
  if (!path) return NULL;
  char *canon = g_canonicalize_filename (path, NULL);
  g_free (path);
  return canon;
}

static gboolean
import_playlist_file (const char *file, GPtrArray *scan_roots)
{
  char *contents = NULL;
  if (!g_file_get_contents (file, &contents, NULL, NULL)) return FALSE;
  if (!g_utf8_validate (contents, -1, NULL)) {
    char *fixed = g_utf8_make_valid (contents, -1); g_free (contents); contents = fixed;
  }
  char *dir = g_path_get_dirname (file);
  PendingPlaylist *pp = g_new0 (PendingPlaylist, 1);
  char *base = g_path_get_basename (file);
  char *dot = strrchr (base, '.'); if (dot) *dot = '\0';
  pp->name = sanitize_name (base); g_free (base);
  if (!*pp->name) { g_free (pp->name); pp->name = g_strdup ("Imported"); }
  pp->paths = g_ptr_array_new_with_free_func (g_free);

  char **lines = g_strsplit (contents, "\n", -1);
  for (int i = 0; lines[i]; i++) {
    char *l = g_strstrip (lines[i]);
    if (!*l || *l == '#') continue;
    if (g_ascii_strncasecmp (l, "File", 4) == 0 && strchr (l, '=')) l = strchr (l, '=') + 1;      /* PLS: FileN=path */
    else if (strchr (l, '=') && !g_path_is_absolute (l)) continue;                                  /* PLS: Title/Length/... */
    char *p = resolve_entry (dir, l);
    if (!p) continue;
    g_ptr_array_add (scan_roots, g_strdup (p));
    g_ptr_array_add (pp->paths, p);
  }
  g_strfreev (lines); g_free (contents); g_free (dir);

  if (!pp->paths->len) { free_pending (pp); return FALSE; }
  if (!pending_playlists) pending_playlists = g_ptr_array_new_with_free_func (free_pending);
  g_ptr_array_add (pending_playlists, pp);
  return TRUE;
}

static void
finish_pending_playlists (void)
{
  if (!pending_playlists) return;
  for (guint i = 0; i < pending_playlists->len; i++) {
    PendingPlaylist *pp = g_ptr_array_index (pending_playlists, i);
    char *name = g_strdup (pp->name);
    for (int n = 2; g_key_file_has_group (A.playlists, name); n++) { g_free (name); name = g_strdup_printf ("%s (%d)", pp->name, n); }
    const char *none[] = { NULL };
    g_key_file_set_string_list (A.playlists, name, "tracks", none, 0);
    guint added = 0;
    for (guint j = 0; j < pp->paths->len; j++) {
      const char *path = g_ptr_array_index (pp->paths, j);
      if (find_by_path (path) && playlist_add (name, path)) added++;
    }
    toast ("Imported playlist “%s” (%u tracks)", name, added);
    g_free (name);
  }
  g_clear_pointer (&pending_playlists, g_ptr_array_unref);
  playlists_save ();
  rebuild_sidebar ();
}

static void
on_scan_batch (GPtrArray *tracks, gpointer ud)
{
  (void) ud;
  g_list_store_splice (A.store, g_list_model_get_n_items (G_LIST_MODEL (A.store)), 0, tracks->pdata, tracks->len);
  A.scan_found += tracks->len;
  update_subtitle ();
}

static void
on_scan_done (guint failed, gboolean missing, gpointer ud)
{
  (void) ud;
  A.scanning = FALSE;
  if (A.scan_found) {
    toast ("Added %u %s", A.scan_found, A.scan_found == 1 ? "track" : "tracks");
    save_library_now ();
    rebuild_sidebar ();
  } else if (failed && !A.scan_silent) {
    toast ("%u %s couldn’t be read. Check that the files are valid audio.", failed, failed == 1 ? "file" : "files");
  } else if (!A.scan_silent && !A.play_after_scan) {
    toast ("No new music found");
  }
  if (missing)
    toast ("Some formats need extra GStreamer plugins. Install gstreamer1.0-plugins-good, -bad, -ugly and gstreamer1.0-libav, then restart.");
  finish_pending_playlists ();
  if (A.play_after_scan) {
    ChTrack *t = find_by_path (A.play_after_scan);
    if (t) play_track (t, TRUE);
    g_clear_pointer (&A.play_after_scan, g_free);
  }
  update_subtitle ();
}

static void
scan_paths (GPtrArray *paths, gboolean silent)
{
  if (A.scanning) { g_ptr_array_unref (paths); if (!silent) toast ("A scan is already running"); return; }
  for (guint i = paths->len; i > 0; i--) {   /* playlists: parse now, scan the tracks they reference */
    const char *p = g_ptr_array_index (paths, i - 1);
    if (g_file_test (p, G_FILE_TEST_IS_REGULAR) && ch_is_playlist_file (p)) {
      import_playlist_file (p, paths);
      g_ptr_array_remove_index (paths, i - 1);
    }
  }
  GHashTable *known = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.store));
  for (guint i = 0; i < n; i++) {
    ChTrack *t = g_list_model_get_item (G_LIST_MODEL (A.store), i);
    g_hash_table_add (known, g_strdup (t->path));
    g_object_unref (t);
  }
  /* remember folders for later rescans */
  gsize nf = 0;
  char **folders = g_key_file_get_string_list (A.settings, "library", "folders", &nf, NULL);
  GPtrArray *fl = g_ptr_array_new ();
  for (gsize i = 0; i < nf; i++) g_ptr_array_add (fl, folders[i]);
  gboolean changed = FALSE;
  for (guint i = 0; i < paths->len; i++) {
    const char *p = g_ptr_array_index (paths, i);
    if (!g_file_test (p, G_FILE_TEST_IS_DIR)) continue;
    gboolean have = FALSE;
    for (guint j = 0; j < fl->len; j++) if (!strcmp (p, g_ptr_array_index (fl, j))) have = TRUE;
    if (!have) { g_ptr_array_add (fl, (gpointer) p); changed = TRUE; }
  }
  if (changed) {
    g_key_file_set_string_list (A.settings, "library", "folders", (const char *const *) fl->pdata, fl->len);
    settings_save ();
  }
  g_ptr_array_unref (fl);
  g_strfreev (folders);

  A.scanning = TRUE; A.scan_silent = silent; A.scan_found = 0;
  update_subtitle ();
  ch_scan_start (paths, known, on_scan_batch, on_scan_done, NULL);
}

static void
prune_missing (void)
{
  for (guint i = g_list_model_get_n_items (G_LIST_MODEL (A.store)); i > 0; i--) {
    ChTrack *t = g_list_model_get_item (G_LIST_MODEL (A.store), i - 1);
    gboolean gone = !g_file_test (t->path, G_FILE_TEST_EXISTS);
    g_object_unref (t);
    if (gone) g_list_store_remove (A.store, i - 1);
  }
}

static gboolean
rescan_folders (gboolean silent)
{
  gsize n = 0;
  char **folders = g_key_file_get_string_list (A.settings, "library", "folders", &n, NULL);
  if (!n) { g_strfreev (folders); return FALSE; }
  prune_missing ();
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  for (gsize i = 0; i < n; i++) g_ptr_array_add (paths, g_strdup (folders[i]));
  g_strfreev (folders);
  scan_paths (paths, silent);
  return TRUE;
}

static gboolean startup_rescan (gpointer d) { (void) d; rescan_folders (TRUE); return G_SOURCE_REMOVE; }

/* ------------------------------------------------------------------ actions */
static void act_play_pause (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; do_toggle (); }
static void act_next (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; do_next (); }
static void act_prev (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; do_prev (); }

static void
act_shuffle (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  A.shuffle = !A.shuffle;
  update_mode_buttons (); refresh_next (); mpris_push ();
  toast (A.shuffle ? "Shuffle on" : "Shuffle off");
  settings_save ();
}

static void
act_repeat (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  A.repeat = (A.repeat + 1) % 3;
  update_mode_buttons (); refresh_next (); mpris_push ();
  settings_save ();
}

static void act_vol_up (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; set_volume_ui (A.volume + 0.05); }
static void act_vol_down (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; set_volume_ui (A.volume - 0.05); }

static void
act_mute (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  A.muted = !A.muted;
  ch_player_set_mute (A.player, A.muted);
  update_volume_ui (); mpris_push ();
}

static void act_seek_fwd (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; gint64 pos = ch_player_get_position (A.player); if (pos >= 0) ch_player_seek (A.player, pos + SEEK_STEP); }
static void act_seek_back (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; gint64 pos = ch_player_get_position (A.player); if (pos >= 0) ch_player_seek (A.player, MAX (0, pos - SEEK_STEP)); }

static void
act_search (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  gboolean on = gtk_search_bar_get_search_mode (GTK_SEARCH_BAR (A.search_bar));
  gtk_search_bar_set_search_mode (GTK_SEARCH_BAR (A.search_bar), !on);
  if (!on) gtk_widget_grab_focus (A.search_entry);
}

static GtkFileDialog *
new_music_dialog (const char *title)
{
  GtkFileDialog *d = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (d, title);
  GtkFileFilter *ff = gtk_file_filter_new ();
  gtk_file_filter_set_name (ff, "Audio files and playlists");
  gtk_file_filter_add_mime_type (ff, "audio/*");
  gtk_file_filter_add_mime_type (ff, "application/ogg");
  gtk_file_filter_add_mime_type (ff, "application/vnd.apple.mpegurl");
  for (const char *const *e = ch_audio_extensions (); *e; e++) gtk_file_filter_add_suffix (ff, *e);
  for (const char *const *e = ch_container_extensions (); *e; e++) gtk_file_filter_add_suffix (ff, *e);
  gtk_file_filter_add_suffix (ff, "m3u"); gtk_file_filter_add_suffix (ff, "m3u8"); gtk_file_filter_add_suffix (ff, "pls");
  GListStore *fs = g_list_store_new (GTK_TYPE_FILE_FILTER);
  g_list_store_append (fs, ff);
  gtk_file_dialog_set_filters (d, G_LIST_MODEL (fs));
  g_object_unref (ff); g_object_unref (fs);
  return d;
}

static void
act_open_files (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  GtkFileDialog *dlg = new_music_dialog ("Add Music Files or Playlists");
  gtk_file_dialog_open_multiple (dlg, GTK_WINDOW (A.window), NULL, on_files_chosen, NULL);
  g_object_unref (dlg);
}

static void
act_open_folder (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  GtkFileDialog *dlg = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (dlg, "Add Music Folders");
  gtk_file_dialog_select_multiple_folders (dlg, GTK_WINDOW (A.window), NULL, on_folders_chosen, NULL);
  g_object_unref (dlg);
}

static void act_equalizer (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; open_equalizer (); }

static void
act_lyrics (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  adw_overlay_split_view_set_show_sidebar (A.split_right, !adw_overlay_split_view_get_show_sidebar (A.split_right));
}

static void
act_sidebar (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  adw_overlay_split_view_set_show_sidebar (A.split_left, !adw_overlay_split_view_get_show_sidebar (A.split_left));
}

static void
act_rescan (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  if (!rescan_folders (FALSE)) toast ("Add a music folder first");
}

static void act_new_playlist (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; ask_new_playlist (NULL); }

static void
act_color_scheme (GSimpleAction *a, GVariant *v, gpointer d)
{
  (void) d;
  const char *s = g_variant_get_string (v, NULL);
  AdwStyleManager *sm = adw_style_manager_get_default ();
  adw_style_manager_set_color_scheme (sm, !strcmp (s, "light") ? ADW_COLOR_SCHEME_FORCE_LIGHT :
                                          !strcmp (s, "dark") ? ADW_COLOR_SCHEME_FORCE_DARK : ADW_COLOR_SCHEME_DEFAULT);
  g_simple_action_set_state (a, v);
  g_key_file_set_string (A.settings, "ui", "color-scheme", s);
  settings_save ();
}

static void
act_track_play (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (t) play_track (t, TRUE);
}

static void
act_track_next (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  g_queue_push_head (A.queue, g_object_ref (t));
  refresh_next ();
  toast ("“%s” will play next", t->title);
}

static void
act_track_queue (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  g_queue_push_tail (A.queue, g_object_ref (t));
  refresh_next ();
  toast ("Added to queue (%u waiting)", A.queue->length);
}

static void
refresh_fav_ui (ChTrack *t)
{
  ch_track_changed (t);
  if (t == A.current) gtk_button_set_icon_name (GTK_BUTTON (A.btn_fav), t->favorite ? "starred-symbolic" : "non-starred-symbolic");
  if (A.mode == M_FAV) gtk_filter_changed (GTK_FILTER (A.filter), GTK_FILTER_CHANGE_DIFFERENT);
  save_soon ();
}

static void
act_track_fav (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  t->favorite = !t->favorite;
  refresh_fav_ui (t);
}

static void
act_fav_current (GtkButton *b, gpointer d)
{
  (void) b; (void) d;
  if (!A.current) return;
  A.current->favorite = !A.current->favorite;
  refresh_fav_ui (A.current);
}

static void
act_track_to_playlist (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  const char *name = g_variant_get_string (p, NULL);
  toast (playlist_add (name, t->path) ? "Added to “%s”" : "Already in “%s”", name);
  refresh_playlist_view ();
}

static void
act_track_to_new_playlist (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (t) ask_new_playlist (t->path);
}

static void
act_track_from_playlist (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t || A.mode != M_PLAYLIST) return;
  playlist_remove_track (A.mode_value, t->path);
  refresh_playlist_view ();
}

static void
act_track_show (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  char *dir = g_path_get_dirname (t->path);
  char *uri = g_filename_to_uri (dir, NULL, NULL);
  GtkUriLauncher *l = gtk_uri_launcher_new (uri);
  gtk_uri_launcher_launch (l, GTK_WINDOW (A.window), NULL, NULL, NULL);
  g_object_unref (l); g_free (uri); g_free (dir);
}

static void
act_track_info (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  char *dur = fmt_time (t->duration);
  char *body = g_strdup_printf ("Artist: %s\nAlbum: %s\nGenre: %s\nYear: %u\nTrack: %u\nDuration: %s\nPlays: %u\n\n%s",
                                t->artist, t->album, *t->genre ? t->genre : "—", t->year, t->track_no, dur, t->play_count, t->path);
  AdwMessageDialog *dlg = ADW_MESSAGE_DIALOG (adw_message_dialog_new (GTK_WINDOW (A.window), t->title, body));
  adw_message_dialog_add_response (dlg, "close", "Close");
  gtk_window_present (GTK_WINDOW (dlg));
  g_free (dur); g_free (body);
}

static void
act_track_remove (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  ChTrack *t = gtk_single_selection_get_selected_item (A.selection);
  if (!t) return;
  g_object_ref (t);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (A.store));
  for (guint i = 0; i < n; i++) {
    ChTrack *x = g_list_model_get_item (G_LIST_MODEL (A.store), i);
    g_object_unref (x);
    if (x == t) { g_list_store_remove (A.store, i); break; }
  }
  g_object_unref (t);
  save_library_now ();
  rebuild_sidebar ();
  toast ("Removed from library");
}

static void
act_playlist_delete (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) d;
  const char *name = g_variant_get_string (p, NULL);
  g_key_file_remove_group (A.playlists, name, NULL);
  playlists_save ();
  if (A.mode == M_PLAYLIST && !g_strcmp0 (A.mode_value, name)) set_mode (M_ALL, NULL);
  rebuild_sidebar ();
}

static void
act_about (GSimpleAction *a, GVariant *p, gpointer d)
{
  (void) a; (void) p; (void) d;
  AdwAboutWindow *w = ADW_ABOUT_WINDOW (adw_about_window_new ());
  g_object_set (w, "application-name", "Chordium", "version", "0.1.0",
                "developer-name", "Chordium contributors",
                "comments", "A modern GTK 4 music player",
                "license-type", GTK_LICENSE_GPL_3_0, "application-icon", "org.example.Chordium", NULL);
  gtk_window_set_transient_for (GTK_WINDOW (w), GTK_WINDOW (A.window));
  gtk_window_present (GTK_WINDOW (w));
}

static void act_quit (GSimpleAction *a, GVariant *p, gpointer d) { (void) a; (void) p; (void) d; g_application_quit (G_APPLICATION (A.app)); }

static const GActionEntry win_actions[] = {
  { "play-pause", act_play_pause }, { "next", act_next }, { "prev", act_prev },
  { "shuffle", act_shuffle }, { "repeat", act_repeat },
  { "vol-up", act_vol_up }, { "vol-down", act_vol_down }, { "mute", act_mute },
  { "seek-fwd", act_seek_fwd }, { "seek-back", act_seek_back },
  { "search", act_search }, { "open-files", act_open_files }, { "open-folder", act_open_folder },
  { "equalizer", act_equalizer }, { "lyrics", act_lyrics }, { "sidebar", act_sidebar },
  { "rescan", act_rescan }, { "new-playlist", act_new_playlist },
  { "color-scheme", NULL, "s", "'default'", act_color_scheme },
  { "track-play", act_track_play }, { "track-next", act_track_next }, { "track-queue", act_track_queue },
  { "track-fav", act_track_fav }, { "track-to-playlist", act_track_to_playlist, "s" },
  { "track-to-new-playlist", act_track_to_new_playlist }, { "track-from-playlist", act_track_from_playlist },
  { "track-show", act_track_show }, { "track-info", act_track_info }, { "track-remove", act_track_remove },
  { "playlist-delete", act_playlist_delete, "s" },
};

/* ------------------------------------------------------------------ MPRIS handlers */
static void mp_raise (gpointer d) { (void) d; gtk_window_present (GTK_WINDOW (A.window)); }
static void mp_quit (gpointer d) { (void) d; g_application_quit (G_APPLICATION (A.app)); }
static void mp_play (gpointer d) { (void) d; if (!ch_player_is_playing (A.player)) do_toggle (); }
static void mp_pause (gpointer d) { (void) d; ch_player_pause (A.player); }
static void mp_play_pause (gpointer d) { (void) d; do_toggle (); }
static void mp_stop (gpointer d) { (void) d; ch_player_stop (A.player); }
static void mp_next (gpointer d) { (void) d; do_next (); }
static void mp_prev (gpointer d) { (void) d; do_prev (); }
static void mp_seek (gpointer d, gint64 off) { (void) d; gint64 p = ch_player_get_position (A.player); if (p >= 0) ch_player_seek (A.player, p + off * 1000); }
static void mp_set_pos (gpointer d, gint64 pos) { (void) d; ch_player_seek (A.player, pos * 1000); }
static void mp_set_vol (gpointer d, double v) { (void) d; set_volume_ui (v); }
static void mp_set_shuffle (gpointer d, gboolean s) { (void) d; if (A.shuffle != s) act_shuffle (NULL, NULL, NULL); }
static void
mp_set_loop (gpointer d, const char *l)
{
  (void) d;
  A.repeat = !strcmp (l, "Track") ? REPEAT_ONE : !strcmp (l, "Playlist") ? REPEAT_ALL : REPEAT_OFF;
  update_mode_buttons (); refresh_next (); mpris_push (); settings_save ();
}
static gint64 mp_get_pos (gpointer d) { (void) d; gint64 p = ch_player_get_position (A.player); return p < 0 ? 0 : p / 1000; }

/* ------------------------------------------------------------------ drag & drop */
static gboolean
on_drop (GtkDropTarget *t, const GValue *v, double x, double y, gpointer d)
{
  (void) t; (void) x; (void) y; (void) d;
  GdkFileList *fl = g_value_get_boxed (v);
  if (!fl) return FALSE;
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  GSList *files = gdk_file_list_get_files (fl);
  for (GSList *l = files; l; l = l->next) {
    char *p = g_file_get_path (l->data);
    if (p) g_ptr_array_add (paths, p);
  }
  g_slist_free (files);
  scan_paths (paths, FALSE);
  return TRUE;
}

static gboolean
on_close_request (GtkWindow *w, gpointer d)
{
  (void) d;
  int ww, hh;
  gtk_window_get_default_size (w, &ww, &hh);
  g_key_file_set_integer (A.settings, "ui", "width", ww);
  g_key_file_set_integer (A.settings, "ui", "height", hh);
  g_key_file_set_boolean (A.settings, "ui", "show-now-playing", adw_overlay_split_view_get_show_sidebar (A.split_right));
  settings_save ();
  if (A.save_id) { g_source_remove (A.save_id); A.save_id = 0; }
  save_library_now ();
  return FALSE;
}

/* ------------------------------------------------------------------ UI construction */
static GtkWidget *
icon_button (const char *icon, const char *tip, const char *action)
{
  GtkWidget *b = gtk_button_new_from_icon_name (icon);
  gtk_widget_set_tooltip_text (b, tip);
  gtk_widget_add_css_class (b, "flat");
  gtk_widget_set_valign (b, GTK_ALIGN_CENTER);
  if (action) gtk_actionable_set_action_name (GTK_ACTIONABLE (b), action);
  return b;
}

static GtkWidget *
build_now_playing_panel (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_top (box, 18); gtk_widget_set_margin_bottom (box, 12);
  gtk_widget_set_margin_start (box, 18); gtk_widget_set_margin_end (box, 18);

  A.cover_big = make_cover (260);
  gtk_box_append (GTK_BOX (box), A.cover_big.root);

  A.np_title = gtk_label_new ("Nothing playing");
  gtk_widget_add_css_class (A.np_title, "title-3");
  gtk_label_set_wrap (GTK_LABEL (A.np_title), TRUE);
  gtk_label_set_justify (GTK_LABEL (A.np_title), GTK_JUSTIFY_CENTER);
  gtk_widget_set_margin_top (A.np_title, 12);
  A.np_artist = gtk_label_new (""); gtk_widget_add_css_class (A.np_artist, "title-4");
  gtk_label_set_ellipsize (GTK_LABEL (A.np_artist), PANGO_ELLIPSIZE_END);
  A.np_album = gtk_label_new (""); gtk_widget_add_css_class (A.np_album, "dim-label");
  gtk_label_set_ellipsize (GTK_LABEL (A.np_album), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (box), A.np_title);
  gtk_box_append (GTK_BOX (box), A.np_artist);
  gtk_box_append (GTK_BOX (box), A.np_album);
  GtkWidget *sep = gtk_separator_new (GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_margin_top (sep, 10); gtk_widget_set_margin_bottom (sep, 4);
  gtk_box_append (GTK_BOX (box), sep);

  A.lyric_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_end (A.lyric_box, 8);
  A.lyric_scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (A.lyric_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (A.lyric_scroll), A.lyric_box);
  gtk_widget_set_vexpand (A.lyric_scroll, TRUE);
  gtk_box_append (GTK_BOX (box), A.lyric_scroll);
  return box;
}

static GtkWidget *
build_player_bar (void)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (bar, "ch-bar");
  gtk_widget_set_margin_start (bar, 12); gtk_widget_set_margin_end (bar, 12);
  gtk_widget_set_margin_top (bar, 6); gtk_widget_set_margin_bottom (bar, 8);

  /* seek row */
  GtkWidget *seek_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  A.lbl_pos = gtk_label_new ("0:00"); A.lbl_dur = gtk_label_new ("0:00");
  gtk_widget_add_css_class (A.lbl_pos, "numeric"); gtk_widget_add_css_class (A.lbl_pos, "caption");
  gtk_widget_add_css_class (A.lbl_dur, "numeric"); gtk_widget_add_css_class (A.lbl_dur, "caption");
  gtk_widget_set_size_request (A.lbl_pos, 44, -1); gtk_widget_set_size_request (A.lbl_dur, 44, -1);
  A.seek = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1, 1);
  gtk_scale_set_draw_value (GTK_SCALE (A.seek), FALSE);
  gtk_widget_set_hexpand (A.seek, TRUE);
  g_signal_connect (A.seek, "change-value", G_CALLBACK (on_seek_change), NULL);
  gtk_box_append (GTK_BOX (seek_row), A.lbl_pos);
  gtk_box_append (GTK_BOX (seek_row), A.seek);
  gtk_box_append (GTK_BOX (seek_row), A.lbl_dur);
  gtk_box_append (GTK_BOX (bar), seek_row);

  GtkWidget *cb = gtk_center_box_new ();

  /* left: mini cover + title */
  GtkWidget *info = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  A.cover_mini = make_cover (48);
  gtk_box_append (GTK_BOX (info), A.cover_mini.root);
  GtkWidget *txt = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_valign (txt, GTK_ALIGN_CENTER);
  A.lbl_title = gtk_label_new ("Not playing");
  gtk_label_set_xalign (GTK_LABEL (A.lbl_title), 0); gtk_label_set_ellipsize (GTK_LABEL (A.lbl_title), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (A.lbl_title), 28);
  gtk_widget_add_css_class (A.lbl_title, "heading");
  A.lbl_artist = gtk_label_new ("");
  gtk_label_set_xalign (GTK_LABEL (A.lbl_artist), 0); gtk_label_set_ellipsize (GTK_LABEL (A.lbl_artist), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (A.lbl_artist), 28);
  gtk_widget_add_css_class (A.lbl_artist, "dim-label"); gtk_widget_add_css_class (A.lbl_artist, "caption");
  gtk_box_append (GTK_BOX (txt), A.lbl_title); gtk_box_append (GTK_BOX (txt), A.lbl_artist);
  gtk_box_append (GTK_BOX (info), txt);
  A.btn_fav = icon_button ("non-starred-symbolic", "Favorite", NULL);
  gtk_widget_set_sensitive (A.btn_fav, FALSE);
  g_signal_connect (A.btn_fav, "clicked", G_CALLBACK (act_fav_current), NULL);
  gtk_box_append (GTK_BOX (info), A.btn_fav);
  gtk_center_box_set_start_widget (GTK_CENTER_BOX (cb), info);

  /* center: transport */
  GtkWidget *tr = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  A.btn_shuffle = icon_button ("media-playlist-shuffle-symbolic", "Shuffle (Ctrl+S)", "win.shuffle");
  GtkWidget *prev = icon_button ("media-skip-backward-symbolic", "Previous (Ctrl+←)", "win.prev");
  A.btn_play = gtk_button_new_from_icon_name ("media-playback-start-symbolic");
  gtk_widget_add_css_class (A.btn_play, "circular"); gtk_widget_add_css_class (A.btn_play, "suggested-action");
  gtk_widget_set_size_request (A.btn_play, 44, 44);
  gtk_widget_set_valign (A.btn_play, GTK_ALIGN_CENTER);
  gtk_actionable_set_action_name (GTK_ACTIONABLE (A.btn_play), "win.play-pause");
  GtkWidget *next = icon_button ("media-skip-forward-symbolic", "Next (Ctrl+→)", "win.next");
  A.btn_repeat = icon_button ("media-playlist-repeat-symbolic", "Repeat", "win.repeat");
  gtk_box_append (GTK_BOX (tr), A.btn_shuffle); gtk_box_append (GTK_BOX (tr), prev);
  gtk_box_append (GTK_BOX (tr), A.btn_play); gtk_box_append (GTK_BOX (tr), next);
  gtk_box_append (GTK_BOX (tr), A.btn_repeat);
  gtk_center_box_set_center_widget (GTK_CENTER_BOX (cb), tr);

  /* right: speed, sleep, eq, volume */
  GtkWidget *rt = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_halign (rt, GTK_ALIGN_END);

  A.btn_speed = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (A.btn_speed), "chordium-speed-symbolic");
  gtk_widget_add_css_class (A.btn_speed, "flat"); gtk_widget_set_valign (A.btn_speed, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (A.btn_speed, "Playback speed");
  GtkWidget *sp_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_set_margin_top (sp_box, 8); gtk_widget_set_margin_bottom (sp_box, 8);
  gtk_widget_set_margin_start (sp_box, 8); gtk_widget_set_margin_end (sp_box, 8);
  A.scale_speed = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0.5, 2.0, 0.05);
  gtk_scale_set_draw_value (GTK_SCALE (A.scale_speed), FALSE);
  gtk_scale_add_mark (GTK_SCALE (A.scale_speed), 1.0, GTK_POS_BOTTOM, "1×");
  gtk_scale_add_mark (GTK_SCALE (A.scale_speed), 0.5, GTK_POS_BOTTOM, "0.5×");
  gtk_scale_add_mark (GTK_SCALE (A.scale_speed), 2.0, GTK_POS_BOTTOM, "2×");
  gtk_widget_set_size_request (A.scale_speed, 220, -1);
  GtkWidget *reset = gtk_button_new_with_label ("Reset");
  g_signal_connect (reset, "clicked", G_CALLBACK (on_speed_reset), NULL);
  gtk_box_append (GTK_BOX (sp_box), gtk_label_new ("Playback speed (pitch preserved)"));
  gtk_box_append (GTK_BOX (sp_box), A.scale_speed);
  gtk_box_append (GTK_BOX (sp_box), reset);
  GtkWidget *sp_pop = gtk_popover_new (); gtk_popover_set_child (GTK_POPOVER (sp_pop), sp_box);
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (A.btn_speed), sp_pop);

  A.btn_sleep = gtk_menu_button_new ();
  GtkWidget *btn_sleep = A.btn_sleep;
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (btn_sleep), "alarm-symbolic");
  gtk_widget_add_css_class (btn_sleep, "flat"); gtk_widget_set_valign (btn_sleep, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (btn_sleep, "Sleep timer");
  GtkWidget *sl_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_margin_top (sl_box, 6); gtk_widget_set_margin_bottom (sl_box, 6);
  gtk_widget_set_margin_start (sl_box, 6); gtk_widget_set_margin_end (sl_box, 6);
  struct { const char *l; int m; } opts[] = { { "Off", 0 }, { "15 minutes", 15 }, { "30 minutes", 30 }, { "45 minutes", 45 },
                                              { "1 hour", 60 }, { "90 minutes", 90 }, { "End of track", -1 } };
  for (guint i = 0; i < G_N_ELEMENTS (opts); i++) {
    GtkWidget *b = gtk_button_new_with_label (opts[i].l);
    gtk_widget_add_css_class (b, "flat");
    g_signal_connect (b, "clicked", G_CALLBACK (on_sleep_btn), GINT_TO_POINTER (opts[i].m));
    gtk_box_append (GTK_BOX (sl_box), b);
  }
  GtkWidget *sl_pop = gtk_popover_new (); gtk_popover_set_child (GTK_POPOVER (sl_pop), sl_box);
  gtk_menu_button_set_popover (GTK_MENU_BUTTON (btn_sleep), sl_pop);

  A.btn_eq = gtk_button_new_from_icon_name ("chordium-equalizer-symbolic");
  GtkWidget *btn_eq = A.btn_eq;
  gtk_widget_add_css_class (btn_eq, "flat"); gtk_widget_set_valign (btn_eq, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text (btn_eq, "Equalizer (Ctrl+E)");
  gtk_actionable_set_action_name (GTK_ACTIONABLE (btn_eq), "win.equalizer");

  A.btn_mute = icon_button ("audio-volume-high-symbolic", "Mute (Ctrl+M)", "win.mute");
  A.scale_vol = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.01);
  gtk_scale_set_draw_value (GTK_SCALE (A.scale_vol), FALSE);
  gtk_widget_set_size_request (A.scale_vol, 110, -1);
  gtk_widget_set_valign (A.scale_vol, GTK_ALIGN_CENTER);
  gtk_range_set_value (GTK_RANGE (A.scale_vol), A.volume);
  g_signal_connect (A.scale_vol, "value-changed", G_CALLBACK (on_volume_changed), NULL);

  gtk_box_append (GTK_BOX (rt), A.btn_speed); gtk_box_append (GTK_BOX (rt), btn_sleep);
  gtk_box_append (GTK_BOX (rt), btn_eq); gtk_box_append (GTK_BOX (rt), A.btn_mute);
  gtk_box_append (GTK_BOX (rt), A.scale_vol);
  gtk_center_box_set_end_widget (GTK_CENTER_BOX (cb), rt);

  gtk_box_append (GTK_BOX (bar), cb);
  return bar;
}

static void
setup_icons (void)
{
  /* Installed builds find the icon through the system icon theme; this also lets ./chordium
     pick it up from data/icons next to the binary when run from the source folder. */
  GtkIconTheme *th = gtk_icon_theme_get_for_display (gdk_display_get_default ());
  char *exe = g_file_read_link ("/proc/self/exe", NULL);
  if (exe) {
    char *dir = g_path_get_dirname (exe);
    char *p = g_build_filename (dir, "data", "icons", NULL);
    if (g_file_test (p, G_FILE_TEST_IS_DIR)) gtk_icon_theme_add_search_path (th, p);
    g_free (p); g_free (dir); g_free (exe);
  }
  gtk_window_set_default_icon_name ("org.example.Chordium");
}

static void
setup_css (void)
{
  GtkCssProvider *css = gtk_css_provider_new ();
  gtk_css_provider_load_from_string (css,
    /* every placeholder / icon shares one colour and full visibility */
    ".ch-note { font-family: 'Noto Music', 'Noto Sans Symbols 2', 'Noto Emoji', 'Segoe UI Symbol', 'Apple Symbols', 'DejaVu Sans', sans-serif; color: @window_fg_color; opacity: 1; }"
    ".cover { border-radius: 12px; }"
    "image, button image { opacity: 1; }"
    ".ch-bar image { -gtk-icon-size: 20px; }"
    ".ch-bar button.suggested-action image { -gtk-icon-size: 24px; }"
    ".ch-on { background-color: alpha(@window_fg_color, 0.16); border-radius: 8px; }"
    "menubutton.ch-on > button { background-color: transparent; }"
    ".lyric { font-size: 1.1em; font-weight: 600; opacity: 0.4; padding: 3px 0; }"
    ".lyric.current { opacity: 1; font-size: 1.3em; font-weight: 800; color: @accent_color; }");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref (css);
}

static void
build_window (void)
{
  setup_icons ();
  setup_css ();
  A.window = ADW_APPLICATION_WINDOW (adw_application_window_new (GTK_APPLICATION (A.app)));
  gtk_window_set_title (GTK_WINDOW (A.window), "Chordium");
  gtk_window_set_default_size (GTK_WINDOW (A.window), kf_int ("ui", "width", 1180), kf_int ("ui", "height", 740));
  g_action_map_add_action_entries (G_ACTION_MAP (A.window), win_actions, G_N_ELEMENTS (win_actions), NULL);
  g_signal_connect (A.window, "close-request", G_CALLBACK (on_close_request), NULL);

  /* models */
  A.store = g_list_store_new (CH_TYPE_TRACK);
  A.filter = gtk_custom_filter_new (filter_func, NULL, NULL);
  A.filtered = gtk_filter_list_model_new (G_LIST_MODEL (A.store), GTK_FILTER (A.filter));
  A.view = GTK_COLUMN_VIEW (gtk_column_view_new (NULL));
  A.sorted = gtk_sort_list_model_new (G_LIST_MODEL (A.filtered), g_object_ref (gtk_column_view_get_sorter (A.view)));
  A.selection = gtk_single_selection_new (G_LIST_MODEL (A.sorted));
  gtk_single_selection_set_autoselect (A.selection, FALSE);
  gtk_single_selection_set_can_unselect (A.selection, TRUE);
  gtk_column_view_set_model (A.view, GTK_SELECTION_MODEL (A.selection));
  gtk_widget_add_css_class (GTK_WIDGET (A.view), "data-table");
  add_column ("", COL_STATE, FALSE, 36);
  add_column ("#", COL_NO, FALSE, 48);
  add_column ("", COL_NOTE, FALSE, 44);
  {
    GListModel *cols = gtk_column_view_get_columns (A.view);
    A.col_no = g_list_model_get_item (cols, 1);   /* the "#" column; hidden when no song has a track number */
  }
  add_column ("Title", COL_TITLE, TRUE, 0);
  add_column ("Artist", COL_ARTIST, TRUE, 0);
  add_column ("Album", COL_ALBUM, TRUE, 0);
  add_column ("Time", COL_TIME, FALSE, 70);
  add_column ("Plays", COL_PLAYS, FALSE, 60);
  g_signal_connect (A.view, "activate", G_CALLBACK (on_row_activate), NULL);
  g_signal_connect (A.sorted, "items-changed", G_CALLBACK (on_model_items_changed), NULL);
  g_signal_connect (A.store, "items-changed", G_CALLBACK (on_store_items_changed), NULL);

  /* header bar */
  GtkWidget *header = adw_header_bar_new ();
  GtkWidget *side_toggle = gtk_toggle_button_new ();
  gtk_button_set_icon_name (GTK_BUTTON (side_toggle), "sidebar-show-symbolic");
  gtk_widget_set_tooltip_text (side_toggle, "Library (F9)");
  adw_header_bar_pack_start (ADW_HEADER_BAR (header), side_toggle);

  GMenu *add_menu = g_menu_new ();
  g_menu_append (add_menu, "Add Files…", "win.open-files");
  g_menu_append (add_menu, "Add Folder…", "win.open-folder");
  GtkWidget *add_btn = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (add_btn), "list-add-symbolic");
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (add_btn), G_MENU_MODEL (add_menu));
  gtk_widget_set_tooltip_text (add_btn, "Add music");
  g_object_unref (add_menu);
  adw_header_bar_pack_start (ADW_HEADER_BAR (header), add_btn);

  A.title = ADW_WINDOW_TITLE (adw_window_title_new ("Chordium", ""));
  adw_header_bar_set_title_widget (ADW_HEADER_BAR (header), GTK_WIDGET (A.title));

  GMenu *main_menu = g_menu_new ();
  GMenu *m1 = g_menu_new ();
  g_menu_append (m1, "Equalizer", "win.equalizer");
  g_menu_append (m1, "Rescan Library", "win.rescan");
  g_menu_append (m1, "New Playlist…", "win.new-playlist");
  g_menu_append_section (main_menu, NULL, G_MENU_MODEL (m1)); g_object_unref (m1);
  GMenu *theme = g_menu_new ();
  const char *tn[] = { "Follow System", "Light", "Dark" }, *tvals[] = { "default", "light", "dark" };
  for (int i = 0; i < 3; i++) {
    GMenuItem *it = g_menu_item_new (tn[i], NULL);
    g_menu_item_set_action_and_target_value (it, "win.color-scheme", g_variant_new_string (tvals[i]));
    g_menu_append_item (theme, it); g_object_unref (it);
  }
  GMenu *m2 = g_menu_new ();
  g_menu_append_submenu (m2, "Appearance", G_MENU_MODEL (theme)); g_object_unref (theme);
  g_menu_append (m2, "About Chordium", "app.about");
  g_menu_append (m2, "Quit", "app.quit");
  g_menu_append_section (main_menu, NULL, G_MENU_MODEL (m2)); g_object_unref (m2);
  GtkWidget *menu_btn = gtk_menu_button_new ();
  gtk_menu_button_set_icon_name (GTK_MENU_BUTTON (menu_btn), "open-menu-symbolic");
  gtk_menu_button_set_menu_model (GTK_MENU_BUTTON (menu_btn), G_MENU_MODEL (main_menu));
  g_object_unref (main_menu);
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), menu_btn);

  GtkWidget *np_toggle = gtk_toggle_button_new ();
  gtk_button_set_icon_name (GTK_BUTTON (np_toggle), "sidebar-show-right-symbolic");
  gtk_widget_set_tooltip_text (np_toggle, "Now Playing & lyrics (Ctrl+L)");
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), np_toggle);

  GtkWidget *search_toggle = gtk_toggle_button_new ();
  gtk_button_set_icon_name (GTK_BUTTON (search_toggle), "system-search-symbolic");
  gtk_widget_set_tooltip_text (search_toggle, "Search (Ctrl+F)");
  adw_header_bar_pack_end (ADW_HEADER_BAR (header), search_toggle);

  /* library sidebar */
  A.sidebar_list = gtk_list_box_new ();
  gtk_widget_add_css_class (A.sidebar_list, "navigation-sidebar");
  g_signal_connect (A.sidebar_list, "row-selected", G_CALLBACK (on_sidebar_selected), NULL);
  g_signal_connect (A.sidebar_list, "row-activated", G_CALLBACK (on_sidebar_activated), NULL);
  GtkGesture *rc = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (rc), GDK_BUTTON_SECONDARY);
  g_signal_connect (rc, "pressed", G_CALLBACK (on_sidebar_rclick), NULL);
  gtk_widget_add_controller (A.sidebar_list, GTK_EVENT_CONTROLLER (rc));
  GtkWidget *side_scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (side_scroll), A.sidebar_list);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (side_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

  /* track list + search + empty state */
  A.search_entry = gtk_search_entry_new ();
  gtk_widget_set_hexpand (A.search_entry, TRUE);
  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (A.search_entry), "Search title, artist, album, genre");
  g_signal_connect (A.search_entry, "search-changed", G_CALLBACK (on_search_changed), NULL);
  A.search_bar = gtk_search_bar_new ();
  gtk_search_bar_set_child (GTK_SEARCH_BAR (A.search_bar), A.search_entry);
  gtk_search_bar_connect_entry (GTK_SEARCH_BAR (A.search_bar), GTK_EDITABLE (A.search_entry));
  gtk_search_bar_set_key_capture_widget (GTK_SEARCH_BAR (A.search_bar), GTK_WIDGET (A.window));
  g_object_bind_property (search_toggle, "active", A.search_bar, "search-mode-enabled", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);

  GtkWidget *list_scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (list_scroll), GTK_WIDGET (A.view));
  gtk_widget_set_vexpand (list_scroll, TRUE);

  GtkWidget *empty = adw_status_page_new ();
  adw_status_page_set_icon_name (ADW_STATUS_PAGE (empty), "folder-music-symbolic");
  adw_status_page_set_title (ADW_STATUS_PAGE (empty), "Welcome to Chordium");
  adw_status_page_set_description (ADW_STATUS_PAGE (empty), "Add your music folder to build your library.\nYou can also drop files or folders onto this window.");
  GtkWidget *add_folder = gtk_button_new_with_label ("Add Music Folder");
  gtk_widget_add_css_class (add_folder, "suggested-action"); gtk_widget_add_css_class (add_folder, "pill");
  gtk_widget_set_halign (add_folder, GTK_ALIGN_CENTER);
  gtk_actionable_set_action_name (GTK_ACTIONABLE (add_folder), "win.open-folder");
  adw_status_page_set_child (ADW_STATUS_PAGE (empty), add_folder);

  A.stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (A.stack), empty, "empty");
  gtk_stack_add_named (GTK_STACK (A.stack), list_scroll, "list");
  gtk_stack_set_visible_child_name (GTK_STACK (A.stack), "empty");
  gtk_widget_set_vexpand (A.stack, TRUE);

  GtkWidget *center = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (center), A.search_bar);
  gtk_box_append (GTK_BOX (center), A.stack);

  GtkWidget *np_panel = build_now_playing_panel ();

  A.split_right = ADW_OVERLAY_SPLIT_VIEW (adw_overlay_split_view_new ());
  adw_overlay_split_view_set_sidebar_position (A.split_right, GTK_PACK_END);
  adw_overlay_split_view_set_sidebar (A.split_right, np_panel);
  adw_overlay_split_view_set_content (A.split_right, center);
  adw_overlay_split_view_set_min_sidebar_width (A.split_right, 300);
  adw_overlay_split_view_set_max_sidebar_width (A.split_right, 340);
  adw_overlay_split_view_set_show_sidebar (A.split_right, kf_bool ("ui", "show-now-playing", FALSE));

  A.split_left = ADW_OVERLAY_SPLIT_VIEW (adw_overlay_split_view_new ());
  adw_overlay_split_view_set_sidebar (A.split_left, side_scroll);
  adw_overlay_split_view_set_content (A.split_left, GTK_WIDGET (A.split_right));
  adw_overlay_split_view_set_min_sidebar_width (A.split_left, 200);
  adw_overlay_split_view_set_max_sidebar_width (A.split_left, 260);
  g_object_bind_property (side_toggle, "active", A.split_left, "show-sidebar", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
  g_object_bind_property (np_toggle, "active", A.split_right, "show-sidebar", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);

  GtkWidget *tv = adw_toolbar_view_new ();
  adw_toolbar_view_add_top_bar (ADW_TOOLBAR_VIEW (tv), header);
  adw_toolbar_view_set_content (ADW_TOOLBAR_VIEW (tv), GTK_WIDGET (A.split_left));
  adw_toolbar_view_add_bottom_bar (ADW_TOOLBAR_VIEW (tv), build_player_bar ());

  A.toasts = ADW_TOAST_OVERLAY (adw_toast_overlay_new ());
  adw_toast_overlay_set_child (A.toasts, tv);
  adw_application_window_set_content (A.window, GTK_WIDGET (A.toasts));

  /* drag & drop */
  GtkDropTarget *dt = gtk_drop_target_new (GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
  g_signal_connect (dt, "drop", G_CALLBACK (on_drop), NULL);
  gtk_widget_add_controller (GTK_WIDGET (A.toasts), GTK_EVENT_CONTROLLER (dt));
}

static void
register_app_actions_and_accels (void)
{
  GSimpleAction *about = g_simple_action_new ("about", NULL);
  g_signal_connect (about, "activate", G_CALLBACK (act_about), NULL);
  g_action_map_add_action (G_ACTION_MAP (A.app), G_ACTION (about));
  GSimpleAction *quit = g_simple_action_new ("quit", NULL);
  g_signal_connect (quit, "activate", G_CALLBACK (act_quit), NULL);
  g_action_map_add_action (G_ACTION_MAP (A.app), G_ACTION (quit));

  struct { const char *act, *acc; } k[] = {
    { "win.play-pause", "<Control>space" }, { "win.next", "<Control>Right" }, { "win.prev", "<Control>Left" },
    { "win.seek-fwd", "<Alt>Right" }, { "win.seek-back", "<Alt>Left" },
    { "win.vol-up", "<Control>Up" }, { "win.vol-down", "<Control>Down" }, { "win.mute", "<Control>m" },
    { "win.shuffle", "<Control>s" }, { "win.repeat", "<Control>r" }, { "win.search", "<Control>f" },
    { "win.open-files", "<Control>o" }, { "win.open-folder", "<Control><Shift>o" },
    { "win.equalizer", "<Control>e" }, { "win.lyrics", "<Control>l" }, { "win.sidebar", "F9" },
    { "win.rescan", "F5" }, { "win.new-playlist", "<Control>n" }, { "app.quit", "<Control>q" },
  };
  for (guint i = 0; i < G_N_ELEMENTS (k); i++) {
    const char *acc[] = { k[i].acc, NULL };
    gtk_application_set_accels_for_action (GTK_APPLICATION (A.app), k[i].act, acc);
  }
}

static void
init_app (void)
{
  char *cfg = g_build_filename (g_get_user_config_dir (), "chordium", NULL);
  char *data = g_build_filename (g_get_user_data_dir (), "chordium", NULL);
  A.settings_file = g_build_filename (cfg, "settings.ini", NULL);
  A.playlists_file = g_build_filename (data, "playlists.ini", NULL);
  A.library_file = g_build_filename (data, "library.ini", NULL);
  g_free (cfg); g_free (data);

  A.queue = g_queue_new (); A.history = g_queue_new ();
  A.lyric_labels = g_ptr_array_new ();
  A.speed = 1.0; A.volume = 0.8;
  settings_load ();

  ChPlayerCallbacks cb = { on_pl_state, on_pl_eos, on_pl_advanced, on_pl_error };
  A.player = ch_player_new (&cb, NULL);
}

void
ch_app_present (AdwApplication *app)
{
  if (A.window) { gtk_window_present (GTK_WINDOW (A.window)); return; }
  A.app = app;
  init_app ();
  build_window ();
  register_app_actions_and_accels ();

  /* restore state */
  ch_player_set_volume (A.player, A.volume);
  ch_player_set_mute (A.player, A.muted);
  ch_player_set_speed (A.player, A.speed);
  gtk_range_set_value (GTK_RANGE (A.scale_speed), A.speed);
  g_signal_connect (A.scale_speed, "value-changed", G_CALLBACK (on_speed_changed), NULL);
  update_feature_icons ();
  eq_apply ();
  update_mode_buttons (); update_volume_ui (); update_play_button ();

  char *cs = g_key_file_get_string (A.settings, "ui", "color-scheme", NULL);
  if (cs) {
    GAction *act = g_action_map_lookup_action (G_ACTION_MAP (A.window), "color-scheme");
    g_action_change_state (act, g_variant_new_string (cs));
    g_free (cs);
  }

  GPtrArray *tracks = ch_library_load (A.library_file);
  if (tracks->len) g_list_store_splice (A.store, 0, 0, tracks->pdata, tracks->len);
  g_ptr_array_unref (tracks);
  rebuild_sidebar ();
  update_subtitle ();
  on_current_changed ();

  ChMprisHandlers h = { mp_raise, mp_quit, mp_play, mp_pause, mp_play_pause, mp_stop, mp_next, mp_prev,
                        mp_seek, mp_set_pos, mp_set_vol, mp_set_shuffle, mp_set_loop, mp_get_pos };
  A.mpris = ch_mpris_new (&h, NULL, "chordium", "Chordium");
  mpris_push ();

  A.tick_id = g_timeout_add (250, tick, NULL);
  g_idle_add (startup_rescan, NULL);
  gtk_window_present (GTK_WINDOW (A.window));
}

void
ch_app_open (AdwApplication *app, GFile **files, int n)
{
  ch_app_present (app);
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  for (int i = 0; i < n; i++) {
    char *p = g_file_get_path (files[i]);
    if (!p) continue;
    if (i == 0 && !g_file_test (p, G_FILE_TEST_IS_DIR) && !A.play_after_scan) A.play_after_scan = g_strdup (p);
    g_ptr_array_add (paths, p);
  }
  scan_paths (paths, FALSE);
}
