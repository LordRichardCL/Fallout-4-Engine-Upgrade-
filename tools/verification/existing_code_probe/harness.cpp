#include "pch.h"
#include <cstdio>
#include <cstdarg>
#include <fstream>
#include <iostream>
#include <filesystem>
#include "scanner.hpp"
void logf(const char*, ...) {}
void log_progress(const std::string&, int, int) {}
// ---- verbatim extract from CSVBuilder/csvbuilder/build_csv.cpp ----
#include "analyze_extract.inc"
int main(int argc, char** argv) {
    const char* name = argv[1];
    ModuleDescriptor m;
    bool meta = scan_plugin_metadata(name, m);
    auto recs = scan_plugin_records(name, m);
    printf("aSWMultiplexer scanner.cpp: metadata_ok=%d isESL=%d records_found=%zu containsWorldspace=%d\n",
           meta, m.isESL, recs.size(), m.containsWorldspace);
    for (auto& r : recs) printf("   record type=%.4s localFormID=%06X\n", (char*)&r.type, r.localFormID);
    std::ofstream log("/dev/null");
    auto a = AnalyzePluginRecords(std::filesystem::path(getenv("FERS_GAME_DIR")) / "Data" / name, log);
    printf("csvbuilder AnalyzePluginRecords: weapons=%d armor=%d keywords=%d lvli=%d worldspace=%d\n",
           a.hasWeapons, a.hasArmor, a.hasKeywords, a.hasLeveledLists, a.touchesWorldspace);
}
