#include "library.h"
#include <gst/gst.h>
#include <gst/pbutils/pbutils.h>
#include <string.h>

/* Pure audio formats (anything GStreamer has a plugin for will play). */
static const char *audio_exts[] = {
  "mp3", "mp2", "mp1", "mpga", "flac", "ogg", "oga", "opus", "spx", "m4a", "m4b", "m4r", "aac", "adts",
  "wav", "wave", "w64", "bwf", "wma", "aif", "aiff", "aifc", "ape", "mac", "mka", "wv", "wvc", "tta", "tak",
  "mpc", "mp+", "mpp", "ac3", "eac3", "ec3", "dts", "dtshd", "au", "snd", "caf", "amr", "awb", "gsm",
  "ra", "weba", "oma", "aa3", "at3", "dsf", "dff", "dsd", "voc", "8svx", "iff", "sf2", "sbc", "mlp", "thd",
  /* tracker / chiptune / MIDI (need gst-plugins-bad / libopenmpt / gme / sid / fluidsynth) */
  "mid", "midi", "kar", "rmi", "mod", "xm", "s3m", "it", "mtm", "669", "med", "stm", "ult", "amf", "okt",
  "sid", "nsf", "nsfe", "spc", "vgm", "vgz", "gbs", "gym", "hes", "kss", "ay", "sap", NULL };

/* Containers that may hold video; accepted only when they carry audio and no video stream. */
static const char *container_exts[] = {
  "mp4", "m4v", "mkv", "webm", "ogv", "ogx", "avi", "mov", "qt", "flv", "wmv", "asf", "3gp", "3g2",
  "ts", "m2ts", "mts", "mpg", "mpeg", "rm", "rmvb", "mxf", NULL };

static const char *playlist_exts[] = { "m3u", "m3u8", "pls", NULL };

static gboolean
ext_in (const char *name, const char **list)
{
  const char *dot = strrchr (name, '.');
  if (!dot) return FALSE;
  for (int i = 0; list[i]; i++)
    if (g_ascii_strcasecmp (dot + 1, list[i]) == 0) return TRUE;
  return FALSE;
}

static gboolean is_audio (const char *name) { return ext_in (name, audio_exts) || ext_in (name, container_exts); }
static gboolean needs_audio_only (const char *name) { return ext_in (name, container_exts); }

gboolean ch_is_playlist_file (const char *name) { return ext_in (name, playlist_exts); }
const char *const *ch_audio_extensions (void) { return audio_exts; }
const char *const *ch_container_extensions (void) { return container_exts; }

static void
collect (const char *dir, GPtrArray *files, int depth)
{
  GDir *d = g_dir_open (dir, 0, NULL);
  if (!d) return;
  const char *n;
  while ((n = g_dir_read_name (d))) {
    if (n[0] == '.') continue;
    char *p = g_build_filename (dir, n, NULL);
    if (g_file_test (p, G_FILE_TEST_IS_DIR)) {
      if (depth < 12) collect (p, files, depth + 1);
      g_free (p);
    } else if (is_audio (n) && g_file_test (p, G_FILE_TEST_IS_REGULAR)) {
      g_ptr_array_add (files, p);
    } else {
      g_free (p);
    }
  }
  g_dir_close (d);
}

/* ---- tag reading ---- */

static void
save_cover (ChTrack *t, GstSample *s)
{
  GstBuffer *buf = gst_sample_get_buffer (s);
  GstMapInfo m;
  if (!buf || !gst_buffer_map (buf, &m, GST_MAP_READ)) return;

  gboolean unknown_album = g_str_equal (t->album, "Unknown Album");
  char *key = unknown_album ? g_strdup (t->path) : g_strdup_printf ("%s|%s", t->artist, t->album);
  char *sum = g_compute_checksum_for_string (G_CHECKSUM_SHA1, key, -1);
  char *dir = g_build_filename (g_get_user_cache_dir (), "chordium", "art", NULL);
  g_mkdir_with_parents (dir, 0755);
  char *file = g_build_filename (dir, sum, NULL);
  if (!g_file_test (file, G_FILE_TEST_EXISTS))
    g_file_set_contents (file, (const char *) m.data, m.size, NULL);
  g_free (t->art_path);
  t->art_path = file;
  gst_buffer_unmap (buf, &m);
  g_free (key); g_free (sum); g_free (dir);
}

static void
find_folder_cover (ChTrack *t)
{
  const char *names[] = { "cover", "folder", "front", "album", "Cover", "Folder", "Front", NULL };
  const char *exts[] = { "jpg", "jpeg", "png", NULL };
  char *dir = g_path_get_dirname (t->path);
  for (int i = 0; names[i] && !t->art_path; i++)
    for (int j = 0; exts[j] && !t->art_path; j++) {
      char *f = g_strdup_printf ("%s/%s.%s", dir, names[i], exts[j]);
      if (g_file_test (f, G_FILE_TEST_IS_REGULAR)) t->art_path = f; else g_free (f);
    }
  g_free (dir);
}

