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
    inline constexpr std::size_t kTraceNullCallers = 4;        ///< distinct callers kept per full index, null path only
    inline constexpr std::size_t kTraceNullIds = 16;           ///< first null form IDs kept per full index (0.10.7)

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
        /// callers: up to kTraceNullCallers distinct callers of null lookups on this index, with counts (0.10.6);
        /// otherCallers: null lookups from callers beyond those.
        struct NullSample
        {
            std::uint32_t firstId = 0, lastId = 0;
            std::uint64_t firstCaller = 0, lastCaller = 0;
            std::array<Caller, kTraceNullCallers> callers{};
            std::uint64_t otherCallers = 0;
            std::vector<std::uint32_t> ids;   ///< the first (up to kTraceNullIds) null form IDs, in arrival order
        };
        std::array<NullSample, kTraceFullIndices> nullSamples{};
        /// lookupTicks/recordTicks: CPU time-stamp-counter cycles this thread spent inside the original lookup and
        /// inside Record() (0.10.4; RL-0018). Threads beyond kTraceThreadSlots are counted but not timed.
        struct Thread { std::uint32_t id = 0; std::uint64_t calls = 0, lookupTicks = 0, recordTicks = 0; };
        std::vector<Thread> threads;                   ///< every recorded thread, busiest first
        std::uint64_t threadOverflow = 0;

        [[nodiscard]] std::uint64_t Calls() const noexcept { return mainThread + otherThreads; }
        [[nodiscard]] std::uint64_t LookupTicks() const noexcept;   ///< summed over threads
        [[nodiscard]] std::uint64_t RecordTicks() const noexcept;   ///< summed over threads
        [[nodiscard]] std::uint64_t TimedCalls() const noexcept;    ///< calls on threads with a slot
        [[nodiscard]] std::uint64_t FullCalls() const noexcept;
        [[nodiscard]] std::uint64_t FullNull() const noexcept;
        [[nodiscard]] std::uint64_t LightCalls() const noexcept;
        [[nodiscard]] std::uint64_t LightNull() const noexcept;
        /// Calls (and nulls) for full indices >= loadedFull: IDs no loaded full plugin can define.
        [[nodiscard]] std::uint64_t AboveLoaded(std::uint32_t loadedFull, bool nullOnly) const noexcept;
    };

    /// Cheap running totals over the thread slots (no copying of the tables), for the save-load window.
    struct LookupTraceTotals { std::uint64_t calls = 0, lookupTicks = 0, recordTicks = 0; };

    inline constexpr std::size_t kTraceNoThreadSlot = kTraceThreadSlots;

    class LookupTraceRecorder
    {
    public:
        void SetMainThread(std::uint32_t threadId) noexcept { m_mainThread.store(threadId, std::memory_order_relaxed); }
        [[nodiscard]] std::uint32_t MainThread() const noexcept { return m_mainThread.load(std::memory_order_relaxed); }

        /// Hot path. `returnAddress` is where the lookup returns to in its caller. Returns the thread's slot, or
        /// kTraceNoThreadSlot, for AddTicks().
        std::size_t Record(std::uint32_t formId, bool found, std::uint64_t returnAddress, std::uint32_t threadId) noexcept;
        /// Hot path. Adds cycles to the thread's own slot. Only the slot's thread writes these two counters, so a
        /// plain load and store suffice (no locked instruction, no sharing between threads).
        void AddTicks(std::size_t slot, std::uint64_t lookupTicks, std::uint64_t recordTicks) noexcept
        {
            if (slot >= kTraceThreadSlots) return;
            auto& t = m_threads[slot];
            t.lookupTicks.store(t.lookupTicks.load(std::memory_order_relaxed) + lookupTicks, std::memory_order_relaxed);
            t.recordTicks.store(t.recordTicks.load(std::memory_order_relaxed) + recordTicks, std::memory_order_relaxed);
        }
        [[nodiscard]] LookupTraceTotals Totals() const noexcept;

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
            std::array<Slot, kTraceNullCallers> callers{};
            std::atomic<std::uint64_t> otherCallers{ 0 };
            std::atomic<std::uint32_t> idCount{ 0 };
            std::array<std::atomic<std::uint32_t>, kTraceNullIds> ids{};
        };
        std::array<NullSlot, kTraceFullIndices> m_nullSamples{};
        struct ThreadSlot
        {
            std::atomic<std::uint32_t> id{ 0 };
            std::atomic<std::uint64_t> calls{ 0 }, lookupTicks{ 0 }, recordTicks{ 0 };
        };
        std::array<ThreadSlot, kTraceThreadSlots> m_threads{};
        std::atomic<std::uint64_t> m_threadOverflow{ 0 };
    };
}
