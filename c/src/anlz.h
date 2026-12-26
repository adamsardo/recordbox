#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"

//
// Reader and writer for the players' analysis files (ANLZ0000.DAT, .EXT and .2EX): a "PMAI"
// header followed by tagged sections, all big-endian. Sections that are not understood can
// be copied as they are.
//

enum anlz_status {
	ANLZ_OK = 0,
	ANLZ_ERR_MEMORY,
	ANLZ_ERR_HEADER,
	ANLZ_ERR_LENGTH,
	ANLZ_ERR_SECTION,
	ANLZ_ERR_PATH,
	ANLZ_ERR_BEATS,
	ANLZ_ERR_TEXT,
};

// One section, its own header included.
struct anlz_section {
	char tag[5];
	const uint8_t *data;
	size_t len;
	size_t header_len;
};

struct anlz_beat {
	uint16_t beat;		// place in the bar, 1-4
	uint16_t bpm100;	// tempo x 100
	uint32_t ms;		// whole milliseconds, cut
};

const char *anlz_strerror(enum anlz_status status);

//
// Reading
//

// Checks that the sections fill the file exactly. `at` holds the offset of a problem.
enum anlz_status anlz_check(const uint8_t *data, size_t len, size_t *at);

// Reads the section at `*at` and moves on. Start with *at = 0; false at the end of the file
// or at a damaged section.
bool anlz_next(const uint8_t *data, size_t len, size_t *at, struct anlz_section *s);

// PPTH: appends the track's path on the drive, as UTF-8.
enum anlz_status anlz_path_read(struct buf *out, const struct anlz_section *s);

// PQTZ: the number of beats, and one beat of a section for which that succeeded.
enum anlz_status anlz_beats_count(const struct anlz_section *s, size_t *count);
struct anlz_beat anlz_beat_at(const struct anlz_section *s, size_t i);

//
// Writing: anlz_begin(), the sections in order, anlz_finish()
//

void anlz_begin(struct buf *out);
void anlz_section_write(struct buf *out, const char tag[4], const uint8_t *header, size_t header_len, const uint8_t *body, size_t body_len);
enum anlz_status anlz_path_write(struct buf *out, const char *path, size_t len);
void anlz_beats_write(struct buf *out, const struct anlz_beat *beats, size_t count);
enum anlz_status anlz_finish(struct buf *out);

// PQT2: the same beats with the microseconds (0-999) within each millisecond.
void anlz_beats_ext_write(struct buf *out, const struct anlz_beat *beats, const uint16_t *micros, size_t count);
