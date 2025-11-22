#include "config.h"
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <pango/pango.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static GtkWidget *entry = NULL;
static GtkWidget *apps_container = NULL;  // Horizontal box for apps
static GtkWidget *launcher_box = NULL;    // Store launcher box for width calculation
static GtkWidget *launcher_window = NULL;  // Store launcher window for closing
static GList *applications = NULL;
static GList *filtered_apps = NULL;

// Forward declarations
static void on_app_button_clicked(GtkButton *button, gpointer user_data);

// Get list of desktop applications
static GList *get_applications(void) {
  GList *apps = NULL;
  const char *xdg_data_dirs[] = {
      "/usr/share/applications",
      "/usr/local/share/applications",
      g_build_filename(g_get_home_dir(), ".local/share/applications", NULL),
      NULL};

  for (int i = 0; xdg_data_dirs[i]; i++) {
    GDir *dir = g_dir_open(xdg_data_dirs[i], 0, NULL);
    if (dir == NULL)
      continue;

    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
      if (g_str_has_suffix(name, ".desktop")) {
        char *path = g_build_filename(xdg_data_dirs[i], name, NULL);
        GKeyFile *key_file = g_key_file_new();
        if (g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, NULL)) {
          char *app_name =
              g_key_file_get_string(key_file, "Desktop Entry", "Name", NULL);
          char *exec =
              g_key_file_get_string(key_file, "Desktop Entry", "Exec", NULL);
          gboolean no_display =
              g_key_file_get_boolean(key_file, "Desktop Entry", "NoDisplay",
                                     NULL) ||
              g_key_file_get_boolean(key_file, "Desktop Entry", "Hidden", NULL);

          if (app_name && exec && !no_display) {
            // Store as a simple string "name|exec"
            char *app_entry = g_strdup_printf("%s|%s", app_name, exec);
            apps = g_list_append(apps, app_entry);
          }

          g_free(app_name);
          g_free(exec);
        }
        g_key_file_unref(key_file);
        g_free(path);
      }
    }
    g_dir_close(dir);
  }

  return apps;
}

// Structure to hold app entry with match score
typedef struct {
  char *app_entry;
  int match_score;
} AppMatch;

// Calculate match score (higher = better match)
static int calculate_match_score(const char *app_name, const char *search_text) {
  if (search_text == NULL || strlen(search_text) == 0)
    return 0;

  char *app_lower = g_ascii_strdown(app_name, -1);
  char *search_lower = g_ascii_strdown(search_text, -1);
  int score = 0;

  // Exact match gets highest score
  if (g_strcmp0(app_lower, search_lower) == 0) {
    score = 1000;
  }
  // Starts with search text gets high score
  else if (g_str_has_prefix(app_lower, search_lower)) {
    score = 500 - strlen(app_name); // Shorter names rank higher
  }
  // Contains search text gets lower score
  else if (g_strstr_len(app_lower, -1, search_lower)) {
    char *pos = g_strstr_len(app_lower, -1, search_lower);
    int position = pos - app_lower;
    score = 100 - position; // Earlier matches rank higher
  }

  g_free(app_lower);
  g_free(search_lower);
  return score;
}

// Compare function for sorting by match score
static gint compare_app_matches(gconstpointer a, gconstpointer b) {
  const AppMatch *match_a = (const AppMatch *)a;
  const AppMatch *match_b = (const AppMatch *)b;
  return match_b->match_score - match_a->match_score; // Descending order
}

