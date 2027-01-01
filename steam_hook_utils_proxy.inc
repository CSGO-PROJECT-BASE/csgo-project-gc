// Part of steam_hook.cpp: ISteamUtils, the signature check
// Not built on its own: steam_hook.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
// stupid hack
constexpr SteamAPICall_t CheckSignatureCall = 0x6666666666666666;

// hook so we can spoof the dll signature checks and get rid of the annoying as fuck insecure message box
class SteamUtilsProxy final : public ISteamUtils
{
private:
    ISteamUtils *const m_original;

public:
    SteamUtilsProxy(ISteamUtils *original)
        : m_original{ original }
    {
    }

    uint32 GetSecondsSinceAppActive() override
    {
        return m_original->GetSecondsSinceAppActive();
    }

    uint32 GetSecondsSinceComputerActive() override
    {
        return m_original->GetSecondsSinceComputerActive();
    }

    EUniverse GetConnectedUniverse() override
    {
        return m_original->GetConnectedUniverse();
    }

    uint32 GetServerRealTime() override
    {
        return m_original->GetServerRealTime();
    }

    const char *GetIPCountry() override
    {
        return m_original->GetIPCountry();
    }

    bool GetImageSize(int iImage, uint32 *pnWidth, uint32 *pnHeight) override
    {
        return m_original->GetImageSize(iImage, pnWidth, pnHeight);
    }

    bool GetImageRGBA(int iImage, uint8 *pubDest, int nDestBufferSize) override
    {
        return m_original->GetImageRGBA(iImage, pubDest, nDestBufferSize);
    }

    bool GetCSERIPPort(uint32 *unIP, uint16 *usPort) override
    {
        return m_original->GetCSERIPPort(unIP, usPort);
    }

    uint8 GetCurrentBatteryPower() override
    {
        return m_original->GetCurrentBatteryPower();
    }

    uint32 GetAppID() override
    {
        return m_original->GetAppID();
    }

    void SetOverlayNotificationPosition(ENotificationPosition eNotificationPosition) override
    {
        m_original->SetOverlayNotificationPosition(eNotificationPosition);
    }

    bool IsAPICallCompleted(SteamAPICall_t hSteamAPICall, bool *pbFailed) override
    {
        if (hSteamAPICall == CheckSignatureCall || CloudFiles::IsFakeCall(hSteamAPICall))
        {
            if (pbFailed)
            {
                *pbFailed = false;
            }

            return true;
        }

        return m_original->IsAPICallCompleted(hSteamAPICall, pbFailed);
    }

    ESteamAPICallFailure GetAPICallFailureReason(SteamAPICall_t hSteamAPICall) override
    {
        // yeah we won't get here
        //if (hSteamAPICall == CheckSignatureCall)
        //{
        //    // not properly handled, shouldn't get here
        //    assert(false);
        //    return k_ESteamAPICallFailureNone;
        //}

        return m_original->GetAPICallFailureReason(hSteamAPICall);
    }

