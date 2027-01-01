// Part of refund.cpp: Finding the server's edict list without waiting for a map load
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// 4 Dec 2026: the edict list from the server's globals.
//
// The Linux dedicated servers do not keep an edict's index in the top half of
// m_NetworkSerialNumber (server 2, 4 Dec 2026: every player's edict said 0, so
// a server's first match after a restart still had no refunds). The CS:GO
// server's CGlobalVars ends with "edict_t *pEdicts", the start of the list,
// which is what SourceMod reads too. Its place is not hard-coded: each pointer
// from +64 to +160 is tried, and one is only taken when the player's edict
// sits a whole number of edicts after it (1 to the highest player slot),
// edict 0 there is in use, is the world (classname worldspawn), and turning
// the world entity back into an edict gives the same address.
edict_t *EdictListFromGlobals(edict_t *playerEdict, int maxClients, int &indexOut)
{
    if (!s_globals || !playerEdict)
    {
        return nullptr;
    }

    const uint8_t *base = reinterpret_cast<const uint8_t *>(s_globals);
    const uintptr_t player = reinterpret_cast<uintptr_t>(playerEdict);
    for (int offset = 64; offset <= 160; offset += 4)
    {
        if (!IsReadable(base + offset, sizeof(void *)))
        {
            break;
        }

        edict_t *candidate = *reinterpret_cast<edict_t *const *>(base + offset);
        const uintptr_t start = reinterpret_cast<uintptr_t>(candidate);
        if (!candidate || start >= player || (player - start) % sizeof(edict_t) != 0)
        {
            continue;
        }

        const int index = static_cast<int>((player - start) / sizeof(edict_t));
        if (index < 1 || index > 64 || (maxClients > 0 && index > maxClients))
        {
            continue;
        }

        if (!IsReadable(candidate, sizeof(edict_t)) || candidate->IsFree() || !candidate->IsFull())
        {
            continue;
        }

        // EdictToBaseEntity goes through the edict's IServerUnknown, so make
        // sure that and its vtable can be read before calling into it
        void *unknown = candidate->m_pUnk;
        if (!unknown || !IsReadable(unknown, sizeof(void *)) || !IsReadable(GetVTable(unknown), sizeof(void *) * 4))
        {
            continue;
        }

        void *world = EdictToBaseEntity(candidate);
        char classname[32] = {};
        if (!world || !ToolsGetKeyValue(world, "classname", classname, sizeof(classname)) || strcmp(classname, "worldspawn"))
        {
            continue;
        }

        if (BaseEntityToEdict(world) != candidate)
        {
            continue;
        }

        Platform::Print("refund: found the edict list in the server globals (+%d), player is edict %d\n", offset, index);
        indexOut = index;
        return candidate;
    }

    return nullptr;
}

// 30 Nov 2026: the edict list without waiting for a map load.
//
// s_edictList used to come only from ServerActivate. On a dedicated server the
// refund installs a few seconds after the process starts -- after the first map
// has already been activated -- so until the next map load it had no edict list
// and did nothing at all: no buy was seen, no REFUND button was sent. That was
// hidden while every match changed map. Since then a match on the map
// the server is already on starts with no map load, so a server's first match
// after a restart could run with refunds dead for everyone (server 2, 30 Nov
// 2026, 20:16 to 20:56 UK: not one refund line in a full 5v5).
//
// CS:GO keeps each edict's own index in the top 16 bits of
// m_NetworkSerialNumber (edict.h: "short m_NetworkSerialNumber; short
// m_EdictIndex;"), so a player's edict says how far it is from the start of the
// list. Before trusting it, every edict from 0 to the highest player slot is
// read (they are all inside the engine's list if the index is right) and each
// one in use must carry its own index, and edict 0 must be the world.
bool FindEdictListFromPlayer(edict_t *playerEdict)
{
    if (s_edictList || s_betweenMaps || !playerEdict || !IsReadable(playerEdict, sizeof(edict_t)))
    {
        return s_edictList != nullptr;
    }

    // tried at most once a second, so a build where this does not hold costs nothing
    static float s_nextTry;
    const float now = s_globals ? s_globals->realtime : 0.0f;
    if (s_globals && now < s_nextTry)
    {
        return false;
    }
    s_nextTry = now + 1.0f;

    int index = static_cast<uint32_t>(playerEdict->m_NetworkSerialNumber) >> 16;
    const int maxClients = MaxClientIndex();
    edict_t *list = nullptr;
    // 4 Dec 2026: the Linux dedicated servers leave the top half of the serial
    // number at 0 (every try on server 2 said "gave index 0"), so the list
    // comes from the server globals instead (see EdictListFromGlobals).
    const bool fromSerial = index >= 1 && index <= 64 && (maxClients <= 0 || index <= maxClients);
    if (fromSerial)
    {
        list = playerEdict - index;
    }
    else
    {
        list = EdictListFromGlobals(playerEdict, maxClients, index);
        if (!list)
        {
            Platform::Print("refund: no edict list yet, a player's edict gave index %d and the server globals had none either; still waiting for a map load\n", index);
            return false;
        }
    }
    const int highest = index > maxClients ? index : maxClients; // not std::max: windows.h defines a max macro
    if (!IsReadable(list, sizeof(edict_t) * static_cast<size_t>(highest + 1)))
    {
        Platform::Print("refund: no edict list yet, and the one worked out from player %d cannot be read; still waiting for a map load\n", index);
        return false;
    }

    // the serial number check below only means something when the serial
    // number carries the index; the globals way is checked in its own function
    for (int i = 0; fromSerial && i <= highest; i++)
    {
        const edict_t &edict = list[i];
        if (edict.IsFree() || !edict.IsFull())
        {
            if (i == 0)
            {
                Platform::Print("refund: no edict list yet, and edict 0 worked out from player %d is not in use; still waiting for a map load\n", index);
                return false;
            }
            continue;
        }
        const int own = static_cast<uint32_t>(edict.m_NetworkSerialNumber) >> 16;
        if (own != i)
        {
            Platform::Print("refund: no edict list yet, and edict %d worked out from player %d says it is %d; still waiting for a map load\n", i, index, own);
            return false;
        }
    }

    void *world = EdictToBaseEntity(list);
    char classname[32] = {};
    if (!world || !ToolsGetKeyValue(world, "classname", classname, sizeof(classname)) || strcmp(classname, "worldspawn"))
    {
        Platform::Print("refund: no edict list yet, and edict 0 worked out from player %d is '%s', not the world; still waiting for a map load\n", index, classname);
        return false;
    }

    s_edictList = list;
    s_purchases.clear();
    s_pending.clear();
    ClearGround();
    ClearRefundPushes();
    SilentReload::LevelChanged();
    Platform::Print("refund: the map was already running when the refund started; found its edict list from player %d's edict, refunds on from now\n", index);
    return true;
}
