#include "pdb.h"

#include <stdlib.h>
#include <string.h>

#include "bytes.h"

#define FILE_HEADER 28
#define TABLE_REF 16
#define HEAP_START 0x28
#define GROUP_BYTES 36
#define ROWS_PER_GROUP 16

#define PAGE_FLAGS 27
#define FLAG_NOT_DATA 0x40

#define INDEX_START 0x20
#define INDEX_ENTRIES (INDEX_START + 28)
#define INDEX_END (PDB_PAGE - 20)
#define NO_PAGE 0x03ffffffu
#define EMPTY_ENTRY 0x1ffffff8u

const char *pdb_strerror(enum pdb_status status)
{
	switch (status) {
	case PDB_OK:
		return "ok";
	case PDB_ERR_MEMORY:
		return "out of memory";
	case PDB_ERR_HEADER:
		return "not a database, or its header is damaged";
	case PDB_ERR_CHAIN:
		return "a table's chain of pages is broken";
	case PDB_ERR_PAGE:
		return "a page is damaged";
	case PDB_ERR_TEXT:
		return "text is not valid UTF-8";
	case PDB_ERR_ROW_SIZE:
		return "a row does not fit";
	case PDB_ERR_TOO_LARGE:
		return "too many tables or pages";
	}
	return "unknown error";
}

static size_t align4(size_t n)
{
	return (n + 3) & ~(size_t)3;
}

// Bytes the row offsets of `n` rows take at the end of a page.
static size_t groups_bytes(size_t n)
{
	if (n == 0)
		return 0;

	size_t full = (n - 1) / ROWS_PER_GROUP;
	return full * GROUP_BYTES + 4 + 2 * (n - full * ROWS_PER_GROUP);
}

// ---------------------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------------------

enum pdb_status pdb_open(struct pdb *db, const uint8_t *data, size_t len)
{
	memset(db, 0, sizeof(*db));
	if (len < FILE_HEADER)
		return PDB_ERR_HEADER;

	size_t page_size = get_le32(data + 4);
	size_t count = get_le32(data + 8);
	if (page_size < 512 || page_size > 65536)
		return PDB_ERR_HEADER;
	if (count > PDB_MAX_TABLES || FILE_HEADER + count * TABLE_REF > len)
		return PDB_ERR_HEADER;

	db->data = data;
	db->len = len;
	db->page_size = page_size;
	db->table_count = count;
	for (size_t i = 0; i < count; i++) {
		const uint8_t *p = data + FILE_HEADER + i * TABLE_REF;

		db->tables[i].type = get_le32(p);
		db->tables[i].empty = get_le32(p + 4);
		db->tables[i].first = get_le32(p + 8);
		db->tables[i].last = get_le32(p + 12);
	}
	return PDB_OK;
}

static const uint8_t *page_at(const struct pdb *db, uint32_t page)
{
	if (page >= db->len / db->page_size)
		return NULL;
	return db->data + (size_t)page * db->page_size;
}

static size_t page_row_count(const uint8_t *pg)
{
	return get_le16(pg + 24) & 0x1fff;
}

static bool is_data_page(const uint8_t *pg, uint32_t type)
{
	return get_le32(pg + 8) == type && !(pg[PAGE_FLAGS] & FLAG_NOT_DATA);
}

// Finds row `i`. Returns false when its offset would lie outside the page.
static bool page_row(const uint8_t *pg, size_t page_size, size_t i, size_t *off, bool *present)
{
	size_t back = i / ROWS_PER_GROUP * GROUP_BYTES;
	size_t k = i % ROWS_PER_GROUP;

	if (back + 6 + 2 * k + HEAP_START > page_size)
		return false;

	const uint8_t *group = pg + page_size - back;
	*off = get_le16(group - 6 - 2 * k);
	*present = get_le16(group - 4) >> k & 1;
	return true;
}

