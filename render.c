#include "render.h"
#include "filter.h"
#include "util.h"
#include "config.h"
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <graphene.h>
#include <string.h>

// Forward declarations
extern void filter_binaries(const char *search_text, GList *binaries,
                               GtkWidget *entry, GtkWidget *apps_container,
                               GtkWidget *launcher_box, GList **filtered_binaries,
                               GList **button_list, int *selected_index);

// Update visual selection indicator
void update_selection(GList *button_list, int selected_index) {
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

// Scroll to make selected item visible
static void scroll_to_selected(LauncherState *state) {
  if (state->selected_index < 0 || !state->button_list || !state->apps_scrolled) {
    return;
  }
  
  GList *selected_item = g_list_nth(state->button_list, state->selected_index);
  if (!selected_item) {
    return;
  }
  
  GtkWidget *item = GTK_WIDGET(selected_item->data);
  if (!gtk_widget_get_realized(item)) {
    return;
  }
  
  // Get the scrolled window's adjustment
  GtkAdjustment *hadj = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(state->apps_scrolled));
  if (!hadj) {
    return;
  }
  
  // Get item position and size relative to apps_container
  graphene_point_t point = GRAPHENE_POINT_INIT(0, 0);
  graphene_point_t result;
  if (!gtk_widget_compute_point(item, state->apps_container, &point, &result)) {
    return;
  }
  
  double item_x = result.x;
  int item_width = gtk_widget_get_width(item);
  
  // Get viewport bounds
  double view_start = gtk_adjustment_get_value(hadj);
  double view_width = gtk_adjustment_get_page_size(hadj);
  double view_end = view_start + view_width;
  
  // Scroll if item is outside viewport
  if (item_x < view_start) {
    // Item is to the left - scroll to show it at the start
    gtk_adjustment_set_value(hadj, item_x);
  } else if (item_x + item_width > view_end) {
    // Item is to the right - scroll to show it at the end
    gtk_adjustment_set_value(hadj, item_x + item_width - view_width);
  }
}

// Launch selected item or raw input text (like mew)
void launch_selected_or_input(LauncherState *state) {
  const char *input_text = gtk_editable_get_text(GTK_EDITABLE(state->entry));
  
  // If selection exists, launch selected item
  if (state->selected_index >= 0 && state->button_list) {
    GList *selected_item = g_list_nth(state->button_list, state->selected_index);
    if (selected_item) {
      GtkWidget *item = GTK_WIDGET(selected_item->data);
      char *exec = (char *)g_object_get_data(G_OBJECT(item), "exec");
      if (exec && strlen(exec) > 0 && strlen(exec) < MAX_EXEC_PATH_LEN) {
        // Exec path is trusted (from our binary list), but validate basic safety
        if (strpbrk(exec, "\n\r\t") == NULL) {
          char *argv[] = {exec, NULL};
          GError *error = NULL;
          if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &error)) {
            if (state->launcher_window) {
              gtk_window_close(GTK_WINDOW(state->launcher_window));
            }
          } else {
            g_error_free(error);
          }
        }
        return;
      }
    }
  }
  
  // Otherwise, if input text is not empty, try to launch it as a command
  if (input_text && strlen(input_text) > 0 && strlen(input_text) < MAX_EXEC_PATH_LEN) {
    // Block dangerous shell metacharacters that could be used for injection
    // g_spawn_async doesn't use a shell, but we validate anyway for safety
    if (strpbrk(input_text, ";&|`$(){}[]<>\"'\\\n\r\t") == NULL) {
      // Simple space-separated argument parsing (no shell interpretation)
      char **argv = g_strsplit(input_text, " ", -1);
      if (argv && argv[0] && strlen(argv[0]) > 0) {
        GError *error = NULL;
        if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &error)) {
          if (state->launcher_window) {
            gtk_window_close(GTK_WINDOW(state->launcher_window));
          }
        } else {
          g_error_free(error);
        }
        g_strfreev(argv);
      } else {
        g_strfreev(argv);
      }
    }
  }
}

