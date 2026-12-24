/* Chordium-cli: terminal (ncurses) front-end sharing library, playlists and settings with the GTK app. */
#define _XOPEN_SOURCE_EXTENDED 1
#include <glib.h>
#include <glib-unix.h>
#include <gio/gio.h>
#include <gst/gst.h>
#include <locale.h>
#include <math.h>
#include <ncurses.h>
#include <signal.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>

#include "track.h"
#include "player.h"
#include "library.h"
#include "lyrics.h"
#include "mpris.h"

#define VERSION "0.1.0"
#define N_BANDS 10
#define STATUS_SECS 4

typedef enum { V_ALL, V_FAV, V_RECENT, V_PLAYED, V_ARTIST, V_ALBUM, V_PLAYLIST } ViewKind;
typedef enum { F_SIDE, F_LIST } Focus;
typedef enum { MODE_NORMAL, MODE_SEARCH, MODE_PROMPT, MODE_EQ, MODE_HELP, MODE_INFO, MODE_PICK, MODE_CONFIRM } Mode;
typedef enum { SORT_ARTIST, SORT_TITLE, SORT_ALBUM, SORT_TIME, SORT_PLAYS, SORT_ADDED, N_SORT } SortKey;
typedef enum { REPEAT_OFF, REPEAT_ALL, REPEAT_ONE } Repeat;
typedef enum { P_ADD_PATH, P_NEW_PLAYLIST, P_NEW_PLAYLIST_ADD } PromptAction;
typedef enum { CF_REMOVE_LIB, CF_DEL_PLAYLIST } ConfirmAction;
typedef enum { C_NONE, C_ACCENT, C_DIM, C_SEL, C_PLAY, C_STAR, C_WARN, C_BAR } ColorId;
typedef struct { char *label; ViewKind kind; char *value; gboolean header; } SideItem;

/* Row symbols, in order, then the sequence starts again for as long as the list goes on. */
static const char *const note_seq[] = { "♩", "♪", "♫", "♬" };

static const char *sort_names[] = { "Artist", "Title", "Album", "Time", "Plays", "Added" };
static const char *eq_freq[N_BANDS] = { "29", "59", "119", "237", "474", "947", "1.9k", "3.8k", "7.5k", "15k" };
static const double eq_presets[][N_BANDS] = {
  { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, { 6, 5, 4, 2, 0, 0, 0, 0, 0, 0 }, { -6, -5, -4, -2, 0, 0, 0, 0, 0, 0 },
  { 0, 0, 0, 0, 0, 1, 2, 4, 5, 6 }, { -2, -3, -3, 1, 3, 3, 3, 1, 0, -1 }, { 5, 4, 3, 1, -1, -1, 1, 3, 4, 5 },
  { -1, 2, 4, 5, 3, 0, -1, -1, -1, -1 }, { 4, 3, 1, 2, -2, -2, 0, 1, 3, 4 }, { 5, 4, 3, 3, -1, -1, 0, 2, 3, 4 },
  { 5, 4, 1, 0, -2, 2, 1, 1, 4, 5 },
};
static const char *eq_names[] = { "Flat", "Bass Boost", "Bass Reducer", "Treble Boost", "Vocal", "Rock", "Pop",
                                  "Jazz", "Classical", "Electronic", "Custom" };
#define N_PRESETS 10
static const int sleep_opts[] = { 0, 15, 30, 45, 60, 90, -1 };

static struct {
  gboolean tui, scan_only;
  GMainLoop *loop; ChPlayer *player; ChMpris *mpris;
  GKeyFile *settings, *playlists; char *settings_file, *playlists_file, *library_file;
  GListStore *store; GPtrArray *view, *side;
  ViewKind kind; char *kind_value; GHashTable *pl_set;
  int side_cur, list_cur, list_top; Focus focus; Mode mode;
  char search[256], prompt[512]; gboolean prompt_fresh; const char *prompt_title; PromptAction prompt_action; char *prompt_path;
  SortKey sort; gboolean sort_rev;
  GQueue *queue, *history;
  ChTrack *current, *next_track; gboolean next_from_queue; guint track_serial;
  gboolean shuffle, muted; Repeat repeat; double volume, speed;
  gboolean scanning, scan_silent; guint scan_found; char *play_after_scan;
  guint save_id, sleep_id, fade_id; int sleep_idx, fade_step; double fade_from; gboolean sleep_eot;
  double eq_gain[N_BANDS]; gboolean eq_enabled; int eq_cur;
  ChLyrics *lyrics;
  gboolean show_lyrics, show_side;
  char status[300]; gint64 status_until;
  gint64 pos, dur;
  ChTrack *pick_track; int pick_cur; ConfirmAction confirm_act; char *confirm_arg; char confirm_msg[300];
  /* geometry for mouse hit-testing */
  int side_w, list_x, list_w, list_y0, list_h, bar_y, bar_x0, bar_x1;
} S;

/* ------------------------------------------------------------------ small helpers */
static void status (const char *fmt, ...) G_GNUC_PRINTF (1, 2);
static void
status (const char *fmt, ...)
{
  va_list ap; va_start (ap, fmt);
  char *m = g_strdup_vprintf (fmt, ap);
  va_end (ap);
  if (S.tui) { g_strlcpy (S.status, m, sizeof S.status); S.status_until = g_get_monotonic_time () + STATUS_SECS * G_USEC_PER_SEC; }
  else g_print ("%s\n", m);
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

static inline int
set_style (WINDOW *w, attr_t a, short pair, void *opts)
{
  if (pair == C_DIM) a |= A_DIM;          /* "dim" = same text colour, lower brightness */
  return wattr_set (w, a, pair, opts);
}

static int cwidth (gunichar c) { int w = wcwidth ((wchar_t) c); return w < 0 ? 0 : w; }
static int
str_cols (const char *s)
{
  int n = 0;
  for (const char *p = s; *p; p = g_utf8_next_char (p)) n += cwidth (g_utf8_get_char (p));
  return n;
}

/* Fit text to exactly w columns (wide-character aware); right = right-align when it is shorter. */
static char *
fit (const char *s, int w, gboolean right)
{
  if (w <= 0) return g_strdup ("");
  char *valid = g_utf8_make_valid (s ? s : "", -1);
  GString *o = g_string_new (NULL);
  int total = str_cols (valid), used = 0;
  if (total <= w) {
    if (right) for (int i = 0; i < w - total; i++) g_string_append_c (o, ' ');
    g_string_append (o, valid);
    used = total + (right ? w - total : 0);
  } else {
    for (const char *p = valid; *p; p = g_utf8_next_char (p)) {
      gunichar c = g_utf8_get_char (p); int cw = cwidth (c);
      if (used + cw > w - 1) break;
      g_string_append_unichar (o, c); used += cw;
    }
    g_string_append (o, "…"); used++;
  }
  for (; used < w; used++) g_string_append_c (o, ' ');
  g_free (valid);
  return g_string_free (o, FALSE);
}

static void
put_text (WINDOW *w, int y, int x, int width, const char *s, attr_t attr, int pair, gboolean right)
{
  char *t = fit (s, width, right);
  set_style (w, attr, pair, NULL);
  mvwaddstr (w, y, x, t);
  set_style (w, A_NORMAL, 0, NULL);
  g_free (t);
}

static double kf_double (const char *g, const char *k, double def) { GError *e = NULL; double v = g_key_file_get_double (S.settings, g, k, &e); if (e) { g_error_free (e); return def; } return v; }
static gboolean kf_bool (const char *g, const char *k, gboolean def) { GError *e = NULL; gboolean v = g_key_file_get_boolean (S.settings, g, k, &e); if (e) { g_error_free (e); return def; } return v; }
static int kf_int (const char *g, const char *k, int def) { GError *e = NULL; int v = g_key_file_get_integer (S.settings, g, k, &e); if (e) { g_error_free (e); return def; } return v; }

static guint store_n (void) { return g_list_model_get_n_items (G_LIST_MODEL (S.store)); }
static ChTrack *store_at (guint i) { ChTrack *t = g_list_model_get_item (G_LIST_MODEL (S.store), i); if (t) g_object_unref (t); return t; }
static ChTrack *
find_by_path (const char *path)
{
  for (guint i = 0, n = store_n (); i < n; i++) { ChTrack *t = store_at (i); if (!strcmp (t->path, path)) return t; }
  return NULL;
}

static ChTrack *
sel_track (void)
{
  if (S.list_cur < 0 || S.list_cur >= (int) S.view->len) return NULL;
  return g_ptr_array_index (S.view, S.list_cur);
}

static char *
expand_home (const char *p)
{
  if (p[0] == '~' && (p[1] == '/' || p[1] == '\0')) return g_strconcat (g_get_home_dir (), p + 1, NULL);
  return g_strdup (p);
}

/* ------------------------------------------------------------------ persistence */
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
  g_key_file_set_double (S.settings, "player", "volume", S.volume);
  g_key_file_set_boolean (S.settings, "player", "muted", S.muted);
  g_key_file_set_boolean (S.settings, "player", "shuffle", S.shuffle);
  g_key_file_set_integer (S.settings, "player", "repeat-mode", S.repeat);
  g_key_file_set_double (S.settings, "player", "speed", S.speed);
  g_key_file_set_boolean (S.settings, "eq", "enabled", S.eq_enabled);
  g_key_file_set_double_list (S.settings, "eq", "gains", S.eq_gain, N_BANDS);
  g_key_file_set_integer (S.settings, "cli", "sort", S.sort);
  g_key_file_set_boolean (S.settings, "cli", "sort-reverse", S.sort_rev);
  g_key_file_set_boolean (S.settings, "cli", "show-lyrics", S.show_lyrics);
  g_key_file_set_boolean (S.settings, "cli", "show-sidebar", S.show_side);
  write_keyfile (S.settings, S.settings_file);
}

static void playlists_save (void) { write_keyfile (S.playlists, S.playlists_file); }
static void save_library_now (void) { ch_library_save (G_LIST_MODEL (S.store), S.library_file); }
static gboolean save_timeout (gpointer d) { (void) d; S.save_id = 0; save_library_now (); return G_SOURCE_REMOVE; }
static void save_soon (void) { if (!S.save_id) S.save_id = g_timeout_add_seconds (3, save_timeout, NULL); }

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
  return g_strstrip (g_string_free (s, FALSE));
}

static GHashTable *
playlist_set (const char *name)
{
  GHashTable *h = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  gsize n = 0; char **l = g_key_file_get_string_list (S.playlists, name, "tracks", &n, NULL);
  for (gsize i = 0; i < n; i++) g_hash_table_add (h, g_strdup (l[i]));
  g_strfreev (l);
  return h;
}

