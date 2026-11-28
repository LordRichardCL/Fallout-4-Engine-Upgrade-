// Independent validation of a plugin file with esplugin (the parser LOOT uses).
use esplugin::{GameId, Plugin};
use std::path::Path;
fn main() {
    let path = std::env::args().nth(1).unwrap();
    let mut p = Plugin::new(GameId::Fallout4, Path::new(&path));
    match p.parse_file(esplugin::ParseOptions::whole_plugin()) {
        Ok(()) => {
            println!("esplugin: parsed OK");
            println!("  masters: {:?}", p.masters().unwrap());
            println!("  record count (HEDR): {:?}", p.record_and_group_count());
            println!("  is light plugin: {}", p.is_light_plugin());
            println!("  overlaps / record ids parsed: count_override_records = {:?}", p.count_override_records());
        }
        Err(e) => println!("esplugin: PARSE ERROR: {e}"),
    }
}
