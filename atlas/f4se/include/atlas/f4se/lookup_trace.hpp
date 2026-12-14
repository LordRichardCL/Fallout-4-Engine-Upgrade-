#pragma once
// A3 lookup tracing (docs/atlas/PROPOSAL_A3_LOOKUP_TRACING.md): the counters the TESForm::LookupByID detour updates.
//
// Record() runs on the game's hot path, on any thread. It only does relaxed atomic increments and a bounded
// lock-free insert into a fixed caller table: no locks, no allocation, no I/O, no engine calls. Take() copies
// the counters for the main-thread summary; it may race with Record() and is then off by a few calls, which is fine.

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace atlas::f4se
{
    inline constexpr std::size_t kTraceFullIndices = 0xFE;     ///< 00..FD
    inline constexpr std::size_t kTraceLightIndices = 0x1000;  ///< FE xxx: 12-bit light index
    inline constexpr std::size_t kTraceCallerSlots = 0x1000;
    inline constexpr std::size_t kTraceCallerProbes = 32;      ///< beyond this, a new caller is counted as overflow
    inline constexpr std::size_t kTraceThreadSlots = 128;      ///< distinct threads tracked; more are counted as overflow

    struct LookupTraceSnapshot
    {
        std::array<std::uint64_t, kTraceFullIndices> full{}, fullNull{};
        std::vector<std::uint64_t> light, lightNull;   ///< kTraceLightIndices each
        std::uint64_t runtime = 0, runtimeNull = 0;    ///< FF xxxxxx
        std::uint64_t mainThread = 0, otherThreads = 0;
        std::uint64_t callerOverflow = 0;
        struct Caller { std::uint64_t returnAddress = 0; std::uint64_t calls = 0; };
        std::vector<Caller> callers;                   ///< every recorded caller, busiest first
        /// First and latest null lookup per full index: which form ID, from where (0 = none yet).
        struct NullSample { std::uint32_t firstId = 0, lastId = 0; std::uint64_t firstCaller = 0, lastCaller = 0; };
        std::array<NullSample, kTraceFullIndices> nullSamples{};
        struct Thread { std::uint32_t id = 0; std::uint64_t calls = 0; };
        std::vector<Thread> threads;                   ///< every recorded thread, busiest first
        std::uint64_t threadOverflow = 0;

        [[nodiscard]] std::uint64_t Calls() const noexcept { return mainThread + otherThreads; }
        [[nodiscard]] std::uint64_t FullCalls() const noexcept;
        [[nodiscard]] std::uint64_t FullNull() const noexcept;
        [[nodiscard]] std::uint64_t LightCalls() const noexcept;
        [[nodiscard]] std::uint64_t LightNull() const noexcept;
        /// Calls (and nulls) for full indices >= loadedFull: IDs no loaded full plugin can define.
        [[nodiscard]] std::uint64_t AboveLoaded(std::uint32_t loadedFull, bool nullOnly) const noexcept;
    };

    class LookupTraceRecorder
    {
    public:
        void SetMainThread(std::uint32_t threadId) noexcept { m_mainThread.store(threadId, std::memory_order_relaxed); }
        [[nodiscard]] std::uint32_t MainThread() const noexcept { return m_mainThread.load(std::memory_order_relaxed); }

        /// Hot path. `returnAddress` is where the lookup returns to in its caller.
        void Record(std::uint32_t formId, bool found, std::uint64_t returnAddress, std::uint32_t threadId) noexcept;

        [[nodiscard]] LookupTraceSnapshot Take() const;

    private:
        static void Bump(std::atomic<std::uint64_t>& c) noexcept { c.fetch_add(1, std::memory_order_relaxed); }

        std::array<std::atomic<std::uint64_t>, kTraceFullIndices> m_full{}, m_fullNull{};
        std::array<std::atomic<std::uint64_t>, kTraceLightIndices> m_light{}, m_lightNull{};
        std::atomic<std::uint64_t> m_runtime{ 0 }, m_runtimeNull{ 0 }, m_mainCalls{ 0 }, m_otherCalls{ 0 }, m_callerOverflow{ 0 };
        std::atomic<std::uint32_t> m_mainThread{ 0 };
        struct Slot { std::atomic<std::uint64_t> key{ 0 }; std::atomic<std::uint64_t> calls{ 0 }; };
        std::array<Slot, kTraceCallerSlots> m_callers{};
        struct NullSlot
        {
            std::atomic<std::uint32_t> firstId{ 0 }, lastId{ 0 };
            std::atomic<std::uint64_t> firstCaller{ 0 }, lastCaller{ 0 };
        };
        std::array<NullSlot, kTraceFullIndices> m_nullSamples{};
        struct ThreadSlot { std::atomic<std::uint32_t> id{ 0 }; std::atomic<std::uint64_t> calls{ 0 }; };
        std::array<ThreadSlot, kTraceThreadSlots> m_threads{};
        std::atomic<std::uint64_t> m_threadOverflow{ 0 };
    };
}