static gboolean
playlist_add (const char *name, const char *path)
{
  gsize n = 0; char **l = g_key_file_get_string_list (S.playlists, name, "tracks", &n, NULL);
  for (gsize i = 0; i < n; i++) if (!strcmp (l[i], path)) { g_strfreev (l); return FALSE; }
  const char **nl = g_new0 (const char *, n + 2);
  for (gsize i = 0; i < n; i++) nl[i] = l[i];
  nl[n] = path;
  g_key_file_set_string_list (S.playlists, name, "tracks", nl, n + 1);
  g_free (nl); g_strfreev (l);
  playlists_save ();
  return TRUE;
}

static void
playlist_remove_track (const char *name, const char *path)
{
  gsize n = 0; char **l = g_key_file_get_string_list (S.playlists, name, "tracks", &n, NULL);
  const char **nl = g_new0 (const char *, n + 1); gsize m = 0;
  for (gsize i = 0; i < n; i++) if (strcmp (l[i], path)) nl[m++] = l[i];
  g_key_file_set_string_list (S.playlists, name, "tracks", nl, m);
  g_free (nl); g_strfreev (l);
  playlists_save ();
}

static void
playlist_create (const char *name)
{
  const char *none[] = { NULL };
  g_key_file_set_string_list (S.playlists, name, "tracks", none, 0);
  playlists_save ();
}

/* ------------------------------------------------------------------ view (filter + sort) */
static void rebuild_side (void);
static void refresh_next (void);

static int
cmp_view (gconstpointer pa, gconstpointer pb)
{
  const ChTrack *a = *(ChTrack *const *) pa, *b = *(ChTrack *const *) pb;
  int c = 0;
  switch (S.sort) {
  case SORT_TITLE: c = g_utf8_collate (a->title, b->title); break;
  case SORT_ALBUM: c = g_utf8_collate (a->album, b->album); if (!c) c = (a->track_no > b->track_no) - (a->track_no < b->track_no); break;
  case SORT_TIME: c = (a->duration > b->duration) - (a->duration < b->duration); break;
  case SORT_PLAYS: c = (a->play_count > b->play_count) - (a->play_count < b->play_count); break;
  case SORT_ADDED: c = (a->added > b->added) - (a->added < b->added); break;
  default:
    c = g_utf8_collate (a->artist, b->artist);
    if (!c) c = g_utf8_collate (a->album, b->album);
    if (!c) c = (a->track_no > b->track_no) - (a->track_no < b->track_no);
    if (!c) c = g_utf8_collate (a->title, b->title);
  }
  return S.sort_rev ? -c : c;
}

static gboolean
matches (ChTrack *t, char **tokens)
{
  switch (S.kind) {
  case V_FAV: if (!t->favorite) return FALSE; break;
  case V_RECENT: if (t->added < g_get_real_time () / G_USEC_PER_SEC - 30 * 86400) return FALSE; break;
  case V_PLAYED: if (!t->play_count) return FALSE; break;
  case V_ARTIST: if (g_strcmp0 (t->artist, S.kind_value)) return FALSE; break;
  case V_ALBUM: if (g_strcmp0 (t->album, S.kind_value)) return FALSE; break;
  case V_PLAYLIST: if (!S.pl_set || !g_hash_table_contains (S.pl_set, t->path)) return FALSE; break;
  default: break;
  }
  for (int i = 0; tokens && tokens[i]; i++) if (*tokens[i] && !strstr (t->search_key, tokens[i])) return FALSE;
  return TRUE;
}

static void
rebuild_view (void)
{
  ChTrack *keep = sel_track ();
  char *cf = g_utf8_casefold (S.search, -1);
  char **tokens = g_strsplit_set (cf, " \t", -1);
  g_free (cf);
  g_ptr_array_set_size (S.view, 0);
  for (guint i = 0, n = store_n (); i < n; i++) { ChTrack *t = store_at (i); if (matches (t, tokens)) g_ptr_array_add (S.view, t); }
  g_strfreev (tokens);
  g_ptr_array_sort (S.view, cmp_view);
  int idx = 0;
  for (guint i = 0; keep && i < S.view->len; i++) if (g_ptr_array_index (S.view, i) == keep) { idx = (int) i; break; }
  S.list_cur = S.view->len ? CLAMP (idx, 0, (int) S.view->len - 1) : 0;
  if (S.list_top > S.list_cur) S.list_top = S.list_cur;
  if (S.player) refresh_next ();
}

static void
set_view (ViewKind kind, const char *value)
{
  S.kind = kind;
  g_free (S.kind_value); S.kind_value = g_strdup (value);
  g_clear_pointer (&S.pl_set, g_hash_table_unref);
  if (kind == V_PLAYLIST) S.pl_set = playlist_set (value);
  S.list_cur = S.list_top = 0;
  rebuild_view ();
}

static void
side_add (const char *label, ViewKind k, const char *value, gboolean header)
{
  SideItem *it = g_new0 (SideItem, 1);
  it->label = g_strdup (label); it->kind = k; it->value = g_strdup (value); it->header = header;
  g_ptr_array_add (S.side, it);
}

static void
free_side_item (gpointer p) { SideItem *it = p; g_free (it->label); g_free (it->value); g_free (it); }

static void
add_unique (gboolean artists)
{
  GHashTable *h = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint i = 0, n = store_n (); i < n; i++) { ChTrack *t = store_at (i); g_hash_table_add (h, artists ? t->artist : t->album); }
  GList *keys = g_list_sort (g_hash_table_get_keys (h), (GCompareFunc) g_utf8_collate);
  for (GList *l = keys; l; l = l->next) side_add (l->data, artists ? V_ARTIST : V_ALBUM, l->data, FALSE);
  g_list_free (keys); g_hash_table_unref (h);
}

static void
rebuild_side (void)
{
  g_ptr_array_set_size (S.side, 0);
  side_add ("Songs", V_ALL, NULL, FALSE);
  side_add ("Favorites", V_FAV, NULL, FALSE);
  side_add ("Recently Added", V_RECENT, NULL, FALSE);
  side_add ("Most Played", V_PLAYED, NULL, FALSE);
  side_add ("PLAYLISTS", V_ALL, NULL, TRUE);
  gsize n = 0; char **names = g_key_file_get_groups (S.playlists, &n);
  for (gsize i = 0; i < n; i++) side_add (names[i], V_PLAYLIST, names[i], FALSE);
  g_strfreev (names);
  side_add ("ARTISTS", V_ALL, NULL, TRUE); add_unique (TRUE);
  side_add ("ALBUMS", V_ALL, NULL, TRUE); add_unique (FALSE);

  gboolean found = FALSE;
  for (guint i = 0; i < S.side->len; i++) {
    SideItem *it = g_ptr_array_index (S.side, i);
    if (!it->header && it->kind == S.kind && !g_strcmp0 (it->value, S.kind_value)) { S.side_cur = (int) i; found = TRUE; break; }
  }
  if (!found) { S.side_cur = 0; set_view (V_ALL, NULL); }
}

static void
side_activate (int idx)
{
  if (idx < 0 || idx >= (int) S.side->len) return;
  SideItem *it = g_ptr_array_index (S.side, idx);
  if (it->header) return;
  S.side_cur = idx;
  set_view (it->kind, it->value);
}

static void
side_move (int dir)
{
  int i = S.side_cur + dir;
  while (i >= 0 && i < (int) S.side->len && ((SideItem *) g_ptr_array_index (S.side, i))->header) i += dir;
  if (i >= 0 && i < (int) S.side->len) side_activate (i);
}

/* ------------------------------------------------------------------ MPRIS */
static void
mpris_push (void)
{
  if (!S.mpris) return;
  ChMprisState m = { 0 }; char *art = NULL;
  m.playing = S.player && ch_player_is_playing (S.player);
  m.has_track = S.current != NULL; m.can_next = m.can_prev = S.current != NULL;
  m.shuffle = S.shuffle;
  m.loop = S.repeat == REPEAT_ONE ? "Track" : S.repeat == REPEAT_ALL ? "Playlist" : "None";
  m.volume = S.muted ? 0.0 : S.volume; m.track_id = S.track_serial;
  if (S.current) {
    m.title = S.current->title; m.artist = S.current->artist; m.album = S.current->album;
    m.length_us = S.current->duration / 1000;
    if (S.current->art_path) { art = g_filename_to_uri (S.current->art_path, NULL, NULL); m.art_url = art; }
  }
  ch_mpris_update (S.mpris, &m);
  g_free (art);
}

/* ------------------------------------------------------------------ playback logic */
static guint
find_index (ChTrack *t)
{
  for (guint i = 0; t && i < S.view->len; i++) if (g_ptr_array_index (S.view, i) == t) return i;
  return S.view->len;
}

static ChTrack *
pick_next (gboolean manual, gboolean *from_queue)
{
  *from_queue = FALSE;
  if (!g_queue_is_empty (S.queue)) { *from_queue = TRUE; return g_queue_peek_head (S.queue); }
  guint n = S.view->len;
  if (!n) return NULL;
  if (S.repeat == REPEAT_ONE && !manual && S.current) return S.current;
  guint idx = find_index (S.current);
  if (S.shuffle) {
    if (n == 1) return (S.repeat != REPEAT_OFF || !S.current || idx >= n) ? g_ptr_array_index (S.view, 0) : NULL;
    guint r = idx < n ? (guint) g_random_int_range (0, (gint) n - 1) : (guint) g_random_int_range (0, (gint) n);
    if (idx < n && r >= idx) r++;
    return g_ptr_array_index (S.view, r);
  }
  if (idx >= n) return g_ptr_array_index (S.view, 0);
  if (idx + 1 < n) return g_ptr_array_index (S.view, idx + 1);
  /* end of the list: start again from the beginning (always for Next; for automatic playback unless repeat is off) */
  return (manual || S.repeat != REPEAT_OFF) ? g_ptr_array_index (S.view, 0) : NULL;
}

static ChTrack *
take_next (gboolean manual)   /* new reference or NULL */
{
  gboolean fq; ChTrack *n = pick_next (manual, &fq);
  if (!n) return NULL;
  g_object_ref (n);
  if (fq) g_object_unref (g_queue_pop_head (S.queue));
  return n;
}

static void
refresh_next (void)
{
  if (!S.player) return;
  S.next_track = pick_next (FALSE, &S.next_from_queue);
  ch_player_set_next_uri (S.player, (S.next_track && !S.sleep_eot) ? S.next_track->uri : NULL);
}

static void
on_current_changed (void)
{
  ch_lyrics_free (S.lyrics);
  S.lyrics = S.current ? ch_lyrics_load (S.current->path) : NULL;
  refresh_next ();
  mpris_push ();
}

