#include "atlas/f4se/lookup_trace.hpp"

#include <algorithm>
#include <numeric>

namespace atlas::f4se
{
    namespace
    {
        template <typename C>
        std::uint64_t Sum(const C& c) { return std::accumulate(c.begin(), c.end(), std::uint64_t{ 0 }); }
    }

    std::uint64_t LookupTraceSnapshot::FullCalls() const noexcept { return Sum(full); }
    std::uint64_t LookupTraceSnapshot::FullNull() const noexcept { return Sum(fullNull); }
    std::uint64_t LookupTraceSnapshot::LightCalls() const noexcept { return Sum(light); }
    std::uint64_t LookupTraceSnapshot::LightNull() const noexcept { return Sum(lightNull); }

    std::uint64_t LookupTraceSnapshot::LookupTicks() const noexcept
    {
        std::uint64_t n = 0;
        for (const auto& t : threads) n += t.lookupTicks;
        return n;
    }

    std::uint64_t LookupTraceSnapshot::RecordTicks() const noexcept
    {
        std::uint64_t n = 0;
        for (const auto& t : threads) n += t.recordTicks;
        return n;
    }

    std::uint64_t LookupTraceSnapshot::TimedCalls() const noexcept
    {
        std::uint64_t n = 0;
        for (const auto& t : threads) n += t.calls;
        return n;
    }

    LookupTraceTotals LookupTraceRecorder::Totals() const noexcept
    {
        LookupTraceTotals totals;
        for (const auto& t : m_threads)
        {
            if (t.id.load(std::memory_order_relaxed) == 0) continue;
            totals.calls += t.calls.load(std::memory_order_relaxed);
            totals.lookupTicks += t.lookupTicks.load(std::memory_order_relaxed);
            totals.recordTicks += t.recordTicks.load(std::memory_order_relaxed);
        }
        return totals;
    }

    std::uint64_t LookupTraceSnapshot::AboveLoaded(std::uint32_t loadedFull, bool nullOnly) const noexcept
    {
        std::uint64_t n = 0;
        for (std::size_t i = loadedFull; i < kTraceFullIndices; ++i) n += nullOnly ? fullNull[i] : full[i];
        return n;
    }

    std::size_t LookupTraceRecorder::Record(std::uint32_t formId, bool found, std::uint64_t returnAddress, std::uint32_t threadId) noexcept
    {
        const std::uint32_t index = formId >> 24;
        if (index < kTraceFullIndices)
        {
            Bump(m_full[index]);
            if (!found)
            {
                Bump(m_fullNull[index]);
                // Null path only (about 7 % of lookups): keep the first and the latest example. A form ID of 0 never
                // has index > 0 with a null caller, so 0 means "none yet".
                auto& s = m_nullSamples[index];
                std::uint32_t none = 0;
                if (s.firstId.load(std::memory_order_relaxed) == 0 && s.firstId.compare_exchange_strong(none, formId, std::memory_order_relaxed))
                    s.firstCaller.store(returnAddress, std::memory_order_relaxed);
                s.lastId.store(formId, std::memory_order_relaxed);
                s.lastCaller.store(returnAddress, std::memory_order_relaxed);
                // Distinct callers of null lookups on this index (claim-once, like the caller table).
                bool kept = false;
                for (auto& slot : s.callers)
                {
                    std::uint64_t key = slot.key.load(std::memory_order_relaxed);
                    if (key == 0 && returnAddress != 0 && slot.key.compare_exchange_strong(key, returnAddress, std::memory_order_relaxed))
                        key = returnAddress;
                    if (key == returnAddress && key != 0) { Bump(slot.calls); kept = true; break; }
                }
                if (!kept) Bump(s.otherCallers);
                // The first null IDs on this index: a reserved position, then one store. Stops once full.
                if (s.idCount.load(std::memory_order_relaxed) < kTraceNullIds)
                    if (const auto at = s.idCount.fetch_add(1, std::memory_order_relaxed); at < kTraceNullIds)
                        s.ids[at].store(formId, std::memory_order_relaxed);
            }
        }
        else if (index == 0xFE)
        {
            const std::uint32_t light = (formId >> 12) & 0xFFF;
            Bump(m_light[light]);
            if (!found) Bump(m_lightNull[light]);
        }
        else
        {
            Bump(m_runtime);
            if (!found) Bump(m_runtimeNull);
        }
        Bump(threadId == m_mainThread.load(std::memory_order_relaxed) ? m_mainCalls : m_otherCalls);

        // Per-thread counts: same bounded claim-once scheme as the caller table (thread IDs are never 0 on Windows).
        std::size_t threadSlot = kTraceNoThreadSlot;
        if (threadId != 0)
        {
            std::size_t t = static_cast<std::size_t>((threadId * 2654435761u) >> 4) & (kTraceThreadSlots - 1);
            for (std::size_t probe = 0; probe < 16 && threadSlot == kTraceNoThreadSlot; ++probe, t = (t + 1) & (kTraceThreadSlots - 1))
            {
                auto& s = m_threads[t];
                std::uint32_t key = s.id.load(std::memory_order_relaxed);
                if (key == 0 && s.id.compare_exchange_strong(key, threadId, std::memory_order_relaxed)) key = threadId;
                if (key == threadId) { Bump(s.calls); threadSlot = t; }
            }
            if (threadSlot == kTraceNoThreadSlot) Bump(m_threadOverflow);
        }

        if (returnAddress == 0) return threadSlot;
        // Open addressing with a bounded probe; a slot's key is claimed once with compare-exchange and never changes.
        std::size_t slot = static_cast<std::size_t>((returnAddress * 0x9E3779B97F4A7C15ull) >> 52) & (kTraceCallerSlots - 1);
        for (std::size_t probe = 0; probe < kTraceCallerProbes; ++probe, slot = (slot + 1) & (kTraceCallerSlots - 1))
        {
            auto& s = m_callers[slot];
            std::uint64_t key = s.key.load(std::memory_order_relaxed);
            if (key == 0 && s.key.compare_exchange_strong(key, returnAddress, std::memory_order_relaxed)) key = returnAddress;
            if (key == returnAddress)
            {
                Bump(s.calls);
                return threadSlot;
            }
        }
        Bump(m_callerOverflow);
        return threadSlot;
    }

