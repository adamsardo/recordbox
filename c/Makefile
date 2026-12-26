CC ?= cc
CFLAGS ?= -O2 -g
WARN = -Wall -Wextra -Wpedantic -Wconversion -Wshadow
SAN = -fsanitize=address,undefined -fno-sanitize-recover=all
B = build

LIB_SRC = src/buf.c src/pdb.c src/anlz.c
APP_SRC = src/file.c src/rewrite.c
HDR = $(wildcard src/*.h)
LIB_OBJ = $(LIB_SRC:src/%.c=$(B)/%.o)
APP_OBJ = $(APP_SRC:src/%.c=$(B)/%.o)

# A checkout of https://github.com/Holzhaus/rekordcrate, for the tests on real files.
REKORDCRATE ?=
DATA = $(REKORDCRATE)/data
DEMO = $(DATA)/complete_export/demo_tracks/PIONEER/USBANLZ

.PHONY: all test test-files parity clean

all: $(B)/libcrecordbox.a $(B)/rbtool

$(B)/%.o: src/%.c $(HDR)
	@mkdir -p $(B)
	$(CC) -std=c11 $(WARN) $(CFLAGS) -c $< -o $@

$(B)/libcrecordbox.a: $(LIB_OBJ)
	rm -f $@
	$(AR) rcs $@ $^

$(B)/rbtool: $(B)/rbtool.o $(APP_OBJ) $(B)/libcrecordbox.a
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(B)/parity: tests/parity.c $(APP_OBJ) $(B)/libcrecordbox.a $(HDR)
	$(CC) -std=c11 $(WARN) $(CFLAGS) $(LDFLAGS) $(filter-out %.h,$^) -o $@

$(B)/test_format: tests/test_format.c $(LIB_SRC) $(APP_SRC) $(HDR)
	@mkdir -p $(B)
	$(CC) -std=c11 $(WARN) $(SAN) -O1 -g $(filter-out %.h,$^) -o $@

test: $(B)/test_format
	$(B)/test_format

test-files: $(B)/test_format
	@test -d "$(DATA)" || { printf '%s\n' "set REKORDCRATE to a rekordcrate checkout" >&2; exit 1; }
	find "$(DATA)" \( -name '*.pdb' -o -name 'ANLZ0000.*' \) -exec $(B)/test_format {} +
	$(B)/test_format --beats $(DEMO)/P016/0000875E/ANLZ0000.DAT $(DEMO)/P016/0000875E/ANLZ0000.EXT
	$(B)/test_format --beats $(DEMO)/P053/0001D21F/ANLZ0000.DAT $(DEMO)/P053/0001D21F/ANLZ0000.EXT

parity: $(B)/parity
	@test -d "$(DATA)" || { printf '%s\n' "set REKORDCRATE to a rekordcrate checkout" >&2; exit 1; }
	cargo build --release --locked --manifest-path tests/rustref/Cargo.toml --target-dir $(B)/rustref
	tests/parity.sh $(B)/parity $(B)/rustref/release/rustref "$(DATA)"

clean:
	rm -rf $(B)