static void
set_current (ChTrack *t, gboolean push_history)
{
  ChTrack *old = S.current;
  S.current = g_object_ref (t);
  S.track_serial++;
  if (old) {
    if (push_history && old != t) {
      g_queue_push_head (S.history, g_object_ref (old));
      if (S.history->length > 200) g_object_unref (g_queue_pop_tail (S.history));
    }
    old->playing = FALSE;
    g_object_unref (old);
  }
  t->playing = TRUE; t->counted = FALSE;
  on_current_changed ();
}

static void
play_track (ChTrack *t, gboolean push_history)
{
  g_object_ref (t);
  set_current (t, push_history);
  ch_player_play_uri (S.player, t->uri);
  g_object_unref (t);
}

static void
do_next (void)
{
  ChTrack *n = take_next (TRUE);
  if (!n) { ch_player_stop (S.player); status ("End of list"); return; }
  play_track (n, TRUE);
  g_object_unref (n);
}

static void
do_prev (void)
{
  gint64 pos = ch_player_get_position (S.player);
  if (pos > 3 * GST_SECOND || !S.current) {
    if (S.current && !ch_player_is_loaded (S.player)) play_track (S.current, FALSE); else ch_player_seek (S.player, 0);
    return;
  }
  if (!g_queue_is_empty (S.history)) { ChTrack *t = g_queue_pop_head (S.history); play_track (t, FALSE); g_object_unref (t); return; }
  guint idx = find_index (S.current);
  if (idx > 0 && idx < S.view->len) play_track (g_ptr_array_index (S.view, idx - 1), FALSE);
  else if (idx == 0 && S.view->len > 1) play_track (g_ptr_array_index (S.view, S.view->len - 1), FALSE);   /* before the first song: jump to the last */
  else ch_player_seek (S.player, 0);
}

static void
do_toggle (void)
{
  if (ch_player_is_loaded (S.player)) { if (ch_player_is_playing (S.player)) ch_player_pause (S.player); else ch_player_play (S.player); return; }
  if (S.current) { play_track (S.current, FALSE); return; }
  ChTrack *t = sel_track ();
  if (t) play_track (t, FALSE); else status ("Nothing to play: press o to add music");
}

static void
do_seek (gint64 delta_ns)
{
  gint64 pos = ch_player_get_position (S.player);
  if (pos >= 0) ch_player_seek (S.player, MAX (0, pos + delta_ns));
}

static void
set_volume (double v, gboolean announce)
{
  S.volume = CLAMP (v, 0.0, 1.0);
  if (S.volume > 0) S.muted = FALSE;
  ch_player_set_mute (S.player, S.muted);
  ch_player_set_volume (S.player, S.volume);
  mpris_push (); settings_save ();
  if (announce) status ("Volume %d%%", (int) round (S.volume * 100));
}

static void
set_speed (double v)
{
  S.speed = CLAMP (round (v / 0.05) * 0.05, 0.5, 2.0);
  ch_player_set_speed (S.player, S.speed);
  status ("Speed %.2f×", S.speed); settings_save ();
}

static void on_pl_state (ChPlayer *p, gboolean playing, gpointer ud) { (void) p; (void) playing; (void) ud; mpris_push (); }

static void
on_pl_eos (ChPlayer *p, gpointer ud)
{
  (void) p; (void) ud;
  if (S.sleep_eot) { S.sleep_eot = FALSE; S.sleep_idx = 0; status ("Sleep timer: playback stopped"); refresh_next (); }
  else {
    ChTrack *n = take_next (FALSE);
    if (n) { play_track (n, n != S.current); g_object_unref (n); return; }
  }
  mpris_push ();
}

static void
on_pl_advanced (ChPlayer *p, gpointer ud)
{
  (void) p; (void) ud;
  ChTrack *n = S.next_track;
  if (!n) return;
  g_object_ref (n);
  if (S.next_from_queue && g_queue_peek_head (S.queue) == n) g_object_unref (g_queue_pop_head (S.queue));
  set_current (n, n != S.current);
  g_object_unref (n);
}

static void on_pl_error (ChPlayer *p, const char *msg, gpointer ud) { (void) p; (void) ud; status ("Playback error: %s", msg); }

