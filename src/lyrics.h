#pragma once
#include <glib.h>

typedef struct { gint64 ms; char *text; } ChLyricLine;
typedef struct { GArray *lines; gboolean synced; } ChLyrics;

ChLyrics *ch_lyrics_load (const char *audio_path);   /* looks for song.lrc beside song.ext */
void      ch_lyrics_free (ChLyrics *l);
gint      ch_lyrics_index_at (ChLyrics *l, gint64 ms);
