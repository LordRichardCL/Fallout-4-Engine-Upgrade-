#include "atlas/formid/formid.hpp"
#include "atlas_test.hpp"

#include <array>

using namespace atlas::formid;

TEST_CASE("full FormIDs decode into index and 24-bit local ID")
{
    const Decoded d = Decode(0x0501ABCD);
    CHECK(d.space == Space::Full);
    CHECK_EQ(d.fullIndex, 0x05);
    CHECK_EQ(d.localId, 0x01ABCDu);
    CHECK_EQ(d.PartialIndex(), 0x05u);
    CHECK_EQ(Describe(0x0501ABCD), std::string("05:01ABCD"));
}

TEST_CASE("light FormIDs decode into 12-bit light index and 12-bit local ID")
{
    const Decoded d = Decode(0xFE012800);
    CHECK(d.space == Space::Light);
    CHECK_EQ(d.lightIndex, 0x012);
    CHECK_EQ(d.localId, 0x800u);
    CHECK_EQ(d.PartialIndex(), 0xFE012u);
    CHECK_EQ(Describe(0xFE012800), std::string("FE:012:800"));
}

TEST_CASE("runtime FormIDs are recognised")
{
    const Decoded d = Decode(0xFF000ABC);
    CHECK(d.space == Space::Runtime);
    CHECK_EQ(d.localId, 0xABCu);
    CHECK_EQ(Describe(0xFF000ABC), std::string("FF:000ABC"));
}

TEST_CASE("documented baseline capacity is 254 full and 4096 light plugins")
{
    CHECK_EQ(kFullPluginCapacity, 254u);
    CHECK_EQ(kLightPluginCapacity, 4096u);
    CHECK(EncodeFull(0xFD, 0x123456).has_value());
    CHECK(!EncodeFull(0xFE, 0).has_value());    // would collide with the light prefix
    CHECK(!EncodeFull(0xFF, 0).has_value());    // would collide with runtime forms
    CHECK(!EncodeFull(0x100, 0).has_value());   // the 257th plugin cannot be expressed in 8 bits
    CHECK(!EncodeFull(0x01, 0x1000000).has_value());
}

TEST_CASE("light encoding round-trips and rejects wide values")
{
    CHECK_EQ(*EncodeLight(0xFFF, 0xFFF), 0xFEFFFFFFu);
    CHECK_EQ(*EncodeLight(0x012, 0x800), 0xFE012800u);
    CHECK(!EncodeLight(0x1000, 0).has_value());
    CHECK(!EncodeLight(0, 0x1000).has_value());
}

TEST_CASE("every full and light FormID round-trips through decode/encode")
{
    for (std::uint32_t index = 0; index <= kMaxFullIndex; index += 7)
        for (std::uint32_t local : { 0u, 1u, 0x800u, 0xFFFFFFu })
        {
            const auto id = EncodeFull(index, local);
            CHECK(id.has_value());
            const Decoded d = Decode(*id);
            CHECK(d.space == Space::Full && d.fullIndex == index && d.localId == local);
        }
    for (std::uint32_t index = 0; index <= kMaxLightIndex; index += 97)
    {
        const auto id = EncodeLight(index, 0xABC);
        const Decoded d = Decode(*id);
        CHECK(d.space == Space::Light && d.lightIndex == index && d.localId == 0xABC);
    }
}

TEST_CASE("file FormIDs: master references become overrides in the master's runtime slot")
{
    // File with masters [Fallout4.esm, SomeLight.esl]; the file itself loads at full index 0x2A.
    const std::array<std::optional<RuntimeSlot>, 2> masters{ RuntimeSlot{ false, 0x00 }, RuntimeSlot{ true, 0x012 } };
    const RuntimeSlot self{ false, 0x2A };

    auto r = TranslateFileFormId(0x00012345, masters, self);
    CHECK(r.isOverride && r.runtimeId == 0x00012345u);

    r = TranslateFileFormId(0x01000801, masters, self);   // record from the light master
    CHECK(r.isOverride && r.runtimeId == 0xFE012801u);

    r = TranslateFileFormId(0x02000800, masters, self);   // index == master count: defined by this file
    CHECK(!r.isOverride && r.runtimeId == 0x2A000800u);
}

TEST_CASE("file FormIDs: malformed and unloadable references are reported, not guessed")
{
    const std::array<std::optional<RuntimeSlot>, 2> masters{ RuntimeSlot{ false, 0x00 }, std::nullopt };
    const RuntimeSlot self{ true, 0x005 };

    CHECK(TranslateFileFormId(0x05000800, masters, self).error == TranslateError::MasterIndexOutOfRange);
    CHECK(TranslateFileFormId(0x01000800, masters, self).error == TranslateError::MasterNotLoaded);
    CHECK(TranslateFileFormId(0x02001000, masters, self).error == TranslateError::LocalIdTooWideForLight);
    CHECK_EQ(*TranslateFileFormId(0x02000FFF, masters, self).runtimeId, 0xFE005FFFu);
}

TEST_MAIN("Atlas.FormID")
