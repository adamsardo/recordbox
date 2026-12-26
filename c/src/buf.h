#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//
// Growing byte buffer. Once an allocation fails, `failed` stays set and later calls do
// nothing, so a caller can check it once at the end. A zeroed struct is an empty buffer.
//

struct buf {
	uint8_t *data;
	size_t len;
	size_t cap;
	bool failed;
};

//
// Building
//

void buf_free(struct buf *b);
bool buf_reserve(struct buf *b, size_t extra);
void buf_add(struct buf *b, const void *data, size_t len);
void buf_add_zeros(struct buf *b, size_t len);
void buf_add_u8(struct buf *b, uint8_t v);

//
// Unicode. Invalid input is replaced by U+FFFD.
//

void buf_add_codepoint(struct buf *b, uint32_t cp);
void buf_add_utf8_lossy(struct buf *b, const uint8_t *s, size_t len);
void buf_add_utf16_lossy(struct buf *b, const uint8_t *s, size_t units, bool big_endian);

// Decodes one character of `s`. Returns its length in bytes, or 0 when it is not valid
// UTF-8; `bad` then holds how many bytes one replacement character stands for.
size_t utf8_decode(const uint8_t *s, size_t len, uint32_t *cp, size_t *bad);
