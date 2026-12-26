#pragma once

#include <stdbool.h>

#include "buf.h"

//
// Whole files. Both print the reason to stderr and return false on failure.
//

bool file_read(const char *path, struct buf *out);

// Never overwrites: fails when `path` exists.
bool file_write_new(const char *path, const struct buf *data);
