#include "filter.h"
#include "config.h"
#include <glib.h>
#include <gtk/gtk.h>
#include <string.h>

// Forward declaration for update_selection
void update_selection(GList *button_list, int selected_index);

// Helper to parse app entry and extract name
// Returns TRUE if valid, FALSE otherwise. Sets name_out and name_len if valid.
static gboolean parse_app_entry(const char *app_entry, char **name_out, size_t *name_len) {
  if (!app_entry) {
    return FALSE;
  }
  
  char *pipe_pos = strstr(app_entry, "|");
  if (pipe_pos == NULL || pipe_pos == app_entry) {
    return FALSE;
  }
  
  size_t len = pipe_pos - app_entry;
  if (len == 0) {
    return FALSE;
  }
  
  *name_out = g_strndup(app_entry, len);
  *name_len = len;
  return (*name_out != NULL);
}

// Tokenized matching like mew - checks if all tokens match
static gboolean tokens_match(const char *app_name, char **tokens, int token_count) {
  if (token_count == 0) {
    return TRUE; // Empty search matches everything
  }
  if (!app_name || !tokens) {
    return FALSE;
  }
  
  char *app_lower = g_ascii_strdown(app_name, -1);
  if (!app_lower) {
    return FALSE;
  }
  
  gboolean all_match = TRUE;
  
  for (int i = 0; i < token_count && tokens[i]; i++) {
    char *token_lower = g_ascii_strdown(tokens[i], -1);
    if (!token_lower) {
      all_match = FALSE;
      break;
    }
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
  if (search_text == NULL || strlen(search_text) == 0 || app_name == NULL) {
    return 0;
  }

  char *app_lower = g_ascii_strdown(app_name, -1);
  if (!app_lower) {
    return 0;
  }
  
  char *search_lower = g_ascii_strdown(search_text, -1);
  if (!search_lower) {
    g_free(app_lower);
    return 0;
  }
  
  int score = 0;
  size_t textsize = strlen(search_text);
  if (textsize > 0) {
    textsize++; // Include null terminator for strncmp
  }

  // Exact match gets highest score (like mew: !fstrncmp(text, item->text, textsize))
  if (textsize > 0 && strncmp(app_lower, search_lower, textsize) == 0) {
    score = 1000;
  }
  // Prefix match (first token is prefix) - like mew: !fstrncmp(tokv[0], item->text, len)
  else if (token_count > 0 && tokens && tokens[0]) {
    char *first_token_lower = g_ascii_strdown(tokens[0], -1);
    if (first_token_lower) {
      size_t token_len = strlen(tokens[0]);
      if (token_len > 0 && strncmp(app_lower, first_token_lower, token_len) == 0) {
        size_t app_len = strlen(app_name);
        score = 500 - (app_len > 500 ? 500 : (int)app_len); // Shorter names rank higher
      }
      // Substring match (contains all tokens)
      else {
        char *pos = g_strstr_len(app_lower, -1, first_token_lower);
        if (pos) {
          int position = (int)(pos - app_lower);
          score = 100 - (position > 100 ? 100 : position); // Earlier matches rank higher
        }
      }
      g_free(first_token_lower);
    }
  }

  g_free(app_lower);
  g_free(search_lower);
  return score;
}

// Filter binaries based on search text
void filter_binaries(const char *search_text, GList *binaries,
                     GtkWidget *entry, GtkWidget *apps_container,
                     GtkWidget *launcher_box, GList **filtered_binaries,
                     GList **button_list, int *selected_index) {
  // No need to calculate available width - we show all items in scrollable container
  
  // Clear existing filtered list
  g_list_free_full(*filtered_binaries, g_free);
  *filtered_binaries = NULL;
  g_list_free(*button_list);
  *button_list = NULL;
  *selected_index = -1;

  // Clear apps container and free exec strings
  GtkWidget *child;
  while ((child = gtk_widget_get_first_child(apps_container)) != NULL) {
    char *exec = (char *)g_object_get_data(G_OBJECT(child), "exec");
    g_free(exec);
    gtk_box_remove(GTK_BOX(apps_container), child);
  }

  // Tokenize search text (like mew)
  char **tokens = NULL;
  int token_count = 0;
  if (search_text && strlen(search_text) > 0 && strlen(search_text) < MAX_SEARCH_TEXT_LEN) {
    tokens = g_strsplit(search_text, " ", -1);
    if (tokens) {
      for (token_count = 0; tokens[token_count] != NULL; token_count++);
    }
  }

  // Build list of matches with scores (mew style: exact, prefix, substring)
  GList *exact_matches = NULL;
  GList *prefix_matches = NULL;
  GList *substring_matches = NULL;
  
  if (search_text == NULL || strlen(search_text) == 0 || token_count == 0) {
    // Show all binaries with score 0
    for (GList *l = binaries; l != NULL; l = l->next) {
      char *app_entry = (char *)l->data;
      char *app_name = NULL;
      size_t name_len = 0;
      
      if (!parse_app_entry(app_entry, &app_name, &name_len)) {
        continue;
      }
      
      AppMatch *match = g_new(AppMatch, 1);
      if (match) {
        match->app_entry = g_strdup(app_entry);
        match->match_score = 0;
        if (match->app_entry) {
          exact_matches = g_list_append(exact_matches, match);
        } else {
          g_free(match);
        }
      }
      g_free(app_name);
    }
  } else {
    // Filter and score by search text (mew style matching)
    for (GList *l = binaries; l != NULL; l = l->next) {
      char *app_entry = (char *)l->data;
      char *app_name = NULL;
      size_t name_len = 0;
      
      if (!parse_app_entry(app_entry, &app_name, &name_len)) {
        continue;
      }
      
      // Check if all tokens match
      if (!tokens_match(app_name, tokens, token_count)) {
        g_free(app_name);
        continue;
      }
      
      int score = calculate_match_score(app_name, search_text, tokens, token_count);
      AppMatch *match = g_new(AppMatch, 1);
      if (match) {
        match->app_entry = g_strdup(app_entry);
        match->match_score = score;
        if (match->app_entry) {
          // Categorize by match type (like mew)
          if (score >= 1000) {
            exact_matches = g_list_append(exact_matches, match);
          } else if (score >= 100) {
            prefix_matches = g_list_append(prefix_matches, match);
          } else {
            substring_matches = g_list_append(substring_matches, match);
          }
        } else {
          g_free(match);
        }
      }
      g_free(app_name);
    }
  }
  
  // Free tokens
  if (tokens) {
    g_strfreev(tokens);
  }
  
  // Combine matches in priority order: exact -> prefix -> substring (like mew)
  GList *matches = exact_matches;
  if (prefix_matches) {
    matches = g_list_concat(matches, prefix_matches);
  }
  if (substring_matches) {
    matches = g_list_concat(matches, substring_matches);
  }

  // Add all filtered apps to horizontal container (no width limit - scrolling enabled)
  for (GList *l = matches; l != NULL; l = l->next) {
    AppMatch *match = (AppMatch *)l->data;
    if (!match || !match->app_entry) {
      if (match) {
        g_free(match->app_entry);
        g_free(match);
      }
      continue;
    }
    
    char *app_entry = match->app_entry;
    char *app_name = NULL;
    size_t name_len = 0;
    
    if (!parse_app_entry(app_entry, &app_name, &name_len)) {
      g_free(match->app_entry);
      g_free(match);
      continue;
    }
    
    char *pipe_pos = strstr(app_entry, "|");
    char *app_exec = g_strdup(pipe_pos + 1);
    
    if (!app_exec || strlen(app_exec) == 0) {
      g_free(app_name);
      g_free(app_exec);
      g_free(match->app_entry);
      g_free(match);
      continue;
    }

    // Create label for the app
    GtkWidget *label = gtk_label_new(app_name);
    if (label) {
      gtk_widget_add_css_class(label, "app-item");

      // Store exec command in label data
      g_object_set_data(G_OBJECT(label), "exec", app_exec);

      // Add to container
      gtk_box_append(GTK_BOX(apps_container), label);
      *filtered_binaries = g_list_append(*filtered_binaries, g_strdup(app_entry));
      *button_list = g_list_append(*button_list, label);
    } else {
      g_free(app_exec);
    }
    g_free(app_name);
    g_free(match->app_entry);
    g_free(match);
  }

  g_list_free(matches);
  
  // Set initial selection to first button if any exist
  if (*button_list) {
    *selected_index = 0;
    update_selection(*button_list, *selected_index);
  } else {
    *selected_index = -1;
  }
}

