// Part of silent_reload.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// SILENT RELOAD: THE PLAYER'S GAME, THE SOUND HOOK.
// Windows game only. Hk_EmitSound (every sound the game plays goes through it: keep it
// cheap), the player's own slowed reload animation, switching the check off again when no
// reload is silent (SweepVerdicts), and InstallClient, which puts the hook into engine.dll.

int __fastcall Hk_EmitSound(void *self, void *, void *filter, int entity, int channel, const char *entry, unsigned hash,
    const char *sample, float volume, int level, int seed, int flags, int pitch, const float *origin, const float *direction,
    void *origins, int update, float soundTime, int speaker, void *params)
{
    NoteOwnNoise(entity, entry, sample, level);
    // 18 Dec 2026: only reload sounds can be changed here, so the name is
    // checked first and the owner looked up only for those
    if (s_anyVerdict && level > 0 && ReloadSound(entry, sample))
    {
        int owner = OwnerPlayer(entity);
        if (!owner)
        {
            // the first-person view model's own sounds: the player's own reload
            const int local = LocalPlayer();
            owner = (local >= 1 && local <= kMaxPlayers && s_verdicts[local].active) ? local : 0;
        }
        if (owner)
        {
            Verdict &verdict = s_verdicts[owner];
            if (verdict.active && GetTickCount64() >= verdict.until)
            {
                verdict.active = false;
            }
            if (verdict.active)
            {
                if (verdict.radius > 0.0f && owner != LocalPlayer())
                {
                    float listener[3];
                    float from[3];
                    const bool haveFrom = origin && Readable(origin, 12) ? (memcpy(from, origin, 12), true)
                                                                         : EntityOrigin(owner, from);
                    if (haveFrom && ListenerOrigin(listener))
                    {
                        const float dx = from[0] - listener[0];
                        const float dy = from[1] - listener[1];
                        const float dz = from[2] - listener[2];
                        if (dx * dx + dy * dy + dz * dz > verdict.radius * verdict.radius)
                        {
                            return 0; // too far away to hear it at all
                        }
                    }
                }
                volume *= verdict.volume;
                level = (std::min)(level, verdict.level);
            }
        }
    }
    return s_ogEmitSound(self, filter, entity, channel, entry, hash, sample, volume, level, seed, flags, pitch, origin,
        direction, origins, update, soundTime, speaker, params);
}

// While the player's own reload is silent, their first-person animation is
// played at the speed the server sent, set here in their own game rather
// than sent by the server (see MakeSilent for why). Starts when the message
// arrives, so the first moment plays at normal speed and then slows: no
// jump. Stops when the animation changes (the reload is over or was cut
// short) or the message runs out, and puts the speed back to normal.
void UpdateOwnAnimation()
{
    if (!s_offViewModel || !s_offVmRate || !s_offVmSeq)
    {
        return;
    }
    const int local = LocalPlayer();
    if (local < 1 || local > kMaxPlayers)
    {
        return;
    }
    Verdict &verdict = s_verdicts[local];
    const bool want = verdict.active && verdict.animRate > 0.0f && GetTickCount64() < verdict.until;
    if (!want && !s_ownSlowed)
    {
        return;
    }
    if (!s_ownSlowed)
    {
        uint8_t *player = ClientEntity(local);
        if (!player || !Readable(player + s_offViewModel, 4))
        {
            return;
        }
        const int index = static_cast<int>(Field<uint32_t>(player, s_offViewModel) & EntEntryMask);
        uint8_t *viewModel = ClientEntity(index);
        if (!viewModel || !Readable(viewModel + s_offVmRate, 4) || !Readable(viewModel + s_offVmSeq, 4))
        {
            return;
        }
        s_ownSlowed = true;
        s_ownViewModel = index;
        s_ownSequence = Field<int>(viewModel, s_offVmSeq);
        s_ownRate = verdict.animRate;
    }
    uint8_t *viewModel = ClientEntity(s_ownViewModel);
    if (!viewModel || !Readable(viewModel + s_offVmRate, 4) || !Readable(viewModel + s_offVmSeq, 4))
    {
        s_ownSlowed = false;
        return;
    }
    if (!want || Field<int>(viewModel, s_offVmSeq) != s_ownSequence)
    {
        if (std::fabs(Field<float>(viewModel, s_offVmRate) - s_ownRate) < 0.001f)
        {
            SetField<float>(viewModel, s_offVmRate, 1.0f);
        }
        s_ownSlowed = false;
        return;
    }
    if (Field<float>(viewModel, s_offVmRate) != s_ownRate)
    {
        SetField<float>(viewModel, s_offVmRate, s_ownRate);
    }
}

// 18 Dec 2026: s_anyVerdict used to stay on for the rest of the map after
// the first silent reload anyone did, so every sound went through the silent
// reload check all game. Now it goes off again once every verdict has run
// out and the player's own animation is back to normal.
void SweepVerdicts()
{
    const ULONGLONG now = GetTickCount64();
    bool any = false;
    for (int i = 1; i <= kMaxPlayers; i++)
    {
        Verdict &verdict = s_verdicts[i];
        if (verdict.active && now >= verdict.until)
        {
            verdict.active = false;
        }
        any = any || verdict.active;
    }
    s_anyVerdict = any || s_ownSlowed;
}

bool InModule(const void *address, HMODULE module)
{
    if (!address || !module)
    {
        return false;
    }
    auto base = reinterpret_cast<const uint8_t *>(module);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    return address >= base && address < base + nt->OptionalHeader.SizeOfImage;
}

// Finds the sound function in the player's game and points it at ours.
void InstallClient()
{
    HMODULE engine = GetModuleHandleA("engine.dll");
    HMODULE client = GetModuleHandleA("client.dll");
    if (!engine || !client)
    {
        return; // not loaded yet: try again next frame
    }
    s_clientTried = true;

    using CreateInterfaceFn = void *(__cdecl *)(const char *, int *);
    auto engineFactory = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(engine, "CreateInterface")));
    auto clientFactory = reinterpret_cast<CreateInterfaceFn>(reinterpret_cast<void *>(GetProcAddress(client, "CreateInterface")));
    void *sound = engineFactory ? engineFactory("IEngineSoundClient003", nullptr) : nullptr;
    s_engineClient = engineFactory ? engineFactory("VEngineClient014", nullptr) : nullptr;
    s_entityList = clientFactory ? clientFactory("VClientEntityList003", nullptr) : nullptr;
    s_baseClient = clientFactory ? clientFactory("VClient018", nullptr) : nullptr;
    if (!sound || !s_engineClient || !s_entityList || !s_baseClient)
    {
        Platform::Print("silentreload: game interfaces missing, silent reloads sound normal in this game\n");
        return;
    }

    void **vtable = *reinterpret_cast<void ***>(sound);
    if (!Readable(vtable + kEmitSoundSlot, sizeof(void *)) || !InModule(vtable[kEmitSoundSlot], engine))
    {
        Platform::Print("silentreload: the sound interface is not as expected, silent reloads sound normal\n");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(vtable + kEmitSoundSlot, sizeof(void *), PAGE_READWRITE, &old))
    {
        Platform::Print("silentreload: could not put the sound hook in\n");
        return;
    }
    s_ogEmitSound = reinterpret_cast<EmitSoundFn>(vtable[kEmitSoundSlot]);
    vtable[kEmitSoundSlot] = reinterpret_cast<void *>(&Hk_EmitSound);
    VirtualProtect(vtable + kEmitSoundSlot, sizeof(void *), old, &old);
    Platform::Print("silentreload: sound hook in\n");
}
