// Part of client_progress.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CLIENT PROGRESS: HONOUR DUELS, CASE WATCH AND THE ARMORY ANSWER.
// Three small bridges between the game's screens and the GC, each through cvars:
// UpdateDuel (the scoreboard's duel buttons), UpdateWatch (the Watch tab: cases, notes,
// recordings) and UpdateOperationAnswer (a refused Armory or pass buy).

// Honour duels (2 Nov 2026): what the scoreboard's player menu pressed, and
// the challenge waiting for this player.
void UpdateDuel()
{
    if (void *out = FindOwnCvar("cs_duel_out"))
    {
        std::string value;
        if (ReadOwnCvar(out, "cs_duel_out", value) && value.size() > 1 && value.size() < 80 &&
            (value[0] == 'c' || value[0] == 'a'))
        {
            VirtualAt<void(__thiscall *)(void *, const char *)>(out, kConVarSetValueSlot)(out, "");
            std::lock_guard<std::mutex> lock(s_mutex);
            if (s_duelOut.size() < 8)
            {
                s_duelOut.push_back(value);
            }
        }
    }
    std::string in;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_duelInDirty)
        {
            return;
        }
        in = s_duelIn;
    }
    if (void *var = FindOwnCvar("cs_duel_in"))
    {
        VirtualAt<void(__thiscall *)(void *, const char *)>(var, kConVarSetValueSlot)(var, in.c_str());
        std::lock_guard<std::mutex> lock(s_mutex);
        if (in == s_duelIn)
        {
            s_duelInDirty = false;
        }
    }
}

void SetCvarText(void *var, const char *value)
{
    VirtualAt<void(__thiscall *)(void *, const char *)>(var, kConVarSetValueSlot)(var, value);
}

// One GC value into one cvar; false while the cvar is not there yet.
bool PutWatchCvar(const char *name, const std::string &value)
{
    void *var = FindOwnCvar(name);
    if (!var)
    {
        return false;
    }
    SetCvarText(var, value.c_str());
    return true;
}

// Case Watch (8 Dec 2026). Four quarters of a second apart:
//  - what the Watch tab pressed (cs_watch_out), emptied once read;
//  - the case's state, a note, and the recordings list, when they changed;
//  - while a case is reviewed: the view locked on the Suspect (account 100
//    in every anonymous recording) and voice on. When the recording stops,
//    the lock comes off again so ordinary recordings can be watched freely.
void UpdateWatch()
{
    if (void *out = FindOwnCvar("cs_watch_out"))
    {
        std::string value;
        if (ReadOwnCvar(out, "cs_watch_out", value) && value.size() > 0 && value.size() < 250)
        {
            SetCvarText(out, "");
            std::lock_guard<std::mutex> lock(s_mutex);
            if (value[0] == 'r')
            {
                s_reviewing = true;
            }
            if (s_watchOut.size() < 8)
            {
                s_watchOut.push_back(value);
            }
        }
    }

    std::string in, note;
    std::vector<std::string> slots;
    bool inDirty, noteDirty, recDirty, reviewing;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        inDirty = s_watchInDirty;
        noteDirty = s_watchNoteDirty;
        recDirty = s_recDirty;
        in = s_watchIn;
        note = s_watchNote;
        slots = s_recSlots;
        reviewing = s_reviewing;
    }
    if (inDirty && PutWatchCvar("cs_watch_in", in))
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (in == s_watchIn)
        {
            s_watchInDirty = false;
        }
    }
    if (noteDirty && PutWatchCvar("cs_watch_note", note))
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (note == s_watchNote)
        {
            s_watchNoteDirty = false;
        }
    }
    if (recDirty)
    {
        bool all = true;
        for (int slot = 0; slot < kRecSlots; ++slot)
        {
            const std::string name = "cs_rec_" + std::to_string(slot);
            const std::string value = slot < static_cast<int>(slots.size()) ? slots[slot] : std::string();
            all = PutWatchCvar(name.c_str(), value) && all;
        }
        if (all)
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (slots == s_recSlots)
            {
                s_recDirty = false;
            }
        }
    }

    if (!reviewing)
    {
        return;
    }
    static bool s_seenDemo;
    static int s_waits;
    const bool demo = EngineBool(82); // IVEngineClient::IsPlayingDemo
    if (demo)
    {
        s_seenDemo = true;
        s_waits = 0;
        // Put back the moment anything (the console, a key) changes them.
        static const struct { const char *name; const char *value; } kReview[] = {
            { "spec_lock_to_accountid", "100" },
            { "voice_enable", "1" },
        };
        for (const auto &want : kReview)
        {
            void *var = FindOwnCvar(want.name);
            std::string now;
            if (var && ReadOwnCvar(var, want.name, now) && now != want.value)
            {
                SetCvarText(var, want.value);
            }
        }
        return;
    }
    // Not playing: the review is over once the recording has played and
    // stopped, or if it never started within 3 minutes (a big case can take
    // longer than 30 seconds to load on a slow PC; the lock used to give up
    // before the recording had even started).
    if (s_seenDemo || ++s_waits > 720)
    {
        if (void *var = FindOwnCvar("spec_lock_to_accountid"))
        {
            SetCvarText(var, "0");
        }
        s_seenDemo = false;
        s_waits = 0;
        std::lock_guard<std::mutex> lock(s_mutex);
        s_reviewing = false;
    }
}

// Armory and pass refusals (3 Dec 2026): the last one into cs_armory_answer.
// Until the page has made the cvar this tries again, at most every 100 ms.
void UpdateOperationAnswer()
{
    static Clock::time_point s_nextTry;
    std::string value;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (!s_opAnswerDirty)
        {
            return;
        }
        value = s_opAnswer;
    }
    const auto now = Clock::now();
    if (now < s_nextTry)
    {
        return;
    }
    s_nextTry = now + std::chrono::milliseconds{ 100 };
    if (void *var = FindOwnCvar("cs_armory_answer"))
    {
        VirtualAt<void(__thiscall *)(void *, const char *)>(var, kConVarSetValueSlot)(var, value.c_str());
        std::lock_guard<std::mutex> lock(s_mutex);
        if (value == s_opAnswer)
        {
            s_opAnswerDirty = false;
        }
    }
}