    LookupTraceSnapshot LookupTraceRecorder::Take() const
    {
        LookupTraceSnapshot s;
        for (std::size_t i = 0; i < kTraceFullIndices; ++i)
        {
            s.full[i] = m_full[i].load(std::memory_order_relaxed);
            s.fullNull[i] = m_fullNull[i].load(std::memory_order_relaxed);
        }
        s.light.resize(kTraceLightIndices);
        s.lightNull.resize(kTraceLightIndices);
        for (std::size_t i = 0; i < kTraceLightIndices; ++i)
        {
            s.light[i] = m_light[i].load(std::memory_order_relaxed);
            s.lightNull[i] = m_lightNull[i].load(std::memory_order_relaxed);
        }
        s.runtime = m_runtime.load(std::memory_order_relaxed);
        s.runtimeNull = m_runtimeNull.load(std::memory_order_relaxed);
        s.mainThread = m_mainCalls.load(std::memory_order_relaxed);
        s.otherThreads = m_otherCalls.load(std::memory_order_relaxed);
        s.callerOverflow = m_callerOverflow.load(std::memory_order_relaxed);
        for (std::size_t i = 0; i < kTraceFullIndices; ++i)
        {
            auto& n = s.nullSamples[i];
            n.firstId = m_nullSamples[i].firstId.load(std::memory_order_relaxed);
            n.firstCaller = m_nullSamples[i].firstCaller.load(std::memory_order_relaxed);
            n.lastId = m_nullSamples[i].lastId.load(std::memory_order_relaxed);
            n.lastCaller = m_nullSamples[i].lastCaller.load(std::memory_order_relaxed);
            for (std::size_t k = 0; k < kTraceNullCallers; ++k)
                n.callers[k] = { m_nullSamples[i].callers[k].key.load(std::memory_order_relaxed),
                                 m_nullSamples[i].callers[k].calls.load(std::memory_order_relaxed) };
            n.otherCallers = m_nullSamples[i].otherCallers.load(std::memory_order_relaxed);
            const auto idCount = std::min<std::size_t>(m_nullSamples[i].idCount.load(std::memory_order_relaxed), kTraceNullIds);
            for (std::size_t k = 0; k < idCount; ++k)
                if (const auto id = m_nullSamples[i].ids[k].load(std::memory_order_relaxed); id != 0) n.ids.push_back(id);
        }
        for (const auto& t : m_threads)
            if (const auto id = t.id.load(std::memory_order_relaxed); id != 0)
                s.threads.push_back({ id, t.calls.load(std::memory_order_relaxed), t.lookupTicks.load(std::memory_order_relaxed),
                                      t.recordTicks.load(std::memory_order_relaxed) });
        std::sort(s.threads.begin(), s.threads.end(), [](const auto& a, const auto& b) { return a.calls != b.calls ? a.calls > b.calls : a.id < b.id; });
        s.threadOverflow = m_threadOverflow.load(std::memory_order_relaxed);
        for (const auto& slot : m_callers)
            if (const auto key = slot.key.load(std::memory_order_relaxed); key != 0)
                s.callers.push_back({ key, slot.calls.load(std::memory_order_relaxed) });
        std::sort(s.callers.begin(), s.callers.end(), [](const auto& a, const auto& b) {
            return a.calls != b.calls ? a.calls > b.calls : a.returnAddress < b.returnAddress;
        });
        return s;
    }
}
