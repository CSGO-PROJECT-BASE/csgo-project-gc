// Part of client_progress.cpp: pulled into that file by #include, in the order written there.
// Not built on its own and not in CMakeLists.txt.
//
// CLIENT PROGRESS: THE REPLAY BAR'S MARKS.
// Finds the .dem file the game has open, reads its kills, deaths and rounds on a thread of
// its own (ReadTimeline) and puts them into the replay bar's cvars (UpdateTimeline).

// --- the replay bar's kills, deaths and rounds (11 Dec 2026) -------------------
// The engine keeps the recording open while it plays. Which file that is
// reaches neither Panorama nor any engine call we know, so it is found among
// the game's own open files: the one whose path ends .dem. Read on a thread
// of its own (a 300 MB recording takes about a second), the marks go into
// s_timeline, and the game thread puts them into cs_tl_0 ... cs_tl_12.

constexpr int kTimelineSlots = 13;
constexpr size_t kTimelinePerSlot = 200; // characters a cvar
std::atomic<unsigned> s_timelineRun{ 0 }; // goes up at every replay start and stop

using FinalPathFn = DWORD(WINAPI *)(HANDLE, LPWSTR, DWORD, DWORD);

bool EndsWithDem(const wchar_t *path, size_t length)
{
    return length > 4 && (path[length - 4] == L'.') && towlower(path[length - 3]) == L'd' &&
           towlower(path[length - 2]) == L'e' && towlower(path[length - 1]) == L'm';
}

// The path of the .dem file this game has open, or "".
std::wstring OpenRecording(FinalPathFn finalPath)
{
    wchar_t path[1024];
    for (uintptr_t value = 4; value < 0x100000; value += 4)
    {
        HANDLE handle = reinterpret_cast<HANDLE>(value);
        if (GetFileType(handle) != FILE_TYPE_DISK)
        {
            continue;
        }
        const DWORD length = finalPath(handle, path, 1024, 0);
        if (length == 0 || length >= 1024 || !EndsWithDem(path, length))
        {
            continue;
        }
        return std::wstring(path, length);
    }
    return std::wstring();
}

// Reads the marks for the replay bar (rounds, kills, bomb) out of the recording
// being played.
void ReadTimeline(unsigned run)
{
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    const auto finalPath = kernel ? reinterpret_cast<FinalPathFn>(
                                        reinterpret_cast<void *>(GetProcAddress(kernel, "GetFinalPathNameByHandleW")))
                                  : nullptr;
    if (!finalPath)
    {
        return;
    }
    uint32_t own;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        own = s_ownAccount;
    }
    std::wstring done;
    // Looked for again every few seconds while the replay plays, in case
    // another recording is started straight from this one.
    for (int look = 0; s_timelineRun.load() == run; look++)
    {
        const std::wstring path = OpenRecording(finalPath);
        if (!path.empty() && path != done)
        {
            done = path;
            FILE *file = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
            DemoTimeline::Result result = DemoTimeline::Read(file, own);
            if (file)
            {
                fclose(file);
            }
            const auto slots = DemoTimeline::Encode(result, run, kTimelineSlots, kTimelinePerSlot);
            if (s_timelineRun.load() != run)
            {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(s_mutex);
                s_timeline = slots;
            }
            size_t marks = result.marks.size();
            Platform::Print("replay bar: %s, %u marks (%s)\n", result.ok ? "recording read" : "recording not read",
                            static_cast<unsigned>(marks),
                            result.ok ? (result.focus == DemoTimeline::Focus::Suspect ? "the Suspect's kills and deaths"
                                         : result.focus == DemoTimeline::Focus::Own   ? "your kills and deaths"
                                         : result.focus == DemoTimeline::Focus::Recorder
                                             ? "the recorder's kills and deaths"
                                             : "rounds only")
                                      : result.error.c_str());
        }
        for (int wait = 0; wait < (path.empty() && look < 10 ? 5 : 30) && s_timelineRun.load() == run; wait++)
        {
            Sleep(100); // half a second while the file is not open yet, then three seconds
        }
    }
}

// Every quarter second: start or stop the reading, and keep the cvars saying
// what they should (the bar makes them with setinfo, which empties them).
void UpdateTimeline()
{
    static bool s_playing;
    const bool demo = EngineBool(82);
    if (demo != s_playing)
    {
        s_playing = demo;
        const unsigned run = ++s_timelineRun;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_timeline.clear();
        }
        if (demo)
        {
            std::thread(ReadTimeline, run).detach();
        }
    }
    // NOTHING TO DO OUTSIDE A REPLAY (stutter fix, 13 Dec 2026). The bar only
    // exists while a recording plays. Once a replay has stopped and the marks
    // have been emptied one time, the cvars are left alone until the next
    // replay, instead of being checked four times a second all game long.
    static bool s_clearedAfterReplay = true;
    if (!demo)
    {
        if (s_clearedAfterReplay)
        {
            return;
        }
        s_clearedAfterReplay = true;
    }
    else
    {
        s_clearedAfterReplay = false;
    }
    std::vector<std::string> want;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        want = s_timeline;
    }
    for (int slot = 0; slot < kTimelineSlots; ++slot)
    {
        const std::string name = "cs_tl_" + std::to_string(slot);
        void *var = FindOwnCvar(name.c_str());
        std::string current;
        if (!var || !ReadOwnCvar(var, name.c_str(), current))
        {
            continue; // not made yet (the bar makes them)
        }
        const std::string &value = slot < static_cast<int>(want.size()) ? want[slot] : std::string();
        if (current != value)
        {
            SetCvarText(var, value.c_str());
        }
    }
}
