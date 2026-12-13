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

    std::uint64_t LookupTraceSnapshot::AboveLoaded(std::uint32_t loadedFull, bool nullOnly) const noexcept
    {
        std::uint64_t n = 0;
        for (std::size_t i = loadedFull; i < kTraceFullIndices; ++i) n += nullOnly ? fullNull[i] : full[i];
        return n;
    }

    void LookupTraceRecorder::Record(std::uint32_t formId, bool found, std::uint64_t returnAddress, std::uint32_t threadId) noexcept
    {
        const std::uint32_t index = formId >> 24;
        if (index < kTraceFullIndices)
        {
            Bump(m_full[index]);
            if (!found) Bump(m_fullNull[index]);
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

        if (returnAddress == 0) return;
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
                return;
            }
        }
        Bump(m_callerOverflow);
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
        for (const auto& slot : m_callers)
            if (const auto key = slot.key.load(std::memory_order_relaxed); key != 0)
                s.callers.push_back({ key, slot.calls.load(std::memory_order_relaxed) });
        std::sort(s.callers.begin(), s.callers.end(), [](const auto& a, const auto& b) {
            return a.calls != b.calls ? a.calls > b.calls : a.returnAddress < b.returnAddress;
        });
        return s;
    }
}