    bool GetAPICallResult(SteamAPICall_t hSteamAPICall, void *pCallback, int cubCallback, int iCallbackExpected, bool *pbFailed) override
    {
        if (hSteamAPICall == CheckSignatureCall
            && cubCallback == sizeof(CheckFileSignature_t)
            && iCallbackExpected == CheckFileSignature_t::k_iCallback)
        {
            if (pbFailed)
            {
                *pbFailed = false;
            }

            CheckFileSignature_t result{};
            result.m_eCheckFileSignature = k_ECheckFileSignatureNoSignaturesFoundForThisApp;
            memcpy(pCallback, &result, sizeof(result));
            return true;
        }

        // C2: a cloud-file call answered locally, polled rather than delivered
        if (CloudFiles::IsFakeCall(hSteamAPICall))
        {
            if (pbFailed)
            {
                *pbFailed = false;
            }
            return CloudFiles::ReadFakeCallResult(hSteamAPICall, pCallback, cubCallback, iCallbackExpected);
        }

        return m_original->GetAPICallResult(hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
    }

    void RunFrame() override
    {
        m_original->RunFrame();
    }

    uint32 GetIPCCallCount() override
    {
        return m_original->GetIPCCallCount();
    }

    void SetWarningMessageHook(SteamAPIWarningMessageHook_t pFunction) override
    {
        m_original->SetWarningMessageHook(pFunction);
    }

    bool IsOverlayEnabled() override
    {
        return m_original->IsOverlayEnabled();
    }

    bool BOverlayNeedsPresent() override
    {
        return m_original->BOverlayNeedsPresent();
    }

    SteamAPICall_t CheckFileSignature([[maybe_unused]] const char *szFileName) override
    {
        // spoof this
        return CheckSignatureCall;
    }

    bool ShowGamepadTextInput(EGamepadTextInputMode eInputMode, EGamepadTextInputLineMode eLineInputMode, const char *pchDescription, uint32 unCharMax, const char *pchExistingText) override
    {
        return m_original->ShowGamepadTextInput(eInputMode, eLineInputMode, pchDescription, unCharMax, pchExistingText);
    }

    uint32 GetEnteredGamepadTextLength() override
    {
        return m_original->GetEnteredGamepadTextLength();
    }

    bool GetEnteredGamepadTextInput(char *pchText, uint32 cchText) override
    {
        return m_original->GetEnteredGamepadTextInput(pchText, cchText);
    }

    const char *GetSteamUILanguage() override
    {
        return m_original->GetSteamUILanguage();
    }

    bool IsSteamRunningInVR() override
    {
        return m_original->IsSteamRunningInVR();
    }

    void SetOverlayNotificationInset(int nHorizontalInset, int nVerticalInset) override
    {
        m_original->SetOverlayNotificationInset(nHorizontalInset, nVerticalInset);
    }

    bool IsSteamInBigPictureMode() override
    {
        return m_original->IsSteamInBigPictureMode();
    }

    void StartVRDashboard() override
    {
        m_original->StartVRDashboard();
    }

    bool IsVRHeadsetStreamingEnabled() override
    {
        return m_original->IsVRHeadsetStreamingEnabled();
    }

    void SetVRHeadsetStreamingEnabled(bool bEnabled) override
    {
        m_original->SetVRHeadsetStreamingEnabled(bEnabled);
    }

    bool IsSteamChinaLauncher() override
    {
        return m_original->IsSteamChinaLauncher();
    }

    bool InitFilterText(uint32 unFilterOptions) override
    {
        return m_original->InitFilterText(unFilterOptions);
    }

    int FilterText(ETextFilteringContext eContext, CSteamID sourceSteamID, const char *pchInputMessage, char *pchOutFilteredText, uint32 nByteSizeOutFilteredText) override
    {
        return m_original->FilterText(eContext, sourceSteamID, pchInputMessage, pchOutFilteredText, nByteSizeOutFilteredText);
    }

    ESteamIPv6ConnectivityState GetIPv6ConnectivityState(ESteamIPv6ConnectivityProtocol eProtocol) override
    {
        return m_original->GetIPv6ConnectivityState(eProtocol);
    }

    bool IsSteamRunningOnSteamDeck() override
    {
        return m_original->IsSteamRunningOnSteamDeck();
    }

    bool ShowFloatingGamepadTextInput(EFloatingGamepadTextInputMode eKeyboardMode, int nTextFieldXPosition, int nTextFieldYPosition, int nTextFieldWidth, int nTextFieldHeight) override
    {
        return m_original->ShowFloatingGamepadTextInput(eKeyboardMode, nTextFieldXPosition, nTextFieldYPosition, nTextFieldWidth, nTextFieldHeight);
    }

    void SetGameLauncherMode(bool bLauncherMode) override
    {
        m_original->SetGameLauncherMode(bLauncherMode);
    }
};

