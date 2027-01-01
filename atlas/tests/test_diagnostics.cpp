#include "atlas/diagnostics/diagnostics.hpp"
#include "atlas_test.hpp"

#include <fstream>

using namespace atlas::diagnostics;

TEST_CASE("everything is off by default and disabled channels emit nothing")
{
    Diagnostics d;
    auto sink = std::make_shared<MemorySink>();
    d.AddSink(sink);
    for (std::size_t i = 0; i < kChannelCount; ++i) CHECK(!d.IsEnabled(static_cast<Channel>(i)));
    d.Emit(Channel::FormLookup, "FormID lookup detected", { { "FormID", Hex8(0x0501ABCD) } });
    CHECK(sink->Lines().empty());
}

TEST_CASE("event lines follow the [ATLAS] format")
{
    Diagnostics d;
    auto sink = std::make_shared<MemorySink>();
    d.AddSink(sink);
    d.SetEnabled(Channel::PluginIndexing, true);
    d.Emit(Channel::PluginIndexing, "Plugin registration detected", { { "Plugin", "Example.esp" }, { "Assigned index", Hex2(0x2A) } });
    const auto lines = sink->Lines();
    CHECK_EQ(lines.size(), static_cast<std::size_t>(1));
    CHECK_EQ(lines[0], std::string("[ATLAS] [PluginIndexing] Plugin registration detected | Plugin: Example.esp | Assigned index: 0x2A"));
}

TEST_CASE("INI config switches channels individually and reports unknown keys")
{
    std::vector<std::string> warnings;
    const auto config = Config::FromIni(
        "[Diagnostics]\n"
        "; comment\n"
        "bPluginIndexing=1\n"
        "bFormLookup = true\n"
        "iFormLookupMaxPerSecond=2\n"
        "bSerialization=0\n"
        "bNoSuchChannel=1\n", &warnings);
    CHECK(config.channels[static_cast<std::size_t>(Channel::PluginIndexing)].enabled);
    CHECK(config.channels[static_cast<std::size_t>(Channel::FormLookup)].enabled);
    CHECK_EQ(config.channels[static_cast<std::size_t>(Channel::FormLookup)].maxEventsPerSecond, 2u);
    CHECK(!config.channels[static_cast<std::size_t>(Channel::Serialization)].enabled);
    CHECK(!config.channels[static_cast<std::size_t>(Channel::Papyrus)].enabled);
    CHECK_EQ(warnings.size(), static_cast<std::size_t>(1));
    CHECK(warnings[0].find("bNoSuchChannel") != std::string::npos);
}

TEST_CASE("hot channels are rate limited and suppressed events are counted")
{
    const auto config = Config::FromIni("bFormLookup=1\niFormLookupMaxPerSecond=3\n");
    Diagnostics d(config);
    auto sink = std::make_shared<MemorySink>();
    d.AddSink(sink);
    for (int i = 0; i < 10; ++i) d.Emit(Channel::FormLookup, "lookup");
    CHECK_EQ(sink->Lines().size(), static_cast<std::size_t>(3));
    CHECK_EQ(d.Suppressed(Channel::FormLookup), 7u);
    d.Summary();
    const auto lines = sink->Lines();
    CHECK_EQ(lines.back(), std::string("[ATLAS] [FormLookup] Summary | emitted: 3 | suppressed by rate limit: 7"));
}

TEST_CASE("file sink appends lines")
{
    const auto path = std::filesystem::temp_directory_path() / "atlas_diag_test.log";
    std::filesystem::remove(path);
    {
        Diagnostics d;
        d.AddSink(std::shared_ptr<Sink>(MakeFileSink(path)));
        d.SetEnabled(Channel::Runtime, true);
        d.Emit(Channel::Runtime, "Runtime", { { "Version", "1.10.163.0" } });
    }
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    CHECK_EQ(line, std::string("[ATLAS] [Runtime] Runtime | Version: 1.10.163.0"));
}

TEST_MAIN("Atlas.Diagnostics")

TEST_CASE("the summary sink keeps the test-report lines and drops the per-plugin detail")
{
    Diagnostics d;
    auto all = std::make_shared<MemorySink>();
    auto kept = std::make_shared<MemorySink>();
    d.AddSink(all);
    d.AddSink(std::shared_ptr<Sink>(MakeFilterSink(kept, SummaryNeedles())));
    d.SetEnabled(Channel::PluginIndexing, true);
    d.SetEnabled(Channel::Runtime, true);
    d.Emit(Channel::PluginIndexing, "Plugin: Example.esp", { { "Index", Hex2(0x2A) } });
    d.Emit(Channel::PluginIndexing, "A4 dry run done", { { "Would share", "3" } });
    d.Emit(Channel::Runtime, "Code fingerprint bytes", { { "RVA", Hex8(0x131FA0) } });
    d.Emit(Channel::PluginIndexing, "WARNING: full plugin at index FD: X.esp");
    d.Emit(Channel::Runtime, "Lookup trace thread", { { "Id", "1" } });
    d.Emit(Channel::Runtime, "Internal error; step skipped", { { "Step", "A4 dry run" } });
    d.Emit(Channel::Runtime, "Code identity check (f4_decomp image_check)", { { "Matched", "16 of 16" } });
    d.Emit(Channel::PluginIndexing, "Medium format instead of sharing (RL-0050)", { { "Fit as they are", "3" } });
    CHECK_EQ(all->Lines().size(), static_cast<std::size_t>(8));
    const auto lines = kept->Lines();
    CHECK_EQ(lines.size(), static_cast<std::size_t>(6));
    CHECK(lines.size() == 6 && lines[0].find("A4 dry run done") != std::string::npos);
    CHECK(lines.size() == 6 && lines[1].find("Code fingerprint bytes") != std::string::npos);
    CHECK(lines.size() == 6 && lines[2].find("WARNING") != std::string::npos);
    CHECK(lines.size() == 6 && lines[3].find("Internal error") != std::string::npos);
    CHECK(lines.size() == 6 && lines[4].find("Code identity check") != std::string::npos);
    CHECK(lines.size() == 6 && lines[5].find("Medium format") != std::string::npos);
}