// Set window width when realized (to get correct monitor)
static void on_window_realize(GtkWidget *widget, gpointer user_data) {
  // Get the monitor this window is on
  GdkDisplay *display = gtk_widget_get_display(widget);
  if (!display) {
    return;
  }
  
  GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
  if (!surface) {
    return;
  }
  
  GdkMonitor *monitor = NULL;
  
  // Try to get monitor at surface location
  monitor = gdk_display_get_monitor_at_surface(display, surface);
  
  // If that fails, try first monitor as fallback
  if (!monitor || !GDK_IS_MONITOR(monitor)) {
    GListModel *monitors = gdk_display_get_monitors(display);
    if (monitors && g_list_model_get_n_items(monitors) > 0) {
      GObject *monitor_obj = g_list_model_get_item(monitors, 0);
      if (monitor_obj && GDK_IS_MONITOR(monitor_obj)) {
        monitor = GDK_MONITOR(monitor_obj);
        g_object_ref(monitor);
      }
      if (monitor_obj) {
        g_object_unref(monitor_obj);
      }
    }
  } else {
    // Monitor from get_monitor_at_surface needs to be ref'd if we're going to unref it
    g_object_ref(monitor);
  }
  
  if (monitor && GDK_IS_MONITOR(monitor)) {
    GdkRectangle geometry;
    gdk_monitor_get_geometry(monitor, &geometry);
    int window_width = geometry.width - (2 * LAUNCHER_PADDING_HORIZONTAL);
    gtk_window_set_default_size(GTK_WINDOW(widget), window_width, -1);
    g_object_unref(monitor);
  }
}

// Wrapper for entry activate signal
static void on_entry_activate(GtkEntry *entry_widget, gpointer user_data) {
  LauncherState *state = (LauncherState *)user_data;
  launch_selected_or_input(state);
}

// Handle entry text change
static void on_entry_changed(GtkEditable *editable, gpointer user_data) {
  LauncherState *state = (LauncherState *)user_data;
  const char *text = gtk_editable_get_text(editable);
  filter_binaries(text, state->binaries, state->entry, 
                     state->apps_container, state->launcher_box,
                     &state->filtered_binaries, &state->button_list, 
                     &state->selected_index);
}

