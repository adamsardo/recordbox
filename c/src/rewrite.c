#include "rewrite.h"

#include <stdlib.h>
#include <string.h>

#include "bytes.h"

struct source {
	struct pdb_bytes *rows;
	struct buf raw;
};

static enum pdb_status collect_rows(struct pdb_table *t, struct source *src, const struct pdb *db)
{
	struct pdb_iter it;
	size_t cap = 0;

	pdb_rows(&it, db, t->type);
	while (pdb_next(&it)) {
		if (t->row_count == cap) {
			cap = cap ? cap * 2 : 64;
			struct pdb_bytes *rows = realloc(src->rows, cap * sizeof(*rows));
			if (!rows)
				return PDB_ERR_MEMORY;
			src->rows = rows;
			t->rows = rows;
		}
		src->rows[t->row_count++] = (struct pdb_bytes){ it.row, it.len };
	}
	return it.status;
}

static enum pdb_status collect_pages(struct pdb_table *t, struct source *src, const struct pdb *db, const struct pdb_table_ref *ref)
{
	uint32_t page = ref->first;

	// pdb_check() has established that the chain is sound.
	for (;;) {
		const uint8_t *pg = db->data + (size_t)page * PDB_PAGE;

		if (!(pg[27] & 0x40) && get_le16(pg + 24) & 0x1fff) {
			buf_add(&src->raw, pg, PDB_PAGE);
			t->raw_page_count++;
		}
		if (page == ref->last)
			break;
		page = get_le32(pg + 12);
	}
	t->raw_pages = src->raw.data;
	return src->raw.failed ? PDB_ERR_MEMORY : PDB_OK;
}

enum pdb_status pdb_rewrite(struct buf *out, const struct pdb *db, uint32_t raw_from)
{
	struct pdb_table tables[PDB_MAX_TABLES] = { 0 };
	struct source src[PDB_MAX_TABLES] = { 0 };
	uint32_t page;
	enum pdb_status status = pdb_check(db, &page);

	if (status == PDB_OK && db->page_size != PDB_PAGE)
		status = PDB_ERR_HEADER;
	for (size_t i = 0; i < db->table_count && status == PDB_OK; i++) {
		tables[i].type = db->tables[i].type;
		tables[i].index_entries = tables[i].type == PDB_TRACKS;
		if (tables[i].type >= raw_from)
			status = collect_pages(&tables[i], &src[i], db, &db->tables[i]);
		else
			status = collect_rows(&tables[i], &src[i], db);
	}
	if (status == PDB_OK)
		status = pdb_write(out, tables, db->table_count, get_le32(db->data + 16), get_le32(db->data + 20));

	for (size_t i = 0; i < db->table_count; i++) {
		free(src[i].rows);
		buf_free(&src[i].raw);
	}
	return status;
}

static enum anlz_status rewrite_beats(struct buf *out, const struct anlz_section *s)
{
	size_t count;
	enum anlz_status status = anlz_beats_count(s, &count);
	if (status != ANLZ_OK)
		return status;

	struct anlz_beat *beats = calloc(count ? count : 1, sizeof(*beats));
	if (!beats)
		return ANLZ_ERR_MEMORY;
	for (size_t i = 0; i < count; i++)
		beats[i] = anlz_beat_at(s, i);
	anlz_beats_write(out, beats, count);
	free(beats);
	return ANLZ_OK;
}

static enum anlz_status rewrite_path(struct buf *out, const struct anlz_section *s)
{
	struct buf path = { 0 };
	enum anlz_status status = anlz_path_read(&path, s);

	if (status == ANLZ_OK)
		status = anlz_path_write(out, (const char *)path.data, path.len);
	buf_free(&path);
	return status;
}

enum anlz_status anlz_rewrite(struct buf *out, const uint8_t *data, size_t len)
{
	struct anlz_section s;
	size_t at;
	enum anlz_status status = anlz_check(data, len, &at);

	anlz_begin(out);
	while (status == ANLZ_OK && anlz_next(data, len, &at, &s)) {
		if (strcmp(s.tag, "PPTH") == 0)
			status = rewrite_path(out, &s);
		else if (strcmp(s.tag, "PQTZ") == 0)
			status = rewrite_beats(out, &s);
		else
			buf_add(out, s.data, s.len);
	}
	return status == ANLZ_OK ? anlz_finish(out) : status;
}