// Where the row at `off` ends: at the next row, or at the end of the used heap.
static size_t page_row_end(const uint8_t *pg, size_t page_size, size_t off)
{
	size_t end = get_le16(pg + 30);
	size_t n = page_row_count(pg);

	if (end > page_size - HEAP_START)
		end = page_size - HEAP_START;
	for (size_t i = 0; i < n; i++) {
		size_t other;
		bool present;

		if (!page_row(pg, page_size, i, &other, &present))
			break;
		if (other > off && other < end)
			end = other;
	}
	return end;
}

void pdb_rows(struct pdb_iter *it, const struct pdb *db, uint32_t type)
{
	memset(it, 0, sizeof(*it));
	it->db = db;
	it->type = type;
	it->done = true;
	for (size_t i = 0; i < db->table_count; i++) {
		if (db->tables[i].type == type) {
			it->page = db->tables[i].first;
			it->last = db->tables[i].last;
			it->done = false;
			break;
		}
	}
}

static bool iter_stop(struct pdb_iter *it, enum pdb_status status)
{
	it->done = true;
	it->status = status;
	it->row = NULL;
	it->len = 0;
	return false;
}

bool pdb_next(struct pdb_iter *it)
{
	if (it->done)
		return false;

	const struct pdb *db = it->db;
	for (;;) {
		const uint8_t *pg = page_at(db, it->page);
		if (!pg)
			return iter_stop(it, PDB_ERR_CHAIN);

		size_t n = is_data_page(pg, it->type) ? page_row_count(pg) : 0;
		while (it->row_index < n) {
			size_t off;
			bool present;

			if (!page_row(pg, db->page_size, it->row_index, &off, &present))
				return iter_stop(it, PDB_ERR_PAGE);
			it->row_index++;
			if (!present)
				continue;

			size_t end = page_row_end(pg, db->page_size, off);
			if (off >= end)
				return iter_stop(it, PDB_ERR_PAGE);
			it->row = pg + HEAP_START + off;
			it->len = end - off;
			return true;
		}

		if (it->page == it->last)
			return iter_stop(it, PDB_OK);
		// More pages than the file has: the chain runs in a circle.
		if (++it->pages_seen >= db->len / db->page_size)
			return iter_stop(it, PDB_ERR_CHAIN);
		it->page = get_le32(pg + 12);
		it->row_index = 0;
	}
}

static bool check_data_page(const uint8_t *pg, size_t page_size)
{
	size_t n = page_row_count(pg);
	size_t used = get_le16(pg + 30);

	if (HEAP_START + used + groups_bytes(n) > page_size)
		return false;
	for (size_t i = 0; i < n; i++) {
		size_t off;
		bool present;

		if (!page_row(pg, page_size, i, &off, &present))
			return false;
		if (present && off >= used)
			return false;
	}
	return true;
}

enum pdb_status pdb_check(const struct pdb *db, uint32_t *page)
{
	size_t pages = db->len / db->page_size;

	*page = 0;
	if (db->len % db->page_size != 0)
		return PDB_ERR_HEADER;

	for (size_t t = 0; t < db->table_count; t++) {
		const struct pdb_table_ref *ref = &db->tables[t];
		uint32_t at = ref->first;

		for (size_t seen = 0;; seen++) {
			const uint8_t *pg = page_at(db, at);

			*page = at;
			if (!pg || seen >= pages)
				return PDB_ERR_CHAIN;
			if (get_le32(pg + 4) != at || get_le32(pg + 8) != ref->type)
				return PDB_ERR_PAGE;
			if (is_data_page(pg, ref->type) && !check_data_page(pg, db->page_size))
				return PDB_ERR_PAGE;
			if (at == ref->last)
				break;
			at = get_le32(pg + 12);
		}
	}
	*page = 0;
	return PDB_OK;
}

uint8_t pdb_u8(const uint8_t *row, size_t len, size_t at)
{
	return at < len ? row[at] : 0;
}

uint16_t pdb_u16(const uint8_t *row, size_t len, size_t at)
{
	return len >= 2 && at <= len - 2 ? get_le16(row + at) : 0;
}

uint32_t pdb_u32(const uint8_t *row, size_t len, size_t at)
{
	return len >= 4 && at <= len - 4 ? get_le32(row + at) : 0;
}

