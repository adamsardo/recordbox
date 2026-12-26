#include "anlz.h"

#include <string.h>

#include "bytes.h"

#define FILE_HEADER 28
#define SECTION_HEADER 12
#define PATH_HEADER 16
#define BEATS_HEADER 24

const char *anlz_strerror(enum anlz_status status)
{
	switch (status) {
	case ANLZ_OK:
		return "ok";
	case ANLZ_ERR_MEMORY:
		return "out of memory";
	case ANLZ_ERR_HEADER:
		return "not an analysis file";
	case ANLZ_ERR_LENGTH:
		return "the file is not as long as its header says";
	case ANLZ_ERR_SECTION:
		return "a section does not fit in the file";
	case ANLZ_ERR_PATH:
		return "the path section is damaged";
	case ANLZ_ERR_BEATS:
		return "the beat section is damaged";
	case ANLZ_ERR_TEXT:
		return "text is not valid UTF-8";
	}
	return "unknown error";
}

// ---------------------------------------------------------------------------------------
// Reading
// ---------------------------------------------------------------------------------------

bool anlz_next(const uint8_t *data, size_t len, size_t *at, struct anlz_section *s)
{
	if (*at == 0) {
		if (len < FILE_HEADER || memcmp(data, "PMAI", 4) != 0)
			return false;
		*at = get_be32(data + 4);
		if (*at < SECTION_HEADER)
			return false;
	}
	if (*at > len || len - *at < SECTION_HEADER)
		return false;

	const uint8_t *p = data + *at;
	size_t header_len = get_be32(p + 4);
	size_t total = get_be32(p + 8);
	if (header_len < SECTION_HEADER || total < header_len || total > len - *at)
		return false;

	memcpy(s->tag, p, 4);
	s->tag[4] = '\0';
	s->data = p;
	s->len = total;
	s->header_len = header_len;
	*at += total;
	return true;
}

enum anlz_status anlz_check(const uint8_t *data, size_t len, size_t *at)
{
	struct anlz_section s;
	bool first = true;

	*at = 0;
	if (len < FILE_HEADER || memcmp(data, "PMAI", 4) != 0 || get_be32(data + 4) != FILE_HEADER)
		return ANLZ_ERR_HEADER;
	if (get_be32(data + 8) != len)
		return ANLZ_ERR_LENGTH;

	size_t pos = FILE_HEADER;
	while (pos < len) {
		*at = pos;
		if (!anlz_next(data, len, &pos, &s))
			return ANLZ_ERR_SECTION;
		if (first && memcmp(s.tag, "PPTH", 4) == 0) {
			struct buf path = { 0 };
			enum anlz_status status = anlz_path_read(&path, &s);

			buf_free(&path);
			if (status != ANLZ_OK)
				return status;
		}
		first = false;
	}
	*at = 0;
	return ANLZ_OK;
}

enum anlz_status anlz_path_read(struct buf *out, const struct anlz_section *s)
{
	if (memcmp(s->tag, "PPTH", 4) != 0 || s->header_len != PATH_HEADER || s->len < PATH_HEADER)
		return ANLZ_ERR_PATH;

	const uint8_t *text = s->data + PATH_HEADER;
	size_t n = get_be32(s->data + 12);
	if (n != s->len - PATH_HEADER || n < 2 || n % 2 != 0 || get_be16(text + n - 2) != 0)
		return ANLZ_ERR_PATH;

	// Half a surrogate pair is an error here: a path has to be exact.
	size_t units = n / 2 - 1;
	for (size_t i = 0; i < units; i++) {
		uint16_t u = get_be16(text + 2 * i);

		if (u < 0xd800 || u > 0xdfff)
			continue;
		if (u > 0xdbff || i + 1 >= units)
			return ANLZ_ERR_PATH;
		uint16_t low = get_be16(text + 2 * i + 2);
		if (low < 0xdc00 || low > 0xdfff)
			return ANLZ_ERR_PATH;
		i++;
	}
	buf_add_utf16_lossy(out, text, units, true);
	return out->failed ? ANLZ_ERR_MEMORY : ANLZ_OK;
}

enum anlz_status anlz_beats_count(const struct anlz_section *s, size_t *count)
{
	*count = 0;
	if (memcmp(s->tag, "PQTZ", 4) != 0 || s->header_len != BEATS_HEADER || s->len < BEATS_HEADER)
		return ANLZ_ERR_BEATS;

	size_t n = get_be32(s->data + 20);
	size_t body = s->len - BEATS_HEADER;
	if (body % 8 != 0 || body / 8 != n)
		return ANLZ_ERR_BEATS;
	*count = n;
	return ANLZ_OK;
}

struct anlz_beat anlz_beat_at(const struct anlz_section *s, size_t i)
{
	const uint8_t *p = s->data + BEATS_HEADER + i * 8;

