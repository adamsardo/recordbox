# C format library

Reads, checks and writes the files a Pioneer CDJ/XDJ player uses on a USB drive. The Rust app
does not use it; it is a separate first step towards C, checked against the app's own code.

| File | Contents |
|---|---|
| `src/pdb.[ch]` | page database: `export.pdb`, `exportExt.pdb` |
| `src/anlz.[ch]` | analysis files: `ANLZ0000.DAT`, `.EXT`, `.2EX` (sections, path, beat grid) |
| `src/buf.[ch]`, `src/bytes.h` | byte buffer, UTF-8/UTF-16, byte order |
| `src/rbtool.c` | command-line tool |

## Building

C11 and libc only.

```bash
make
```

This gives `build/libcrecordbox.a` and `build/rbtool`:

```
rbtool check FILE...          check databases and analysis files
rbtool info FILE              tables of a database, or sections of an analysis file
rbtool tracks FILE            tracks of export.pdb: id, artist, title, path
rbtool beats FILE             beats of an ANLZ0000.DAT: ms, beat in bar, BPM
rbtool rewrite FILE NEWFILE   read a file and write it again; never overwrites
```

A rewritten database holds the same rows, but not the deleted ones, and its pages are laid out
again. A rewritten analysis file is identical to the original.

## Tests

`make test` needs no files. The other two need a checkout of
[rekordcrate](https://github.com/Holzhaus/rekordcrate), which has real rekordbox exports:

```bash
make test-files REKORDCRATE=/path/to/rekordcrate
```

```bash
make parity REKORDCRATE=/path/to/rekordcrate
```

- `test-files` rebuilds every file and feeds damaged copies to the readers, with the address and
  undefined-behaviour sanitizers on.
- `parity` runs the app's `pdb.rs` and the C code on the same files and compares rows, strings
  and complete rewritten databases byte for byte. It needs cargo.

## Different from pdb.rs on purpose

- A damaged page or a chain that runs in a circle is an error, not a crash or a cut-off list.
- A row is at most 4048 bytes. `pdb.rs` allows 4050, which does not leave room for its offset.
- A track table of more than 1004 data pages is refused: its index page has no room for more.

## Not done yet

- Building the track, playlist and other rows from a library
- Waveform, cue and phrase sections (they are copied as they are)
- The analysis folder name, the player settings files, and writing to a drive
