// Windows-only primitives for the A3 lookup trace. Every decision (gates, patch plan) is made in portable code;
// this file only allocates the stub near the target, writes it, swaps one aligned 8-byte word, and hosts the detour.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "atlas/f4se/win_trace_host.hpp"

#include <atomic>
#include <cstring>
#include <filesystem>

#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#define ATLAS_RETURN_ADDRESS() reinterpret_cast<std::uintptr_t>(_ReturnAddress())
#define ATLAS_NOINLINE __declspec(noinline)
#else
#include <x86intrin.h>
#define ATLAS_RETURN_ADDRESS() reinterpret_cast<std::uintptr_t>(__builtin_return_address(0))
#define ATLAS_NOINLINE __attribute__((noinline))
#endif

namespace atlas::f4se::win
{
    namespace
    {
        // The detour receives and forwards all four register arguments unchanged (the function is documented and
        // observed with one, in ECX; forwarding RDX/R8/R9 costs nothing and keeps the hook transparent if it reads more).
        using LookupFn = std::uint64_t (*)(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t);

        std::atomic<LookupFn> g_original{ nullptr };
        LookupTraceRecorder g_recorder;

        ATLAS_NOINLINE std::uint64_t LookupDetour(std::uint64_t rcx, std::uint64_t rdx, std::uint64_t r8, std::uint64_t r9)
        {
            // 0.10.4 (RL-0018): time stamps around the original and around the recording, added to this thread's own
            // slot, so the save-load cost of the trace can be measured rather than inferred.
            const std::uint64_t t0 = __rdtsc();
            const std::uint64_t result = g_original.load(std::memory_order_acquire)(rcx, rdx, r8, r9);
            const std::uint64_t t1 = __rdtsc();
            const std::size_t slot = g_recorder.Record(static_cast<std::uint32_t>(rcx), result != 0, ATLAS_RETURN_ADDRESS(), GetCurrentThreadId());
            g_recorder.AddTicks(slot, t1 - t0, __rdtsc() - t1);
            return result;   // unchanged
        }

        void* Ptr(std::uint64_t a) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(a)); }

        class WinTraceHost final : public TraceHost
        {
        public:
            std::uint64_t AllocateNear(std::uint64_t target, std::size_t size) override
            {
                SYSTEM_INFO si{};
                GetSystemInfo(&si);
                const std::uint64_t gran = si.dwAllocationGranularity;
                const std::uint64_t reach = 0x7FF00000ull;   // under 2 GB, leaving room for the stub itself
                const std::uint64_t minAddr = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
                const std::uint64_t maxAddr = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);
                const std::uint64_t lo = target > reach + minAddr ? target - reach : minAddr;
                const std::uint64_t hi = target + reach < maxAddr ? target + reach : maxAddr;
                auto tryAt = [&](std::uint64_t at) -> std::uint64_t {
                    void* p = VirtualAlloc(Ptr(at), size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                    return reinterpret_cast<std::uintptr_t>(p);
                };
                // Downward from the target, region by region.
                for (std::uint64_t at = (target / gran) * gran; at > lo;)
                {
                    MEMORY_BASIC_INFORMATION mbi{};
                    if (!VirtualQuery(Ptr(at), &mbi, sizeof mbi)) break;
                    if (mbi.State == MEM_FREE)
                        if (const auto p = tryAt(at)) return p;
                    const auto base = reinterpret_cast<std::uintptr_t>(mbi.AllocationBase ? mbi.AllocationBase : mbi.BaseAddress);
                    if (base < gran || base - gran < lo) break;
                    at = ((base - gran) / gran) * gran;
                }
                // Upward.
                for (std::uint64_t at = ((target + gran - 1) / gran) * gran; at < hi;)
                {
                    MEMORY_BASIC_INFORMATION mbi{};
                    if (!VirtualQuery(Ptr(at), &mbi, sizeof mbi)) break;
                    if (mbi.State == MEM_FREE)
                        if (const auto p = tryAt(at)) return p;
                    at = ((reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize + gran - 1) / gran) * gran;
                }
                return 0;
            }

            bool WriteStub(std::uint64_t address, std::span<const std::uint8_t> bytes) override
            {
                std::memcpy(Ptr(address), bytes.data(), bytes.size());
                DWORD old = 0;
                if (!VirtualProtect(Ptr(address), bytes.size(), PAGE_EXECUTE_READ, &old)) return false;
                return FlushInstructionCache(GetCurrentProcess(), Ptr(address), bytes.size()) != 0;
            }

            bool PatchWord(std::uint64_t address, std::uint64_t expected, std::uint64_t replacement) override
            {
                if (address % 8 != 0) return false;
                DWORD old = 0;
                if (!VirtualProtect(Ptr(address), 8, PAGE_EXECUTE_READWRITE, &old)) return false;
                const auto previous = static_cast<std::uint64_t>(InterlockedCompareExchange64(
                    static_cast<volatile LONG64*>(Ptr(address)), static_cast<LONG64>(replacement), static_cast<LONG64>(expected)));
                DWORD ignored = 0;
                VirtualProtect(Ptr(address), 8, old, &ignored);
                FlushInstructionCache(GetCurrentProcess(), Ptr(address), 8);
                return previous == expected;
            }

            std::uint64_t DetourAddress() const override { return reinterpret_cast<std::uintptr_t>(&LookupDetour); }

            void SetTrampoline(std::uint64_t address) override
            {
                g_original.store(reinterpret_cast<LookupFn>(static_cast<std::uintptr_t>(address)), std::memory_order_release);
            }

            LookupTraceRecorder& Recorder() override { return g_recorder; }
            std::uint32_t CurrentThreadId() const override { return GetCurrentThreadId(); }
            std::uint64_t Cycles() const override { return __rdtsc(); }

            std::string ModuleOf(std::uint64_t address) const override
            {
                HMODULE module = nullptr;
                if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        static_cast<LPCWSTR>(Ptr(address)), &module))
                    return {};
                wchar_t path[MAX_PATH * 4] = {};
                if (!GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)))) return {};
                return std::filesystem::path(path).filename().string();
            }
        };

        WinTraceHost g_host;
    }

    TraceHost& LookupTraceHost() { return g_host; }
}
