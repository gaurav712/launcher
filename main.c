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
static GList *button_list = NULL;  // List of visible buttons
static int selected_index = -1;     // Currently selected button index (-1 = none)

// Forward declarations
static void update_selection(void);
static void launch_selected_or_input(void);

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

// Tokenized matching like mew - checks if all tokens match
static gboolean tokens_match(const char *app_name, char **tokens, int token_count) {
  if (token_count == 0)
    return TRUE;
  
  char *app_lower = g_ascii_strdown(app_name, -1);
  gboolean all_match = TRUE;
  
  for (int i = 0; i < token_count; i++) {
    char *token_lower = g_ascii_strdown(tokens[i], -1);
    if (!g_strstr_len(app_lower, -1, token_lower)) {
      all_match = FALSE;
      g_free(token_lower);
      break;
    }
    g_free(token_lower);
  }
  
  g_free(app_lower);
  return all_match;
}

// Calculate match score (higher = better match) - mew style
static int calculate_match_score(const char *app_name, const char *search_text, char **tokens, int token_count) {
  if (search_text == NULL || strlen(search_text) == 0)
    return 0;

  char *app_lower = g_ascii_strdown(app_name, -1);
  char *search_lower = g_ascii_strdown(search_text, -1);
  int score = 0;
  size_t textsize = strlen(search_text) + 1;

  // Exact match gets highest score (like mew: !fstrncmp(text, item->text, textsize))
  if (strncmp(app_lower, search_lower, textsize) == 0) {
    score = 1000;
  }
  // Prefix match (first token is prefix) - like mew: !fstrncmp(tokv[0], item->text, len)
  else if (token_count > 0) {
    char *first_token_lower = g_ascii_strdown(tokens[0], -1);
    size_t token_len = strlen(tokens[0]);
    if (strncmp(app_lower, first_token_lower, token_len) == 0) {
      score = 500 - strlen(app_name); // Shorter names rank higher
    }
    // Substring match (contains all tokens)
    else if (g_strstr_len(app_lower, -1, first_token_lower)) {
      char *pos = g_strstr_len(app_lower, -1, first_token_lower);
      int position = pos - app_lower;
      score = 100 - position; // Earlier matches rank higher
    }
    g_free(first_token_lower);
  }

  g_free(app_lower);
  g_free(search_lower);
  return score;
}


// Filter applications based on search text
static void filter_applications(const char *search_text) {
  // Clear existing filtered list
  g_list_free_full(filtered_apps, g_free);
  filtered_apps = NULL;
  g_list_free(button_list);
  button_list = NULL;
  selected_index = -1;

  // Clear apps container and free exec strings
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(apps_container)) != NULL) {
    char *exec = (char *)g_object_get_data(G_OBJECT(child), "exec");
    if (exec)
      g_free(exec);
    gtk_box_remove(GTK_BOX(apps_container), child);
  }

  // Tokenize search text (like mew)
  char **tokens = NULL;
  int token_count = 0;
  if (search_text && strlen(search_text) > 0) {
    char *search_copy = g_strdup(search_text);
    char *token = strtok(search_copy, " ");
    while (token) {
      tokens = g_realloc(tokens, (token_count + 1) * sizeof(char*));
      tokens[token_count++] = g_strdup(token);
      token = strtok(NULL, " ");
    }
    g_free(search_copy);
  }

  // Build list of matches with scores (mew style: exact, prefix, substring)
  GList *exact_matches = NULL;
  GList *prefix_matches = NULL;
  GList *substring_matches = NULL;
  
  if (search_text == NULL || strlen(search_text) == 0 || token_count == 0) {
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
      exact_matches = g_list_append(exact_matches, match);
      
      g_free(app_name);
    }
  } else {
    // Filter and score by search text (mew style matching)
    for (GList *l = applications; l != NULL; l = l->next) {
      char *app_entry = (char *)l->data;
      char *pipe_pos = strstr(app_entry, "|");
      if (pipe_pos == NULL)
        continue;
      char *app_name = g_strndup(app_entry, pipe_pos - app_entry);
      
      // Check if all tokens match
      if (!tokens_match(app_name, tokens, token_count)) {
        g_free(app_name);
        continue;
      }
      
      int score = calculate_match_score(app_name, search_text, tokens, token_count);
      AppMatch *match = g_new(AppMatch, 1);
      match->app_entry = g_strdup(l->data);
      match->match_score = score;
      
      // Categorize by match type (like mew)
      if (score >= 1000) {
        exact_matches = g_list_append(exact_matches, match);
      } else if (score >= 100) {
        prefix_matches = g_list_append(prefix_matches, match);
      } else {
        substring_matches = g_list_append(substring_matches, match);
      }
      
      g_free(app_name);
    }
  }
  
  // Free tokens
  if (tokens) {
    for (int i = 0; i < token_count; i++) {
      g_free(tokens[i]);
    }
    g_free(tokens);
  }
  
  // Combine matches in priority order: exact -> prefix -> substring (like mew)
  GList *matches = exact_matches;
  if (prefix_matches) {
    if (matches) {
      GList *last = g_list_last(matches);
      last->next = prefix_matches;
      prefix_matches->prev = last;
    } else {
      matches = prefix_matches;
    }
  }
  if (substring_matches) {
    if (matches) {
      GList *last = g_list_last(matches);
      last->next = substring_matches;
      substring_matches->prev = last;
    } else {
      matches = substring_matches;
    }
  }

  // Matches are already in priority order: exact -> prefix -> substring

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
      // Create label for the app (only if it fits)
      GtkWidget *label = gtk_label_new(app_name);
      gtk_widget_add_css_class(label, "app-item");

      // Store exec command in label data
      g_object_set_data(G_OBJECT(label), "exec", app_exec);

      // Add to container
      if (current_width > 0) {
        current_width += LAUNCHER_ELEMENT_GAP;
      }
      current_width += button_width;
      gtk_box_append(GTK_BOX(apps_container), label);
      filtered_apps = g_list_append(filtered_apps, g_strdup(app_entry));
      button_list = g_list_append(button_list, label);  // Track label for selection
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
  
  // Set initial selection to first button if any exist
  if (button_list) {
    selected_index = 0;
    update_selection();
  } else {
    selected_index = -1;
  }
}

