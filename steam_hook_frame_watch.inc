// Part of steam_hook.cpp: The game's frames watched, and long GC messages and stalls written to the log
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// --- the game's frames, watched (21 Oct 2026) ---------------------------------
//
// Players with big inventories (1,800 items) report slow inventories and
// frame drops in game. What the GC hands the game -- an SO cache create,
// update or destroy, or the whole cache -- the game handles on its main
// thread, inside the callback below (client.dll: the inventory, then the
// Panorama events that rebuild the menus), and every StatTrak kill in a match
// is one such update. Nothing measured that. So, in every build and always
// on, cheaply: how long the game takes over each GC message (logged when it
// is 8 ms or more), and any frame that takes far longer than the frames
// around it (50 ms or more, and four times the usual), with the last GC
// message handed over before it. Both rate-limited; a quiet log says nothing
// is wrong.
namespace FrameWatch
{
using WatchClock = std::chrono::steady_clock;
WatchClock::time_point s_lastFrame;
WatchClock::time_point s_started;
double s_usualMs = 0.0;          // a slow average of the frames that are not spikes
uint32_t s_lastGcType = 0;
uint32_t s_lastGcBytes = 0;
double s_lastGcMs = 0.0;
WatchClock::time_point s_lastGcAt;
bool s_haveGc = false;
WatchClock::time_point s_nextSpikeLog;
WatchClock::time_point s_gcLogWindow;
int s_gcLogsInWindow = 0;
uint64_t s_spikes = 0;

double MsBetween(WatchClock::time_point from, WatchClock::time_point to)
{
    return std::chrono::duration<double, std::milli>(to - from).count();
}

const char *TypeName(uint32_t type)
{
    switch (type & 0x7FFFFFFFu)
    {
    case 21: return "an item made";          // k_ESOMsg_Create
    case 22: return "an item changed";       // k_ESOMsg_Update (a StatTrak kill is one)
    case 23: return "an item gone";          // k_ESOMsg_Destroy
    case 24: return "the whole inventory";   // k_ESOMsg_CacheSubscribed
    case 26: return "several items changed"; // k_ESOMsg_UpdateMultiple
    default: return "another GC message";
    }
}

// At the start of every frame's callbacks (the engine runs them once a frame).
void Frame()
{
    const WatchClock::time_point now = WatchClock::now();
    if (s_lastFrame == WatchClock::time_point{})
    {
        s_lastFrame = now;
        s_started = now;
        return;
    }
    const double ms = MsBetween(s_lastFrame, now);
    s_lastFrame = now;
    const bool spike = s_usualMs > 0.0 && ms >= 50.0 && ms >= 4.0 * s_usualMs;
    if (!spike)
    {
        s_usualMs = s_usualMs <= 0.0 ? ms : s_usualMs * 0.98 + ms * 0.02;
        return;
    }
    s_spikes++;
    // the first half minute is start-up (loading, the menus building): not watched
    if (MsBetween(s_started, now) < 30000.0 || now < s_nextSpikeLog)
    {
        return;
    }
    s_nextSpikeLog = now + std::chrono::seconds{ 2 };
    if (s_haveGc && MsBetween(s_lastGcAt, now) < 1500.0)
    {
        Platform::Print("frames: a frame took %.0f ms (usually %.1f); %.0f ms before it the game was handed %s "
                        "(%u bytes, %.1f ms to handle)%s\n",
            ms, s_usualMs, MsBetween(s_lastGcAt, now), TypeName(s_lastGcType), s_lastGcBytes, s_lastGcMs,
            ms >= 1000.0 ? " -- a load?" : "");
    }
    else
    {
        Platform::Print("frames: a frame took %.0f ms (usually %.1f); no GC message to the game in the 1.5 s before "
                        "it%s\n",
            ms, s_usualMs, ms >= 1000.0 ? " -- a load?" : "");
    }
}

// Around the game's handling of one GC message.
void GcHandled(uint32_t type, uint32_t bytes, double ms, size_t waiting)
{
    s_haveGc = true;
    s_lastGcType = type;
    s_lastGcBytes = bytes;
    s_lastGcMs = ms;
    s_lastGcAt = WatchClock::now();
    if (ms < 8.0)
    {
        return;
    }
    if (s_lastGcAt - s_gcLogWindow > std::chrono::seconds{ 1 })
    {
        s_gcLogWindow = s_lastGcAt;
        s_gcLogsInWindow = 0;
    }
    if (++s_gcLogsInWindow > 5)
    {
        return; // a wave of them: five a second is enough to see it
    }
    Platform::Print("frames: the game took %.1f ms over %s (%u bytes; %zu more GC messages waiting)\n", ms,
        TypeName(type), bytes, waiting);
}
} // namespace FrameWatch