// Handle key press events (mew-style navigation)
static gboolean on_key_press(GtkEventControllerKey *controller,
                              guint keyval, guint keycode,
                              GdkModifierType state, gpointer user_data) {
  LauncherState *launcher_state = (LauncherState *)user_data;
  int button_count = g_list_length(launcher_state->button_list);
  
  switch (keyval) {
    case GDK_KEY_Escape:
      gtk_window_close(GTK_WINDOW(launcher_state->launcher_window));
      return TRUE;
      
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
      // Move selection left, or if at start, do nothing
      if (launcher_state->selected_index > 0) {
        launcher_state->selected_index--;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;  // Let entry handle cursor movement
      
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
      // Move selection right
      if (launcher_state->selected_index >= 0 && launcher_state->selected_index < button_count - 1) {
        launcher_state->selected_index++;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;  // Let entry handle cursor movement
      
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      // Move to previous item (same as left for horizontal layout)
      if (launcher_state->selected_index > 0) {
        launcher_state->selected_index--;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      // Move to next item (same as right for horizontal layout)
      if (launcher_state->selected_index >= 0 && launcher_state->selected_index < button_count - 1) {
        launcher_state->selected_index++;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home:
      // Jump to first item
      if (button_count > 0) {
        launcher_state->selected_index = 0;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_End:
    case GDK_KEY_KP_End:
      // Jump to last item
      if (button_count > 0) {
        launcher_state->selected_index = button_count - 1;
        update_selection(launcher_state->button_list, launcher_state->selected_index);
        scroll_to_selected(launcher_state);
        return TRUE;
      }
      return FALSE;
      
    case GDK_KEY_Tab:
      // Auto-complete: fill input with selected item text (like mew)
      if (launcher_state->selected_index >= 0 && launcher_state->button_list) {
        GList *selected_item = g_list_nth(launcher_state->button_list, launcher_state->selected_index);
        if (selected_item) {
          GtkWidget *label = GTK_WIDGET(selected_item->data);
          if (GTK_IS_LABEL(label)) {
            const char *text = gtk_label_get_text(GTK_LABEL(label));
            gtk_editable_set_text(GTK_EDITABLE(launcher_state->entry), text);
            // Move cursor to end
            gtk_editable_set_position(GTK_EDITABLE(launcher_state->entry), -1);
            // Trigger filtering with new text
            filter_binaries(text, launcher_state->binaries, launcher_state->entry,
                              launcher_state->apps_container, launcher_state->launcher_box,
                              &launcher_state->filtered_binaries, &launcher_state->button_list,
                              &launcher_state->selected_index);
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

void create_launcher(GtkApplication *app, LauncherState *state) {
  state->launcher_window = gtk_application_window_new(app);
  gtk_layer_init_for_window(GTK_WINDOW(state->launcher_window));
  gtk_layer_set_namespace(GTK_WINDOW(state->launcher_window), LAUNCHER_WINDOW_NAME);
  // Set layer to OVERLAY (highest layer) to overlap status bar
  gtk_layer_set_layer(GTK_WINDOW(state->launcher_window), GTK_LAYER_SHELL_LAYER_OVERLAY);

  // Enable keyboard interactivity for launcher
  gtk_layer_set_keyboard_mode(GTK_WINDOW(state->launcher_window),
                              GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);

  // Anchor to top edge (same as bar)
  gtk_layer_set_anchor(GTK_WINDOW(state->launcher_window), GTK_LAYER_SHELL_EDGE_TOP,
                       TRUE);
  gtk_layer_set_anchor(GTK_WINDOW(state->launcher_window), GTK_LAYER_SHELL_EDGE_LEFT,
                       TRUE);
  // Don't anchor to right - we'll set fixed width instead

  // Set margins for padding (same as bar)
  gtk_layer_set_margin(GTK_WINDOW(state->launcher_window), GTK_LAYER_SHELL_EDGE_TOP,
                       LAUNCHER_PADDING_TOP);
  gtk_layer_set_margin(GTK_WINDOW(state->launcher_window), GTK_LAYER_SHELL_EDGE_LEFT,
                       LAUNCHER_PADDING_HORIZONTAL);
  
  // Calculate and set fixed window width (screen width - 2 * horizontal padding)
  // Use a callback to set size after window is realized to ensure we get correct monitor
  g_signal_connect(state->launcher_window, "realize", G_CALLBACK(on_window_realize), state);

  // Set exclusive zone to -1 to overlap status bar (doesn't reserve space)
  gtk_layer_set_exclusive_zone(GTK_WINDOW(state->launcher_window), -1);

  // Make window background transparent
  gtk_widget_add_css_class(GTK_WIDGET(state->launcher_window), "transparent-window");

  // Create outer container with padding (transparent - no background)
  GtkWidget *outer_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_hexpand(outer_box, TRUE);
  gtk_widget_set_halign(outer_box, GTK_ALIGN_FILL);

  // Create inner launcher container (with background, border, etc.)
  state->launcher_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, LAUNCHER_ELEMENT_GAP);
  gtk_widget_set_size_request(state->launcher_box, -1, LAUNCHER_HEIGHT);
  gtk_widget_set_vexpand(state->launcher_box, FALSE);
  gtk_widget_set_hexpand(state->launcher_box, TRUE);
  gtk_widget_set_halign(state->launcher_box, GTK_ALIGN_FILL);
  gtk_widget_set_valign(state->launcher_box, GTK_ALIGN_START);
  gtk_widget_add_css_class(state->launcher_box, "launcher");

  // Create CSS for the launcher and transparent window
  GtkCssProvider *css_provider = gtk_css_provider_new();

  // Convert hex color to rgba for opacity support
  guint bg_r = 0, bg_g = 0, bg_b = 0;
  guint border_r = 0, border_g = 0, border_b = 0;
  guint selected_bg_r = 0, selected_bg_g = 0, selected_bg_b = 0;
  guint selected_text_r = 0, selected_text_g = 0, selected_text_b = 0;
  if (sscanf(LAUNCHER_BACKGROUND_COLOR, "#%02x%02x%02x", &bg_r, &bg_g, &bg_b) != 3) {
    // Fallback to default dark gray if parsing fails
    bg_r = 0x1D; bg_g = 0x20; bg_b = 0x21;
  }
  if (sscanf(LAUNCHER_BORDER_COLOR, "#%02x%02x%02x", &border_r, &border_g, &border_b) != 3) {
    // Fallback to default beige if parsing fails
    border_r = 0xEB; border_g = 0xDB; border_b = 0xB2;
  }
  if (sscanf(LAUNCHER_SELECTED_BACKGROUND_COLOR, "#%02x%02x%02x", &selected_bg_r, &selected_bg_g, &selected_bg_b) != 3) {
    // Fallback to default beige if parsing fails
    selected_bg_r = 0xEB; selected_bg_g = 0xDB; selected_bg_b = 0xB2;
  }
  if (sscanf(LAUNCHER_SELECTED_TEXT_COLOR, "#%02x%02x%02x", &selected_text_r, &selected_text_g, &selected_text_b) != 3) {
    // Fallback to default dark gray if parsing fails
    selected_text_r = 0x1D; selected_text_g = 0x20; selected_text_b = 0x21;
  }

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
      "  font-family: %s;"
      "  font-size: %dpt;"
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
      "}"
      "scrolledwindow {"
      "  border: none;"
      "  background: transparent;"
      "}"
      "scrolledwindow scrollbar {"
      "  opacity: 0;"
      "  margin-bottom: -10px;"
      "}"
      "scrolledwindow scrollbar slider {"
      "  margin-bottom: -10px;"
      "}"
      ".app-item {"
      "  padding: 0px;"
      "}"
      ".app-item-selected {"
      "  background-color: rgb(%u, %u, %u);"
      "  color: rgb(%u, %u, %u);"
      "  border: none;"
      "  border-radius: 3px;"
      "  padding: 2px 4px;"
      "}",
      bg_r, bg_g, bg_b, LAUNCHER_BACKGROUND_OPACITY, LAUNCHER_BORDER_WIDTH,
      border_r, border_g, border_b, LAUNCHER_BACKGROUND_OPACITY,
      LAUNCHER_BORDER_RADIUS, 
      LAUNCHER_CONTENT_PADDING_HORIZONTAL, LAUNCHER_CONTENT_PADDING_HORIZONTAL,
      LAUNCHER_CONTENT_PADDING_VERTICAL, LAUNCHER_CONTENT_PADDING_VERTICAL,
      LAUNCHER_HEIGHT,
      LAUNCHER_FONT, LAUNCHER_TEXT_SIZE, LAUNCHER_FONT, LAUNCHER_TEXT_SIZE,
      LAUNCHER_FONT, LAUNCHER_TEXT_SIZE,
      selected_bg_r, selected_bg_g, selected_bg_b,
      selected_text_r, selected_text_g, selected_text_b);

  gtk_css_provider_load_from_string(css_provider, css);
  gtk_style_context_add_provider_for_display(
      gdk_display_get_default(), GTK_STYLE_PROVIDER(css_provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_free(css);
  g_object_unref(css_provider);

  // Create entry field
  state->entry = gtk_entry_new();
  gtk_widget_set_vexpand(state->entry, FALSE);
  gtk_widget_set_hexpand(state->entry, FALSE);
  gtk_widget_set_size_request(state->entry, 200, -1); // Fixed width for entry
  g_signal_connect(state->entry, "changed", G_CALLBACK(on_entry_changed), state);
  gtk_box_append(GTK_BOX(state->launcher_box), state->entry);

  // Create scrolled window for apps container
  state->apps_scrolled = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(state->apps_scrolled, FALSE);
  gtk_widget_set_hexpand(state->apps_scrolled, TRUE);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(state->apps_scrolled),
                                  GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(state->apps_scrolled), FALSE);
  gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(state->apps_scrolled), FALSE);
  
  // Create horizontal container for apps
  state->apps_container = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, LAUNCHER_ELEMENT_GAP);
  gtk_widget_set_vexpand(state->apps_container, FALSE);
  gtk_widget_set_hexpand(state->apps_container, FALSE); // Don't expand - let it be as wide as content
  gtk_widget_set_halign(state->apps_container, GTK_ALIGN_START);
  gtk_widget_set_valign(state->apps_container, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class(state->apps_container, "apps-container");
  
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(state->apps_scrolled), state->apps_container);
  gtk_box_append(GTK_BOX(state->launcher_box), state->apps_scrolled);

  gtk_box_append(GTK_BOX(outer_box), state->launcher_box);
  gtk_window_set_child(GTK_WINDOW(state->launcher_window), outer_box);

  // Connect key press handler using event controller
  // Connect to both window and entry to catch all keys
  GtkEventController *key_controller = gtk_event_controller_key_new();
  g_signal_connect(key_controller, "key-pressed",
                   G_CALLBACK(on_key_press), state);
  gtk_widget_add_controller(state->launcher_window, key_controller);
  
  // Also connect to entry for better key handling
  GtkEventController *entry_key_controller = gtk_event_controller_key_new();
  g_signal_connect(entry_key_controller, "key-pressed",
                   G_CALLBACK(on_key_press), state);
  gtk_widget_add_controller(state->entry, entry_key_controller);
  
  // Connect to entry's activate signal - this is the primary way to handle Return key
  g_signal_connect(state->entry, "activate", G_CALLBACK(on_entry_activate), state);

  // Load binaries
  state->binaries = get_binaries();
  filter_binaries(NULL, state->binaries, state->entry,
                     state->apps_container, state->launcher_box,
                     &state->filtered_binaries, &state->button_list,
                     &state->selected_index);

  // Focus entry on show
  g_signal_connect(state->launcher_window, "show",
                   G_CALLBACK(gtk_widget_grab_focus), state->entry);

  gtk_widget_set_visible(state->launcher_window, TRUE);
  gtk_widget_grab_focus(state->entry);
}

