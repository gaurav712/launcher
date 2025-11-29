#include "render.h"
#include <glib.h>
#include <gtk/gtk.h>

static void activate(GtkApplication *app, gpointer user_data) {
  LauncherState *state = (LauncherState *)user_data;
  create_launcher(app, state);
}

int main(int argc, char **argv) {
  // Initialize state
  LauncherState state = {0};
  
  GtkApplication *app =
      gtk_application_new("org.example.launcher", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), &state);

  int status = g_application_run(G_APPLICATION(app), argc, argv);

  // Cleanup
  g_list_free_full(state.binaries, g_free);
  g_list_free_full(state.filtered_binaries, g_free);
  g_list_free(state.button_list);
  g_object_unref(app);

  return status;
}
