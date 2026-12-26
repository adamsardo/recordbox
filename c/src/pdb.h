#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"

//
// Reader and writer for the players' page database (export.pdb and exportExt.pdb).
//
// The file is a row of 4096-byte pages. Page 0 lists the tables; each table is a chain of
// pages, an index page first. Rows sit in a heap at the start of a data page, and are found
// through groups of 16 row offsets stored backwards from the end of the page.
//

#define PDB_PAGE 4096
#define PDB_MAX_TABLES 64
#define PDB_MAX_STRING_CHARS 255

// Largest row a page can hold, its padding included.
#define PDB_MAX_ROW 4048

// Data pages an index page can list, when a table has index entries.
#define PDB_MAX_INDEX_ENTRIES 1004

enum pdb_status {
	PDB_OK = 0,
	PDB_ERR_MEMORY,
	PDB_ERR_HEADER,
	PDB_ERR_CHAIN,
	PDB_ERR_PAGE,
	PDB_ERR_TEXT,
	PDB_ERR_ROW_SIZE,
	PDB_ERR_TOO_LARGE,
};

enum pdb_table_type {
	PDB_TRACKS = 0,
	PDB_GENRES = 1,
	PDB_ARTISTS = 2,
	PDB_ALBUMS = 3,
	PDB_LABELS = 4,
	PDB_KEYS = 5,
	PDB_COLORS = 6,
	PDB_PLAYLIST_TREE = 7,
	PDB_PLAYLIST_ENTRIES = 8,
	PDB_HISTORY_PLAYLISTS = 11,
	PDB_HISTORY_ENTRIES = 12,
	PDB_ARTWORK = 13,
	PDB_COLUMNS = 16,
	PDB_MENU = 17,
	PDB_HISTORY = 19,
};

struct pdb_table_ref {
	uint32_t type;
	uint32_t empty;
	uint32_t first;
	uint32_t last;
};

// A view on a database in memory: `data` belongs to the caller and must outlive it.
struct pdb {
	const uint8_t *data;
	size_t len;
	size_t page_size;
	size_t table_count;
	struct pdb_table_ref tables[PDB_MAX_TABLES];
};

// Walks over the present rows of one table.
struct pdb_iter {
	//
	// Current row, valid after pdb_next() returned true. `len` runs to the next row in the
	// heap, so it can include up to 3 bytes of padding.
	//
	const uint8_t *row;
	size_t len;

	//
	// Position
	//
	const struct pdb *db;
	uint32_t type;
	uint32_t page;
	uint32_t last;
	size_t row_index;
	size_t pages_seen;
	bool done;

	//
	// Why the walk ended: PDB_OK at the end of the table
	//
	enum pdb_status status;
};

struct pdb_bytes {
	const uint8_t *data;
	size_t len;
};

// A table to be written.
struct pdb_table {
	uint32_t type;

	//
	// Rows, already encoded
	//
	const struct pdb_bytes *rows;
	size_t row_count;

	//
	// Whole data pages written after the rows as they are; only the page number, the table
	// type and the link to the next page are set. For tables that are not understood.
	//
	const uint8_t *raw_pages;
	size_t raw_page_count;

	//
	// Options
	//
	bool index_entries;	// list the data pages in the index page (track table)
	bool index_shift;	// set bytes 2-3 of each row to 0x20 * its index in the page
};

const char *pdb_strerror(enum pdb_status status);

//
// Reading. Nothing here reads outside the file, however damaged it is.
//

enum pdb_status pdb_open(struct pdb *db, const uint8_t *data, size_t len);
void pdb_rows(struct pdb_iter *it, const struct pdb *db, uint32_t type);
bool pdb_next(struct pdb_iter *it);

// Checks the whole structure. On failure `page` holds the page that is wrong.
enum pdb_status pdb_check(const struct pdb *db, uint32_t *page);

// Fields of a row; 0 when the field lies outside it.
uint8_t pdb_u8(const uint8_t *row, size_t len, size_t at);
uint16_t pdb_u16(const uint8_t *row, size_t len, size_t at);
uint32_t pdb_u32(const uint8_t *row, size_t len, size_t at);

//
// Strings. Text is UTF-8, without a terminating NUL.
//

// Appends the string at `pos` to `out`.
void pdb_string_read(struct buf *out, const uint8_t *data, size_t len, size_t pos);

// The same for string `index` of the offset array at `table_at`.
void pdb_row_string(struct buf *out, const uint8_t *row, size_t len, size_t table_at, size_t index, bool wide);

// Appends the encoded form of `text`, cut at PDB_MAX_STRING_CHARS characters.
enum pdb_status pdb_string_write(struct buf *out, const char *text, size_t len);

// The form used for the ISRC, the first string of a track.
void pdb_isrc_write(struct buf *out, const char *text, size_t len);

//
// Writing
//

// Appends a row: the fixed part, an offset array and the encoded strings. `wide` selects
// 16-bit offsets; without it, PDB_ERR_ROW_SIZE means the row needs them.
enum pdb_status pdb_row_write(struct buf *out, const uint8_t *fixed, size_t fixed_len, const struct pdb_bytes *strings, size_t count, bool wide);

// Appends a complete database to `out`, which must be empty.
enum pdb_status pdb_write(struct buf *out, const struct pdb_table *tables, size_t count, uint32_t unknown, uint32_t sequence);
