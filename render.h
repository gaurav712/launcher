#ifndef RENDER_H
#define RENDER_H

#include <glib.h>
#include <gtk/gtk.h>

// Structure to hold UI state
typedef struct {
  GtkWidget *entry;
  GtkWidget *apps_container;
  GtkWidget *apps_scrolled;
  GtkWidget *launcher_box;
  GtkWidget *launcher_window;
  GList *binaries;
  GList *filtered_binaries;
  GList *button_list;
  int selected_index;
} LauncherState;

// Create and show the launcher window
void create_launcher(GtkApplication *app, LauncherState *state);

// Update visual selection indicator
void update_selection(GList *button_list, int selected_index);

// Launch selected item or raw input text
void launch_selected_or_input(LauncherState *state);

#endif // RENDER_H

