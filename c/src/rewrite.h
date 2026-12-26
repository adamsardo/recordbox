#pragma once

#include "anlz.h"
#include "buf.h"
#include "pdb.h"

//
// Reading a file and building it again from what was read
//

// Tables from `raw_from` on are copied page by page, the others row by row.
enum pdb_status pdb_rewrite(struct buf *out, const struct pdb *db, uint32_t raw_from);

enum anlz_status anlz_rewrite(struct buf *out, const uint8_t *data, size_t len);
