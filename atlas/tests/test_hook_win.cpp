// Windows only. Real patching through the A3 hook primitives (win_trace_host.cpp) on a SYNTHETIC function that starts
// with the same instruction as TESForm::LookupByID (48 89 5C 24 08). Never touches a game. The gates are tested
// portably in test_f4se; this proves the mechanics: near allocation, atomic entry swap, pass-through, race safety.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "atlas_test.hpp"
#include "atlas/core/hook_site.hpp"
#include "atlas/f4se/win_trace_host.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

using namespace atlas;

namespace
{
    // mov [rsp+8], rbx ; lea eax, [rcx+0x100] ; ret      -> returns (uint32)(id + 0x100); 0xFFFFFF00 gives null
    const std::uint8_t kBody[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x8D, 0x81, 0x00, 0x01, 0x00, 0x00, 0xC3 };
    using Fn = std::uint64_t (*)(std::uint32_t);

    struct Synthetic
    {
        std::uint8_t* code = nullptr;
        Fn fn = nullptr;
    };

    Synthetic MakeFunction()
    {
        auto* p = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        std::memset(p, 0xCC, 4096);
        std::memcpy(p, kBody, sizeof kBody);
        DWORD old = 0;
        VirtualProtect(p, 4096, PAGE_EXECUTE_READ, &old);
        FlushInstructionCache(GetCurrentProcess(), p, 4096);
        return { p, reinterpret_cast<Fn>(p) };
    }

    DWORD Protection(const void* p)
    {
        MEMORY_BASIC_INFORMATION mbi{};
        VirtualQuery(p, &mbi, sizeof mbi);
        return mbi.Protect;
    }

    std::uint64_t Addr(const void* p) { return reinterpret_cast<std::uintptr_t>(p); }

    core::HookPlan Plan(f4se::TraceHost& host, const Synthetic& s)
    {
        const core::HookSite site{ core::kOldGen, "Test::Synthetic", 0x1000, { 0x48, 0x89, 0x5C, 0x24, 0x08 }, "test" };
        const auto pattern = *core::BytePattern::Parse("48 89 5C 24 08 8D 81 00 01 00 00 C3");
        const std::vector<std::uint8_t> bytes(s.code, s.code + 16);
        const auto stub = host.AllocateNear(Addr(s.code), core::kStubSize);
        return core::PlanEntryHook(site, pattern, Addr(s.code), bytes, stub, host.DetourAddress());
    }
}

TEST_CASE("AllocateNear returns an aligned block within rel32 range")
{
    auto& host = f4se::win::LookupTraceHost();
    const auto s = MakeFunction();
    const auto stub = host.AllocateNear(Addr(s.code), core::kStubSize);
    CHECK(stub != 0);
    CHECK(stub % 16 == 0);
    const auto distance = stub > Addr(s.code) ? stub - Addr(s.code) : Addr(s.code) - stub;
    CHECK(distance < 0x7FFFFFFFull);
}

TEST_CASE("PatchWord writes nothing when the expected word differs, and restores the page protection")
{
    auto& host = f4se::win::LookupTraceHost();
    const auto s = MakeFunction();
    std::uint8_t before[8];
    std::memcpy(before, s.code, 8);
    CHECK(!host.PatchWord(Addr(s.code), 0x1122334455667788ull, 0x9090909090909090ull));   // another mod's bytes, say
    CHECK(std::memcmp(before, s.code, 8) == 0);
    CHECK(!host.PatchWord(Addr(s.code) + 1, 0, 0));                                       // misaligned: refused
    CHECK_EQ(Protection(s.code), static_cast<DWORD>(PAGE_EXECUTE_READ));
    CHECK_EQ(s.fn(5), 0x105u);
}

TEST_CASE("an entry that is already patched is refused by the planner")
{
    auto& host = f4se::win::LookupTraceHost();
    auto s = MakeFunction();
    DWORD old = 0;
    VirtualProtect(s.code, 8, PAGE_EXECUTE_READWRITE, &old);
    s.code[0] = 0xE9;   // a jump someone else wrote
    VirtualProtect(s.code, 8, old, &old);
    const auto plan = Plan(host, s);
    CHECK(!plan.ok);
    CHECK(plan.refusal.find("stolen bytes") != std::string::npos);
}

TEST_CASE("install under load: 8 threads, results unchanged, every later call counted, caller attributed")
{
    auto& host = f4se::win::LookupTraceHost();
    const auto s = MakeFunction();
    host.Recorder().SetMainThread(GetCurrentThreadId());

    std::atomic<bool> stop{ false };
    std::atomic<std::uint64_t> made{ 0 }, wrong{ 0 };
    std::vector<std::thread> threads;
    for (std::uint32_t t = 0; t < 8; ++t)
        threads.emplace_back([&, t] {
            for (std::uint32_t i = 0; !stop.load(std::memory_order_relaxed); ++i)
            {
                const std::uint32_t id = (i * 2654435761u) ^ (t << 28);
                if (s.fn(id) != static_cast<std::uint32_t>(id + 0x100u)) wrong.fetch_add(1);
                made.fetch_add(1, std::memory_order_relaxed);
            }
        });
    while (made.load() < 200000) std::this_thread::yield();

    const auto plan = Plan(host, s);
    CHECK(plan.ok);
    CHECK(host.WriteStub(plan.stub, plan.stubBytes));
    host.SetTrampoline(plan.trampoline);
    CHECK(host.PatchWord(Addr(s.code), plan.originalWord, plan.patchedWord));   // while 8 threads are calling it
    CHECK_EQ(s.code[0], 0xE9);
    CHECK_EQ(core::LoadWord(std::span<const std::uint8_t>(s.code, 8)), plan.patchedWord);
    CHECK_EQ(Protection(s.code), static_cast<DWORD>(PAGE_EXECUTE_READ));

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    stop = true;
    for (auto& th : threads) th.join();
    CHECK_EQ(wrong.load(), 0u);   // no torn instruction, no wrong result, before or after the swap

    const auto mid = host.Recorder().Take();
    CHECK(mid.Calls() > 0);
    CHECK(mid.Calls() <= made.load());
    CHECK_EQ(mid.otherThreads, mid.Calls());

    // Exact accounting once the hook is in place: 1,000 light-plugin IDs (FE 001 xxx) and one runtime ID that returns null.
    for (std::uint32_t i = 0; i < 1000; ++i) CHECK_EQ(s.fn(0xFE001000u + i), static_cast<std::uint64_t>(0xFE001100u + i));
    CHECK_EQ(s.fn(0xFFFFFF00u), 0u);
    const auto after = host.Recorder().Take();
    CHECK_EQ(after.Calls() - mid.Calls(), 1001u);
    CHECK_EQ(after.mainThread - mid.mainThread, 1001u);
    CHECK_EQ(after.light[1] - mid.light[1], 1000u);
    CHECK_EQ(after.runtimeNull - mid.runtimeNull, 1u);
    CHECK(!after.callers.empty());
    if (!after.callers.empty()) CHECK(host.ModuleOf(after.callers[0].returnAddress).find("test_hook_win") != std::string::npos);
}

TEST_MAIN("Atlas.HookWin")
