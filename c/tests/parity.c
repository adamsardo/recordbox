//
// Prints what the C code makes of a file. tests/rustref prints the same from the app's own
// pdb.rs; tests/parity.sh compares the two.
//

#include <stdio.h>
#include <string.h>

#include "../src/file.h"
#include "../src/pdb.h"
#include "../src/rewrite.h"

static void hex(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		printf("%02x", p[i]);
}

static void rows(const struct buf *f)
{
	struct pdb db;

	if (pdb_open(&db, f->data, f->len) != PDB_OK)
		return;
	for (size_t t = 0; t < db.table_count; t++) {
		struct pdb_iter it;

		pdb_rows(&it, &db, db.tables[t].type);
		while (pdb_next(&it)) {
			printf("%u ", (unsigned)it.type);
			hex(it.row, it.len);
			printf("\n");
		}
	}
}

// Reads a string at every offset of the file.
static void decode(const struct buf *f)
{
	struct buf s = { 0 };

	for (size_t at = 0; at < f->len; at++) {
		uint64_t h = 0xcbf29ce484222325;

		s.len = 0;
		pdb_string_read(&s, f->data, f->len, at);
		for (size_t i = 0; i < s.len; i++)
			h = (h ^ s.data[i]) * 0x100000001b3;
		printf("%zu %zu %016llx\n", at, s.len, (unsigned long long)h);
	}
	buf_free(&s);
}

// Encodes every line of the file.
static void encode(const struct buf *f)
{
	size_t at = 0;

	while (at < f->len) {
		const char *line = (const char *)f->data + at;
		const char *end = memchr(line, '\n', f->len - at);
		size_t n = end ? (size_t)(end - line) : f->len - at;
		struct buf s = { 0 };

		if (pdb_string_write(&s, line, n) != PDB_OK)
			printf("error");
		hex(s.data, s.len);
		printf(" ");
		s.len = 0;
		pdb_isrc_write(&s, line, n);
		hex(s.data, s.len);
		printf("\n");
		buf_free(&s);
		at += n + 1;
	}
}

static int rewrite(const struct buf *f, const char *to)
{
	struct buf out = { 0 };
	struct pdb db;
	int ok = pdb_open(&db, f->data, f->len) == PDB_OK && pdb_rewrite(&out, &db, PDB_COLUMNS) == PDB_OK && file_write_new(to, &out);

	buf_free(&out);
	return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
	struct buf f = { 0 };
	int status = 0;

	if (argc < 3 || !file_read(argv[2], &f))
		return 2;
	if (strcmp(argv[1], "rows") == 0)
		rows(&f);
	else if (strcmp(argv[1], "decode") == 0)
		decode(&f);
	else if (strcmp(argv[1], "encode") == 0)
		encode(&f);
	else if (strcmp(argv[1], "rewrite") == 0 && argc == 4)
		status = rewrite(&f, argv[3]);
	else
		status = 2;
	buf_free(&f);
	return status;
}