	return (struct anlz_beat){
		.beat = get_be16(p),
		.bpm100 = get_be16(p + 2),
		.ms = get_be32(p + 4),
	};
}

// ---------------------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------------------

static void put_beat(uint8_t *p, const struct anlz_beat *b)
{
	put_be16(p, b->beat);
	put_be16(p + 2, b->bpm100);
	put_be32(p + 4, b->ms);
}

static void section_start(struct buf *out, const char tag[4], const uint8_t *header, size_t header_len, size_t body_len)
{
	uint8_t h[SECTION_HEADER];
	size_t total = SECTION_HEADER + header_len;

	if (body_len > UINT32_MAX - total) {
		out->failed = true;
		return;
	}
	memcpy(h, tag, 4);
	put_be32(h + 4, (uint32_t)total);
	put_be32(h + 8, (uint32_t)(total + body_len));
	buf_add(out, h, sizeof(h));
	buf_add(out, header, header_len);
}

void anlz_section_write(struct buf *out, const char tag[4], const uint8_t *header, size_t header_len, const uint8_t *body, size_t body_len)
{
	section_start(out, tag, header, header_len, body_len);
	buf_add(out, body, body_len);
}

void anlz_begin(struct buf *out)
{
	// The length at 8 is filled in by anlz_finish().
	static const uint8_t header[FILE_HEADER] = {
		'P', 'M', 'A', 'I', 0, 0, 0, FILE_HEADER, 0, 0, 0, 0,
		0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,
	};

	buf_add(out, header, sizeof(header));
}

enum anlz_status anlz_finish(struct buf *out)
{
	if (out->failed)
		return ANLZ_ERR_MEMORY;
	if (out->len < FILE_HEADER || out->len > UINT32_MAX)
		return ANLZ_ERR_LENGTH;
	put_be32(out->data + 8, (uint32_t)out->len);
	return ANLZ_OK;
}

enum anlz_status anlz_path_write(struct buf *out, const char *path, size_t len)
{
	const uint8_t *s = (const uint8_t *)path;
	struct buf body = { 0 };
	uint8_t u[4];

	for (size_t i = 0; i < len;) {
		uint32_t cp;
		size_t bad;
		size_t n = utf8_decode(s + i, len - i, &cp, &bad);

		if (!n) {
			buf_free(&body);
			return ANLZ_ERR_TEXT;
		}
		if (cp < 0x10000) {
			put_be16(u, (uint16_t)cp);
			buf_add(&body, u, 2);
		} else {
			put_be16(u, (uint16_t)(0xd800 + ((cp - 0x10000) >> 10)));
			put_be16(u + 2, (uint16_t)(0xdc00 + ((cp - 0x10000) & 0x3ff)));
			buf_add(&body, u, 4);
		}
		i += n;
	}
	buf_add_zeros(&body, 2);
	if (body.failed) {
		buf_free(&body);
		return ANLZ_ERR_MEMORY;
	}

	put_be32(u, (uint32_t)body.len);
	anlz_section_write(out, "PPTH", u, 4, body.data, body.len);
	buf_free(&body);
	return out->failed ? ANLZ_ERR_MEMORY : ANLZ_OK;
}

void anlz_beats_write(struct buf *out, const struct anlz_beat *beats, size_t count)
{
	uint8_t h[12] = { 0, 0, 0, 0, 0, 8, 0, 0 };

	put_be32(h + 8, (uint32_t)count);
	section_start(out, "PQTZ", h, sizeof(h), count * 8);
	for (size_t i = 0; i < count; i++) {
		uint8_t e[8];

		put_beat(e, &beats[i]);
		buf_add(out, e, sizeof(e));
	}
}

void anlz_beats_ext_write(struct buf *out, const struct anlz_beat *beats, const uint16_t *micros, size_t count)
{
	uint8_t h[44] = { 0 };
	uint32_t sum = 0;

	// 0, 0x01000002, 0, first beat, last beat, count, sum of all fields, 8 zero bytes
	put_be32(h + 4, 0x01000002);
	if (count) {
		put_beat(h + 12, &beats[0]);
		put_beat(h + 20, &beats[count - 1]);
	}
	for (size_t i = 0; i < count; i++)
		sum += (uint32_t)beats[i].beat + beats[i].bpm100 + beats[i].ms;
	put_be32(h + 28, (uint32_t)count);
	put_be32(h + 32, sum);

	section_start(out, "PQT2", h, sizeof(h), count * 2);
	for (size_t i = 0; i < count; i++) {
		uint8_t e[2];

		put_be16(e, micros[i] < 999 ? micros[i] : 999);
		buf_add(out, e, sizeof(e));
	}
}