// Filter applications based on search text
static void filter_applications(const char *search_text) {
  // Clear existing filtered list
  g_list_free_full(filtered_apps, g_free);
  filtered_apps = NULL;

  // Clear apps container and free exec strings
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(apps_container)) != NULL) {
    char *exec = (char *)g_object_get_data(G_OBJECT(child), "exec");
    if (exec)
      g_free(exec);
    gtk_box_remove(GTK_BOX(apps_container), child);
  }

  // Build list of matches with scores
  GList *matches = NULL;
  if (search_text == NULL || strlen(search_text) == 0) {
    // Show all applications with score 0
    for (GList *l = applications; l != NULL; l = l->next) {
      char *app_entry = (char *)l->data;
      char *pipe_pos = strstr(app_entry, "|");
      if (pipe_pos == NULL)
        continue;
      char *app_name = g_strndup(app_entry, pipe_pos - app_entry);
      
      AppMatch *match = g_new(AppMatch, 1);
      match->app_entry = g_strdup(l->data);
      match->match_score = 0;
      matches = g_list_append(matches, match);
      
      g_free(app_name);
    }
  } else {
    // Filter and score by search text
    char *search_lower = g_ascii_strdown(search_text, -1);
    for (GList *l = applications; l != NULL; l = l->next) {
      char *app_entry = (char *)l->data;
      char *pipe_pos = strstr(app_entry, "|");
      if (pipe_pos == NULL)
        continue;
      char *app_name = g_strndup(app_entry, pipe_pos - app_entry);
      char *app_name_lower = g_ascii_strdown(app_name, -1);
      
      if (g_strstr_len(app_name_lower, -1, search_lower)) {
        int score = calculate_match_score(app_name, search_text);
        AppMatch *match = g_new(AppMatch, 1);
        match->app_entry = g_strdup(l->data);
        match->match_score = score;
        matches = g_list_append(matches, match);
      }
      
      g_free(app_name);
      g_free(app_name_lower);
    }
    g_free(search_lower);
  }

  // Sort by match score (best matches first)
  matches = g_list_sort(matches, compare_app_matches);

  // Get available width for the apps container
  int available_width = -1;
  if (gtk_widget_get_realized(apps_container)) {
    // Get the actual allocated width of the apps container
    available_width = gtk_widget_get_width(apps_container);
  } else if (gtk_widget_get_realized(launcher_box)) {
    // If apps_container not realized yet, calculate from launcher_box
    int launcher_width = gtk_widget_get_width(launcher_box);
    int entry_width = 200; // Entry field width
    if (gtk_widget_get_realized(entry)) {
      entry_width = gtk_widget_get_width(entry);
    }
    // In GTK4, CSS padding is applied to the content area
    // gtk_widget_get_width() returns the allocated width which may or may not include padding
    // To be safe, we'll subtract padding and calculate conservatively
    // Available = launcher allocated width - padding (both sides) - entry - gap
    available_width = launcher_width 
                      - (2 * LAUNCHER_CONTENT_PADDING_HORIZONTAL)
                      - entry_width 
                      - LAUNCHER_ELEMENT_GAP;
    // Ensure it's not negative
    if (available_width < 0) {
      available_width = launcher_width - entry_width - LAUNCHER_ELEMENT_GAP;
    }
  }
  // If not realized yet, estimate based on screen width minus margins
  if (available_width <= 0) {
    GdkDisplay *display = gdk_display_get_default();
    if (display) {
      GListModel *monitors = gdk_display_get_monitors(display);
      if (monitors && g_list_model_get_n_items(monitors) > 0) {
        GdkMonitor *monitor = g_list_model_get_item(monitors, 0);
        if (monitor) {
          GdkRectangle geometry;
          gdk_monitor_get_geometry(monitor, &geometry);
          // Subtract: window margins, border (both sides), content padding (both sides), entry width, gap
          int border_total = (int)(2 * LAUNCHER_BORDER_WIDTH);
          available_width = geometry.width 
                            - (2 * LAUNCHER_PADDING_HORIZONTAL) 
                            - border_total
                            - (2 * LAUNCHER_CONTENT_PADDING_HORIZONTAL)
                            - 200 
                            - LAUNCHER_ELEMENT_GAP;
          g_object_unref(monitor);
        } else {
          int border_total = (int)(2 * LAUNCHER_BORDER_WIDTH);
          available_width = 1920 - border_total - (2 * LAUNCHER_CONTENT_PADDING_HORIZONTAL) - 200 - LAUNCHER_ELEMENT_GAP; // Fallback default
        }
      } else {
        int border_total = (int)(2 * LAUNCHER_BORDER_WIDTH);
        available_width = 1920 - border_total - (2 * LAUNCHER_CONTENT_PADDING_HORIZONTAL) - 200 - LAUNCHER_ELEMENT_GAP; // Fallback default
      }
    } else {
      int border_total = (int)(2 * LAUNCHER_BORDER_WIDTH);
      available_width = 1920 - border_total - (2 * LAUNCHER_CONTENT_PADDING_HORIZONTAL) - 200 - LAUNCHER_ELEMENT_GAP; // Fallback default
    }
  }
  
  // Safety check: ensure available_width is positive
  if (available_width <= 0) {
    available_width = 100; // Minimum fallback
  }

  // Add filtered apps to horizontal container, fitting as many as possible
  int current_width = 0;
  
  for (GList *l = matches; l != NULL; l = l->next) {
    AppMatch *match = (AppMatch *)l->data;
    char *app_entry = match->app_entry;
    char *pipe_pos = strstr(app_entry, "|");
    if (pipe_pos == NULL) {
      g_free(match->app_entry);
      g_free(match);
      continue;
    }
    
    char *app_name = g_strndup(app_entry, pipe_pos - app_entry);
    char *app_exec = g_strdup(pipe_pos + 1);

    // Estimate button width using Pango (before creating the button)
    int button_width;
    // Use entry widget's context for consistent font measurement
    PangoContext *context = gtk_widget_get_pango_context(entry);
    if (context == NULL) {
      // Fallback: create a temporary label to get context
      GtkWidget *temp_label = gtk_label_new("");
      context = gtk_widget_get_pango_context(temp_label);
    }
    if (context) {
      PangoLayout *layout = pango_layout_new(context);
      pango_layout_set_text(layout, app_name, -1);
      PangoFontDescription *font_desc = pango_font_description_from_string(LAUNCHER_FONT);
      pango_font_description_set_size(font_desc, LAUNCHER_TEXT_SIZE * PANGO_SCALE);
      pango_layout_set_font_description(layout, font_desc);
      PangoRectangle rect;
      pango_layout_get_pixel_extents(layout, NULL, &rect);
      button_width = rect.width; // Just text width, no margins or borders
      g_object_unref(layout);
      pango_font_description_free(font_desc);
    } else {
      // Fallback: rough estimate based on character count
      button_width = strlen(app_name) * 7; // ~7px per char, no margins
    }

    // Check if button fits before creating it
    // Account for gap between elements if not the first button
    int needed_width = (current_width > 0 ? LAUNCHER_ELEMENT_GAP : 0) + button_width;
    // Use strict < comparison to ensure we never exceed available width
    if (current_width == 0 || (current_width + needed_width < available_width)) {
      // Create button for the app (only if it fits)
      GtkWidget *button = gtk_button_new();
      GtkWidget *label = gtk_label_new(app_name);
      gtk_button_set_child(GTK_BUTTON(button), label);
      gtk_widget_add_css_class(button, "app-button");

      // Store exec command in button data
      g_object_set_data(G_OBJECT(button), "exec", app_exec);

      // Connect click handler
      g_signal_connect(button, "clicked", G_CALLBACK(on_app_button_clicked), NULL);

      // Add to container
      if (current_width > 0) {
        current_width += LAUNCHER_ELEMENT_GAP;
      }
      current_width += button_width;
      gtk_box_append(GTK_BOX(apps_container), button);
      filtered_apps = g_list_append(filtered_apps, g_strdup(app_entry));
      g_free(app_name);
    } else {
      // Button doesn't fit, stop adding more
      g_free(app_name);
      g_free(app_exec);
      // Break out of loop since no more buttons will fit
      break;
    }
    g_free(match->app_entry);
    g_free(match);
  }

  g_list_free(matches);
}

