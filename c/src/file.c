#include "file.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

bool file_read(const char *path, struct buf *out)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return false;
	}

	uint8_t chunk[65536];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
		buf_add(out, chunk, n);

	bool ok = !ferror(f) && !out->failed;
	if (!ok)
		fprintf(stderr, "%s: could not be read\n", path);
	fclose(f);
	return ok;
}

bool file_write_new(const char *path, const struct buf *data)
{
	FILE *f = fopen(path, "wbx");
	if (!f) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return false;
	}

	bool ok = fwrite(data->data, 1, data->len, f) == data->len;
	if (fclose(f) != 0)
		ok = false;
	if (!ok) {
		fprintf(stderr, "%s: could not be written\n", path);
		remove(path);
	}
	return ok;
}
