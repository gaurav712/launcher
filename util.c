#include "util.h"
#include "config.h"
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// Check if a file is executable
static gboolean is_executable(const char *path) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return FALSE;
  }
  return (st.st_mode & S_IXUSR) || (st.st_mode & S_IXGRP) || (st.st_mode & S_IXOTH);
}

// Get list of binaries from PATH environment variable only
GList *get_binaries(void) {
  GList *binaries = NULL;
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  
  const char *path_env = g_getenv("PATH");
  if (!path_env) {
    g_hash_table_unref(seen);
    return NULL;
  }
  
  // Limit PATH length to prevent resource exhaustion
  if (strlen(path_env) > MAX_PATH_ENV_LEN) {
    g_hash_table_unref(seen);
    return NULL;
  }
  
  char **path_dirs = g_strsplit(path_env, ":", -1);
  if (!path_dirs) {
    g_hash_table_unref(seen);
    return NULL;
  }
  
  for (int i = 0; path_dirs[i] != NULL; i++) {
    const char *dir_path = path_dirs[i];
    if (dir_path[0] == '\0' || strlen(dir_path) > MAX_PATH_LEN) {
      continue; // Skip empty or overly long paths
    }
    
    GDir *dir = g_dir_open(dir_path, 0, NULL);
    if (!dir) {
      continue;
    }
    
    const char *name;
    while ((name = g_dir_read_name(dir)) != NULL) {
      // Skip hidden files and limit name length
      if (name[0] == '.' || strlen(name) > MAX_FILENAME_LEN) {
        continue;
      }
      
      // Check if we've already seen this binary name
      if (g_hash_table_contains(seen, name)) {
        continue;
      }
      
      char *full_path = g_build_filename(dir_path, name, NULL);
      if (is_executable(full_path)) {
        char *binary_entry = g_strdup_printf("%s|%s", name, full_path);
        binaries = g_list_append(binaries, binary_entry);
        g_hash_table_add(seen, g_strdup(name));
      }
      g_free(full_path);
    }
    
    g_dir_close(dir);
  }
  
  g_strfreev(path_dirs);
  g_hash_table_unref(seen);
  
  return binaries;
}
