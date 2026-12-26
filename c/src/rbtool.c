#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "anlz.h"
#include "file.h"
#include "pdb.h"
#include "rewrite.h"

static const char USAGE[] =
	"usage: rbtool COMMAND FILE...\n"
	"\n"
	"  check FILE...          check databases and analysis files\n"
	"  info FILE              list the tables of a database or the sections of an analysis file\n"
	"  tracks FILE            list the tracks of export.pdb: id, artist, title, path\n"
	"  beats FILE             list the beats of an ANLZ0000.DAT: ms, beat in bar, BPM\n"
	"  rewrite FILE NEWFILE   read a file and write it again; never overwrites\n";

static bool is_anlz(const struct buf *f)
{
	return f->len >= 4 && memcmp(f->data, "PMAI", 4) == 0;
}

static const char *table_name(const char *path, uint32_t type)
{
	const char *base = strrchr(path, '/');

	// exportExt.pdb numbers its tables differently.
	if (strcmp(base ? base + 1 : path, "exportExt.pdb") == 0)
		return type == 3 ? "tags" : type == 4 ? "track tags" : "";

	switch (type) {
	case PDB_TRACKS:
		return "tracks";
	case PDB_GENRES:
		return "genres";
	case PDB_ARTISTS:
		return "artists";
	case PDB_ALBUMS:
		return "albums";
	case PDB_LABELS:
		return "labels";
	case PDB_KEYS:
		return "keys";
	case PDB_COLORS:
		return "colours";
	case PDB_PLAYLIST_TREE:
		return "playlists";
	case PDB_PLAYLIST_ENTRIES:
		return "playlist entries";
	case PDB_HISTORY_PLAYLISTS:
		return "history playlists";
	case PDB_HISTORY_ENTRIES:
		return "history entries";
	case PDB_ARTWORK:
		return "artwork";
	case PDB_COLUMNS:
		return "columns";
	case PDB_MENU:
		return "menu";
	case PDB_HISTORY:
		return "export history";
	default:
		return "";
	}
}

static bool open_db(struct pdb *db, const char *path, const struct buf *f)
{
	enum pdb_status status = pdb_open(db, f->data, f->len);

	if (status != PDB_OK)
		fprintf(stderr, "%s: %s\n", path, pdb_strerror(status));
	return status == PDB_OK;
}

static bool cmd_check(const char *path, const struct buf *f)
{
	if (is_anlz(f)) {
		size_t at;
		enum anlz_status status = anlz_check(f->data, f->len, &at);

		if (status == ANLZ_OK)
			printf("%s: ok\n", path);
		else
			printf("%s: %s (at byte %zu)\n", path, anlz_strerror(status), at);
		return status == ANLZ_OK;
	}

	struct pdb db;
	uint32_t page;
	if (!open_db(&db, path, f))
		return false;
	enum pdb_status status = pdb_check(&db, &page);
	if (status == PDB_OK)
		printf("%s: ok\n", path);
	else
		printf("%s: %s (page %u)\n", path, pdb_strerror(status), (unsigned)page);
	return status == PDB_OK;
}

static bool cmd_info(const char *path, const struct buf *f)
{
	if (is_anlz(f)) {
		struct anlz_section s;
		size_t at = 0;

		if (anlz_check(f->data, f->len, &at) != ANLZ_OK)
			return cmd_check(path, f);
		while (anlz_next(f->data, f->len, &at, &s)) {
			// A damaged tag must not reach the terminal as control characters.
			for (size_t i = 0; i < 4; i++) {
				if (!isprint((unsigned char)s.tag[i]))
					s.tag[i] = '?';
			}
			printf("%s %8zu bytes\n", s.tag, s.len);
		}
		return true;
	}

	struct pdb db;
	bool ok = true;
	if (!open_db(&db, path, f))
		return false;
	for (size_t i = 0; i < db.table_count; i++) {
		struct pdb_iter it;
		size_t n = 0;

		pdb_rows(&it, &db, db.tables[i].type);
		while (pdb_next(&it))
			n++;
		printf("%3u %-18s %7zu rows%s%s\n", (unsigned)db.tables[i].type, table_name(path, db.tables[i].type), n,
			it.status == PDB_OK ? "" : "  ", it.status == PDB_OK ? "" : pdb_strerror(it.status));
		ok = ok && it.status == PDB_OK;
	}
	return ok;
}

static void print_text(const struct buf *text)
{
	for (size_t i = 0; i < text->len; i++) {
		uint8_t c = text->data[i];

		putchar(c < 0x20 || c == 0x7f ? ' ' : c);
	}
}

