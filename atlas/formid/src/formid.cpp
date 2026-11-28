#include "atlas/formid/formid.hpp"

#include <cstdio>

namespace atlas::formid
{
    std::uint32_t Decoded::PartialIndex() const noexcept
    {
        switch (space)
        {
        case Space::Light: return 0xFE000u | lightIndex;
        case Space::Runtime: return kRuntimePrefix;
        default: return fullIndex;
        }
    }

    Decoded Decode(FormId id) noexcept
    {
        Decoded d;
        d.raw = id;
        const auto high = static_cast<std::uint8_t>(id >> 24);
        if (high == kLightPrefix)
        {
            d.space = Space::Light;
            d.lightIndex = static_cast<std::uint16_t>((id >> 12) & 0xFFFu);
            d.localId = id & kMaxLightLocalId;
        }
        else if (high == kRuntimePrefix)
        {
            d.space = Space::Runtime;
            d.localId = id & kMaxFullLocalId;
        }
        else
        {
            d.space = Space::Full;
            d.fullIndex = high;
            d.localId = id & kMaxFullLocalId;
        }
        return d;
    }

    std::optional<FormId> EncodeFull(std::uint32_t fullIndex, std::uint32_t localId) noexcept
    {
        if (fullIndex > kMaxFullIndex || localId > kMaxFullLocalId) return std::nullopt;
        return (fullIndex << 24) | localId;
    }

    std::optional<FormId> EncodeLight(std::uint32_t lightIndex, std::uint32_t localId) noexcept
    {
        if (lightIndex > kMaxLightIndex || localId > kMaxLightLocalId) return std::nullopt;
        return (static_cast<FormId>(kLightPrefix) << 24) | (lightIndex << 12) | localId;
    }

    std::string Describe(FormId id)
    {
        const Decoded d = Decode(id);
        char buf[32];
        switch (d.space)
        {
        case Space::Light:
            std::snprintf(buf, sizeof buf, "FE:%03X:%03X", d.lightIndex, d.localId);
            break;
        case Space::Runtime:
            std::snprintf(buf, sizeof buf, "FF:%06X", d.localId);
            break;
        default:
            std::snprintf(buf, sizeof buf, "%02X:%06X", d.fullIndex, d.localId);
            break;
        }
        return buf;
    }

    TranslateResult TranslateFileFormId(FormId fileFormId, std::span<const std::optional<RuntimeSlot>> masters,
        RuntimeSlot self) noexcept
    {
        TranslateResult result;
        const std::uint32_t masterIndex = fileFormId >> 24;
        const std::uint32_t local = fileFormId & kMaxFullLocalId;

        RuntimeSlot target;
        if (masterIndex < masters.size())
        {
            result.isOverride = true;
            if (!masters[masterIndex])
            {
                result.error = TranslateError::MasterNotLoaded;
                return result;
            }
            target = *masters[masterIndex];
        }
        else if (masterIndex == masters.size())
        {
            target = self;
        }
        else
        {
            result.error = TranslateError::MasterIndexOutOfRange;
            return result;
        }

        if (target.light)
        {
            if (local > kMaxLightLocalId)
            {
                result.error = TranslateError::LocalIdTooWideForLight;
                return result;
            }
            result.runtimeId = EncodeLight(target.index, local);
        }
        else
        {
            result.runtimeId = EncodeFull(target.index, local);
        }
        return result;
    }

    const char* ToString(TranslateError error) noexcept
    {
        switch (error)
        {
        case TranslateError::None: return "none";
        case TranslateError::MasterIndexOutOfRange: return "master index out of range";
        case TranslateError::MasterNotLoaded: return "master not loaded";
        case TranslateError::LocalIdTooWideForLight: return "local ID too wide for a light plugin";
        }
        return "?";
    }
}
