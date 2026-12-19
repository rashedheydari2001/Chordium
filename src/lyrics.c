#include "lyrics.h"
#include <stdio.h>
#include <string.h>

static int
cmp_line (gconstpointer a, gconstpointer b)
{
  const ChLyricLine *x = a, *y = b;
  return (x->ms > y->ms) - (x->ms < y->ms);
}

static void
add_line (ChLyrics *l, gint64 ms, const char *text)
{
  ChLyricLine ln = { ms, g_strdup (text) };
  g_array_append_val (l->lines, ln);
}

ChLyrics *
ch_lyrics_load (const char *audio_path)
{
  const char *dot = strrchr (audio_path, '.');
  size_t base = dot ? (size_t) (dot - audio_path) : strlen (audio_path);
  const char *exts[] = { ".lrc", ".LRC", ".txt", NULL };
  char *contents = NULL;

  for (int i = 0; exts[i] && !contents; i++) {
    char *p = g_strdup_printf ("%.*s%s", (int) base, audio_path, exts[i]);
    if (!g_file_get_contents (p, &contents, NULL, NULL)) contents = NULL;
    g_free (p);
  }
  if (!contents) return NULL;

  if (!g_utf8_validate (contents, -1, NULL)) {
    char *fixed = g_utf8_make_valid (contents, -1);
    g_free (contents);
    contents = fixed;
  }

  ChLyrics *l = g_new0 (ChLyrics, 1);
  l->lines = g_array_new (FALSE, TRUE, sizeof (ChLyricLine));
  GArray *plain = g_array_new (FALSE, TRUE, sizeof (ChLyricLine));
  ChLyrics tmp = { plain, FALSE };

  char **rows = g_strsplit (contents, "\n", -1);
  for (int r = 0; rows[r]; r++) {
    char *line = g_strstrip (rows[r]);
    gint64 stamps[16]; int n = 0; gboolean meta = FALSE;
    char *p = line;
    while (*p == '[') {
      char *end = strchr (p, ']');
      if (!end) break;
      int m; double s;
      if (sscanf (p + 1, "%d:%lf", &m, &s) == 2) {
        if (n < 16) stamps[n++] = (gint64) ((m * 60 + s) * 1000.0);
      } else {
        meta = TRUE;   /* [ar:..] [ti:..] etc. */
      }
      p = end + 1;
    }
    if (meta && n == 0) continue;
    char *text = g_strstrip (p);
    if (n > 0) {
      l->synced = TRUE;
      for (int i = 0; i < n; i++) add_line (l, stamps[i], *text ? text : "♪");
    } else if (*line) {
      add_line (&tmp, -1, line);
    }
  }
  g_strfreev (rows);
  g_free (contents);

  if (l->synced) {
    g_array_sort (l->lines, cmp_line);
    for (guint i = 0; i < plain->len; i++) g_free (g_array_index (plain, ChLyricLine, i).text);
    g_array_free (plain, TRUE);
  } else {
    g_array_free (l->lines, TRUE);
    l->lines = plain;
  }
  if (l->lines->len == 0) { ch_lyrics_free (l); return NULL; }
  return l;
}

void
ch_lyrics_free (ChLyrics *l)
{
  if (!l) return;
  for (guint i = 0; i < l->lines->len; i++)
    g_free (g_array_index (l->lines, ChLyricLine, i).text);
  g_array_free (l->lines, TRUE);
  g_free (l);
}

gint
ch_lyrics_index_at (ChLyrics *l, gint64 ms)
{
  if (!l || !l->synced) return -1;
  gint idx = -1;
  for (guint i = 0; i < l->lines->len; i++) {
    if (g_array_index (l->lines, ChLyricLine, i).ms <= ms) idx = (gint) i; else break;
  }
  return idx;
}
