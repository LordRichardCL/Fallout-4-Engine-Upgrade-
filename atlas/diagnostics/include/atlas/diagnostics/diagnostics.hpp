#pragma once
// Atlas.Diagnostics: structured, switchable diagnostics for Project Atlas.
//
// This library only FORMATS and ROUTES events. It installs no hooks: future hooks call Emit() once their
// targets are verified (address status 'verified', see atlas/core/address_db.hpp).
//
// Output format (one line per event):
//   [ATLAS] [PluginIndexing] Plugin: Example.esp | Assigned index: 0x2A
//
// Design for hot paths (form lookup can run millions of times a minute):
//   - a disabled channel costs one relaxed atomic load (IsEnabled);
//   - enabled channels can be rate limited per second; suppressed events are counted, never lost silently.

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace atlas::diagnostics
{
    enum class Channel : std::uint8_t
    {
        Runtime,
        PluginRegistration,
        PluginIndexing,
        FormIdConstruction,
        FormIdTranslation,
        FormLookup,
        ReferenceResolution,
        Serialization,
        Papyrus,
        Count
    };

    inline constexpr std::size_t kChannelCount = static_cast<std::size_t>(Channel::Count);

    [[nodiscard]] const char* ToString(Channel c) noexcept;

    using Field = std::pair<std::string_view, std::string>;

    /// "0x0000002A" style helpers for consistent formatting.
    [[nodiscard]] std::string Hex8(std::uint32_t value);
    [[nodiscard]] std::string Hex2(std::uint32_t value);

    class Sink
    {
    public:
        virtual ~Sink() = default;
        virtual void Write(std::string_view line) = 0;
        virtual void Flush() {}
    };

    /// Appends lines to a file (created if missing). Flushes on every line so a crash keeps the evidence.
    [[nodiscard]] std::unique_ptr<Sink> MakeFileSink(const std::filesystem::path& path);

    /// Passes on only the lines that contain one of `needles` (e.g. a short test summary next to the full log).
    [[nodiscard]] std::unique_ptr<Sink> MakeFilterSink(std::shared_ptr<Sink> inner, std::vector<std::string> needles);

    /// The lines AtlasDiagnostics.summary.log keeps: the results a test report needs (TESTING.md), without the
    /// per-plugin and per-lookup detail.
    [[nodiscard]] const std::vector<std::string>& SummaryNeedles();

    /// Keeps lines in memory (tests, in-game console).
    class MemorySink final : public Sink
    {
    public:
        void Write(std::string_view line) override;
        [[nodiscard]] std::vector<std::string> Lines() const;
    private:
        mutable std::mutex m_mutex;
        std::vector<std::string> m_lines;
    };

    struct ChannelConfig
    {
        bool enabled = false;
        std::uint32_t maxEventsPerSecond = 0;   ///< 0 = unlimited
    };

    struct Config
    {
        std::array<ChannelConfig, kChannelCount> channels{};

        /// Reads "[Diagnostics]" style INI text: bPluginIndexing=1, iFormLookupMaxPerSecond=200.
        /// Unknown keys are reported in `warnings`. Everything defaults to OFF.
        [[nodiscard]] static Config FromIni(std::string_view text, std::vector<std::string>* warnings = nullptr);
    };

    class Diagnostics
    {
    public:
        explicit Diagnostics(Config config = {});

        void AddSink(std::shared_ptr<Sink> sink);
        void SetEnabled(Channel c, bool enabled) noexcept;

        [[nodiscard]] bool IsEnabled(Channel c) const noexcept
        {
            return m_enabled[static_cast<std::size_t>(c)].load(std::memory_order_relaxed);
        }

        /// Emits "[ATLAS] [Channel] message | key: value | ..." if the channel is enabled and within its rate.
        void Emit(Channel c, std::string_view message, std::initializer_list<Field> fields = {});

        /// Events dropped by rate limiting, per channel (reported in Summary()).
        [[nodiscard]] std::uint64_t Suppressed(Channel c) const noexcept;

        /// Writes one summary line per channel that emitted or suppressed events.
        void Summary();

    private:
        using Clock = std::chrono::steady_clock;

        void WriteLine(const std::string& line);
        bool Admit(std::size_t index);

        Config m_config;
        std::array<std::atomic<bool>, kChannelCount> m_enabled{};
        std::array<std::atomic<std::uint64_t>, kChannelCount> m_emitted{};
        std::array<std::atomic<std::uint64_t>, kChannelCount> m_suppressed{};

        std::mutex m_rateMutex;
        std::array<Clock::time_point, kChannelCount> m_windowStart{};
        std::array<std::uint32_t, kChannelCount> m_windowCount{};

        std::mutex m_sinkMutex;
        std::vector<std::shared_ptr<Sink>> m_sinks;
    };
}