// ---------------------------------------------------------------------------------------
// Strings
//
// Short ASCII:  (len + 1) << 1 | 1, text
// Long ASCII:   0x40, u16 len + 4, 0, text
// UTF-16LE:     0x90, u16 len + 4, 0, text
// ISRC:         0x90, u16 len + 6, 0, 0x03, ASCII text, NUL
// ---------------------------------------------------------------------------------------

static bool is_isrc(const uint8_t *body, size_t len)
{
	if (len < 3 || body[0] != 3 || body[len - 1] != 0)
		return false;
	for (size_t i = 1; i < len - 1; i++) {
		if (body[i] < 0x20 || body[i] > 0x7e)
			return false;
	}
	return true;
}

void pdb_string_read(struct buf *out, const uint8_t *data, size_t len, size_t pos)
{
	if (pos >= len)
		return;

	uint8_t kind = data[pos];
	size_t left = len - pos;
	if (kind & 1) {
		size_t n = kind >> 1;

		n = n ? n - 1 : 0;
		if (n > left - 1)
			n = left - 1;
		buf_add_utf8_lossy(out, data + pos + 1, n);
		return;
	}
	if (left < 4 || (kind != 0x40 && kind != 0x90))
		return;

	const uint8_t *body = data + pos + 4;
	size_t n = get_le16(data + pos + 1);
	n = n > 4 ? n - 4 : 0;
	if (n > left - 4)
		n = left - 4;

	if (kind == 0x40)
		buf_add_utf8_lossy(out, body, n);
	else if (is_isrc(body, n))
		buf_add(out, body + 1, n - 2);
	else
		buf_add_utf16_lossy(out, body, n / 2, false);
}

void pdb_row_string(struct buf *out, const uint8_t *row, size_t len, size_t table_at, size_t index, bool wide)
{
	size_t at = wide ? table_at + 2 + index * 2 : table_at + 1 + index;

	if (at + (wide ? 2 : 1) > len)
		return;
	pdb_string_read(out, row, len, wide ? get_le16(row + at) : row[at]);
}

static void long_header(struct buf *out, uint8_t kind, size_t len)
{
	uint8_t h[4] = { kind, 0, 0, 0 };

	put_le16(h + 1, (uint16_t)len);
	buf_add(out, h, sizeof(h));
}

enum pdb_status pdb_string_write(struct buf *out, const char *text, size_t len)
{
	const uint8_t *s = (const uint8_t *)text;
	bool ascii = true;
	size_t units = 0;
	size_t end = 0;
	uint32_t cp;
	size_t bad;

	for (size_t chars = 0; chars < PDB_MAX_STRING_CHARS && end < len; chars++) {
		size_t n = utf8_decode(s + end, len - end, &cp, &bad);

		if (!n)
			return PDB_ERR_TEXT;
		ascii = ascii && n == 1;
		units += n == 4 ? 2 : 1;
		end += n;
	}

	if (ascii && end <= 126) {
		buf_add_u8(out, (uint8_t)((end + 1) << 1 | 1));
		buf_add(out, s, end);
	} else if (ascii) {
		long_header(out, 0x40, end + 4);
		buf_add(out, s, end);
	} else {
		long_header(out, 0x90, units * 2 + 4);
		for (size_t i = 0; i < end;) {
			uint8_t u[4];

			i += utf8_decode(s + i, end - i, &cp, &bad);
			if (cp < 0x10000) {
				put_le16(u, (uint16_t)cp);
				buf_add(out, u, 2);
			} else {
				put_le16(u, (uint16_t)(0xd800 + ((cp - 0x10000) >> 10)));
				put_le16(u + 2, (uint16_t)(0xdc00 + ((cp - 0x10000) & 0x3ff)));
				buf_add(out, u, 4);
			}
		}
	}
	return out->failed ? PDB_ERR_MEMORY : PDB_OK;
}

