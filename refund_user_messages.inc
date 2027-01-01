// Part of refund.cpp: The SendUserMessage hook, which hides the drop message and lets the silent reload
// choose who hears it
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// resolved offsets
//-----------------------------------------------------------------------------

using ServerActivateFn = void(REFUND_CALL *)(REFUND_THIS, edict_t *, int, int);
using LevelShutdownFn = void(REFUND_CALL *)(REFUND_THIS);
using ClientCommandFn = void(REFUND_CALL *)(REFUND_THIS, edict_t *, const CCommand &);
using SendUserMessageFn = void(REFUND_CALL *)(REFUND_THIS, void *, int, const void *);

ServerActivateFn s_ogServerActivate;
LevelShutdownFn s_ogLevelShutdown;
ClientCommandFn s_ogClientCommand;
SendUserMessageFn s_ogSendUserMessage;

// The refund detaches the weapon with the game's own "drop" command, and
// CCSPlayer::HandleDropWeapon center-prints "You dropped your %s1", which is
// wrong for a refund. The message cannot be replaced (SendUserMessage takes a
// google::protobuf::Message and the game's protobuf is a different major
// version than ours, so handing it our object would call through a mismatched
// vtable), but it can be swallowed for the instant the drop runs.
bool s_suppressUserMessages;

// 11 Dec 2026: the silent reload decides who hears a silent reload's sounds
// (Refund::SetUserMessageFilter).
Refund::UserMessageFilterFn s_userMessageFilter;

// Runs for each message the server sends to players, so one kind can be held
// back.
void REFUND_CALL Hk_SendUserMessage(REFUND_THIS, void *filter, int message, const void *msg)
{
    if (s_suppressUserMessages)
    {
        return;
    }

    if (s_userMessageFilter)
    {
        void *replacement = nullptr;
        const int verdict = s_userMessageFilter(filter, message, msg, &replacement);
        if (verdict == 1)
        {
            return;
        }
        if (verdict == 2 && replacement)
        {
            filter = replacement;
        }
    }

    s_ogSendUserMessage(REFUND_THIS_FWD, filter, message, msg);
}

#if defined(_WIN32)
bool PointsIntoModule(const void *address, const char *moduleName)
{
    HMODULE module = GetModuleHandleA(moduleName);
    if (!module || !address)
    {
        return false;
    }

    auto base = reinterpret_cast<const uint8_t *>(module);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);

    return address >= base && address < base + nt->OptionalHeader.SizeOfImage;
}
#else
bool PointsIntoEngine(const void *address)
{
    LinuxModule engine;
    if (!address || !FindLinuxModule(kEngineModuleNames, std::size(kEngineModuleNames), engine))
    {
        return false;
    }
    const uintptr_t at = reinterpret_cast<uintptr_t>(address);
    return at >= engine.start && at < engine.end;
}
#endif

// Puts that hook in once.
bool EnsureUserMessageHook(edict_t *playerEdict)
{
    static int state; // 0 unknown, 1 hooked, -1 unavailable

    if (!state)
    {
        // this vtable is shared by everything in the engine, so make sure the
        // slot at least holds engine code before replacing it
#if defined(_WIN32)
        bool plausible = EngineUsable(playerEdict)
            && PointsIntoModule(GetVTable(s_engine)[VTable::SendUserMessage], "engine.dll");
#else
        bool plausible = EngineUsable(playerEdict)
            && PointsIntoEngine(GetVTable(s_engine)[VTable::SendUserMessage]);
#endif

        state = (plausible
                    && PatchVTable(s_engine, VTable::SendUserMessage,
                        reinterpret_cast<void *>(&Hk_SendUserMessage),
                        reinterpret_cast<void **>(&s_ogSendUserMessage)))
            ? 1
            : -1;

        Platform::Print("refund: drop-notice suppression %s\n", state > 0 ? "installed" : "unavailable");
    }

    return state > 0;
}

