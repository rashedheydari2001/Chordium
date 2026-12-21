#pragma once
#include <gio/gio.h>
#include "track.h"

typedef void (*ChScanBatchFunc) (GPtrArray *tracks, gpointer ud);   /* main thread; array of ChTrack */
typedef void (*ChScanDoneFunc)  (guint failed, gboolean missing_plugins, gpointer ud);   /* main thread */

/* Takes ownership of roots (array of char* paths: files or folders) and known (set of paths to skip). */
void ch_scan_start (GPtrArray *roots, GHashTable *known,
                    ChScanBatchFunc batch, ChScanDoneFunc done, gpointer ud);

GPtrArray *ch_library_load (const char *file);               /* array of ChTrack, owned refs */
void       ch_library_save (GListModel *store, const char *file);

gboolean           ch_is_playlist_file (const char *name);         /* .m3u .m3u8 .pls */
const char *const *ch_audio_extensions (void);
const char *const *ch_container_extensions (void);