// Handle entry text change
static void on_entry_changed(GtkEditable *editable, gpointer user_data) {
  const char *text = gtk_editable_get_text(editable);
  filter_applications(text);
}

// Handle app button click
static void on_app_button_clicked(GtkButton *button, gpointer user_data) {
  char *exec = (char *)g_object_get_data(G_OBJECT(button), "exec");
  if (exec) {
    // Execute the application
    char *command = g_strdup_printf("%s &", exec);
    system(command);
    g_free(command);
    if (launcher_window) {
      gtk_window_close(GTK_WINDOW(launcher_window));
    }
  }
}

// Handle key press events
static gboolean on_key_press(GtkEventControllerKey *controller,
                              guint keyval, guint keycode,
                              GdkModifierType state, gpointer user_data) {
  if (keyval == GDK_KEY_Escape) {
    gtk_window_close(GTK_WINDOW(user_data));
    return TRUE;
  }
  return FALSE;
}

static void create_launcher(GtkApplication *app) {
  launcher_window = gtk_application_window_new(app);
  gtk_layer_init_for_window(GTK_WINDOW(launcher_window));
  gtk_layer_set_namespace(GTK_WINDOW(launcher_window), "launcher");
  // Set layer to OVERLAY (highest layer) to overlap status bar
  gtk_layer_set_layer(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_LAYER_OVERLAY);

  // Enable keyboard interactivity for launcher
  gtk_layer_set_keyboard_mode(GTK_WINDOW(launcher_window),
                              GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);

  // Anchor to top edge (same as bar)
  gtk_layer_set_anchor(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_TOP,
                       TRUE);
  gtk_layer_set_anchor(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_LEFT,
                       TRUE);
  gtk_layer_set_anchor(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_RIGHT,
                       TRUE);

  // Set margins for padding (same as bar)
  gtk_layer_set_margin(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_TOP,
                       LAUNCHER_PADDING_TOP);
  gtk_layer_set_margin(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_LEFT,
                       LAUNCHER_PADDING_HORIZONTAL);
  gtk_layer_set_margin(GTK_WINDOW(launcher_window), GTK_LAYER_SHELL_EDGE_RIGHT,
                       LAUNCHER_PADDING_HORIZONTAL);

  // Set exclusive zone to -1 to overlap status bar (doesn't reserve space)
  gtk_layer_set_exclusive_zone(GTK_WINDOW(launcher_window), -1);

  // Make window background transparent
  gtk_widget_add_css_class(GTK_WIDGET(launcher_window), "transparent-window");

  // Create outer container with padding (transparent - no background)
  GtkWidget *outer_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_hexpand(outer_box, TRUE);
  gtk_widget_set_halign(outer_box, GTK_ALIGN_FILL);

  // Create inner launcher container (with background, border, etc.)
  launcher_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, LAUNCHER_ELEMENT_GAP);
  gtk_widget_set_size_request(launcher_box, -1, LAUNCHER_HEIGHT);
  gtk_widget_set_vexpand(launcher_box, FALSE);
  gtk_widget_set_hexpand(launcher_box, TRUE);
  gtk_widget_set_halign(launcher_box, GTK_ALIGN_FILL);
  gtk_widget_set_valign(launcher_box, GTK_ALIGN_START);
  gtk_widget_add_css_class(launcher_box, "launcher");

  // Create CSS for the launcher and transparent window
  GtkCssProvider *css_provider = gtk_css_provider_new();

  // Convert hex color to rgba for opacity support
  guint bg_r, bg_g, bg_b;
  guint border_r, border_g, border_b;
  sscanf(LAUNCHER_BACKGROUND_COLOR, "#%02x%02x%02x", &bg_r, &bg_g, &bg_b);
  sscanf(LAUNCHER_BORDER_COLOR, "#%02x%02x%02x", &border_r, &border_g,
         &border_b);

  gchar *css = g_strdup_printf(
      ".transparent-window {"
      "  background-color: transparent;"
      "}"
      ".launcher {"
      "  background-color: rgba(%u, %u, %u, %.2f);"
      "  border: %.2fpx solid rgba(%u, %u, %u, %.2f);"
      "  border-radius: %dpx;"
      "  padding-left: %dpx;"
      "  padding-right: %dpx;"
      "  padding-top: %dpx;"
      "  padding-bottom: %dpx;"
      "  min-height: %dpx;"
      "  max-height: %dpx;"
      "  height: %dpx;"
      "  overflow: hidden;"
      "  font-family: %s;"
      "  font-size: %dpt;"
      "  align-items: center;"
      "}"
      ".launcher label {"
      "  font-family: %s;"
      "  font-size: %dpt;"
      "  margin-top: 0px;"
      "  margin-bottom: 0px;"
      "}"
      ".launcher entry {"
      "  font-family: %s;"
      "  font-size: %dpt;"
      "  background-color: transparent;"
      "  border: none;"
      "  box-shadow: none;"
      "}"
      ".apps-container {"
      "  overflow: hidden;"
      "  align-items: center;"
      "}"
      ".app-button {"
      "  background-color: rgba(%u, %u, %u, 0.3);"
      "  padding: 0px;"
      "}"
      ".app-button:hover {"
      "  background-color: rgba(%u, %u, %u, 0.5);"
      "}"
      ".app-button:active {"
      "  background-color: rgba(%u, %u, %u, 0.7);"
      "}",
      bg_r, bg_g, bg_b, LAUNCHER_BACKGROUND_OPACITY, LAUNCHER_BORDER_WIDTH,
      border_r, border_g, border_b, LAUNCHER_BACKGROUND_OPACITY,
      LAUNCHER_BORDER_RADIUS, 
      LAUNCHER_CONTENT_PADDING_HORIZONTAL, LAUNCHER_CONTENT_PADDING_HORIZONTAL,
      LAUNCHER_CONTENT_PADDING_VERTICAL, LAUNCHER_CONTENT_PADDING_VERTICAL,
      LAUNCHER_HEIGHT, LAUNCHER_HEIGHT, LAUNCHER_HEIGHT,
      LAUNCHER_FONT, LAUNCHER_TEXT_SIZE, LAUNCHER_FONT, LAUNCHER_TEXT_SIZE,
      LAUNCHER_FONT, LAUNCHER_TEXT_SIZE,
      bg_r, bg_g, bg_b,
      bg_r, bg_g, bg_b,
      bg_r, bg_g, bg_b);

  gtk_css_provider_load_from_string(css_provider, css);
  gtk_style_context_add_provider_for_display(
      gdk_display_get_default(), GTK_STYLE_PROVIDER(css_provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_free(css);
  g_object_unref(css_provider);

  // Create entry field
  entry = gtk_entry_new();
  gtk_widget_set_vexpand(entry, FALSE);
  gtk_widget_set_hexpand(entry, FALSE);
  gtk_widget_set_size_request(entry, 200, -1); // Fixed width for entry
  g_signal_connect(entry, "changed", G_CALLBACK(on_entry_changed), NULL);
  gtk_box_append(GTK_BOX(launcher_box), entry);

  // Create horizontal container for apps
  apps_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, LAUNCHER_ELEMENT_GAP);
  gtk_widget_set_vexpand(apps_container, FALSE);
  gtk_widget_set_hexpand(apps_container, TRUE);
  gtk_widget_set_halign(apps_container, GTK_ALIGN_START);
  gtk_widget_set_valign(apps_container, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(apps_container, "apps-container");
  gtk_box_append(GTK_BOX(launcher_box), apps_container);

  gtk_box_append(GTK_BOX(outer_box), launcher_box);
  gtk_window_set_child(GTK_WINDOW(launcher_window), outer_box);

  // Connect key press handler using event controller
  GtkEventController *key_controller = gtk_event_controller_key_new();
  g_signal_connect(key_controller, "key-pressed",
                   G_CALLBACK(on_key_press), launcher_window);
  gtk_widget_add_controller(launcher_window, key_controller);

  // Load applications
  applications = get_applications();
  filter_applications(NULL);

  // Focus entry on show
  g_signal_connect(launcher_window, "show",
                   G_CALLBACK(gtk_widget_grab_focus), entry);

  gtk_widget_set_visible(launcher_window, TRUE);
  gtk_widget_grab_focus(entry);
}

static void activate(GtkApplication *app, gpointer user_data) {
  create_launcher(app);
}

int main(int argc, char **argv) {
  GtkApplication *app =
      gtk_application_new("org.example.launcher", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);

  int status = g_application_run(G_APPLICATION(app), argc, argv);

  // Cleanup
  g_list_free_full(applications, g_free);
  g_list_free_full(filtered_apps, g_free);
  g_object_unref(app);

  return status;
}

