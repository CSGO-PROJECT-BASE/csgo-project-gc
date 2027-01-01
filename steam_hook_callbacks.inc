// Part of steam_hook.cpp: Steam callbacks and call results, the spoofed ones and the real ones
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
struct CallbackHook
{
    int id;
    CCallbackBase *callback;
};

static bool ShouldHookCallback(int id)
{
    if (id == UserStatsReceived_t::k_iCallback && !AppId::IsOriginal())
    {
        return true;
    }

    // we want to spoof all gc callbacks
    switch (id)
    {
    case GCMessageAvailable_t::k_iCallback:
    case GCMessageFailed_t::k_iCallback:
    case MicroTxnAuthorizationResponse_t::k_iCallback:
        return true;

    default:
        return false;
    }
}

class CallbackAccessor : public CCallbackBase
{
public:
    bool IsGameServer()
    {
        return m_nCallbackFlags & CCallbackBase::k_ECallbackFlagsGameServer;
    }

    void SetRegistered()
    {
        m_nCallbackFlags |= CCallbackBase::k_ECallbackFlagsRegistered;
    }

    void UnsetRegistered()
    {
        m_nCallbackFlags &= ~CCallbackBase::k_ECallbackFlagsRegistered;
    }
};

class CallbackHooks
{
public:
    // returns true if callback was spoofed
    bool RegisterCallback(CCallbackBase *callback, int id)
    {
        if (!ShouldHookCallback(id))
        {
            return false;
        }

        assert((void *)callback != (void *)0xDDDDDDDD);
        CallbackHook callbackHook{ id, callback };
        m_hooks.push_back(callbackHook);

        static_cast<CallbackAccessor *>(callback)->SetRegistered();
        return true;
    }

    // returns true if callback was spoofed
    bool UnregisterCallback(CCallbackBase *callback)
    {
        bool unregistered = false;

        // iterate over all hooks, just in case...
        for (auto it = m_hooks.begin(); it != m_hooks.end();)
        {
            if (it->callback == callback)
            {
                unregistered = true;
                it = m_hooks.erase(it);
            }
            else
            {
                ++it;
            }
        }

        if (unregistered)
        {
            static_cast<CallbackAccessor *>(callback)->UnsetRegistered();
            return true;
        }

        return false;
    }

    // runs callbacks matching id immediately
    void RunCallback(bool server, int id, void *param)
    {
        // The game can register or unregister a callback from inside one
        // (a listener torn down or rebuilt while it handles a GC message).
        // That changed m_hooks under the loop that was walking it, and a
        // vector that grows or shrinks under its own iterator is a crash.
        // So the matching callbacks are picked first, and each one is only
        // run if it is still registered when its turn comes.
        std::vector<CCallbackBase *> matching;
        for (const CallbackHook &hook : m_hooks)
        {
            bool serverCallback = static_cast<CallbackAccessor *>(hook.callback)->IsGameServer();
            if (server == serverCallback && hook.id == id)
            {
                matching.push_back(hook.callback);
            }
        }

        for (CCallbackBase *callback : matching)
        {
            if (IsRegistered(callback, id))
            {
                callback->Run(param);
            }
        }
    }

private:
    bool IsRegistered(CCallbackBase *callback, int id) const
    {
        for (const CallbackHook &hook : m_hooks)
        {
            if (hook.callback == callback && hook.id == id)
            {
                return true;
            }
        }
        return false;
    }

    std::vector<CallbackHook> m_hooks;
};

static CallbackHooks s_callbackHooks;

static void (*Og_SteamAPI_RegisterCallback)(class CCallbackBase *pCallback, int iCallback);
static void (*Og_SteamAPI_UnregisterCallback)(class CCallbackBase *pCallback);

// C2: CCallResults the game registered for fake (locally answered) calls.
// Real handles go to steam_api as before; these are delivered from the
// client pump below, the frame after the call was made.
struct CallResultHook
{
    CCallbackBase *callback;
    SteamAPICall_t handle;
};
static std::vector<CallResultHook> s_callResultHooks;
static std::mutex s_callResultMutex;
static void (*Og_SteamAPI_RegisterCallResult)(class CCallbackBase *pCallback, SteamAPICall_t hAPICall);
static void (*Og_SteamAPI_UnregisterCallResult)(class CCallbackBase *pCallback, SteamAPICall_t hAPICall);

static void Hk_SteamAPI_RegisterCallResult(class CCallbackBase *pCallback, SteamAPICall_t hAPICall)
{
    if (CloudFiles::IsFakeCall(hAPICall))
    {
        std::lock_guard<std::mutex> lock{ s_callResultMutex };
        s_callResultHooks.push_back({ pCallback, hAPICall });
        return;
    }
    Og_SteamAPI_RegisterCallResult(pCallback, hAPICall);
}

static void Hk_SteamAPI_UnregisterCallResult(class CCallbackBase *pCallback, SteamAPICall_t hAPICall)
{
    {
        std::lock_guard<std::mutex> lock{ s_callResultMutex };
        for (auto it = s_callResultHooks.begin(); it != s_callResultHooks.end(); ++it)
        {
            if (it->callback == pCallback && it->handle == hAPICall)
            {
                s_callResultHooks.erase(it);
                CloudFiles::ForgetFakeCall(hAPICall);
                return;
            }
        }
    }
    Og_SteamAPI_UnregisterCallResult(pCallback, hAPICall);
}

// Delivers every fake call that has a CCallResult waiting for it, then ages
// the rest (a game that polls instead reads them through SteamUtils).
static void DeliverFakeCallResults()
{
    for (const CloudFiles::FakeCall &call : CloudFiles::PendingFakeCalls())
    {
        CCallbackBase *callback = nullptr;
        {
            std::lock_guard<std::mutex> lock{ s_callResultMutex };
            for (auto it = s_callResultHooks.begin(); it != s_callResultHooks.end(); ++it)
            {
                if (it->handle == call.handle)
                {
                    callback = it->callback;
                    s_callResultHooks.erase(it);
                    break;
                }
            }
        }
        if (callback == nullptr)
        {
            continue;
        }
        // Copied: Run may re-enter and make another call.
        std::vector<uint8_t> payload = call.payload;
        CloudFiles::ForgetFakeCall(call.handle);
        callback->Run(payload.data(), false, call.handle);
    }
    CloudFiles::AgeFakeCalls();
}
static void (*Og_SteamAPI_RunCallbacks)();
static void (*Og_SteamGameServer_RunCallbacks)();

static void Hk_SteamAPI_RegisterCallback(class CCallbackBase *pCallback, int iCallback)
{
    if (s_callbackHooks.RegisterCallback(pCallback, iCallback))
    {
        return;
    }

    Og_SteamAPI_RegisterCallback(pCallback, iCallback);
}

static void Hk_SteamAPI_UnregisterCallback(class CCallbackBase *pCallback)
{
    if (s_callbackHooks.UnregisterCallback(pCallback))
    {
        return;
    }

    Og_SteamAPI_UnregisterCallback(pCallback);
}

