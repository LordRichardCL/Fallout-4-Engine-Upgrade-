#pragma once
// Atlas.Core: version-specific address database with an evidence policy enforced in code.
//
// Engineering rules 1, 2, 4 and 8: addresses are never invented, never shared between runtimes, and a hook
// target must be VERIFIED. The policy below makes it impossible to resolve an unverified address for hooking.
//
// File format (UTF-8, tab-separated, '#' comments), one file per runtime, e.g. data/addresses/1.10.163.0.tsv:
//   runtime  id  kind  rva  status  confidence  source  evidence
//   1.10.163.0  TESForm::LookupByID  function  0x00152C90  documented  medium  F4SE 0.6.23 GameForms.cpp:4  ...

#include "atlas/core/runtime.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace atlas::core
{
    enum class AddressStatus : std::uint8_t
    {
        Rejected,     ///< shown to be wrong; kept so the mistake is never repeated
        Documented,   ///< taken from a secondary source (F4SE, CommonLibF4, Address Library); not checked by Atlas
        Located,      ///< confirmed to exist in this exact executable (e.g. FERS: a function starts at this RVA)
        Verified      ///< behaviour confirmed (static analysis + runtime observation), safe to hook
    };

    enum class Confidence : std::uint8_t { Low, Medium, High };

    /// What the caller wants to do with the address. Stronger purposes need stronger evidence.
    enum class Purpose : std::uint8_t
    {
        Research,   ///< display / compare: Documented or better
        Probe,      ///< read-only evidence collection in the running game (atlas::f4se address probe): Documented or
                    ///< better. Results are only logged; nothing may act on them.
        Read,       ///< read memory at runtime (e.g. a global pointer): Located or better
        Call,       ///< call the function: Located or better
        Hook        ///< patch or detour: Verified only
    };

    struct AddressEntry
    {
        RuntimeVersion runtime;
        std::string id;
        std::string kind;        ///< function | global | vtable | data
        std::uint64_t rva = 0;
        AddressStatus status = AddressStatus::Documented;
        Confidence confidence = Confidence::Low;
        std::string source;
        std::string evidence;
    };

    struct ResolveResult
    {
        std::optional<std::uint64_t> rva;
        std::string refusal;   ///< why the address was not returned
    };

    class AddressDatabase
    {
    public:
        /// Loads a TSV file. Returns false and fills `errors` on malformed lines or duplicate ids.
        bool LoadFile(const std::filesystem::path& path, std::vector<std::string>& errors);
        bool LoadText(const std::string& text, const std::string& origin, std::vector<std::string>& errors);

        [[nodiscard]] const AddressEntry* Find(const RuntimeVersion& runtime, const std::string& id) const;

        /// The only way runtime code should obtain an address. Refuses on version mismatch,
        /// rejected entries, or evidence weaker than the purpose requires.
        [[nodiscard]] ResolveResult Resolve(const RuntimeVersion& runtime, const std::string& id, Purpose purpose) const;

        [[nodiscard]] const std::vector<AddressEntry>& Entries() const noexcept { return m_entries; }

    private:
        std::vector<AddressEntry> m_entries;
    };

    [[nodiscard]] const char* ToString(AddressStatus s) noexcept;
    [[nodiscard]] const char* ToString(Purpose p) noexcept;
    [[nodiscard]] AddressStatus MinimumStatusFor(Purpose p) noexcept;
}
