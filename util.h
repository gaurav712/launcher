#ifndef UTIL_H
#define UTIL_H

#include <glib.h>

// Get list of binaries from PATH
// Returns a GList of strings in format "name|exec"
GList *get_binaries(void);

#endif // UTIL_H