static ChTrack *
discover_file (GstDiscoverer *disc, const char *path, gboolean *missing)
{
  char *uri = g_filename_to_uri (path, NULL, NULL);
  GError *err = NULL;
  GstDiscovererInfo *info = gst_discoverer_discover_uri (disc, uri, &err);
  g_free (uri);
  g_clear_error (&err);
  if (!info) return NULL;
  GstDiscovererResult res = gst_discoverer_info_get_result (info);
  gboolean degraded = (res == GST_DISCOVERER_MISSING_PLUGINS);
  if (degraded) *missing = TRUE;
  /* A file whose decoder is missing is still added (tags/duration may be absent); it just won't play
     until the plugin is installed. Video containers are never added in that state. */
  if ((res != GST_DISCOVERER_OK && !degraded) || (degraded && needs_audio_only (path))) {
    g_object_unref (info);
    return NULL;
  }
  if (!degraded) {
    GList *astreams = gst_discoverer_info_get_audio_streams (info);
    GList *vstreams = gst_discoverer_info_get_video_streams (info);
    gboolean ok = astreams != NULL && !(needs_audio_only (path) && vstreams != NULL);
    gst_discoverer_stream_info_list_free (astreams);
    gst_discoverer_stream_info_list_free (vstreams);
    if (!ok) { g_object_unref (info); return NULL; }
  }

  ChTrack *t = ch_track_new (path);
  t->duration = gst_discoverer_info_get_duration (info);
  if (t->duration < 0) t->duration = 0;
  t->added = g_get_real_time () / G_USEC_PER_SEC;

  const GstTagList *tags = gst_discoverer_info_get_tags (info);
  if (tags) {
    char *title = NULL, *artist = NULL, *album = NULL, *genre = NULL;
    gst_tag_list_get_string (tags, GST_TAG_TITLE, &title);
    if (!gst_tag_list_get_string (tags, GST_TAG_ARTIST, &artist))
      gst_tag_list_get_string (tags, GST_TAG_ALBUM_ARTIST, &artist);
    gst_tag_list_get_string (tags, GST_TAG_ALBUM, &album);
    gst_tag_list_get_string (tags, GST_TAG_GENRE, &genre);
    ch_track_set_tags (t, title, artist, album, genre);
    g_free (title); g_free (artist); g_free (album); g_free (genre);

    guint tn = 0;
    if (gst_tag_list_get_uint (tags, GST_TAG_TRACK_NUMBER, &tn)) t->track_no = tn;

    GstDateTime *dt = NULL; GDate *date = NULL;
    if (gst_tag_list_get_date_time (tags, GST_TAG_DATE_TIME, &dt)) {
      t->year = gst_date_time_get_year (dt);
      gst_date_time_unref (dt);
    } else if (gst_tag_list_get_date (tags, GST_TAG_DATE, &date)) {
      t->year = g_date_get_year (date);
      g_date_free (date);
    }

    GstSample *s = NULL;
    if (gst_tag_list_get_sample (tags, GST_TAG_IMAGE, &s) ||
        gst_tag_list_get_sample (tags, GST_TAG_PREVIEW_IMAGE, &s)) {
      save_cover (t, s);
      gst_sample_unref (s);
    }
  }
  if (!t->art_path) find_folder_cover (t);
  g_object_unref (info);
  return t;
}

/* ---- scan job ---- */

typedef struct {
  guint failed; gboolean missing;
  GPtrArray *roots; GHashTable *known;
  ChScanBatchFunc batch; ChScanDoneFunc done; gpointer ud;
} ScanJob;

typedef struct { ScanJob *job; GPtrArray *tracks; gboolean finished; } Flush;

static gboolean
flush_idle (gpointer data)
{
  Flush *f = data;
  if (f->tracks) {
    if (f->tracks->len) f->job->batch (f->tracks, f->job->ud);
    g_ptr_array_unref (f->tracks);
  }
  if (f->finished) {
    f->job->done (f->job->failed, f->job->missing, f->job->ud);
    g_ptr_array_unref (f->job->roots);
    g_hash_table_unref (f->job->known);
    g_free (f->job);
  }
  g_free (f);
  return G_SOURCE_REMOVE;
}

static void
send_flush (ScanJob *job, GPtrArray *tracks, gboolean finished)
{
  Flush *f = g_new0 (Flush, 1);
  f->job = job; f->tracks = tracks; f->finished = finished;
  g_idle_add (flush_idle, f);
}

static GPtrArray *new_batch (void) { return g_ptr_array_new_with_free_func (g_object_unref); }

