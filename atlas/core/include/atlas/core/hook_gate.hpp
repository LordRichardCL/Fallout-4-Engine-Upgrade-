#pragma once
// Atlas.Core: the single decision a hook installer must obtain before patching game code.
//
// A hook may be installed only when ALL of these hold (engineering rules 1, 2, 4, 8):
//   1. the address resolves for Purpose::Hook, i.e. status 'verified' for this exact runtime;
//   2. a byte signature is recorded for the same id, runtime and RVA;
//   3. the bytes currently at that RVA match the signature (no other build, no prior patch).
// This header decides; it does not patch anything.

#include "atlas/core/address_db.hpp"
#include "atlas/core/signatures.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace atlas::core
{
    struct HookDecision
    {
        bool allowed = false;
        std::optional<std::uint64_t> rva;
        std::string reason;   ///< why it was refused, or what was checked when allowed
    };

    [[nodiscard]] HookDecision EvaluateHook(const AddressDatabase& addresses, const SignatureDatabase& signatures,
                                            const RuntimeVersion& runtime, const std::string& id,
                                            std::span<const std::uint8_t> bytesAtRva);
}