void pdb_isrc_write(struct buf *out, const char *text, size_t len)
{
	uint8_t keep[64];
	size_t n = 0;

	for (size_t i = 0; i < len && n < sizeof(keep); i++) {
		uint8_t c = (uint8_t)text[i];

		if (c >= 0x20 && c <= 0x7e)
			keep[n++] = c;
	}
	if (n == 0) {
		buf_add_u8(out, 3);
		return;
	}
	long_header(out, 0x90, n + 6);
	buf_add_u8(out, 3);
	buf_add(out, keep, n);
	buf_add_u8(out, 0);
}

// ---------------------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------------------

enum pdb_status pdb_row_write(struct buf *out, const uint8_t *fixed, size_t fixed_len, const struct pdb_bytes *strings, size_t count, bool wide)
{
	size_t width = wide ? 2 : 1;
	size_t start = out->len;
	size_t limit = wide ? 0xffff : 0xff;

	if (fixed_len > PDB_MAX_ROW || count > PDB_MAX_ROW)
		return PDB_ERR_ROW_SIZE;

	buf_add(out, fixed, fixed_len);
	buf_add_zeros(out, width * (count + 1));
	if (out->failed)
		return PDB_ERR_MEMORY;
	out->data[start + fixed_len] = 3;

	for (size_t i = 0; i < count; i++) {
		// Both long forms start on a 4-byte boundary.
		if (strings[i].len && (strings[i].data[0] == 0x90 || strings[i].data[0] == 0x40))
			buf_add_zeros(out, align4(out->len - start) - (out->len - start));

		size_t off = out->len - start;
		if (off > limit) {
			out->len = start;
			return PDB_ERR_ROW_SIZE;
		}
		buf_add(out, strings[i].data, strings[i].len);
		if (out->failed)
			return PDB_ERR_MEMORY;

		uint8_t *at = out->data + start + fixed_len + width * (i + 1);
		if (wide)
			put_le16(at, (uint16_t)off);
		else
			*at = (uint8_t)off;
	}
	return PDB_OK;
}

// How many rows from `from` on go into one page.
static size_t rows_in_page(const struct pdb_table *t, size_t from)
{
	size_t used = 0;
	size_t n = 0;

	while (from + n < t->row_count) {
		size_t len = align4(t->rows[from + n].len);

		if (n && HEAP_START + used + len + groups_bytes(n + 1) > PDB_PAGE)
			break;
		used += len;
		n++;
	}
	return n;
}

static size_t count_row_pages(const struct pdb_table *t)
{
	size_t pages = 0;

	for (size_t at = 0; at < t->row_count; at += rows_in_page(t, at))
		pages++;
	return pages;
}

static void write_index_page(uint8_t *pg, const struct pdb_table *t, uint32_t page, size_t data_pages)
{
	uint8_t *ix = pg + INDEX_START;
	uint16_t entries = t->index_entries ? (uint16_t)data_pages : 0;
	size_t at = INDEX_ENTRIES;

	// The next page is the first data page, or the empty page when there is none.
	put_le32(pg + 4, page);
	put_le32(pg + 8, t->type);
	put_le32(pg + 12, page + 1);
	put_le32(pg + 16, 1);
	pg[PAGE_FLAGS] = 0x64;

	put_le16(ix, 0x1fff);
	put_le16(ix + 2, 0x1fff);
	put_le16(ix + 4, 0x03ec);
	put_le16(ix + 6, entries);
	put_le32(ix + 8, page);
	put_le32(ix + 12, data_pages ? page + 1 : NO_PAGE);
	put_le32(ix + 16, NO_PAGE);
	put_le32(ix + 20, 0);
	put_le16(ix + 24, entries);
	put_le16(ix + 26, 0x1fff);
	for (uint32_t i = 0; i < entries; i++, at += 4)
		put_le32(pg + at, (page + 1 + i) << 3);
	for (; at + 4 <= INDEX_END; at += 4)
		put_le32(pg + at, EMPTY_ENTRY);
}

