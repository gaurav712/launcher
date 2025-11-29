#include "filter.h"
#include "config.h"
#include <glib.h>
#include <gtk/gtk.h>
#include <string.h>

// Forward declaration for update_selection
void update_selection(GList *button_list, int selected_index);

// Tokenized matching like mew - checks if all tokens match
static gboolean tokens_match(const char *app_name, char **tokens, int token_count) {
  if (token_count == 0 || !app_name || !tokens) {
    return token_count == 0;
  }
  
  char *app_lower = g_ascii_strdown(app_name, -1);
  gboolean all_match = TRUE;
  
  for (int i = 0; i < token_count && tokens[i]; i++) {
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
    if (exec)
      g_free(exec);
    gtk_box_remove(GTK_BOX(apps_container), child);
  }

  // Tokenize search text (like mew)
  char **tokens = NULL;
  int token_count = 0;
  if (search_text && strlen(search_text) > 0 && strlen(search_text) < 1024) {
    tokens = g_strsplit(search_text, " ", -1);
    for (token_count = 0; tokens[token_count] != NULL; token_count++);
  }

  // Build list of matches with scores (mew style: exact, prefix, substring)
  GList *exact_matches = NULL;
  GList *prefix_matches = NULL;
  GList *substring_matches = NULL;
  
  if (search_text == NULL || strlen(search_text) == 0 || token_count == 0) {
    // Show all binaries with score 0
    for (GList *l = binaries; l != NULL; l = l->next) {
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
    for (GList *l = binaries; l != NULL; l = l->next) {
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
    char *app_entry = match->app_entry;
    char *pipe_pos = strstr(app_entry, "|");
    if (pipe_pos == NULL) {
      g_free(match->app_entry);
      g_free(match);
      continue;
    }
    
    char *app_name = g_strndup(app_entry, pipe_pos - app_entry);
    char *app_exec = g_strdup(pipe_pos + 1);

    // Create label for the app
    GtkWidget *label = gtk_label_new(app_name);
    gtk_widget_add_css_class(label, "app-item");

    // Store exec command in label data
    g_object_set_data(G_OBJECT(label), "exec", app_exec);

    // Add to container
    gtk_box_append(GTK_BOX(apps_container), label);
    *filtered_binaries = g_list_append(*filtered_binaries, g_strdup(app_entry));
    *button_list = g_list_append(*button_list, label);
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