static void artist_name(struct buf *out, const struct pdb *db, uint32_t id)
{
	struct pdb_iter it;

	pdb_rows(&it, db, PDB_ARTISTS);
	while (id && pdb_next(&it)) {
		if (pdb_u32(it.row, it.len, 4) == id) {
			pdb_row_string(out, it.row, it.len, 8, 0, pdb_u16(it.row, it.len, 0) & 4);
			return;
		}
	}
}

static bool cmd_tracks(const char *path, const struct buf *f)
{
	struct pdb db;
	struct pdb_iter it;

	if (is_anlz(f)) {
		fprintf(stderr, "%s: not a database\n", path);
		return false;
	}
	if (!open_db(&db, path, f))
		return false;

	pdb_rows(&it, &db, PDB_TRACKS);
	while (pdb_next(&it)) {
		bool wide = pdb_u16(it.row, it.len, 0) & 4;
		struct buf artist = { 0 };
		struct buf title = { 0 };
		struct buf file = { 0 };

		artist_name(&artist, &db, pdb_u32(it.row, it.len, 0x44));
		pdb_row_string(&title, it.row, it.len, 0x5c, 17, wide);
		pdb_row_string(&file, it.row, it.len, 0x5c, 20, wide);
		printf("%u\t", (unsigned)pdb_u32(it.row, it.len, 0x48));
		print_text(&artist);
		putchar('\t');
		print_text(&title);
		putchar('\t');
		print_text(&file);
		putchar('\n');
		buf_free(&artist);
		buf_free(&title);
		buf_free(&file);
	}
	if (it.status != PDB_OK)
		fprintf(stderr, "%s: %s\n", path, pdb_strerror(it.status));
	return it.status == PDB_OK;
}

static bool cmd_beats(const char *path, const struct buf *f)
{
	struct anlz_section s;
	size_t at = 0;

	if (anlz_check(f->data, f->len, &at) != ANLZ_OK) {
		cmd_check(path, f);
		return false;
	}
	while (anlz_next(f->data, f->len, &at, &s)) {
		size_t count;

		if (strcmp(s.tag, "PQTZ") != 0)
			continue;
		if (anlz_beats_count(&s, &count) != ANLZ_OK) {
			fprintf(stderr, "%s: %s\n", path, anlz_strerror(ANLZ_ERR_BEATS));
			return false;
		}
		for (size_t i = 0; i < count; i++) {
			struct anlz_beat b = anlz_beat_at(&s, i);

			printf("%u\t%u\t%u.%02u\n", (unsigned)b.ms, b.beat, b.bpm100 / 100, b.bpm100 % 100);
		}
		return true;
	}
	fprintf(stderr, "%s: no beats in this file\n", path);
	return false;
}

static bool cmd_rewrite(const char *path, const struct buf *f, const char *to)
{
	struct buf out = { 0 };
	const char *error = NULL;

	if (is_anlz(f)) {
		enum anlz_status status = anlz_rewrite(&out, f->data, f->len);

		if (status != ANLZ_OK)
			error = anlz_strerror(status);
	} else {
		struct pdb db;
		enum pdb_status status = pdb_open(&db, f->data, f->len);

		if (status == PDB_OK)
			status = pdb_rewrite(&out, &db, UINT32_MAX);
		if (status != PDB_OK)
			error = pdb_strerror(status);
	}
	if (error)
		fprintf(stderr, "%s: %s\n", path, error);
	bool ok = !error && file_write_new(to, &out);
	buf_free(&out);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fputs(USAGE, stderr);
		return 2;
	}

	const char *cmd = argv[1];
	bool rewrite = strcmp(cmd, "rewrite") == 0;
	bool (*run)(const char *, const struct buf *) = NULL;
	if (strcmp(cmd, "check") == 0)
		run = cmd_check;
	else if (strcmp(cmd, "info") == 0)
		run = cmd_info;
	else if (strcmp(cmd, "tracks") == 0)
		run = cmd_tracks;
	else if (strcmp(cmd, "beats") == 0)
		run = cmd_beats;
	if ((!run && !rewrite) || (run != cmd_check && argc != (rewrite ? 4 : 3))) {
		fputs(USAGE, stderr);
		return 2;
	}

	bool ok = true;
	for (int i = 2; i < (rewrite ? 3 : argc); i++) {
		struct buf f = { 0 };

		if (!file_read(argv[i], &f))
			ok = false;
		else if (rewrite)
			ok = cmd_rewrite(argv[i], &f, argv[3]);
		else
			ok = run(argv[i], &f) && ok;
		buf_free(&f);
	}
	return ok ? 0 : 1;
}