static void write_data_page(uint8_t *pg, const struct pdb_table *t, uint32_t page, uint32_t seq, size_t from, size_t n)
{
	size_t used = 0;

	put_le32(pg + 4, page);
	put_le32(pg + 8, t->type);
	put_le32(pg + 12, page + 1);
	put_le32(pg + 16, seq);
	// 13 bits of row offsets, 11 bits of present rows, then the page flags.
	put_le32(pg + 24, (uint32_t)n | (uint32_t)n << 13 | 0x24u << 24);

	for (size_t i = 0; i < n; i++) {
		const struct pdb_bytes *row = &t->rows[from + i];
		uint8_t *to = pg + HEAP_START + used;
		uint8_t *group = pg + PDB_PAGE - i / ROWS_PER_GROUP * GROUP_BYTES;
		size_t k = i % ROWS_PER_GROUP;
		uint16_t flags = (uint16_t)(get_le16(group - 4) | 1u << k);

		if (row->len)
			memcpy(to, row->data, row->len);
		if (t->index_shift && row->len >= 4)
			put_le16(to + 2, (uint16_t)(i * 0x20));
		put_le16(group - 6 - 2 * k, (uint16_t)used);
		put_le16(group - 4, flags);
		put_le16(group - 2, flags);
		used += align4(row->len);
	}

	put_le16(pg + 28, (uint16_t)(PDB_PAGE - HEAP_START - used - groups_bytes(n)));
	put_le16(pg + 30, (uint16_t)used);
	put_le16(pg + 32, (uint16_t)n);
	put_le16(pg + 34, 0);
}

enum pdb_status pdb_write(struct buf *out, const struct pdb_table *tables, size_t count, uint32_t unknown, uint32_t sequence)
{
	size_t data_pages[PDB_MAX_TABLES];
	size_t pages = 1;

	if (count > PDB_MAX_TABLES)
		return PDB_ERR_TOO_LARGE;
	for (size_t t = 0; t < count; t++) {
		for (size_t i = 0; i < tables[t].row_count; i++) {
			if (tables[t].rows[i].len > PDB_MAX_ROW)
				return PDB_ERR_ROW_SIZE;
		}
		data_pages[t] = count_row_pages(&tables[t]) + tables[t].raw_page_count;
		if (tables[t].index_entries && data_pages[t] > PDB_MAX_INDEX_ENTRIES)
			return PDB_ERR_TOO_LARGE;
		pages += data_pages[t] + 2;
	}
	// An index entry has 29 bits for the page number.
	if (pages >= 1u << 29)
		return PDB_ERR_TOO_LARGE;

	buf_add_zeros(out, pages * PDB_PAGE);
	if (out->failed)
		return PDB_ERR_MEMORY;

	uint8_t *file = out->data;
	put_le32(file + 4, PDB_PAGE);
	put_le32(file + 8, (uint32_t)count);
	put_le32(file + 12, (uint32_t)pages);
	put_le32(file + 16, unknown);
	put_le32(file + 20, sequence);

	// Each table takes an index page, its data pages and one empty page.
	uint32_t page = 1;
	uint32_t seq = 2;
	for (size_t i = 0; i < count; i++) {
		const struct pdb_table *t = &tables[i];
		uint8_t *ref = file + FILE_HEADER + i * TABLE_REF;
		uint32_t index = page++;
		uint32_t last = index + (uint32_t)data_pages[i];

		put_le32(ref, t->type);
		put_le32(ref + 4, last + 1);
		put_le32(ref + 8, index);
		put_le32(ref + 12, last);
		write_index_page(file + (size_t)index * PDB_PAGE, t, index, data_pages[i]);

		for (size_t from = 0; from < t->row_count; page++) {
			size_t n = rows_in_page(t, from);

			write_data_page(file + (size_t)page * PDB_PAGE, t, page, seq++, from, n);
			from += n;
		}
		for (size_t k = 0; k < t->raw_page_count; k++, page++) {
			uint8_t *pg = file + (size_t)page * PDB_PAGE;

			memcpy(pg, t->raw_pages + k * PDB_PAGE, PDB_PAGE);
			put_le32(pg + 4, page);
			put_le32(pg + 8, t->type);
			put_le32(pg + 12, page + 1);
		}
		page++;
	}
	return PDB_OK;
}
