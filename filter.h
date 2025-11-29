#ifndef FILTER_H
#define FILTER_H

#include <glib.h>
#include <gtk/gtk.h>

// Structure to hold app entry with match score
typedef struct {
  char *app_entry;
  int match_score;
} AppMatch;

// Filter binaries based on search text
// This function handles UI updates and manages the filtered list
void filter_binaries(const char *search_text, GList *binaries,
                     GtkWidget *entry, GtkWidget *apps_container,
                     GtkWidget *launcher_box, GList **filtered_binaries,
                     GList **button_list, int *selected_index);

#endif // FILTER_H

