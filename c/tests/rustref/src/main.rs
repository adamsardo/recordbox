//! The app's own pdb.rs, run on a file: the reference for tests/parity.c.

#[allow(dead_code)]
#[path = "../../../../app/src/export/pdb.rs"]
mod pdb;

use pdb::{Database, TableSpec};

/// The present rows of a page, each with the bytes the page allots it.
fn page_rows(pg: &[u8]) -> Vec<Vec<u8>> {
    pdb::page_rows(pg).into_iter().filter(|r| r.2).map(|(at, len, _)| pg[0x28 + at..0x28 + at + len].to_vec()).collect()
}

fn table_rows(db: &Database, page_type: u32) -> Vec<Vec<u8>> {
    db.data_pages(page_type).iter().flat_map(|p| page_rows(p)).collect()
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let bytes = std::fs::read(&args[2]).unwrap();
    match args[1].as_str() {
        "rows" => {
            let db = Database::parse(bytes).unwrap();
            for t in &db.tables {
                for r in table_rows(&db, t.0) {
                    println!("{} {}", t.0, hex(&r));
                }
            }
        }
        "decode" => {
            for at in 0..bytes.len() {
                let s = pdb::read_dstr(&bytes, at);
                let h = s.bytes().fold(0xcbf2_9ce4_8422_2325u64, |h, b| (h ^ b as u64).wrapping_mul(0x0100_0000_01b3));
                println!("{at} {} {h:016x}", s.len());
            }
        }
        "encode" => {
            for line in String::from_utf8(bytes).unwrap().split_terminator('\n') {
                println!("{} {}", hex(&pdb::dstr(line)), hex(&pdb::dstr_isrc(line)));
            }
        }
        "rewrite" => {
            let (unknown, sequence) = (pdb::rd_u32(&bytes, 16), pdb::rd_u32(&bytes, 20));
            let db = Database::parse(bytes).unwrap();
            let specs: Vec<TableSpec> = db
                .tables
                .iter()
                .map(|t| {
                    let raw = t.0 >= 16;
                    TableSpec {
                        page_type: t.0,
                        rows: if raw { vec![] } else { table_rows(&db, t.0) },
                        raw_pages: if raw { db.data_pages(t.0) } else { vec![] },
                        index_entries: t.0 == 0,
                        index_shift: false,
                    }
                })
                .collect();
            std::fs::write(&args[3], pdb::write_database(&specs, unknown, sequence).unwrap()).unwrap();
        }
        // Reads all rows the way the app reads a drive.
        "read" => {
            let db = Database::parse(bytes).unwrap();
            println!("{} rows", db.tables.iter().map(|t| db.rows(t.0).len()).sum::<usize>());
        }
        // A track table of `args[3]` pages with one row of `args[4]` bytes each.
        "pages" => {
            let n: usize = args[3].parse().unwrap();
            let spec = TableSpec { page_type: 0, rows: vec![vec![0; args[4].parse().unwrap()]; n], index_entries: true, ..Default::default() };
            println!("{} bytes", pdb::write_database(&[spec], 0, 0).unwrap().len());
        }
        other => panic!("unknown command {other}"),
    }
}