/* sleep timer */
static gboolean
fade_step (gpointer d)
{
  (void) d;
  S.fade_step++;
  ch_player_set_volume (S.player, S.fade_from * (1.0 - S.fade_step / 30.0));
  if (S.fade_step >= 30) {
    S.fade_id = 0; ch_player_pause (S.player); ch_player_set_volume (S.player, S.volume);
    status ("Sleep timer: playback paused"); S.sleep_idx = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static gboolean
sleep_fire (gpointer d)
{
  (void) d;
  S.sleep_id = 0;
  if (ch_player_is_playing (S.player)) { S.fade_step = 0; S.fade_from = S.volume; S.fade_id = g_timeout_add (100, fade_step, NULL); }
  return G_SOURCE_REMOVE;
}

static void
cycle_sleep (void)
{
  if (S.sleep_id) { g_source_remove (S.sleep_id); S.sleep_id = 0; }
  gboolean was_eot = S.sleep_eot;
  S.sleep_eot = FALSE;
  S.sleep_idx = (S.sleep_idx + 1) % G_N_ELEMENTS (sleep_opts);
  int m = sleep_opts[S.sleep_idx];
  if (m > 0) { S.sleep_id = g_timeout_add_seconds (m * 60, sleep_fire, NULL); status ("Sleep timer: %d minutes", m); }
  else if (m < 0) { S.sleep_eot = TRUE; status ("Sleep timer: stop after this track"); }
  else status ("Sleep timer off");
  if (was_eot != S.sleep_eot) refresh_next ();
}

/* ------------------------------------------------------------------ equalizer */
static void eq_apply (void) { for (int i = 0; i < N_BANDS; i++) ch_player_set_eq_band (S.player, i, S.eq_enabled ? S.eq_gain[i] : 0.0); }

static int
eq_preset_index (void)
{
  for (int p = 0; p < N_PRESETS; p++) {
    gboolean same = TRUE;
    for (int i = 0; i < N_BANDS; i++) if (fabs (eq_presets[p][i] - S.eq_gain[i]) > 0.01) same = FALSE;
    if (same) return p;
  }
  return N_PRESETS;
}

static void
eq_set_preset (int p)
{
  p = (p % (N_PRESETS)) ; if (p < 0) p += N_PRESETS;
  for (int i = 0; i < N_BANDS; i++) S.eq_gain[i] = eq_presets[p][i];
  eq_apply (); settings_save ();
}

/* ------------------------------------------------------------------ library scanning / playlist import */
typedef struct { char *name; GPtrArray *paths; } PendingPlaylist;
static GPtrArray *pending_playlists;

static void free_pending (gpointer p) { PendingPlaylist *pp = p; g_free (pp->name); g_ptr_array_unref (pp->paths); g_free (pp); }

static char *
resolve_entry (const char *dir, const char *entry)
{
  char *e = g_strstrip (g_strdup (entry));
  if (!*e || g_str_has_prefix (e, "http://") || g_str_has_prefix (e, "https://") || g_str_has_prefix (e, "mms://") || g_str_has_prefix (e, "rtsp://")) { g_free (e); return NULL; }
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
  if (!g_utf8_validate (contents, -1, NULL)) { char *f = g_utf8_make_valid (contents, -1); g_free (contents); contents = f; }
  char *dir = g_path_get_dirname (file);
  PendingPlaylist *pp = g_new0 (PendingPlaylist, 1);
  char *base = g_path_get_basename (file); char *dot = strrchr (base, '.'); if (dot) *dot = '\0';
  pp->name = sanitize_name (base); g_free (base);
  if (!*pp->name) { g_free (pp->name); pp->name = g_strdup ("Imported"); }
  pp->paths = g_ptr_array_new_with_free_func (g_free);
  char **lines = g_strsplit (contents, "\n", -1);
  for (int i = 0; lines[i]; i++) {
    char *l = g_strstrip (lines[i]);
    if (!*l || *l == '#') continue;
    if (g_ascii_strncasecmp (l, "File", 4) == 0 && strchr (l, '=')) l = strchr (l, '=') + 1;
    else if (strchr (l, '=') && !g_path_is_absolute (l)) continue;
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
    for (int n = 2; g_key_file_has_group (S.playlists, name); n++) { g_free (name); name = g_strdup_printf ("%s (%d)", pp->name, n); }
    playlist_create (name);
    guint added = 0;
    for (guint j = 0; j < pp->paths->len; j++) { const char *p = g_ptr_array_index (pp->paths, j); if (find_by_path (p) && playlist_add (name, p)) added++; }
    status ("Imported playlist “%s” (%u tracks)", name, added);
    g_free (name);
  }
  g_clear_pointer (&pending_playlists, g_ptr_array_unref);
}

static void
on_scan_batch (GPtrArray *tracks, gpointer ud)
{
  (void) ud;
  g_list_store_splice (S.store, store_n (), 0, tracks->pdata, tracks->len);
  S.scan_found += tracks->len;
  if (S.scan_only) { g_printerr ("\rFound %u tracks…", S.scan_found); }
  else { char b[64]; g_snprintf (b, sizeof b, "Scanning… %u found", S.scan_found); status ("%s", b); rebuild_view (); }
}

static void
on_scan_done (guint failed, gboolean missing, gpointer ud)
{
  (void) ud;
  S.scanning = FALSE;
  if (S.scan_found) { save_library_now (); }
  finish_pending_playlists ();
  if (S.scan_only) {
    g_printerr ("\r%*s\r", 40, "");
    g_print ("Added %u new track%s", S.scan_found, S.scan_found == 1 ? "" : "s");
    if (failed) g_print (", %u file%s couldn't be read", failed, failed == 1 ? "" : "s");
    g_print (". Library: %u tracks.\n", store_n ());
    if (missing) g_print ("Some formats need extra GStreamer plugins (gst-plugins-good/bad/ugly, gst-libav).\n");
    g_main_loop_quit (S.loop);
    return;
  }
  rebuild_side (); rebuild_view ();
  if (S.scan_found) status ("Added %u %s", S.scan_found, S.scan_found == 1 ? "track" : "tracks");
  else if (failed && !S.scan_silent) status ("%u %s couldn’t be read", failed, failed == 1 ? "file" : "files");
  else if (!S.scan_silent && !S.play_after_scan) status ("No new music found");
  if (missing) status ("Some formats need extra GStreamer plugins: install gst-plugins-good/bad/ugly and gst-libav");
  if (S.play_after_scan) { ChTrack *t = find_by_path (S.play_after_scan); if (t) play_track (t, TRUE); g_clear_pointer (&S.play_after_scan, g_free); }
}

static void
scan_paths (GPtrArray *paths, gboolean silent)
{
  if (S.scanning) { g_ptr_array_unref (paths); status ("A scan is already running"); return; }
  for (guint i = paths->len; i > 0; i--) {
    const char *p = g_ptr_array_index (paths, i - 1);
    if (g_file_test (p, G_FILE_TEST_IS_REGULAR) && ch_is_playlist_file (p)) { import_playlist_file (p, paths); g_ptr_array_remove_index (paths, i - 1); }
  }
  GHashTable *known = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0, n = store_n (); i < n; i++) g_hash_table_add (known, g_strdup (store_at (i)->path));

  gsize nf = 0; char **folders = g_key_file_get_string_list (S.settings, "library", "folders", &nf, NULL);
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
  if (changed) { g_key_file_set_string_list (S.settings, "library", "folders", (const char *const *) fl->pdata, fl->len); settings_save (); }
  g_ptr_array_unref (fl); g_strfreev (folders);

  S.scanning = TRUE; S.scan_silent = silent; S.scan_found = 0;
  ch_scan_start (paths, known, on_scan_batch, on_scan_done, NULL);
}

static void
prune_missing (void)
{
  for (guint i = store_n (); i > 0; i--)
    if (!g_file_test (store_at (i - 1)->path, G_FILE_TEST_EXISTS)) g_list_store_remove (S.store, i - 1);
}

static gboolean
rescan_folders (gboolean silent)
{
  gsize n = 0; char **folders = g_key_file_get_string_list (S.settings, "library", "folders", &n, NULL);
  if (!n) { g_strfreev (folders); return FALSE; }
  prune_missing ();
  GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
  for (gsize i = 0; i < n; i++) g_ptr_array_add (paths, g_strdup (folders[i]));
  g_strfreev (folders);
  scan_paths (paths, silent);
  return TRUE;
}

/* ------------------------------------------------------------------ drawing */
static void
init_colors (void)
{
  if (!has_colors ()) return;
  start_color ();
  use_default_colors ();
  /* one theme: a single accent colour for everything that is "on" / playing / highlighted */
  init_pair (C_ACCENT, COLOR_CYAN, -1);
  init_pair (C_DIM, -1, -1);
  init_pair (C_SEL, COLOR_BLACK, COLOR_CYAN);
  init_pair (C_PLAY, COLOR_CYAN, -1);
  init_pair (C_STAR, COLOR_CYAN, -1);
  init_pair (C_WARN, COLOR_CYAN, -1);
  init_pair (C_BAR, COLOR_CYAN, -1);
}

static WINDOW *
make_overlay (int h, int w, const char *title)
{
  int rows, cols; getmaxyx (stdscr, rows, cols);
  h = MIN (h, rows - 2); w = MIN (w, cols - 2);
  WINDOW *win = newwin (h, w, (rows - h) / 2, (cols - w) / 2);
  werase (win); box (win, 0, 0);
  char *t = g_strdup_printf (" %s ", title);
  set_style (win, A_BOLD, C_ACCENT, NULL); mvwaddstr (win, 0, 2, t); set_style (win, A_NORMAL, 0, NULL);
  g_free (t);
  return win;
}

static void
draw_sidebar (int rows)
{
  int h = rows - 4;
  for (int r = 0; r < h; r++) {
    int idx = r + MAX (0, S.side_cur - h + 3 > 0 ? S.side_cur - h + 3 : 0);
    if (idx >= (int) S.side->len) break;
    SideItem *it = g_ptr_array_index (S.side, idx);
    int y = 1 + r;
    if (it->header) { put_text (stdscr, y, 0, S.side_w, it->label, A_BOLD, C_DIM, FALSE); continue; }
    gboolean active = idx == S.side_cur;
    char *txt = g_strdup_printf (" %s%s", active ? "● " : "  ", it->label);
    if (active && S.focus == F_SIDE) put_text (stdscr, y, 0, S.side_w, txt, A_BOLD, C_SEL, FALSE);
    else if (active) put_text (stdscr, y, 0, S.side_w, txt, A_BOLD, C_ACCENT, FALSE);
    else put_text (stdscr, y, 0, S.side_w, txt, A_NORMAL, 0, FALSE);
    g_free (txt);
  }
  for (int y = 1; y < rows - 3; y++) { set_style (stdscr, A_NORMAL, C_DIM, NULL); mvwaddstr (stdscr, y, S.side_w, "│"); }
  set_style (stdscr, A_NORMAL, 0, NULL);
}

static void
draw_list (int rows)
{
  int x = S.list_x, w = S.list_w, h = rows - 4;
  S.list_y0 = 2; S.list_h = h - 1;
  if (S.list_cur < S.list_top) S.list_top = S.list_cur;
  if (S.list_cur >= S.list_top + S.list_h) S.list_top = S.list_cur - S.list_h + 1;
  if (S.list_top < 0) S.list_top = 0;

  gboolean show_album = w >= 70, show_artist = w >= 48;
  int time_w = 7, mark_w = 3;
  int flex = w - mark_w - time_w - 1 - (show_artist ? 1 : 0) - (show_album ? 1 : 0);
  int title_w = show_album ? flex * 40 / 100 : show_artist ? flex * 55 / 100 : flex;
  int artist_w = show_artist ? (show_album ? flex * 28 / 100 : flex - title_w) : 0;
  int album_w = show_album ? flex - title_w - artist_w : 0;

  /* column header */
  char hdr[512]; int cx = x;
  put_text (stdscr, 1, cx, mark_w, "", A_NORMAL, 0, FALSE); cx += mark_w;
  g_snprintf (hdr, sizeof hdr, "Title%s", S.sort == SORT_TITLE ? (S.sort_rev ? " ▼" : " ▲") : "");
  put_text (stdscr, 1, cx, title_w, hdr, A_BOLD | A_UNDERLINE, 0, FALSE); cx += title_w + 1;
  if (show_artist) { g_snprintf (hdr, sizeof hdr, "Artist%s", S.sort == SORT_ARTIST ? (S.sort_rev ? " ▼" : " ▲") : ""); put_text (stdscr, 1, cx, artist_w, hdr, A_BOLD | A_UNDERLINE, 0, FALSE); cx += artist_w + 1; }
  if (show_album) { g_snprintf (hdr, sizeof hdr, "Album%s", S.sort == SORT_ALBUM ? (S.sort_rev ? " ▼" : " ▲") : ""); put_text (stdscr, 1, cx, album_w, hdr, A_BOLD | A_UNDERLINE, 0, FALSE); cx += album_w + 1; }
  g_snprintf (hdr, sizeof hdr, "Time%s", S.sort == SORT_TIME ? (S.sort_rev ? " ▼" : " ▲") : "");
  put_text (stdscr, 1, cx, time_w, hdr, A_BOLD | A_UNDERLINE, 0, TRUE);

  if (!S.view->len) {
    const char *m = store_n () ? "No tracks match." : "Your library is empty. Press  o  to add a music folder, or run: chordium-cli ~/Music";
    put_text (stdscr, 3, x, w, m, A_NORMAL, C_DIM, FALSE);
    return;
  }
  for (int r = 0; r < S.list_h; r++) {
    int idx = S.list_top + r;
    if (idx >= (int) S.view->len) break;
    ChTrack *t = g_ptr_array_index (S.view, idx);
    int y = S.list_y0 + r; cx = x;
    gboolean sel = idx == S.list_cur;
    attr_t attr = A_NORMAL; int pair = 0;
    if (sel && S.focus == F_LIST) { attr = A_BOLD; pair = C_SEL; }
    else if (t->playing) { attr = A_BOLD; pair = C_PLAY; }
    else if (sel) { attr = A_BOLD | A_UNDERLINE; }
    if (sel && S.focus == F_LIST) put_text (stdscr, y, x, w, "", attr, pair, FALSE);   /* paint full row */
    const char *mark = t->playing ? (ch_player_is_playing (S.player) ? "▶" : "⏸") : t->favorite ? "★" : note_seq[idx % G_N_ELEMENTS (note_seq)];
    put_text (stdscr, y, cx, mark_w, mark, attr, (pair == C_SEL) ? pair : (t->playing ? C_PLAY : C_STAR), FALSE); cx += mark_w;
    put_text (stdscr, y, cx, title_w, t->title, attr, pair, FALSE); cx += title_w + 1;
    if (show_artist) { put_text (stdscr, y, cx, artist_w, t->artist, attr, pair, FALSE); cx += artist_w + 1; }
    if (show_album) { put_text (stdscr, y, cx, album_w, t->album, attr, pair, FALSE); cx += album_w + 1; }
    char *tm = fmt_time (t->duration);
    put_text (stdscr, y, cx, time_w, tm, attr, pair, TRUE);
    g_free (tm);
  }
  if ((int) S.view->len > S.list_h) {   /* scrollbar */
    int th = MAX (1, S.list_h * S.list_h / (int) S.view->len);
    int ty = S.list_y0 + (S.list_h - th) * S.list_top / MAX (1, (int) S.view->len - S.list_h);
    for (int i = 0; i < th; i++) { set_style (stdscr, A_NORMAL, C_DIM, NULL); mvwaddstr (stdscr, ty + i, x + w - 1, "┃"); }
    set_style (stdscr, A_NORMAL, 0, NULL);
  }
}

static void
draw_lyrics (int x, int w, int rows)
{
  int h = rows - 4;
  for (int y = 1; y < rows - 3; y++) { set_style (stdscr, A_NORMAL, C_DIM, NULL); mvwaddstr (stdscr, y, x - 1, "│"); }
  set_style (stdscr, A_NORMAL, 0, NULL);
  put_text (stdscr, 1, x + 1, w - 2, "Lyrics", A_BOLD | A_UNDERLINE, 0, FALSE);
  if (!S.current) { put_text (stdscr, 3, x + 1, w - 2, "Nothing playing", A_NORMAL, C_DIM, FALSE); return; }
  if (!S.lyrics) { put_text (stdscr, 3, x + 1, w - 2, "No lyrics found.", A_NORMAL, C_DIM, FALSE); put_text (stdscr, 4, x + 1, w - 2, "Put song.lrc next to song.mp3", A_NORMAL, C_DIM, FALSE); return; }
  int idx = ch_lyrics_index_at (S.lyrics, S.pos > 0 ? S.pos / GST_MSECOND : 0);
  int rowsn = h - 2, first = S.lyrics->synced ? idx - rowsn / 2 : 0;
  for (int r = 0; r < rowsn; r++) {
    int li = first + r;
    if (li < 0 || li >= (int) S.lyrics->lines->len) continue;
    ChLyricLine *ln = &g_array_index (S.lyrics->lines, ChLyricLine, li);
    gboolean cur = S.lyrics->synced && li == idx;
    put_text (stdscr, 3 + r, x + 1, w - 2, ln->text, cur ? A_BOLD : A_NORMAL, cur ? C_ACCENT : (S.lyrics->synced ? C_DIM : 0), FALSE);
  }
}

static void
draw_player (int rows, int cols)
{
  gboolean playing = S.player && ch_player_is_playing (S.player);
  /* now playing line */
  char *np;
  if (S.current) np = g_strdup_printf ("%s %s — %s  ·  %s", playing ? "▶" : "⏸", S.current->title, S.current->artist, S.current->album);
  else np = g_strdup ("  Nothing playing");
  char ind[200] = "";
  g_strlcat (ind, S.shuffle ? "⤮ shuffle  " : "", sizeof ind);
  if (S.repeat != REPEAT_OFF) g_strlcat (ind, S.repeat == REPEAT_ONE ? "⟲ one  " : "⟲ all  ", sizeof ind);
  if (S.queue->length) { char q[32]; g_snprintf (q, sizeof q, "queue %u  ", S.queue->length); g_strlcat (ind, q, sizeof ind); }
  if (S.sleep_idx) g_strlcat (ind, S.sleep_eot ? "💤 end of track  " : "💤 on  ", sizeof ind);
  char v[48]; g_snprintf (v, sizeof v, S.muted ? "muted  " : "vol %d%%  ", (int) round (S.volume * 100)); g_strlcat (ind, v, sizeof ind);
  if (fabs (S.speed - 1.0) > 0.001) { g_snprintf (v, sizeof v, "%.2f×  ", S.speed); g_strlcat (ind, v, sizeof ind); }
  if (S.eq_enabled && eq_preset_index () != 0) g_strlcat (ind, "EQ  ", sizeof ind);
  int iw = MIN (str_cols (ind), cols / 2);
  put_text (stdscr, rows - 3, 0, cols - iw - 1, np, A_BOLD, playing ? C_PLAY : 0, FALSE);
  put_text (stdscr, rows - 3, cols - iw, iw, ind, A_NORMAL, C_DIM, TRUE);
  g_free (np);

  /* progress */
  char *tp = fmt_time (S.pos > 0 ? S.pos : 0), *td = fmt_time (S.dur > 0 ? S.dur : 0);
  put_text (stdscr, rows - 2, 0, 7, tp, A_NORMAL, 0, TRUE);
  put_text (stdscr, rows - 2, cols - 7, 7, td, A_NORMAL, 0, FALSE);
  g_free (tp); g_free (td);
  S.bar_y = rows - 2; S.bar_x0 = 8; S.bar_x1 = cols - 9;
  int bw = S.bar_x1 - S.bar_x0 + 1;
  if (bw > 4) {
    int filled = (S.dur > 0 && S.pos > 0) ? (int) ((double) S.pos / S.dur * (bw - 1)) : 0;
    for (int i = 0; i < bw; i++) {
      set_style (stdscr, i <= filled ? A_BOLD : A_NORMAL, i <= filled ? C_BAR : C_DIM, NULL);
      mvwaddstr (stdscr, rows - 2, S.bar_x0 + i, i == filled && S.dur > 0 ? "●" : (i < filled ? "━" : "─"));
    }
    set_style (stdscr, A_NORMAL, 0, NULL);
  }

  /* status / hint / input line */
  int y = rows - 1;
  if (S.mode == MODE_SEARCH || S.mode == MODE_PROMPT) {
    char *line = g_strdup_printf ("%s%s", S.mode == MODE_SEARCH ? "/" : S.prompt_title, S.mode == MODE_SEARCH ? S.search : S.prompt);
    put_text (stdscr, y, 0, cols, line, A_BOLD, C_ACCENT, FALSE);
    wmove (stdscr, y, MIN (cols - 1, str_cols (line)));
    g_free (line);
  } else if (S.status[0] && g_get_monotonic_time () < S.status_until) {
    put_text (stdscr, y, 0, cols, S.status, A_BOLD, C_WARN, FALSE);
  } else if (S.mode == MODE_CONFIRM) {
    put_text (stdscr, y, 0, cols, S.confirm_msg, A_BOLD, C_WARN, FALSE);
  } else {
    put_text (stdscr, y, 0, cols, " space play/pause · n/p next/prev · ←/→ seek · / search · o add music · e equalizer · ? help · q quit", A_NORMAL, C_DIM, FALSE);
  }
}

static void
draw_overlays (void)
{
  int rows, cols; getmaxyx (stdscr, rows, cols);
  (void) rows;
  if (S.mode == MODE_EQ) {
    WINDOW *w = make_overlay (N_BANDS + 8, 58, "Equalizer");
    int pi = eq_preset_index ();
    char *l1 = g_strdup_printf ("Status: %s    Preset: %s", S.eq_enabled ? "ON" : "OFF", eq_names[pi]);
    put_text (w, 1, 2, 54, l1, A_BOLD, 0, FALSE); g_free (l1);
    for (int i = 0; i < N_BANDS; i++) {
      gboolean cur = i == S.eq_cur;
      char *lab = g_strdup_printf ("%5s Hz", eq_freq[i]);
      put_text (w, 3 + i, 2, 9, lab, cur ? A_BOLD : A_NORMAL, cur ? C_ACCENT : 0, FALSE); g_free (lab);
      int sw = 30, pos = (int) round ((S.eq_gain[i] + 12.0) / 24.0 * (sw - 1));
      GString *bar = g_string_new (NULL);
      for (int k = 0; k < sw; k++) g_string_append (bar, k == pos ? "●" : k == (sw - 1) / 2 ? "┼" : "─");
      put_text (w, 3 + i, 12, sw, bar->str, cur ? A_BOLD : A_NORMAL, cur ? C_ACCENT : C_DIM, FALSE);
      g_string_free (bar, TRUE);
      char *db = g_strdup_printf ("%+.1f dB", S.eq_gain[i]);
      put_text (w, 3 + i, 44, 10, db, cur ? A_BOLD : A_NORMAL, 0, TRUE); g_free (db);
    }
    put_text (w, N_BANDS + 4, 2, 54, "↑/↓ band   ←/→ ±0.5 dB (Shift ±2)   p/P preset", A_NORMAL, C_DIM, FALSE);
    put_text (w, N_BANDS + 5, 2, 54, "space on/off   0 flat   Esc close", A_NORMAL, C_DIM, FALSE);
    wnoutrefresh (stdscr); wnoutrefresh (w); delwin (w);
  } else if (S.mode == MODE_HELP) {
    static const char *help[] = {
      "PLAYBACK", "space  play / pause", "n / p  next / previous", "← / →  seek ∓5 s  (Shift ∓30 s)", "+ / -  volume    m  mute",
      "s  shuffle    r  repeat", "[ / ]  speed   Backspace reset speed", "t  sleep timer    e  equalizer",
      "BROWSE", "↑ ↓ / j k  move    g / G  top / bottom", "Enter  play    Tab  switch pane", "1-4  Songs / Favs / Recent / Played",
      "/  search    Esc  clear    S  sort    z  reverse", "l  lyrics    b  sidebar    i  track info",
      "LIBRARY", "o  add folder / file / playlist (Tab completes)", "R  rescan    f  favorite    F  favorite playing",
      "a  add to queue    A  play next    c  clear queue", "P  add to playlist    N  new playlist",
      "x  remove from playlist    X  remove from library", "D  delete playlist (sidebar)", "mouse: click, double-click, wheel, seek bar",
      "?  this help      q  quit" };
    int n = G_N_ELEMENTS (help);
    gboolean two = cols >= 96;
    int colw = two ? 46 : 58, per = two ? (n + 1) / 2 : n;
    int h = per + 3, w = two ? colw * 2 + 5 : colw + 4;
    WINDOW *win = make_overlay (h, w, "Chordium-cli — shortcuts");
    int maxr = h - 3;
    for (int i = 0; i < n; i++) {
      int c = two ? i / per : 0, r = two ? i % per : i;
      if (r >= maxr) continue;   /* tiny terminals: show what fits */
      gboolean head = g_ascii_isupper (help[i][0]) && g_ascii_isupper (help[i][1]);
      put_text (win, 1 + r, 2 + c * (colw + 1), colw, help[i], head ? A_BOLD : A_NORMAL, head ? C_ACCENT : 0, FALSE);
    }
    put_text (win, h - 2, 2, 30, "press any key", A_NORMAL, C_DIM, FALSE);
    wnoutrefresh (stdscr); wnoutrefresh (win); delwin (win);
  } else if (S.mode == MODE_INFO) {
    ChTrack *t = sel_track ();
    if (t) {
      WINDOW *w = make_overlay (11, MIN (cols - 4, 78), "Track info");
      char *dur = fmt_time (t->duration);
      char *l[8];
      l[0] = g_strdup_printf ("Title   %s", t->title); l[1] = g_strdup_printf ("Artist  %s", t->artist);
      l[2] = g_strdup_printf ("Album   %s", t->album); l[3] = g_strdup_printf ("Genre   %s", *t->genre ? t->genre : "—");
      l[4] = g_strdup_printf ("Year    %u    Track %u    Time %s    Plays %u", t->year, t->track_no, dur, t->play_count);
      l[5] = g_strdup_printf ("Path    %s", t->path); l[6] = NULL;
      for (int i = 0; l[i]; i++) { put_text (w, 1 + i, 2, MIN (cols - 8, 74), l[i], A_NORMAL, 0, FALSE); g_free (l[i]); }
      g_free (dur);
      put_text (w, 9, 2, 40, "press any key", A_NORMAL, C_DIM, FALSE);
      wnoutrefresh (stdscr); wnoutrefresh (w); delwin (w);
    }
  } else if (S.mode == MODE_PICK) {
    gsize n = 0; char **names = g_key_file_get_groups (S.playlists, &n);
    WINDOW *w = make_overlay (MIN ((int) n + 5, 18), 44, "Add to playlist");
    int maxrows = MIN ((int) n + 1, 12);
    int first = MAX (0, S.pick_cur - maxrows + 1);
    for (int r = 0; r < maxrows; r++) {
      int i = first + r; if (i > (int) n) break;
      const char *label = i < (int) n ? names[i] : "＋ New playlist…";
      put_text (w, 1 + r, 2, 38, label, i == S.pick_cur ? A_BOLD : A_NORMAL, i == S.pick_cur ? C_SEL : 0, FALSE);
    }
    put_text (w, maxrows + 2, 2, 38, "Enter choose · Esc cancel", A_NORMAL, C_DIM, FALSE);
    g_strfreev (names);
    wnoutrefresh (stdscr); wnoutrefresh (w); delwin (w);
  }
}

static void
draw (void)
{
  if (!S.tui) return;
  int rows, cols; getmaxyx (stdscr, rows, cols);
  werase (stdscr);
  if (rows < 8 || cols < 30) { mvaddstr (0, 0, "Terminal too small"); wrefresh (stdscr); return; }

  /* header */
  char *vname = NULL;
  switch (S.kind) {
  case V_ALL: vname = g_strdup ("Songs"); break; case V_FAV: vname = g_strdup ("Favorites"); break;
  case V_RECENT: vname = g_strdup ("Recently Added"); break; case V_PLAYED: vname = g_strdup ("Most Played"); break;
  case V_PLAYLIST: vname = g_strdup_printf ("Playlist: %s", S.kind_value); break;
  default: vname = g_strdup (S.kind_value); break;
  }
  char *head = g_strdup_printf (" ♪ Chordium   %s · %u %s%s%s", vname, S.view->len, S.view->len == 1 ? "song" : "songs",
                                S.search[0] ? "   🔍 " : "", S.search);
  char *right = g_strdup_printf ("sort: %s %s ", sort_names[S.sort], S.sort_rev ? "▼" : "▲");
  put_text (stdscr, 0, 0, cols, head, A_BOLD, C_SEL, FALSE);
  int rw = str_cols (right);
  put_text (stdscr, 0, cols - rw, rw, right, A_BOLD, C_SEL, TRUE);
  g_free (vname); g_free (head); g_free (right);

  S.side_w = (S.show_side && cols >= 64) ? 24 : 0;
  int lyr_w = (S.show_lyrics && cols >= 100) ? 38 : 0;
  S.list_x = S.side_w ? S.side_w + 1 : 0;
  S.list_w = cols - S.list_x - (lyr_w ? lyr_w + 1 : 0);
  if (S.side_w) draw_sidebar (rows);
  draw_list (rows);
  if (lyr_w) draw_lyrics (cols - lyr_w, lyr_w, rows);
  draw_player (rows, cols);

  curs_set (S.mode == MODE_SEARCH || S.mode == MODE_PROMPT ? 1 : 0);
  wnoutrefresh (stdscr);
  draw_overlays ();
  doupdate ();
}

/* ------------------------------------------------------------------ input */
static void
text_append (char *buf, size_t cap, gunichar c)
{
  char u[8]; int n = g_unichar_to_utf8 (c, u); u[n] = 0;
  if (strlen (buf) + n < cap) strcat (buf, u);
}

static void
text_backspace (char *buf)
{
  size_t len = strlen (buf);
  if (!len) return;
  char *p = g_utf8_find_prev_char (buf, buf + len);
  if (p) *p = 0;
}

static void
complete_path (char *buf, size_t cap)
{
  const char *slash = strrchr (buf, '/');
  char *typed_dir = slash ? g_strndup (buf, slash - buf + 1) : g_strdup ("");
  char *prefix = g_strdup (slash ? slash + 1 : buf);
  char *dir_x = expand_home (*typed_dir ? typed_dir : "./");
  GDir *d = g_dir_open (dir_x, 0, NULL);
  if (!d) goto out;
  GPtrArray *m = g_ptr_array_new_with_free_func (g_free);
  const char *nm;
  while ((nm = g_dir_read_name (d))) {
    if (nm[0] == '.' && prefix[0] != '.') continue;
    if (g_str_has_prefix (nm, prefix)) g_ptr_array_add (m, g_strdup (nm));
  }
  g_dir_close (d);
  if (m->len) {
    char *common = g_strdup (g_ptr_array_index (m, 0));
    for (guint i = 1; i < m->len; i++) {
      const char *o = g_ptr_array_index (m, i); size_t k = 0;
      while (common[k] && o[k] && common[k] == o[k]) k++;
      common[k] = 0;
    }
    char *full = g_strconcat (typed_dir, common, NULL);
    if (m->len == 1) {
      char *chk = g_build_filename (dir_x, common, NULL);
      if (g_file_test (chk, G_FILE_TEST_IS_DIR)) { char *f2 = g_strconcat (full, "/", NULL); g_free (full); full = f2; }
      g_free (chk);
    } else status ("%u matches", m->len);
    g_strlcpy (buf, full, cap);
    g_free (full); g_free (common);
  }
  g_ptr_array_unref (m);
out:
  g_free (typed_dir); g_free (prefix); g_free (dir_x);
}

static void
run_prompt (void)
{
  char *text = g_strstrip (g_strdup (S.prompt));
  PromptAction act = S.prompt_action;
  S.mode = MODE_NORMAL;
  if (*text) {
    if (act == P_ADD_PATH) {
      char *p = expand_home (text);
      char *abs = g_canonicalize_filename (p, NULL);
      g_free (p);
      if (!g_file_test (abs, G_FILE_TEST_EXISTS)) status ("Not found: %s", text);
      else { GPtrArray *paths = g_ptr_array_new_with_free_func (g_free); g_ptr_array_add (paths, abs); abs = NULL; scan_paths (paths, FALSE); }
      g_free (abs);
    } else {
      char *name = sanitize_name (text);
      if (!*name) { g_free (name); g_free (text); return; }
      if (g_key_file_has_group (S.playlists, name)) status ("Playlist “%s” already exists", name);
      else {
        playlist_create (name);
        if (act == P_NEW_PLAYLIST_ADD && S.prompt_path) playlist_add (name, S.prompt_path);
        status ("Created playlist “%s”", name);
        rebuild_side ();
      }
      g_free (name);
    }
  }
  g_clear_pointer (&S.prompt_path, g_free);
  g_free (text);
}

static void
start_prompt (const char *title, PromptAction act, const char *initial)
{
  S.mode = MODE_PROMPT; S.prompt_title = title; S.prompt_action = act;
  g_strlcpy (S.prompt, initial ? initial : "", sizeof S.prompt);
  S.prompt_fresh = TRUE;   /* a leading "/" or "~" typed now replaces the suggestion */
}

static void
ask_confirm (ConfirmAction a, const char *arg, const char *msg)
{
  S.mode = MODE_CONFIRM; S.confirm_act = a;
  g_free (S.confirm_arg); S.confirm_arg = g_strdup (arg);
  g_snprintf (S.confirm_msg, sizeof S.confirm_msg, " %s  (y/n)", msg);
}

static void
do_confirm_yes (void)
{
  S.mode = MODE_NORMAL;
  if (S.confirm_act == CF_DEL_PLAYLIST && S.confirm_arg) {
    g_key_file_remove_group (S.playlists, S.confirm_arg, NULL); playlists_save ();
    if (S.kind == V_PLAYLIST && !g_strcmp0 (S.kind_value, S.confirm_arg)) set_view (V_ALL, NULL);
    rebuild_side (); status ("Playlist deleted");
  } else if (S.confirm_act == CF_REMOVE_LIB) {
    ChTrack *t = sel_track ();
    if (!t) return;
    g_object_ref (t);
    for (guint i = 0, n = store_n (); i < n; i++) if (store_at (i) == t) { g_list_store_remove (S.store, i); break; }
    g_object_unref (t);
    save_library_now (); rebuild_side (); rebuild_view (); status ("Removed from library");
  }
}

static void
list_move (int d)
{
  int n = (int) S.view->len;
  if (!n) return;
  int t = S.list_cur + d;
  if (d == 1 && t >= n) t = 0;            /* past the last song: back to the first */
  else if (d == -1 && t < 0) t = n - 1;   /* above the first song: to the last */
  S.list_cur = CLAMP (t, 0, n - 1);
}

static void
toggle_fav (ChTrack *t)
{
  if (!t) return;
  t->favorite = !t->favorite;
  save_soon ();
  status (t->favorite ? "★ Added to Favorites" : "Removed from Favorites");
  if (S.kind == V_FAV) rebuild_view ();
}

static void
handle_pick (int code, gboolean fn)
{
  gsize n = 0; char **names = g_key_file_get_groups (S.playlists, &n);
  if (fn && code == KEY_UP) S.pick_cur = MAX (0, S.pick_cur - 1);
  else if (fn && code == KEY_DOWN) S.pick_cur = MIN ((int) n, S.pick_cur + 1);
  else if (code == 27 && !fn) { S.mode = MODE_NORMAL; g_clear_object (&S.pick_track); }
  else if ((!fn && (code == '\n' || code == '\r')) || (fn && code == KEY_ENTER)) {
    if (S.pick_cur < (int) n && S.pick_track) {
      status (playlist_add (names[S.pick_cur], S.pick_track->path) ? "Added to “%s”" : "Already in “%s”", names[S.pick_cur]);
      if (S.kind == V_PLAYLIST) { g_clear_pointer (&S.pl_set, g_hash_table_unref); S.pl_set = playlist_set (S.kind_value); rebuild_view (); }
      S.mode = MODE_NORMAL;
    } else if (S.pick_track) {
      g_free (S.prompt_path); S.prompt_path = g_strdup (S.pick_track->path);
      start_prompt ("New playlist name: ", P_NEW_PLAYLIST_ADD, "");
    }
    g_clear_object (&S.pick_track);
  }
  g_strfreev (names);
}

static void
handle_eq (int code, gboolean fn)
{
  double step = 0.5;
  if (fn) {
    switch (code) {
    case KEY_UP: S.eq_cur = MAX (0, S.eq_cur - 1); break;
    case KEY_DOWN: S.eq_cur = MIN (N_BANDS - 1, S.eq_cur + 1); break;
    case KEY_SLEFT: step = 2.0; G_GNUC_FALLTHROUGH;
    case KEY_LEFT: S.eq_gain[S.eq_cur] = MAX (-12, S.eq_gain[S.eq_cur] - step); eq_apply (); settings_save (); break;
    case KEY_SRIGHT: step = 2.0; G_GNUC_FALLTHROUGH;
    case KEY_RIGHT: S.eq_gain[S.eq_cur] = MIN (12, S.eq_gain[S.eq_cur] + step); eq_apply (); settings_save (); break;
    default: break;
    }
    return;
  }
  switch (code) {
  case 27: case 'q': case 'e': S.mode = MODE_NORMAL; break;
  case ' ': S.eq_enabled = !S.eq_enabled; eq_apply (); settings_save (); break;
  case 'p': { int c = eq_preset_index (); eq_set_preset (c >= N_PRESETS ? 0 : c + 1); break; }
  case 'P': { int c = eq_preset_index (); eq_set_preset (c >= N_PRESETS ? N_PRESETS - 1 : c - 1); break; }
  case '0': case 'f': eq_set_preset (0); break;
  case 'j': S.eq_cur = MIN (N_BANDS - 1, S.eq_cur + 1); break;
  case 'k': S.eq_cur = MAX (0, S.eq_cur - 1); break;
  default: break;
  }
}

static void
open_pick (ChTrack *t)
{
  if (!t) return;
  g_clear_object (&S.pick_track);
  S.pick_track = g_object_ref (t); S.pick_cur = 0; S.mode = MODE_PICK;
}

static void
handle_mouse (void)
{
  MEVENT ev;
  if (getmouse (&ev) != OK) return;
  if (S.mode != MODE_NORMAL) return;
#ifdef BUTTON5_PRESSED
  if (ev.bstate & BUTTON5_PRESSED) { if (ev.x >= S.list_x) list_move (3); else side_move (1); return; }
#endif
  if (ev.bstate & BUTTON4_PRESSED) { if (ev.x >= S.list_x) list_move (-3); else side_move (-1); return; }
  gboolean click = ev.bstate & (BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED | BUTTON1_PRESSED);
  if (!click) return;
  if (ev.y == S.bar_y && ev.x >= S.bar_x0 && ev.x <= S.bar_x1 && S.dur > 0) {
    double f = (double) (ev.x - S.bar_x0) / MAX (1, S.bar_x1 - S.bar_x0);
    ch_player_seek (S.player, (gint64) (f * S.dur));
    return;
  }
  if (S.side_w && ev.x < S.side_w && ev.y >= 1) {
    int h = LINES - 4;
    int base = MAX (0, S.side_cur - h + 3 > 0 ? S.side_cur - h + 3 : 0);
    S.focus = F_SIDE;
    side_activate (base + ev.y - 1);
    return;
  }
  if (ev.x >= S.list_x && ev.y >= S.list_y0 && ev.y < S.list_y0 + S.list_h) {
    int idx = S.list_top + ev.y - S.list_y0;
    if (idx < (int) S.view->len) {
      S.focus = F_LIST; S.list_cur = idx;
      if (ev.bstate & BUTTON1_DOUBLE_CLICKED) play_track (g_ptr_array_index (S.view, idx), TRUE);
    }
  }
}

static void
handle_key (int code, gboolean fn, gunichar wc)
{
  /* text-entry modes */
  if (S.mode == MODE_SEARCH) {
    if (fn && code == KEY_BACKSPACE) { text_backspace (S.search); rebuild_view (); }
    else if (fn && (code == KEY_ENTER)) S.mode = MODE_NORMAL;
    else if (fn && code == KEY_RESIZE) {}
    else if (!fn && (code == '\n' || code == '\r')) { S.mode = MODE_NORMAL; }
    else if (!fn && code == 27) { S.search[0] = 0; S.mode = MODE_NORMAL; rebuild_view (); }
    else if (!fn && (code == 127 || code == 8)) { text_backspace (S.search); rebuild_view (); }
    else if (!fn && code == 21) { S.search[0] = 0; rebuild_view (); }
    else if (fn && (code == KEY_UP || code == KEY_DOWN)) { list_move (code == KEY_UP ? -1 : 1); }
    else if (!fn && code >= 32) { text_append (S.search, sizeof S.search, wc); S.list_top = 0; rebuild_view (); }
    return;
  }
  if (S.mode == MODE_PROMPT) {
    if ((fn && code == KEY_ENTER) || (!fn && (code == '\n' || code == '\r'))) run_prompt ();
    else if (!fn && code == 27) { S.mode = MODE_NORMAL; g_clear_pointer (&S.prompt_path, g_free); }
    else if ((fn && code == KEY_BACKSPACE) || (!fn && (code == 127 || code == 8))) text_backspace (S.prompt);
    else if (!fn && code == 21) S.prompt[0] = 0;
    else if (!fn && code == 9 && S.prompt_action == P_ADD_PATH) complete_path (S.prompt, sizeof S.prompt);
    else if (!fn && code >= 32) {
      if (S.prompt_fresh && S.prompt_action == P_ADD_PATH && (wc == '/' || wc == '~')) S.prompt[0] = 0;
      text_append (S.prompt, sizeof S.prompt, wc);
    }
    if (!(fn == FALSE && code == 9)) S.prompt_fresh = FALSE;
    return;
  }
  if (S.mode == MODE_PICK) { handle_pick (code, fn); return; }
  if (S.mode == MODE_EQ) { handle_eq (code, fn); return; }
  if (S.mode == MODE_CONFIRM) { if (!fn && (code == 'y' || code == 'Y')) do_confirm_yes (); else S.mode = MODE_NORMAL; return; }
  if (S.mode == MODE_HELP || S.mode == MODE_INFO) { S.mode = MODE_NORMAL; return; }

  /* normal mode */
  if (fn) {
    switch (code) {
    case KEY_MOUSE: handle_mouse (); break;
    case KEY_UP: if (S.focus == F_SIDE) side_move (-1); else list_move (-1); break;
    case KEY_DOWN: if (S.focus == F_SIDE) side_move (1); else list_move (1); break;
    case KEY_PPAGE: list_move (-MAX (1, S.list_h - 1)); break;
    case KEY_NPAGE: list_move (MAX (1, S.list_h - 1)); break;
    case KEY_HOME: S.list_cur = 0; break;
    case KEY_END: if (S.view->len) S.list_cur = S.view->len - 1; break;
    case KEY_LEFT: do_seek (-5 * GST_SECOND); break;
    case KEY_RIGHT: do_seek (5 * GST_SECOND); break;
    case KEY_SLEFT: do_seek (-30 * GST_SECOND); break;
    case KEY_SRIGHT: do_seek (30 * GST_SECOND); break;
    case KEY_BACKSPACE: set_speed (1.0); break;
    case KEY_BTAB: S.focus = S.focus == F_LIST && S.side_w ? F_SIDE : F_LIST; break;
    case KEY_F (1): S.mode = MODE_HELP; break;
    case KEY_ENTER: goto enter;
    default: break;
    }
    return;
  }
  switch (code) {
  case 'q': g_main_loop_quit (S.loop); break;
  case 'Q': g_main_loop_quit (S.loop); break;
  case ' ': do_toggle (); break;
  case 'n': do_next (); break;
  case 'p': do_prev (); break;
  case 'j': if (S.focus == F_SIDE) side_move (1); else list_move (1); break;
  case 'k': if (S.focus == F_SIDE) side_move (-1); else list_move (-1); break;
  case 'g': S.list_cur = 0; break;
  case 'G': if (S.view->len) S.list_cur = S.view->len - 1; break;
  case 9: S.focus = (S.focus == F_LIST && S.side_w) ? F_SIDE : F_LIST; break;
  case 127: case 8: set_speed (1.0); break;
  case '\n': case '\r':
  enter:
    if (S.focus == F_SIDE) { S.focus = F_LIST; }
    else { ChTrack *t = sel_track (); if (t) play_track (t, TRUE); }
    break;
  case '+': case '=': set_volume (S.volume + 0.05, TRUE); break;
  case '-': case '_': set_volume (S.volume - 0.05, TRUE); break;
  case 'm': S.muted = !S.muted; ch_player_set_mute (S.player, S.muted); mpris_push (); settings_save (); status (S.muted ? "Muted" : "Unmuted"); break;
  case '[': set_speed (S.speed - 0.05); break;
  case ']': set_speed (S.speed + 0.05); break;
  case 's': S.shuffle = !S.shuffle; refresh_next (); mpris_push (); settings_save (); status (S.shuffle ? "Shuffle on" : "Shuffle off"); break;
  case 'r': S.repeat = (S.repeat + 1) % 3; refresh_next (); mpris_push (); settings_save ();
            status (S.repeat == REPEAT_OFF ? "Repeat off" : S.repeat == REPEAT_ALL ? "Repeat all" : "Repeat one"); break;
  case '/': S.mode = MODE_SEARCH; S.focus = F_LIST; break;
  case 27: if (S.search[0]) { S.search[0] = 0; rebuild_view (); } break;
  case 'S': S.sort = (S.sort + 1) % N_SORT; rebuild_view (); settings_save (); status ("Sorted by %s", sort_names[S.sort]); break;
  case 'z': S.sort_rev = !S.sort_rev; rebuild_view (); settings_save (); break;
  case 'l': S.show_lyrics = !S.show_lyrics; settings_save (); if (S.show_lyrics && COLS < 100) status ("Widen the terminal to at least 100 columns to see lyrics"); break;
  case 'b': S.show_side = !S.show_side; if (!S.show_side) S.focus = F_LIST; settings_save (); break;
  case 'i': if (sel_track ()) S.mode = MODE_INFO; break;
  case '?': S.mode = MODE_HELP; break;
  case 'e': S.mode = MODE_EQ; break;
  case 't': cycle_sleep (); break;
  case 'o': start_prompt ("Add folder, file or playlist: ", P_ADD_PATH, "~/"); break;
  case 'R': if (!rescan_folders (FALSE)) status ("Add a music folder first (o)"); break;
  case 'f': toggle_fav (sel_track ()); break;
  case 'F': toggle_fav (S.current); break;
  case 'a': { ChTrack *t = sel_track (); if (t) { g_queue_push_tail (S.queue, g_object_ref (t)); refresh_next (); status ("Queued “%s” (%u waiting)", t->title, S.queue->length); } break; }
  case 'A': { ChTrack *t = sel_track (); if (t) { g_queue_push_head (S.queue, g_object_ref (t)); refresh_next (); status ("“%s” plays next", t->title); } break; }
  case 'c': g_queue_clear_full (S.queue, g_object_unref); refresh_next (); status ("Queue cleared"); break;
  case 'P': open_pick (sel_track ()); break;
  case 'N': start_prompt ("New playlist name: ", P_NEW_PLAYLIST, ""); break;
  case 'x': { ChTrack *t = sel_track (); if (t && S.kind == V_PLAYLIST) { playlist_remove_track (S.kind_value, t->path); g_clear_pointer (&S.pl_set, g_hash_table_unref); S.pl_set = playlist_set (S.kind_value); rebuild_view (); status ("Removed from playlist"); } break; }
  case 'X': { ChTrack *t = sel_track (); if (t) { char *m = g_strdup_printf ("Remove “%s” from the library?", t->title); ask_confirm (CF_REMOVE_LIB, NULL, m); g_free (m); } break; }
  case 'D': if (S.kind == V_PLAYLIST) { char *m = g_strdup_printf ("Delete playlist “%s”?", S.kind_value); ask_confirm (CF_DEL_PLAYLIST, S.kind_value, m); g_free (m); } else status ("Select a playlist in the sidebar first"); break;
  case '1': S.focus = F_LIST; side_activate (0); break;
  case '2': S.focus = F_LIST; side_activate (1); break;
  case '3': S.focus = F_LIST; side_activate (2); break;
  case '4': S.focus = F_LIST; side_activate (3); break;
  case 12: clearok (curscr, TRUE); break;
  default: break;
  }
}

static gboolean
stdin_cb (gint fd, GIOCondition cond, gpointer d)
{
  (void) fd; (void) cond; (void) d;
  wint_t wc;
  int r;
  while ((r = get_wch (&wc)) != ERR) {
    gboolean fn = (r == KEY_CODE_YES);
    handle_key ((int) wc, fn, (gunichar) wc);
    if (!g_main_loop_is_running (S.loop)) return G_SOURCE_REMOVE;
  }
  draw ();
  return G_SOURCE_CONTINUE;
}

static gboolean
tick_cb (gpointer d)
{
  (void) d;
  S.pos = -1; S.dur = 0;
  if (S.current && ch_player_is_loaded (S.player)) {
    S.pos = ch_player_get_position (S.player);
    S.dur = ch_player_get_duration (S.player);
    if (S.dur <= 0) S.dur = S.current->duration;
    if (S.dur > 0 && S.current->duration <= 0) S.current->duration = S.dur;
    if (S.pos >= 0 && !S.current->counted && S.pos > MIN (30 * GST_SECOND, S.dur > 0 ? S.dur / 2 : 30 * GST_SECOND)) {
      S.current->counted = TRUE; S.current->play_count++; save_soon ();
    }
  } else if (S.current) {
    S.dur = S.current->duration;
  }
  draw ();
  return G_SOURCE_CONTINUE;
}

static gboolean quit_cb (gpointer d) { (void) d; g_main_loop_quit (S.loop); return G_SOURCE_REMOVE; }

/* MPRIS handlers */
static void mp_noop (gpointer d) { (void) d; }
static void mp_quit (gpointer d) { (void) d; g_main_loop_quit (S.loop); }
static void mp_play (gpointer d) { (void) d; if (!ch_player_is_playing (S.player)) do_toggle (); }
static void mp_pause (gpointer d) { (void) d; ch_player_pause (S.player); }
static void mp_play_pause (gpointer d) { (void) d; do_toggle (); }
static void mp_stop (gpointer d) { (void) d; ch_player_stop (S.player); }
static void mp_next (gpointer d) { (void) d; do_next (); }
static void mp_prev (gpointer d) { (void) d; do_prev (); }
static void mp_seek (gpointer d, gint64 off) { (void) d; do_seek (off * 1000); }
static void mp_set_pos (gpointer d, gint64 pos) { (void) d; ch_player_seek (S.player, pos * 1000); }
static void mp_set_vol (gpointer d, double v) { (void) d; set_volume (v, FALSE); }
static void mp_set_shuffle (gpointer d, gboolean s) { (void) d; S.shuffle = s; refresh_next (); mpris_push (); settings_save (); }
static void mp_set_loop (gpointer d, const char *l) { (void) d; S.repeat = !strcmp (l, "Track") ? REPEAT_ONE : !strcmp (l, "Playlist") ? REPEAT_ALL : REPEAT_OFF; refresh_next (); mpris_push (); settings_save (); }
static gint64 mp_get_pos (gpointer d) { (void) d; gint64 p = ch_player_get_position (S.player); return p < 0 ? 0 : p / 1000; }

/* ------------------------------------------------------------------ startup */
static void
init_state (void)
{
  char *cfg = g_build_filename (g_get_user_config_dir (), "chordium", NULL);
  char *data = g_build_filename (g_get_user_data_dir (), "chordium", NULL);
  S.settings_file = g_build_filename (cfg, "settings.ini", NULL);
  S.playlists_file = g_build_filename (data, "playlists.ini", NULL);
  S.library_file = g_build_filename (data, "library.ini", NULL);
  g_free (cfg); g_free (data);

  S.settings = g_key_file_new (); g_key_file_load_from_file (S.settings, S.settings_file, G_KEY_FILE_NONE, NULL);
  S.playlists = g_key_file_new (); g_key_file_load_from_file (S.playlists, S.playlists_file, G_KEY_FILE_NONE, NULL);
  S.volume = kf_double ("player", "volume", 0.8); S.muted = kf_bool ("player", "muted", FALSE);
  S.shuffle = kf_bool ("player", "shuffle", FALSE); S.repeat = CLAMP (kf_int ("player", "repeat-mode", REPEAT_ALL), 0, 2);
  S.speed = kf_double ("player", "speed", 1.0); S.eq_enabled = kf_bool ("eq", "enabled", TRUE);
  gsize len = 0; double *g = g_key_file_get_double_list (S.settings, "eq", "gains", &len, NULL);
  if (g && len == N_BANDS) for (int i = 0; i < N_BANDS; i++) S.eq_gain[i] = g[i];
  g_free (g);
  S.sort = CLAMP (kf_int ("cli", "sort", SORT_ARTIST), 0, N_SORT - 1); S.sort_rev = kf_bool ("cli", "sort-reverse", FALSE);
  S.show_lyrics = kf_bool ("cli", "show-lyrics", FALSE); S.show_side = kf_bool ("cli", "show-sidebar", TRUE);
  S.focus = F_LIST;

  S.store = g_list_store_new (CH_TYPE_TRACK);
  S.view = g_ptr_array_new (); S.side = g_ptr_array_new_with_free_func (free_side_item);
  S.queue = g_queue_new (); S.history = g_queue_new ();

  GPtrArray *tracks = ch_library_load (S.library_file);
  if (tracks->len) g_list_store_splice (S.store, 0, 0, tracks->pdata, tracks->len);
  g_ptr_array_unref (tracks);
}

static void
init_player (void)
{
  ChPlayerCallbacks cb = { on_pl_state, on_pl_eos, on_pl_advanced, on_pl_error };
  S.player = ch_player_new (&cb, NULL);
  if (!S.player) { g_printerr ("Could not create the GStreamer player (is gstreamer's 'playbin' installed?)\n"); exit (1); }
  ch_player_set_volume (S.player, S.volume); ch_player_set_mute (S.player, S.muted);
  ch_player_set_speed (S.player, S.speed); eq_apply ();
}

static void
usage (void)
{
  g_print ("Chordium-cli %s — terminal music player\n\n"
           "Usage:\n"
           "  chordium-cli [FILE|FOLDER|PLAYLIST ...]   open the player (adds and plays what you pass)\n"
           "  chordium-cli scan FOLDER ...              add music to the library and exit\n"
           "  chordium-cli list [WORDS ...]             print the library (optionally filtered)\n"
           "  chordium-cli --help | --version\n\n"
           "Inside the player press ? for all shortcuts. The library, playlists and\n"
           "settings are shared with the graphical Chordium.\n", VERSION);
}

static int
cmd_list (int argc, char **argv)
{
  init_state ();
  char *q = NULL;
  if (argc > 0) { char *j = g_strjoinv (" ", argv); q = g_utf8_casefold (j, -1); g_free (j); }
  char **tok = q ? g_strsplit (q, " ", -1) : NULL;
  for (guint i = 0, n = store_n (); i < n; i++) {
    ChTrack *t = store_at (i); gboolean ok = TRUE;
    for (int k = 0; tok && tok[k]; k++) if (*tok[k] && !strstr (t->search_key, tok[k])) ok = FALSE;
    if (!ok) continue;
    char *d = fmt_time (t->duration);
    g_print ("%s - %s  [%s]  (%s)  %s\n", t->artist, t->title, t->album, d, t->path);
    g_free (d);
  }
  g_strfreev (tok); g_free (q);
  return 0;
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  if (argc > 1 && (!strcmp (argv[1], "--help") || !strcmp (argv[1], "-h") || !strcmp (argv[1], "help"))) { usage (); return 0; }
  if (argc > 1 && (!strcmp (argv[1], "--version") || !strcmp (argv[1], "-V"))) { g_print ("chordium-cli %s\n", VERSION); return 0; }
  gst_init (&argc, &argv);
  if (argc > 1 && !strcmp (argv[1], "list")) return cmd_list (argc - 2, argv + 2);

  S.loop = g_main_loop_new (NULL, FALSE);
  init_state ();

  if (argc > 1 && !strcmp (argv[1], "scan")) {
    if (argc < 3) { g_printerr ("Usage: chordium-cli scan FOLDER ...\n"); return 2; }
    S.scan_only = TRUE;
    GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
    for (int i = 2; i < argc; i++) { char *p = expand_home (argv[i]); g_ptr_array_add (paths, g_canonicalize_filename (p, NULL)); g_free (p); }
    scan_paths (paths, FALSE);
    g_main_loop_run (S.loop);
    settings_save ();
    return 0;
  }

  /* interactive mode */
  init_player ();
  S.tui = TRUE;
  initscr (); cbreak (); noecho (); keypad (stdscr, TRUE); nodelay (stdscr, TRUE); set_escdelay (25);
  init_colors ();
  mousemask (ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
  mouseinterval (200);
  curs_set (0);

  rebuild_side (); rebuild_view ();
  ChMprisHandlers h = { mp_noop, mp_quit, mp_play, mp_pause, mp_play_pause, mp_stop, mp_next, mp_prev,
                        mp_seek, mp_set_pos, mp_set_vol, mp_set_shuffle, mp_set_loop, mp_get_pos };
  S.mpris = ch_mpris_new (&h, NULL, "chordium_cli", "Chordium (terminal)");

  /* paths from the command line */
  if (argc > 1) {
    GPtrArray *paths = g_ptr_array_new_with_free_func (g_free);
    for (int i = 1; i < argc; i++) {
      char *p = expand_home (argv[i]); char *abs = g_canonicalize_filename (p, NULL); g_free (p);
      if (i == 1 && g_file_test (abs, G_FILE_TEST_IS_REGULAR) && !ch_is_playlist_file (abs)) S.play_after_scan = g_strdup (abs);
      g_ptr_array_add (paths, abs);
    }
    scan_paths (paths, FALSE);
  } else {
    rescan_folders (TRUE);
  }

  g_unix_fd_add (STDIN_FILENO, G_IO_IN, stdin_cb, NULL);
  g_unix_signal_add (SIGINT, quit_cb, NULL); g_unix_signal_add (SIGTERM, quit_cb, NULL); g_unix_signal_add (SIGHUP, quit_cb, NULL);
  g_timeout_add (250, tick_cb, NULL);
  draw ();
  g_main_loop_run (S.loop);

  endwin ();
  if (S.save_id) g_source_remove (S.save_id);
  settings_save (); save_library_now ();
  ch_mpris_free (S.mpris);
  ch_player_free (S.player);
  return 0;
}
