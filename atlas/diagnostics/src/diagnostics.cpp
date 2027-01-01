#include "atlas/diagnostics/diagnostics.hpp"

#include <cctype>
#include <charconv>
#include <cstdio>
#include <fstream>

namespace atlas::diagnostics
{
    namespace
    {
        constexpr std::array<const char*, kChannelCount> kNames{
            "Runtime", "PluginRegistration", "PluginIndexing", "FormIdConstruction", "FormIdTranslation",
            "FormLookup", "ReferenceResolution", "Serialization", "Papyrus"
        };

        class FileSink final : public Sink
        {
        public:
            explicit FileSink(const std::filesystem::path& path) : m_out(path, std::ios::app) {}
            void Write(std::string_view line) override
            {
                std::lock_guard lock(m_mutex);
                m_out << line << '\n';
                m_out.flush();
            }
        private:
            std::mutex m_mutex;
            std::ofstream m_out;
        };

        std::string_view TrimView(std::string_view s)
        {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
            return s;
        }

        bool EqualsIgnoreCase(std::string_view a, std::string_view b)
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
            return true;
        }
    }

    const char* ToString(Channel c) noexcept
    {
        const auto i = static_cast<std::size_t>(c);
        return i < kChannelCount ? kNames[i] : "?";
    }

    std::string Hex8(std::uint32_t value)
    {
        char buf[16];
        std::snprintf(buf, sizeof buf, "0x%08X", value);
        return buf;
    }

    std::string Hex2(std::uint32_t value)
    {
        char buf[16];
        std::snprintf(buf, sizeof buf, "0x%02X", value);
        return buf;
    }

    std::unique_ptr<Sink> MakeFileSink(const std::filesystem::path& path) { return std::make_unique<FileSink>(path); }

    namespace
    {
        class FilterSink final : public Sink
        {
        public:
            FilterSink(std::shared_ptr<Sink> inner, std::vector<std::string> needles) : m_inner(std::move(inner)), m_needles(std::move(needles)) {}
            void Write(std::string_view line) override
            {
                if (!m_inner) return;
                for (const auto& n : m_needles)
                    if (line.find(n) != std::string_view::npos) { m_inner->Write(line); return; }
            }
            void Flush() override { if (m_inner) m_inner->Flush(); }
        private:
            std::shared_ptr<Sink> m_inner;
            std::vector<std::string> m_needles;
        };
    }

    std::unique_ptr<Sink> MakeFilterSink(std::shared_ptr<Sink> inner, std::vector<std::string> needles)
    {
        return std::make_unique<FilterSink>(std::move(inner), std::move(needles));
    }

    const std::vector<std::string>& SummaryNeedles()
    {
        // Message names follow "[ATLAS] [Channel] ", so "] X" matches a message that starts with X.
        static const std::vector<std::string> kNeedles{
            "] Query", "] Executable", "] Address database", "] Plugin limits", "] Prediction", "] Over limit",
            "] File list", "] Startup timing", "] A4 ", "] Medium ", "] Code ", "WARNING", "Internal error", "refused", "skipped", "error",
        };
        return kNeedles;
    }

    void MemorySink::Write(std::string_view line)
    {
        std::lock_guard lock(m_mutex);
        m_lines.emplace_back(line);
    }

    std::vector<std::string> MemorySink::Lines() const
    {
        std::lock_guard lock(m_mutex);
        return m_lines;
    }

    Config Config::FromIni(std::string_view text, std::vector<std::string>* warnings)
    {
        Config config;
        std::size_t pos = 0;
        int lineNumber = 0;
        while (pos <= text.size())
        {
            const auto nl = text.find('\n', pos);
            auto line = TrimView(text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos));
            pos = nl == std::string_view::npos ? text.size() + 1 : nl + 1;
            ++lineNumber;
            if (line.empty() || line.front() == ';' || line.front() == '#' || line.front() == '[') continue;
            const auto eq = line.find('=');
            if (eq == std::string_view::npos)
            {
                if (warnings) warnings->push_back("line " + std::to_string(lineNumber) + ": expected key=value");
                continue;
            }
            const auto key = TrimView(line.substr(0, eq));
            const auto value = TrimView(line.substr(eq + 1));

            bool matched = false;
            for (std::size_t i = 0; i < kChannelCount; ++i)
            {
                const std::string name = kNames[i];
                if (EqualsIgnoreCase(key, "b" + name))
                {
                    config.channels[i].enabled = value == "1" || EqualsIgnoreCase(value, "true");
                    matched = true;
                }
                else if (EqualsIgnoreCase(key, "i" + name + "MaxPerSecond"))
                {
                    std::uint32_t n = 0;
                    const auto [p, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
                    if (ec == std::errc{} && p == value.data() + value.size()) config.channels[i].maxEventsPerSecond = n;
                    else if (warnings) warnings->push_back("line " + std::to_string(lineNumber) + ": bad number for " + std::string(key));
                    matched = true;
                }
            }
            if (!matched && warnings) warnings->push_back("line " + std::to_string(lineNumber) + ": unknown key " + std::string(key));
        }
        return config;
    }

    Diagnostics::Diagnostics(Config config) : m_config(config)
    {
        for (std::size_t i = 0; i < kChannelCount; ++i)
        {
            m_enabled[i].store(config.channels[i].enabled, std::memory_order_relaxed);
            m_emitted[i].store(0);
            m_suppressed[i].store(0);
        }
    }

    void Diagnostics::AddSink(std::shared_ptr<Sink> sink)
    {
        std::lock_guard lock(m_sinkMutex);
        m_sinks.push_back(std::move(sink));
    }

    void Diagnostics::SetEnabled(Channel c, bool enabled) noexcept
    {
        m_enabled[static_cast<std::size_t>(c)].store(enabled, std::memory_order_relaxed);
    }

    bool Diagnostics::Admit(std::size_t index)
    {
        const auto limit = m_config.channels[index].maxEventsPerSecond;
        if (limit == 0) return true;
        std::lock_guard lock(m_rateMutex);
        const auto now = Clock::now();
        if (now - m_windowStart[index] >= std::chrono::seconds(1))
        {
            m_windowStart[index] = now;
            m_windowCount[index] = 0;
        }
        if (m_windowCount[index] >= limit) return false;
        ++m_windowCount[index];
        return true;
    }

    void Diagnostics::Emit(Channel c, std::string_view message, std::initializer_list<Field> fields)
    {
        if (!IsEnabled(c)) return;
        const auto i = static_cast<std::size_t>(c);
        if (!Admit(i))
        {
            m_suppressed[i].fetch_add(1, std::memory_order_relaxed);
            return;
        }
        std::string line = "[ATLAS] [";
        line += kNames[i];
        line += "] ";
        line += message;
        for (const auto& [key, value] : fields)
        {
            line += " | ";
            line += key;
            line += ": ";
            line += value;
        }
        m_emitted[i].fetch_add(1, std::memory_order_relaxed);
        WriteLine(line);
    }

    std::uint64_t Diagnostics::Suppressed(Channel c) const noexcept
    {
        return m_suppressed[static_cast<std::size_t>(c)].load(std::memory_order_relaxed);
    }

    void Diagnostics::Summary()
    {
        for (std::size_t i = 0; i < kChannelCount; ++i)
        {
            const auto emitted = m_emitted[i].load();
            const auto suppressed = m_suppressed[i].load();
            if (emitted == 0 && suppressed == 0) continue;
            WriteLine(std::string("[ATLAS] [") + kNames[i] + "] Summary | emitted: " + std::to_string(emitted) +
                      " | suppressed by rate limit: " + std::to_string(suppressed));
        }
    }

    void Diagnostics::WriteLine(const std::string& line)
    {
        std::lock_guard lock(m_sinkMutex);
        for (const auto& sink : m_sinks) sink->Write(line);
    }
}
