//
// Checks that need no files: strings, rows, limits and damaged input.
// With files as arguments: rebuilds each one, then feeds damaged copies to every reader.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/anlz.h"
#include "../src/bytes.h"
#include "../src/file.h"
#include "../src/pdb.h"
#include "../src/rewrite.h"

static int failures;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
			failures++; \
		} \
	} while (0)

static void check_string(const char *text, const char *want)
{
	struct buf enc = { 0 };
	struct buf dec = { 0 };

	CHECK(pdb_string_write(&enc, text, strlen(text)) == PDB_OK);
	pdb_string_read(&dec, enc.data, enc.len, 0);
	CHECK(dec.len == strlen(want) && (dec.len == 0 || memcmp(dec.data, want, dec.len) == 0));
	buf_free(&enc);
	buf_free(&dec);
}

static void test_strings(void)
{
	char x[301];
	char cut[256];
	size_t lens[] = { 0, 1, 126, 127, 254, 255 };
	struct buf b = { 0 };

	memset(x, 'x', sizeof(x));
	for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); i++) {
		x[lens[i]] = '\0';
		check_string(x, x);
		x[lens[i]] = 'x';
	}
	x[300] = '\0';
	memset(cut, 'x', 255);
	cut[255] = '\0';
	check_string(x, cut);
	check_string("Ünïcødé ✓ 𝄞", "Ünïcødé ✓ 𝄞");

	CHECK(pdb_string_write(&b, "Pink", 4) == PDB_OK);
	CHECK(b.len == 5 && memcmp(b.data, "\x0bPink", 5) == 0);
	buf_free(&b);

	CHECK(pdb_string_write(&b, "a\xff", 2) == PDB_ERR_TEXT);
	CHECK(b.len == 0);
	CHECK(pdb_string_write(&b, "\xed\xa0\x80", 3) == PDB_ERR_TEXT);
	buf_free(&b);

	// As in a real export.
	static const uint8_t isrc[] = { 0x90, 0x12, 0, 0, 3, 'D', 'E', 'O', 'Q', '9', '1', '7', '1', '0', '0', '3', '2', 0 };
	pdb_isrc_write(&b, "DEOQ91710032", 12);
	CHECK(b.len == sizeof(isrc) && memcmp(b.data, isrc, sizeof(isrc)) == 0);
	struct buf t = { 0 };
	pdb_string_read(&t, b.data, b.len, 0);
	CHECK(t.len == 12 && memcmp(t.data, "DEOQ91710032", 12) == 0);
	buf_free(&t);
	buf_free(&b);
}

static void test_rows(void)
{
	struct buf enc[40] = { 0 };
	struct pdb_bytes rows[40];
	struct buf file = { 0 };
	struct pdb db;
	struct pdb_iter it;
	uint32_t page;
	uint32_t n = 0;

	for (uint32_t i = 0; i < 40; i++) {
		uint8_t fixed[8] = { 0x60 };
		char name[32];
		struct buf s = { 0 };

		put_le32(fixed + 4, i + 1);
		snprintf(name, sizeof(name), "Artist %u", (unsigned)i);
		CHECK(pdb_string_write(&s, name, strlen(name)) == PDB_OK);
		CHECK(pdb_row_write(&enc[i], fixed, sizeof(fixed), &(struct pdb_bytes){ s.data, s.len }, 1, false) == PDB_OK);
		rows[i] = (struct pdb_bytes){ enc[i].data, enc[i].len };
		buf_free(&s);
	}

	struct pdb_table table = { .type = PDB_ARTISTS, .rows = rows, .row_count = 40, .index_shift = true };
	CHECK(pdb_write(&file, &table, 1, 5, 3) == PDB_OK);
	CHECK(pdb_open(&db, file.data, file.len) == PDB_OK);
	CHECK(pdb_check(&db, &page) == PDB_OK);
	pdb_rows(&it, &db, PDB_ARTISTS);
	while (pdb_next(&it)) {
		struct buf name = { 0 };
		char want[32];

		snprintf(want, sizeof(want), "Artist %u", (unsigned)n);
		CHECK(pdb_u32(it.row, it.len, 4) == n + 1);
		CHECK(pdb_u16(it.row, it.len, 2) == n * 0x20);
		pdb_row_string(&name, it.row, it.len, 8, 0, false);
		CHECK(name.len == strlen(want) && memcmp(name.data, want, name.len) == 0);
		buf_free(&name);
		n++;
	}
	CHECK(it.status == PDB_OK && n == 40);

	// A page that claims more rows than it can hold.
	put_le16(file.data + 2 * PDB_PAGE + 24, 0xffff);
	CHECK(pdb_check(&db, &page) == PDB_ERR_PAGE && page == 2);
	pdb_rows(&it, &db, PDB_ARTISTS);
	while (pdb_next(&it))
		;
	CHECK(it.status == PDB_ERR_PAGE);

	// A chain that runs in a circle.
	put_le32(file.data + 28 + 12, 3);
	put_le32(file.data + 2 * PDB_PAGE + 12, 1);
	put_le16(file.data + 2 * PDB_PAGE + 24, 0);
	CHECK(pdb_open(&db, file.data, file.len) == PDB_OK);
	CHECK(pdb_check(&db, &page) == PDB_ERR_CHAIN);
	pdb_rows(&it, &db, PDB_ARTISTS);
	while (pdb_next(&it))
		;
	CHECK(it.status == PDB_ERR_CHAIN);

	buf_free(&file);
	for (size_t i = 0; i < 40; i++)
		buf_free(&enc[i]);
}

