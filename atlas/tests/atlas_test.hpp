#pragma once
// Minimal, dependency-free test harness so every Atlas component builds and tests on any machine
// (MSVC, GCC, Clang) without fetching a framework.

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace atlas_test
{
    struct Case { const char* name; std::function<void()> body; };
    inline std::vector<Case>& Registry() { static std::vector<Case> r; return r; }
    inline int& Failures() { static int f = 0; return f; }
    struct Registrar { Registrar(const char* n, std::function<void()> b) { Registry().push_back({ n, std::move(b) }); } };

    inline void Fail(const char* file, int line, const std::string& what)
    {
        ++Failures();
        std::printf("  FAILED %s:%d  %s\n", file, line, what.c_str());
    }

    inline int RunAll(const char* suite)
    {
        int failedCases = 0;
        for (auto& c : Registry())
        {
            const int before = Failures();
            c.body();
            const bool ok = Failures() == before;
            if (!ok) ++failedCases;
            std::printf("[%s] %s %s\n", suite, ok ? "PASS" : "FAIL", c.name);
        }
        std::printf("[%s] %zu cases, %d failed\n", suite, Registry().size(), failedCases);
        return failedCases == 0 ? 0 : 1;
    }
}

#define ATLAS_CAT2(a, b) a##b
#define ATLAS_CAT(a, b) ATLAS_CAT2(a, b)
#define TEST_CASE(name)                                                                                     \
    static void ATLAS_CAT(atlas_case_, __LINE__)();                                                         \
    static atlas_test::Registrar ATLAS_CAT(atlas_reg_, __LINE__)(name, ATLAS_CAT(atlas_case_, __LINE__));   \
    static void ATLAS_CAT(atlas_case_, __LINE__)()
#define CHECK(expr) do { if (!(expr)) atlas_test::Fail(__FILE__, __LINE__, #expr); } while (0)
#define CHECK_EQ(a, b) do { if (!((a) == (b))) atlas_test::Fail(__FILE__, __LINE__, std::string(#a " == " #b)); } while (0)
#define TEST_MAIN(suite) int main() { return atlas_test::RunAll(suite); }