// Update visual selection indicator
static void update_selection(void) {
  int index = 0;
  for (GList *l = button_list; l != NULL; l = l->next, index++) {
    GtkWidget *item = GTK_WIDGET(l->data);
    if (index == selected_index) {
      gtk_widget_add_css_class(item, "app-item-selected");
    } else {
      gtk_widget_remove_css_class(item, "app-item-selected");
    }
  }
}

// Launch selected item or raw input text (like mew)
static void launch_selected_or_input(void) {
  const char *input_text = gtk_editable_get_text(GTK_EDITABLE(entry));
  
  // If selection exists, launch selected item
  if (selected_index >= 0 && button_list) {
    GList *selected_item = g_list_nth(button_list, selected_index);
    if (selected_item) {
      GtkWidget *item = GTK_WIDGET(selected_item->data);
      char *exec = (char *)g_object_get_data(G_OBJECT(item), "exec");
      if (exec) {
        char *command = g_strdup_printf("%s &", exec);
        system(command);
        g_free(command);
        if (launcher_window) {
          gtk_window_close(GTK_WINDOW(launcher_window));
        }
        return;
      }
    }
  }
  
  // Otherwise, if input text is not empty, try to launch it as a command
  if (input_text && strlen(input_text) > 0) {
    char *command = g_strdup_printf("%s &", input_text);
    system(command);
    g_free(command);
    if (launcher_window) {
      gtk_window_close(GTK_WINDOW(launcher_window));
    }
  }
}

// Wrapper for entry activate signal
static void on_entry_activate(GtkEntry *entry_widget, gpointer user_data) {
  launch_selected_or_input();
}

// Handle entry text change
static void on_entry_changed(GtkEditable *editable, gpointer user_data) {
  const char *text = gtk_editable_get_text(editable);
  filter_applications(text);
}


// Handle key press events (mew-style navigation)
static gboolean on_key_press(GtkEventControllerKey *controller,
                              guint keyval, guint keycode,
                              GdkModifierType state, gpointer user_data) {
  int button_count = g_list_length(button_list);
  
  switch (keyval) {
    case GDK_KEY_Escape:
      gtk_window_close(GTK_WINDOW(user_data));
      return TRUE;
      
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
      // Move selection left, or if at start, do nothing
      if (selected_index > 0) {
        selected_index--;
        update_selection();
        return TRUE;
      }
      return FALSE;  // Let entry handle cursor movement
      
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
      // Move selection right
      if (selected_index >= 0 && selected_index < button_count - 1) {
        selected_index++;
        update_selection();
        return TRUE;
      }
      return FALSE;  // Let entry handle cursor movement
      
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      // Move to previous item (same as left for horizontal layout)
      if (selected_index > 0) {
        selected_index--;
        update_selection();
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      // Move to next item (same as right for horizontal layout)
      if (selected_index >= 0 && selected_index < button_count - 1) {
        selected_index++;
        update_selection();
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home:
      // Jump to first item
      if (button_count > 0) {
        selected_index = 0;
        update_selection();
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_End:
    case GDK_KEY_KP_End:
      // Jump to last item
      if (button_count > 0) {
        selected_index = button_count - 1;
        update_selection();
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Tab:
      // Auto-complete: fill input with selected item text (like mew)
      if (selected_index >= 0 && button_list) {
        GList *selected_item = g_list_nth(button_list, selected_index);
        if (selected_item) {
          GtkWidget *label = GTK_WIDGET(selected_item->data);
          if (GTK_IS_LABEL(label)) {
            const char *text = gtk_label_get_text(GTK_LABEL(label));
            gtk_editable_set_text(GTK_EDITABLE(entry), text);
            // Move cursor to end
            gtk_editable_set_position(GTK_EDITABLE(entry), -1);
            // Trigger filtering with new text
            filter_applications(text);
            return TRUE;
          }
        }
      }
      return FALSE;
      
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
      // Let entry's activate signal handle this - don't intercept
      return FALSE;
      
    default:
      return FALSE;
  }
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
      ".app-item {"
      "  padding: 0px;"
      "}"
      ".app-item-selected {"
      "  background-color: rgba(%u, %u, %u, 0.8);"
      "  border: 1px solid rgba(%u, %u, %u, %.2f);"
      "  border-radius: 3px;"
      "  padding: 2px 4px;"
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
      border_r, border_g, border_b, LAUNCHER_BACKGROUND_OPACITY);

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
  // Connect to both window and entry to catch all keys
  GtkEventController *key_controller = gtk_event_controller_key_new();
  g_signal_connect(key_controller, "key-pressed",
                   G_CALLBACK(on_key_press), launcher_window);
  gtk_widget_add_controller(launcher_window, key_controller);
  
  // Also connect to entry for better key handling
  GtkEventController *entry_key_controller = gtk_event_controller_key_new();
  g_signal_connect(entry_key_controller, "key-pressed",
                   G_CALLBACK(on_key_press), launcher_window);
  gtk_widget_add_controller(entry, entry_key_controller);
  
  // Connect to entry's activate signal - this is the primary way to handle Return key
  g_signal_connect(entry, "activate", G_CALLBACK(on_entry_activate), NULL);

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

