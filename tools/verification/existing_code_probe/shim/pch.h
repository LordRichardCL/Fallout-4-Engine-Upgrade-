#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>
#define MAX_PATH 4096
// Shim: the game executable lives in $FERS_GAME_DIR (so Data/ is beside it).
inline unsigned long GetModuleFileNameA(void*, char* buf, unsigned long n) {
    std::string p = std::string(getenv("FERS_GAME_DIR")) + "/Fallout4.exe";
    std::strncpy(buf, p.c_str(), n); return (unsigned long)p.size(); }