static void test_limits(void)
{
	static uint8_t big[PDB_MAX_ROW + 1];
	static struct pdb_bytes rows[PDB_MAX_INDEX_ENTRIES + 1];
	struct pdb_table t = { .type = PDB_TRACKS, .rows = rows, .row_count = 1, .index_entries = true };
	struct buf out = { 0 };
	struct pdb db;
	uint32_t page;

	rows[0] = (struct pdb_bytes){ big, PDB_MAX_ROW + 1 };
	CHECK(pdb_write(&out, &t, 1, 0, 0) == PDB_ERR_ROW_SIZE);

	// One row to a page: as many pages as the index holds, then one more.
	for (size_t i = 0; i <= PDB_MAX_INDEX_ENTRIES; i++)
		rows[i] = (struct pdb_bytes){ big, PDB_MAX_ROW };
	t.row_count = PDB_MAX_INDEX_ENTRIES + 1;
	CHECK(pdb_write(&out, &t, 1, 0, 0) == PDB_ERR_TOO_LARGE);
	t.row_count = PDB_MAX_INDEX_ENTRIES;
	CHECK(pdb_write(&out, &t, 1, 0, 0) == PDB_OK);
	CHECK(pdb_open(&db, out.data, out.len) == PDB_OK && pdb_check(&db, &page) == PDB_OK);
	buf_free(&out);

	// Offsets that need 16 bits.
	struct pdb_bytes two[2] = { { big, 300 }, { big, 1 } };
	CHECK(pdb_row_write(&out, big, 8, two, 2, false) == PDB_ERR_ROW_SIZE && out.len == 0);
	CHECK(pdb_row_write(&out, big, 8, two, 2, true) == PDB_OK);
	buf_free(&out);
}

static void read_everything(const uint8_t *data, size_t len)
{
	struct buf out = { 0 };
	struct pdb db;
	uint32_t page;

	if (pdb_open(&db, data, len) == PDB_OK) {
		(void)pdb_check(&db, &page);
		for (size_t t = 0; t < db.table_count; t++) {
			struct pdb_iter it;

			pdb_rows(&it, &db, db.tables[t].type);
			while (pdb_next(&it)) {
				out.len = 0;
				for (size_t i = 0; i < 21; i++)
					pdb_row_string(&out, it.row, it.len, 0x5c, i, i & 1);
				pdb_string_read(&out, it.row, it.len, 4);
			}
		}
		out.len = 0;
		(void)pdb_rewrite(&out, &db, PDB_COLUMNS);
	}
	buf_free(&out);

	struct anlz_section s;
	size_t at = 0;
	while (anlz_next(data, len, &at, &s)) {
		size_t count;

		(void)anlz_path_read(&out, &s);
		(void)anlz_beats_count(&s, &count);
		for (size_t i = 0; i < count; i++)
			(void)anlz_beat_at(&s, i);
	}
	buf_free(&out);
	(void)anlz_rewrite(&out, data, len);
	buf_free(&out);
}

