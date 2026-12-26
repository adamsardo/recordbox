#include "buf.h"

#include <stdlib.h>
#include <string.h>

#include "bytes.h"

void buf_free(struct buf *b)
{
	free(b->data);
	memset(b, 0, sizeof(*b));
}

bool buf_reserve(struct buf *b, size_t extra)
{
	if (b->failed)
		return false;
	if (extra <= b->cap - b->len)
		return true;
	if (extra > SIZE_MAX / 2 - b->len) {
		b->failed = true;
		return false;
	}

	size_t cap = b->cap ? b->cap : 64;
	while (cap < b->len + extra)
		cap *= 2;

	uint8_t *data = realloc(b->data, cap);
	if (!data) {
		b->failed = true;
		return false;
	}
	b->data = data;
	b->cap = cap;
	return true;
}

void buf_add(struct buf *b, const void *data, size_t len)
{
	if (len == 0 || !buf_reserve(b, len))
		return;
	memcpy(b->data + b->len, data, len);
	b->len += len;
}

void buf_add_zeros(struct buf *b, size_t len)
{
	if (len == 0 || !buf_reserve(b, len))
		return;
	memset(b->data + b->len, 0, len);
	b->len += len;
}

void buf_add_u8(struct buf *b, uint8_t v)
{
	buf_add(b, &v, 1);
}

void buf_add_codepoint(struct buf *b, uint32_t cp)
{
	uint8_t u[4];
	size_t n;

	if (cp < 0x80) {
		u[0] = (uint8_t)cp;
		n = 1;
	} else if (cp < 0x800) {
		u[0] = (uint8_t)(0xc0 | cp >> 6);
		u[1] = (uint8_t)(0x80 | (cp & 0x3f));
		n = 2;
	} else if (cp < 0x10000) {
		u[0] = (uint8_t)(0xe0 | cp >> 12);
		u[1] = (uint8_t)(0x80 | (cp >> 6 & 0x3f));
		u[2] = (uint8_t)(0x80 | (cp & 0x3f));
		n = 3;
	} else {
		u[0] = (uint8_t)(0xf0 | cp >> 18);
		u[1] = (uint8_t)(0x80 | (cp >> 12 & 0x3f));
		u[2] = (uint8_t)(0x80 | (cp >> 6 & 0x3f));
		u[3] = (uint8_t)(0x80 | (cp & 0x3f));
		n = 4;
	}
	buf_add(b, u, n);
}

size_t utf8_decode(const uint8_t *s, size_t len, uint32_t *cp, size_t *bad)
{
	*bad = 1;
	if (len == 0)
		return 0;

	uint8_t c = s[0];
	if (c < 0x80) {
		*cp = c;
		return 1;
	}

	// Range of the second byte: rules out overlong forms, surrogates and > U+10FFFF.
	uint8_t lo = 0x80;
	uint8_t hi = 0xbf;
	size_t n;
	if (c >= 0xc2 && c <= 0xdf) {
		n = 2;
		*cp = c & 0x1f;
	} else if (c >= 0xe0 && c <= 0xef) {
		n = 3;
		*cp = c & 0x0f;
		if (c == 0xe0)
			lo = 0xa0;
		if (c == 0xed)
			hi = 0x9f;
	} else if (c >= 0xf0 && c <= 0xf4) {
		n = 4;
		*cp = c & 0x07;
		if (c == 0xf0)
			lo = 0x90;
		if (c == 0xf4)
			hi = 0x8f;
	} else {
		return 0;
	}

	for (size_t i = 1; i < n; i++) {
		if (i >= len || s[i] < lo || s[i] > hi) {
			*bad = i;
			return 0;
		}
		*cp = *cp << 6 | (s[i] & 0x3f);
		lo = 0x80;
		hi = 0xbf;
	}
	return n;
}

void buf_add_utf8_lossy(struct buf *b, const uint8_t *s, size_t len)
{
	size_t i = 0;

	while (i < len) {
		uint32_t cp;
		size_t bad;
		size_t n = utf8_decode(s + i, len - i, &cp, &bad);

		if (n) {
			buf_add(b, s + i, n);
			i += n;
		} else {
			buf_add_codepoint(b, 0xfffd);
			i += bad;
		}
	}
}

void buf_add_utf16_lossy(struct buf *b, const uint8_t *s, size_t units, bool big_endian)
{
	for (size_t i = 0; i < units; i++) {
		uint32_t u = big_endian ? get_be16(s + 2 * i) : get_le16(s + 2 * i);

		if (u >= 0xd800 && u < 0xe000) {
			uint32_t low = 0;

			if (u < 0xdc00 && i + 1 < units)
				low = big_endian ? get_be16(s + 2 * i + 2) : get_le16(s + 2 * i + 2);
			if (low >= 0xdc00 && low < 0xe000) {
				u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
				i++;
			} else {
				u = 0xfffd;
			}
		}
		buf_add_codepoint(b, u);
	}
}