static gpointer
scan_thread (gpointer data)
{
  ScanJob *job = data;
  GPtrArray *files = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; i < job->roots->len; i++) {
    const char *r = g_ptr_array_index (job->roots, i);
    if (g_file_test (r, G_FILE_TEST_IS_DIR)) collect (r, files, 0);
    else if (is_audio (r) && g_file_test (r, G_FILE_TEST_IS_REGULAR)) g_ptr_array_add (files, g_strdup (r));
  }

  GstDiscoverer *disc = gst_discoverer_new (5 * GST_SECOND, NULL);
  GPtrArray *batch = new_batch ();
  for (guint i = 0; disc && i < files->len; i++) {
    const char *f = g_ptr_array_index (files, i);
    if (g_hash_table_contains (job->known, f)) continue;
    g_hash_table_add (job->known, g_strdup (f));
    ChTrack *t = discover_file (disc, f, &job->missing);
    if (!t) { job->failed++; continue; }
    g_ptr_array_add (batch, t);
    if (batch->len >= 25) { send_flush (job, batch, FALSE); batch = new_batch (); }
  }
  send_flush (job, batch, TRUE);
  if (disc) g_object_unref (disc);
  g_ptr_array_unref (files);
  return NULL;
}

void
ch_scan_start (GPtrArray *roots, GHashTable *known, ChScanBatchFunc batch,
               ChScanDoneFunc done, gpointer ud)
{
  ScanJob *job = g_new0 (ScanJob, 1);
  job->roots = roots; job->known = known; job->batch = batch; job->done = done; job->ud = ud;
  g_thread_unref (g_thread_new ("chordium-scan", scan_thread, job));
}

/* ---- persistence ---- */

GPtrArray *
ch_library_load (const char *file)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (g_object_unref);
  GKeyFile *kf = g_key_file_new ();
  if (g_key_file_load_from_file (kf, file, G_KEY_FILE_NONE, NULL)) {
    gsize n = 0;
    char **groups = g_key_file_get_groups (kf, &n);
    for (gsize i = 0; i < n; i++) {
      const char *g = groups[i];
      char *path = g_key_file_get_string (kf, g, "path", NULL);
      if (!path || !g_file_test (path, G_FILE_TEST_EXISTS)) { g_free (path); continue; }
      ChTrack *t = ch_track_new (path);
      char *title = g_key_file_get_string (kf, g, "title", NULL);
      char *artist = g_key_file_get_string (kf, g, "artist", NULL);
      char *album = g_key_file_get_string (kf, g, "album", NULL);
      char *genre = g_key_file_get_string (kf, g, "genre", NULL);
      ch_track_set_tags (t, title, artist, album, genre);
      g_free (title); g_free (artist); g_free (album); g_free (genre);
      t->art_path = g_key_file_get_string (kf, g, "art", NULL);
      if (t->art_path && !g_file_test (t->art_path, G_FILE_TEST_EXISTS)) g_clear_pointer (&t->art_path, g_free);
      t->track_no = g_key_file_get_integer (kf, g, "track", NULL);
      t->year = g_key_file_get_integer (kf, g, "year", NULL);
      t->play_count = g_key_file_get_integer (kf, g, "plays", NULL);
      t->duration = g_key_file_get_int64 (kf, g, "duration", NULL);
      t->added = g_key_file_get_int64 (kf, g, "added", NULL);
      t->favorite = g_key_file_get_boolean (kf, g, "favorite", NULL);
      g_ptr_array_add (out, t);
      g_free (path);
    }
    g_strfreev (groups);
  }
  g_key_file_free (kf);
  return out;
}

void
ch_library_save (GListModel *store, const char *file)
{
  GKeyFile *kf = g_key_file_new ();
  guint n = g_list_model_get_n_items (store);
  for (guint i = 0; i < n; i++) {
    ChTrack *t = g_list_model_get_item (store, i);
    char *g = g_compute_checksum_for_string (G_CHECKSUM_SHA1, t->path, -1);
    g_key_file_set_string (kf, g, "path", t->path);
    g_key_file_set_string (kf, g, "title", t->title);
    g_key_file_set_string (kf, g, "artist", t->artist);
    g_key_file_set_string (kf, g, "album", t->album);
    g_key_file_set_string (kf, g, "genre", t->genre);
    if (t->art_path) g_key_file_set_string (kf, g, "art", t->art_path);
    g_key_file_set_integer (kf, g, "track", t->track_no);
    g_key_file_set_integer (kf, g, "year", t->year);
    g_key_file_set_integer (kf, g, "plays", t->play_count);
    g_key_file_set_int64 (kf, g, "duration", t->duration);
    g_key_file_set_int64 (kf, g, "added", t->added);
    g_key_file_set_boolean (kf, g, "favorite", t->favorite);
    g_free (g);
    g_object_unref (t);
  }
  char *dir = g_path_get_dirname (file);
  g_mkdir_with_parents (dir, 0755);
  g_key_file_save_to_file (kf, file, NULL);
  g_free (dir);
  g_key_file_free (kf);
}