static void damage(const struct buf *file, unsigned rounds)
{
	uint8_t *copy = malloc(file->len);
	uint32_t r = 0x2545f491;

	if (!copy || file->len == 0) {
		free(copy);
		return;
	}
	for (unsigned k = 0; k < rounds; k++) {
		size_t len = file->len;

		memcpy(copy, file->data, len);
		for (unsigned i = 0; i < 1 + k % 8; i++) {
			r ^= r << 13;
			r ^= r >> 17;
			r ^= r << 5;
			// Half of the damage goes to the headers, where it matters most.
			size_t at = r % len;
			if (i & 1)
				at = at / PDB_PAGE * PDB_PAGE + at % 48;
			if (at < len)
				copy[at] = (uint8_t)(r >> 24);
		}
		if (k % 5 == 0)
			len = r % len;

		// An allocation of the exact size, so that the sanitizer sees any overrun.
		uint8_t *exact = malloc(len ? len : 1);
		if (exact) {
			memcpy(exact, copy, len);
			read_everything(exact, len);
		}
		free(exact);
	}
	free(copy);
}

static void test_file(const char *path)
{
	struct buf f = { 0 };
	struct buf out = { 0 };

	if (!file_read(path, &f)) {
		failures++;
	} else if (f.len >= 4 && memcmp(f.data, "PMAI", 4) == 0) {
		CHECK(anlz_rewrite(&out, f.data, f.len) == ANLZ_OK);
		CHECK(out.len == f.len && memcmp(out.data, f.data, f.len) == 0);
		damage(&f, 400);
	} else {
		struct pdb db;
		uint32_t page;

		CHECK(pdb_open(&db, f.data, f.len) == PDB_OK);
		CHECK(pdb_check(&db, &page) == PDB_OK);
		CHECK(pdb_rewrite(&out, &db, UINT32_MAX) == PDB_OK);
		damage(&f, f.len > 1000000 ? 10 : 400);
	}
	buf_free(&f);
	buf_free(&out);
}

// The .EXT file's PQT2 section must follow from the .DAT file's beats.
static void test_beats_ext(const char *dat_path, const char *ext_path)
{
	struct buf dat = { 0 };
	struct buf ext = { 0 };
	struct anlz_section s;
	struct anlz_beat *beats = NULL;
	size_t count = 0;
	size_t at = 0;
	bool found = false;

	CHECK(file_read(dat_path, &dat) && file_read(ext_path, &ext));
	while (anlz_next(dat.data, dat.len, &at, &s)) {
		if (strcmp(s.tag, "PQTZ") == 0 && anlz_beats_count(&s, &count) == ANLZ_OK) {
			beats = calloc(count + 1, sizeof(*beats));
			for (size_t i = 0; beats && i < count; i++)
				beats[i] = anlz_beat_at(&s, i);
		}
	}
	at = 0;
	while (beats && anlz_next(ext.data, ext.len, &at, &s)) {
		if (strcmp(s.tag, "PQT2") != 0)
			continue;
		found = true;
		CHECK(s.len == 56 + 2 * count);
		if (s.len != 56 + 2 * count)
			continue;

		uint16_t *micros = calloc(count + 1, sizeof(*micros));
		struct buf out = { 0 };
		for (size_t i = 0; micros && i < count; i++)
			micros[i] = get_be16(s.data + 56 + 2 * i);
		if (micros)
			anlz_beats_ext_write(&out, beats, micros, count);
		CHECK(out.len == s.len && memcmp(out.data, s.data, s.len) == 0);
		free(micros);
		buf_free(&out);
	}
	CHECK(found);
	free(beats);
	buf_free(&dat);
	buf_free(&ext);
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--beats") == 0) {
		test_beats_ext(argv[2], argv[3]);
	} else {
		test_strings();
		test_rows();
		test_limits();
		for (int i = 1; i < argc; i++)
			test_file(argv[i]);
	}
	if (failures) {
		fprintf(stderr, "%d checks failed\n", failures);
		return 1;
	}
	printf("ok (%d files)\n", argc > 1 && argv[1][0] == '-' ? 2 : argc - 1);
	return 0;
}
