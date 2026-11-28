#pragma once
// Minimal F4SE 0.6.23 plugin ABI, transcribed from the F4SE source so Atlas builds without vendoring F4SE.
// Every definition cites ianpatt/f4se tag v0.6.23. Only what Atlas.Diagnostics uses is declared.
// Layouts are checked with static_asserts on 64-bit builds.

#include <cstddef>
#include <cstdint>

namespace atlas::f4se
{
    using UInt32 = std::uint32_t;
    using PluginHandle = UInt32;                                   // f4se/PluginAPI.h:3
    inline constexpr PluginHandle kPluginHandle_Invalid = 0xFFFFFFFF;  // PluginAPI.h:15

    enum InterfaceId : UInt32                                      // PluginAPI.h:18-28
    {
        kInterface_Invalid = 0,
        kInterface_Messaging,
        kInterface_Scaleform,
        kInterface_Papyrus,
        kInterface_Serialization,
        kInterface_Task,
        kInterface_Object,
        kInterface_Trampoline,
    };

    struct F4SEInterface                                           // PluginAPI.h:31-44 (first members only)
    {
        UInt32 f4seVersion;
        UInt32 runtimeVersion;                                     // MAKE_EXE_VERSION(major, minor, build)
        UInt32 editorVersion;
        UInt32 isEditor;
        void* (*QueryInterface)(UInt32 id);
        PluginHandle (*GetPluginHandle)();
        UInt32 (*GetReleaseIndex)();
    };

    struct F4SEMessagingInterface                                  // PluginAPI.h:80-120
    {
        struct Message
        {
            const char* sender;
            UInt32 type;
            UInt32 dataLen;
            void* data;
        };
        using EventCallback = void (*)(Message* msg);

        enum { kInterfaceVersion = 1 };

        enum MessageType : UInt32                                   // PluginAPI.h:96-116
        {
            kMessage_PostLoad,
            kMessage_PostPostLoad,
            kMessage_PreLoadGame,      // data: char* save path
            kMessage_PostLoadGame,     // data: bool success
            kMessage_PreSaveGame,
            kMessage_PostSaveGame,
            kMessage_DeleteGame,       // data: char* save path
            kMessage_InputLoaded,
            kMessage_NewGame,
            kMessage_GameLoaded,
            kMessage_GameDataReady     // data: bool (false before loading, true when finished)
        };

        UInt32 interfaceVersion;
        bool (*RegisterListener)(PluginHandle listener, const char* sender, EventCallback handler);
        bool (*Dispatch)(PluginHandle sender, UInt32 messageType, void* data, UInt32 dataLen, const char* receiver);
    };

    struct PluginInfo                                              // PluginAPI.h:234-244
    {
        enum { kInfoVersion = 1 };
        UInt32 infoVersion;
        const char* name;
        UInt32 version;
    };

    /// f4se_common/f4se_version.h:12-13
    constexpr UInt32 MakeExeVersion(UInt32 major, UInt32 minor, UInt32 build, UInt32 sub = 0)
    {
        return ((major & 0xFF) << 24) | ((minor & 0xFF) << 16) | ((build & 0xFFF) << 4) | (sub & 0xF);
    }

    /// f4se_common/f4se_version.h:69 (0x010A0A30)
    inline constexpr UInt32 kRuntime_1_10_163 = MakeExeVersion(1, 10, 163);
    static_assert(kRuntime_1_10_163 == 0x010A0A30);

#if defined(_WIN64) || defined(__x86_64__)
    static_assert(offsetof(F4SEInterface, QueryInterface) == 0x10);
    static_assert(offsetof(F4SEMessagingInterface, RegisterListener) == 0x08);
    static_assert(offsetof(F4SEMessagingInterface::Message, data) == 0x10);
    static_assert(sizeof(PluginInfo) == 0x18);
#endif
}
