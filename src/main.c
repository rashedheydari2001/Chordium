#include <adwaita.h>
#include <gst/gst.h>
#include "app.h"

static void
on_activate (GApplication *a, gpointer d)
{
  (void) d;
  ch_app_present (ADW_APPLICATION (a));
}

static void
on_open (GApplication *a, GFile **files, int n, const char *hint, gpointer d)
{
  (void) hint; (void) d;
  ch_app_open (ADW_APPLICATION (a), files, n);
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  AdwApplication *app = adw_application_new ("org.example.Chordium", G_APPLICATION_HANDLES_OPEN);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (on_open), NULL);
  int status = g_application_run (G_APPLICATION (app), argc, argv);
  g_object_unref (app);
  return status;
}
