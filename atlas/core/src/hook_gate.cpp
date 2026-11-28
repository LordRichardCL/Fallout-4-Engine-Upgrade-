#include "atlas/core/hook_gate.hpp"

namespace atlas::core
{
    HookDecision EvaluateHook(const AddressDatabase& addresses, const SignatureDatabase& signatures,
                              const RuntimeVersion& runtime, const std::string& id, std::span<const std::uint8_t> bytesAtRva)
    {
        HookDecision d;
        const auto resolved = addresses.Resolve(runtime, id, Purpose::Hook);
        if (!resolved.rva)
        {
            d.reason = "address policy: " + resolved.refusal;
            return d;
        }
        d.rva = resolved.rva;
        const auto check = signatures.Check(runtime, id, *resolved.rva, bytesAtRva);
        if (check != SignatureCheck::Match)
        {
            d.reason = std::string("signature: ") + ToString(check);
            return d;
        }
        d.allowed = true;
        d.reason = "verified address and matching signature";
        return d;
    }
}
