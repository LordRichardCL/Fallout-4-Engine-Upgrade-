#include "atlas/research/save_scan.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace atlas::research
{
    namespace
    {
        bool PluginName(const std::uint8_t* p, std::size_t len)
        {
            if (len < 5 || len > 260) return false;
            for (std::size_t i = 0; i < len; ++i)
                if (p[i] < 0x20 || p[i] > 0x7E) return false;
            std::string ext(reinterpret_cast<const char*>(p + len - 4), 4);
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return ext == ".esm" || ext == ".esp" || ext == ".esl";
        }

        /// A name at `at`: uint16 LE length then the name. Returns its length, or 0.
        std::size_t NameAt(const std::vector<std::uint8_t>& b, std::size_t at)
        {
            if (at + 2 > b.size()) return 0;
            const std::size_t len = static_cast<std::size_t>(b[at] | (b[at + 1] << 8));
            if (at + 2 + len > b.size() || !PluginName(&b[at + 2], len)) return 0;
            return len;
        }
    }

    SaveScan ScanSave(const std::vector<std::uint8_t>& b)
    {
        SaveScan scan;
        scan.size = b.size();
        scan.head.assign(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(64, b.size())));
        std::size_t at = 0;
        while (at + 2 < b.size())
        {
            const auto len = NameAt(b, at);
            if (!len) { ++at; continue; }
            SaveNameRun run;
            run.offset = at;
            const std::size_t from = at >= 8 ? at - 8 : 0;
            run.before.assign(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(at));
            std::size_t cur = at;
            for (std::size_t l = len; l; l = NameAt(b, cur))
            {
                run.names.emplace_back(reinterpret_cast<const char*>(&b[cur + 2]), l);
                cur += 2 + l;
            }
            run.end = cur;
            const auto n = run.names.size();
            if (at >= 1) run.byteBeforeIsCount = b[at - 1] == (n & 0xFF) && n <= 0xFF;
            if (at >= 2) run.u16BeforeIsCount = static_cast<std::size_t>(b[at - 2] | (b[at - 1] << 8)) == n;
            scan.names += n;
            scan.runs.push_back(std::move(run));
            at = cur;
        }
        if (!scan.runs.empty())
        {
            const auto e = static_cast<std::size_t>(scan.runs.back().end);
            scan.afterLastRun.assign(b.begin() + static_cast<std::ptrdiff_t>(e),
                                     b.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(b.size(), e + 32)));
        }
        return scan;
    }

    std::optional<SaveScan> ScanSaveFile(const std::filesystem::path& path, std::string* problem)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            if (problem) *problem = "cannot open " + path.string();
            return std::nullopt;
        }
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return ScanSave(bytes);
    }
}
