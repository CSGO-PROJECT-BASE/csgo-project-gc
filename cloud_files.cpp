#include "stdafx.h"
#include "cloud_files.h"
#include "platform.h"

#include <steam/isteamremotestorage.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator> // 7 Oct 2026: std::next, for the pending-read clean-up
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Everything the game keeps "in the cloud" lives under this directory,
// relative to the game's working directory like gc_log.txt and inventory.txt.
// Steam Cloud file names are paths ("cfg/csgo_saved_item_shuffles.txt"); the
// same path is used under the root, so the store reads as the cloud would.
constexpr const char *CloudRoot = "csgo_gc/cloud";

// Parked fake calls nobody registered a CCallResult for nor polled are
// dropped after this many frames -- a leak otherwise, and a poll that comes
// this late is not coming.
constexpr unsigned FakeCallMaxFrames = 60 * 60;

namespace
{

std::mutex s_fakeCallMutex;
std::vector<CloudFiles::FakeCall> s_fakeCalls;
// Steam hands out small handles; these are far away from anything real.
SteamAPICall_t s_nextFakeHandle = 0x7C1D000000000001ULL;

SteamAPICall_t NewFakeCall(int callbackId, const void *payload, size_t size)
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    CloudFiles::FakeCall call;
    call.handle = s_nextFakeHandle++;
    call.callbackId = callbackId;
    call.payload.assign(static_cast<const uint8_t *>(payload), static_cast<const uint8_t *>(payload) + size);
    s_fakeCalls.push_back(std::move(call));
    return s_fakeCalls.back().handle;
}

// "cfg/x.txt" -> csgo_gc/cloud/cfg/x.txt, with anything that could climb out
// of the root removed. Steam itself rejects names with ".." in them.
bool CloudPath(const char *name, std::filesystem::path &pathOut)
{
    if (!name || !*name)
    {
        return false;
    }
    std::string cleaned;
    for (const char *c = name; *c; c++)
    {
        cleaned += (*c == '\\') ? '/' : *c;
    }
    if (cleaned.find("..") != std::string::npos || cleaned.front() == '/' || cleaned.find(':') != std::string::npos)
    {
        return false;
    }
    pathOut = std::filesystem::path{ CloudRoot } / cleaned;
    return true;
}

bool ReadWhole(const std::filesystem::path &path, std::vector<uint8_t> &out)
{
    std::ifstream in{ path, std::ios::binary };
    if (!in)
    {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool WriteWhole(const std::filesystem::path &path, const void *data, size_t size)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    // Written beside and renamed over, so a crash mid-write leaves the old
    // file rather than half of the new one.
    const std::filesystem::path temp = path.string() + ".tmp";
    {
        std::ofstream out{ temp, std::ios::binary | std::ios::trunc };
        if (!out)
        {
            return false;
        }
        out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
        if (!out)
        {
            return false;
        }
    }
    std::filesystem::rename(temp, path, ec);
    if (ec)
    {
        std::filesystem::remove(path, ec);
        std::filesystem::rename(temp, path, ec);
    }
    return !ec;
}

class SteamRemoteStorageProxy final : public ISteamRemoteStorage
{
private:
    ISteamRemoteStorage *const m_original;
    std::mutex m_mutex;
    // FileWriteStream* in flight: handle -> (path, bytes so far)
    struct Stream
    {
        std::filesystem::path path;
        std::vector<uint8_t> data;
    };
    std::map<UGCFileWriteStreamHandle_t, Stream> m_streams;
    UGCFileWriteStreamHandle_t m_nextStream = 1;
    // FileReadAsync in flight: handle -> bytes read, for FileReadAsyncComplete
    // 7 Oct 2026: each waiting read now carries the time it was asked for.
    // If the game never came back for one (its call result had aged out),
    // the bytes stayed here for the rest of the session; anything older than
    // two minutes is now dropped when the next read is asked for.
    struct PendingRead
    {
        std::vector<uint8_t> data;
        std::chrono::steady_clock::time_point at;
    };
    std::map<SteamAPICall_t, PendingRead> m_pendingReads;
    // GetFileCount / GetFileNameAndSize: the listing taken at the count.
    std::vector<std::pair<std::string, int32>> m_listing;

    void Log(const char *what, const char *file, bool ok)
    {
        static int logged = 0;
        if (logged++ < 40)
        {
            Platform::Print("cloud: %s %s -> %s\n", what, file ? file : "?", ok ? "ok" : "FAILED");
        }
    }

public:
    explicit SteamRemoteStorageProxy(ISteamRemoteStorage *original)
        : m_original{ original }
    {
        std::error_code ec;
        std::filesystem::create_directories(CloudRoot, ec);
        Platform::Print("cloud: Steam Cloud answered locally from %s\n", CloudRoot);
    }

    // ---- the file store -------------------------------------------------

    bool FileWrite(const char *pchFile, const void *pvData, int32 cubData) override
    {
        std::filesystem::path path;
        if (!CloudPath(pchFile, path) || cubData < 0)
        {
            return false;
        }
        std::lock_guard<std::mutex> lock{ m_mutex };
        const bool ok = WriteWhole(path, pvData, static_cast<size_t>(cubData));
        Log("write", pchFile, ok);
        return ok;
    }

    int32 FileRead(const char *pchFile, void *pvData, int32 cubDataToRead) override
    {
        std::filesystem::path path;
        if (!CloudPath(pchFile, path) || cubDataToRead <= 0 || !pvData)
        {
            return 0;
        }
        std::vector<uint8_t> bytes;
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            if (!ReadWhole(path, bytes))
            {
                return 0;
            }
        }
        const int32 count = static_cast<int32>(std::min<size_t>(bytes.size(), static_cast<size_t>(cubDataToRead)));
        std::memcpy(pvData, bytes.data(), static_cast<size_t>(count));
        return count;
    }

    SteamAPICall_t FileWriteAsync(const char *pchFile, const void *pvData, uint32 cubData) override
    {
        // Written now; "completed" on the next frame through the fake call.
        const bool ok = FileWrite(pchFile, pvData, static_cast<int32>(cubData));
        RemoteStorageFileWriteAsyncComplete_t result{};
        result.m_eResult = ok ? k_EResultOK : k_EResultFail;
        return NewFakeCall(RemoteStorageFileWriteAsyncComplete_t::k_iCallback, &result, sizeof(result));
    }

    SteamAPICall_t FileReadAsync(const char *pchFile, uint32 nOffset, uint32 cubToRead) override
    {
        std::filesystem::path path;
        std::vector<uint8_t> bytes;
        bool ok = CloudPath(pchFile, path);
        if (ok)
        {
            std::lock_guard<std::mutex> lock{ m_mutex };
            ok = ReadWhole(path, bytes);
        }
        std::vector<uint8_t> slice;
        if (ok && nOffset <= bytes.size())
        {
            const size_t end = std::min<size_t>(bytes.size(), static_cast<size_t>(nOffset) + cubToRead);
            slice.assign(bytes.begin() + nOffset, bytes.begin() + end);
        }
        else
        {
            ok = false;
        }
        RemoteStorageFileReadAsyncComplete_t result{};
        result.m_eResult = ok ? k_EResultOK : k_EResultFileNotFound;
        result.m_nOffset = nOffset;
        result.m_cubRead = static_cast<uint32>(slice.size());
        // The handle is part of the payload, so it is made first and patched in.
        const SteamAPICall_t handle = NewFakeCall(RemoteStorageFileReadAsyncComplete_t::k_iCallback, &result, sizeof(result));
        result.m_hFileReadAsync = handle;
        {
            std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
            for (auto &call : s_fakeCalls)
            {
                if (call.handle == handle)
                {
                    call.payload.assign(reinterpret_cast<const uint8_t *>(&result),
                        reinterpret_cast<const uint8_t *>(&result) + sizeof(result));
                }
            }
        }
        std::lock_guard<std::mutex> lock{ m_mutex };
        const auto now = std::chrono::steady_clock::now();
        for (auto it = m_pendingReads.begin(); it != m_pendingReads.end();)
        {
            it = (now - it->second.at > std::chrono::minutes{ 2 }) ? m_pendingReads.erase(it) : std::next(it);
        }
        PendingRead &pending = m_pendingReads[handle];
        pending.data = std::move(slice);
        pending.at = now;
        return handle;
    }

    bool FileReadAsyncComplete(SteamAPICall_t hReadCall, void *pvBuffer, uint32 cubToRead) override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        const auto it = m_pendingReads.find(hReadCall);
        if (it == m_pendingReads.end())
        {
            return m_original->FileReadAsyncComplete(hReadCall, pvBuffer, cubToRead);
        }
        if (pvBuffer && cubToRead)
        {
            std::memcpy(pvBuffer, it->second.data.data(), std::min<size_t>(it->second.data.size(), cubToRead));
        }
        m_pendingReads.erase(it);
        return true;
    }

    bool FileForget(const char *pchFile) override
    {
        return FileExists(pchFile);  // "stop syncing" -- the file stays
    }

    bool FileDelete(const char *pchFile) override
    {
        std::filesystem::path path;
        if (!CloudPath(pchFile, path))
        {
            return false;
        }
        std::lock_guard<std::mutex> lock{ m_mutex };
        std::error_code ec;
        const bool ok = std::filesystem::remove(path, ec) && !ec;
        Log("delete", pchFile, ok);
        return ok;
    }

    bool SetSyncPlatforms(const char *pchFile, ERemoteStoragePlatform) override
    {
        return FileExists(pchFile);
    }

    UGCFileWriteStreamHandle_t FileWriteStreamOpen(const char *pchFile) override
    {
        std::filesystem::path path;
        if (!CloudPath(pchFile, path))
        {
            return k_UGCFileStreamHandleInvalid;
        }
        std::lock_guard<std::mutex> lock{ m_mutex };
        const UGCFileWriteStreamHandle_t handle = m_nextStream++;
        m_streams[handle].path = path;
        return handle;
    }

    bool FileWriteStreamWriteChunk(UGCFileWriteStreamHandle_t writeHandle, const void *pvData, int32 cubData) override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        const auto it = m_streams.find(writeHandle);
        if (it == m_streams.end() || cubData < 0)
        {
            return false;
        }
        const auto *bytes = static_cast<const uint8_t *>(pvData);
        it->second.data.insert(it->second.data.end(), bytes, bytes + cubData);
        return true;
    }

    bool FileWriteStreamClose(UGCFileWriteStreamHandle_t writeHandle) override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        const auto it = m_streams.find(writeHandle);
        if (it == m_streams.end())
        {
            return false;
        }
        const bool ok = WriteWhole(it->second.path, it->second.data.data(), it->second.data.size());
        m_streams.erase(it);
        return ok;
    }

    bool FileWriteStreamCancel(UGCFileWriteStreamHandle_t writeHandle) override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        return m_streams.erase(writeHandle) != 0;
    }

    bool FileExists(const char *pchFile) override
    {
        std::filesystem::path path;
        std::error_code ec;
        return CloudPath(pchFile, path) && std::filesystem::is_regular_file(path, ec);
    }

    bool FilePersisted(const char *pchFile) override
    {
        return FileExists(pchFile);
    }

    int32 GetFileSize(const char *pchFile) override
    {
        std::filesystem::path path;
        std::error_code ec;
        if (!CloudPath(pchFile, path))
        {
            return 0;
        }
        const auto size = std::filesystem::file_size(path, ec);
        return ec ? 0 : static_cast<int32>(size);
    }

    int64 GetFileTimestamp(const char *pchFile) override
    {
        std::filesystem::path path;
        std::error_code ec;
        if (!CloudPath(pchFile, path))
        {
            return 0;
        }
        const auto stamp = std::filesystem::last_write_time(path, ec);
        if (ec)
        {
            return 0;
        }
        // file_clock -> unix seconds, the way Steam reports it (C++17: no
        // clock_cast, so the two clocks are bridged through "now")
        const auto sys = std::chrono::system_clock::now() +
                         std::chrono::duration_cast<std::chrono::system_clock::duration>(
                             stamp - std::filesystem::file_time_type::clock::now());
        return static_cast<int64>(std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count());
    }

    ERemoteStoragePlatform GetSyncPlatforms(const char *) override
    {
        return k_ERemoteStoragePlatformAll;
    }

    int32 GetFileCount() override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        m_listing.clear();
        std::error_code ec;
        const std::filesystem::path root{ CloudRoot };
        for (std::filesystem::recursive_directory_iterator it{ root, ec }, end; !ec && it != end; it.increment(ec))
        {
            if (!it->is_regular_file(ec) || it->path().extension() == ".tmp")
            {
                continue;
            }
            std::string name = std::filesystem::relative(it->path(), root, ec).generic_string();
            const auto size = it->file_size(ec);
            m_listing.emplace_back(std::move(name), static_cast<int32>(size));
        }
        return static_cast<int32>(m_listing.size());
    }

    const char *GetFileNameAndSize(int iFile, int32 *pnFileSizeInBytes) override
    {
        std::lock_guard<std::mutex> lock{ m_mutex };
        if (iFile < 0 || static_cast<size_t>(iFile) >= m_listing.size())
        {
            return nullptr;
        }
        if (pnFileSizeInBytes)
        {
            *pnFileSizeInBytes = m_listing[static_cast<size_t>(iFile)].second;
        }
        return m_listing[static_cast<size_t>(iFile)].first.c_str();
    }

    bool GetQuota(uint64 *pnTotalBytes, uint64 *puAvailableBytes) override
    {
        // A gigabyte, nine tenths free: enough that nothing ever asks twice.
        if (pnTotalBytes)
        {
            *pnTotalBytes = 1024ULL * 1024 * 1024;
        }
        if (puAvailableBytes)
        {
            *puAvailableBytes = 1024ULL * 1024 * 1024 * 9 / 10;
        }
        return true;
    }

    bool IsCloudEnabledForAccount() override
    {
        return true;
    }

    bool IsCloudEnabledForApp() override
    {
        return true;
    }

    void SetCloudEnabledForApp(bool) override
    {
    }

    int32 GetLocalFileChangeCount() override
    {
        return 0;
    }

    const char *GetLocalFileChange(int, ERemoteStorageLocalFileChange *, ERemoteStorageFilePathType *) override
    {
        return nullptr;
    }

    bool BeginFileWriteBatch() override
    {
        return true;
    }

    bool EndFileWriteBatch() override
    {
        return true;
    }

    // ---- workshop / UGC: the real interface's business -----------------

    SteamAPICall_t FileShare(const char *pchFile) override
    {
        return m_original->FileShare(pchFile);
    }

    SteamAPICall_t UGCDownload(UGCHandle_t hContent, uint32 unPriority) override
    {
        return m_original->UGCDownload(hContent, unPriority);
    }

    bool GetUGCDownloadProgress(UGCHandle_t hContent, int32 *pnBytesDownloaded, int32 *pnBytesExpected) override
    {
        return m_original->GetUGCDownloadProgress(hContent, pnBytesDownloaded, pnBytesExpected);
    }

    bool GetUGCDetails(UGCHandle_t hContent, AppId_t *pnAppID, char **ppchName, int32 *pnFileSizeInBytes, CSteamID *pSteamIDOwner) override
    {
        return m_original->GetUGCDetails(hContent, pnAppID, ppchName, pnFileSizeInBytes, pSteamIDOwner);
    }

    int32 UGCRead(UGCHandle_t hContent, void *pvData, int32 cubDataToRead, uint32 cOffset, EUGCReadAction eAction) override
    {
        return m_original->UGCRead(hContent, pvData, cubDataToRead, cOffset, eAction);
    }

    int32 GetCachedUGCCount() override
    {
        return m_original->GetCachedUGCCount();
    }

    UGCHandle_t GetCachedUGCHandle(int32 iCachedContent) override
    {
        return m_original->GetCachedUGCHandle(iCachedContent);
    }

    SteamAPICall_t PublishWorkshopFile(const char *pchFile, const char *pchPreviewFile, AppId_t nConsumerAppId, const char *pchTitle, const char *pchDescription, ERemoteStoragePublishedFileVisibility eVisibility, SteamParamStringArray_t *pTags, EWorkshopFileType eWorkshopFileType) override
    {
        return m_original->PublishWorkshopFile(pchFile, pchPreviewFile, nConsumerAppId, pchTitle, pchDescription, eVisibility, pTags, eWorkshopFileType);
    }

    PublishedFileUpdateHandle_t CreatePublishedFileUpdateRequest(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->CreatePublishedFileUpdateRequest(unPublishedFileId);
    }

    bool UpdatePublishedFileFile(PublishedFileUpdateHandle_t updateHandle, const char *pchFile) override
    {
        return m_original->UpdatePublishedFileFile(updateHandle, pchFile);
    }

    bool UpdatePublishedFilePreviewFile(PublishedFileUpdateHandle_t updateHandle, const char *pchPreviewFile) override
    {
        return m_original->UpdatePublishedFilePreviewFile(updateHandle, pchPreviewFile);
    }

    bool UpdatePublishedFileTitle(PublishedFileUpdateHandle_t updateHandle, const char *pchTitle) override
    {
        return m_original->UpdatePublishedFileTitle(updateHandle, pchTitle);
    }

    bool UpdatePublishedFileDescription(PublishedFileUpdateHandle_t updateHandle, const char *pchDescription) override
    {
        return m_original->UpdatePublishedFileDescription(updateHandle, pchDescription);
    }

    bool UpdatePublishedFileVisibility(PublishedFileUpdateHandle_t updateHandle, ERemoteStoragePublishedFileVisibility eVisibility) override
    {
        return m_original->UpdatePublishedFileVisibility(updateHandle, eVisibility);
    }

    bool UpdatePublishedFileTags(PublishedFileUpdateHandle_t updateHandle, SteamParamStringArray_t *pTags) override
    {
        return m_original->UpdatePublishedFileTags(updateHandle, pTags);
    }

    SteamAPICall_t CommitPublishedFileUpdate(PublishedFileUpdateHandle_t updateHandle) override
    {
        return m_original->CommitPublishedFileUpdate(updateHandle);
    }

    SteamAPICall_t GetPublishedFileDetails(PublishedFileId_t unPublishedFileId, uint32 unMaxSecondsOld) override
    {
        return m_original->GetPublishedFileDetails(unPublishedFileId, unMaxSecondsOld);
    }

    SteamAPICall_t DeletePublishedFile(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->DeletePublishedFile(unPublishedFileId);
    }

    SteamAPICall_t EnumerateUserPublishedFiles(uint32 unStartIndex) override
    {
        return m_original->EnumerateUserPublishedFiles(unStartIndex);
    }

    SteamAPICall_t SubscribePublishedFile(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->SubscribePublishedFile(unPublishedFileId);
    }

    SteamAPICall_t EnumerateUserSubscribedFiles(uint32 unStartIndex) override
    {
        return m_original->EnumerateUserSubscribedFiles(unStartIndex);
    }

    SteamAPICall_t UnsubscribePublishedFile(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->UnsubscribePublishedFile(unPublishedFileId);
    }

    bool UpdatePublishedFileSetChangeDescription(PublishedFileUpdateHandle_t updateHandle, const char *pchChangeDescription) override
    {
        return m_original->UpdatePublishedFileSetChangeDescription(updateHandle, pchChangeDescription);
    }

    SteamAPICall_t GetPublishedItemVoteDetails(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->GetPublishedItemVoteDetails(unPublishedFileId);
    }

    SteamAPICall_t UpdateUserPublishedItemVote(PublishedFileId_t unPublishedFileId, bool bVoteUp) override
    {
        return m_original->UpdateUserPublishedItemVote(unPublishedFileId, bVoteUp);
    }

    SteamAPICall_t GetUserPublishedItemVoteDetails(PublishedFileId_t unPublishedFileId) override
    {
        return m_original->GetUserPublishedItemVoteDetails(unPublishedFileId);
    }

    SteamAPICall_t EnumerateUserSharedWorkshopFiles(CSteamID steamId, uint32 unStartIndex, SteamParamStringArray_t *pRequiredTags, SteamParamStringArray_t *pExcludedTags) override
    {
        return m_original->EnumerateUserSharedWorkshopFiles(steamId, unStartIndex, pRequiredTags, pExcludedTags);
    }

    SteamAPICall_t PublishVideo(EWorkshopVideoProvider eVideoProvider, const char *pchVideoAccount, const char *pchVideoIdentifier, const char *pchPreviewFile, AppId_t nConsumerAppId, const char *pchTitle, const char *pchDescription, ERemoteStoragePublishedFileVisibility eVisibility, SteamParamStringArray_t *pTags) override
    {
        return m_original->PublishVideo(eVideoProvider, pchVideoAccount, pchVideoIdentifier, pchPreviewFile, nConsumerAppId, pchTitle, pchDescription, eVisibility, pTags);
    }

    SteamAPICall_t SetUserPublishedFileAction(PublishedFileId_t unPublishedFileId, EWorkshopFileAction eAction) override
    {
        return m_original->SetUserPublishedFileAction(unPublishedFileId, eAction);
    }

    SteamAPICall_t EnumeratePublishedFilesByUserAction(EWorkshopFileAction eAction, uint32 unStartIndex) override
    {
        return m_original->EnumeratePublishedFilesByUserAction(eAction, unStartIndex);
    }

    SteamAPICall_t EnumeratePublishedWorkshopFiles(EWorkshopEnumerationType eEnumerationType, uint32 unStartIndex, uint32 unCount, uint32 unDays, SteamParamStringArray_t *pTags, SteamParamStringArray_t *pUserTags) override
    {
        return m_original->EnumeratePublishedWorkshopFiles(eEnumerationType, unStartIndex, unCount, unDays, pTags, pUserTags);
    }

    SteamAPICall_t UGCDownloadToLocation(UGCHandle_t hContent, const char *pchLocation, uint32 unPriority) override
    {
        return m_original->UGCDownloadToLocation(hContent, pchLocation, unPriority);
    }

};

} // namespace

namespace CloudFiles
{

bool IsFakeCall(SteamAPICall_t handle)
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    for (const auto &call : s_fakeCalls)
    {
        if (call.handle == handle)
        {
            return true;
        }
    }
    return false;
}

// Copies the payload for a poll (SteamUtils::GetAPICallResult). Returns false
// when the handle is unknown or the caller's expectations do not match.
bool ReadFakeCallResult(SteamAPICall_t handle, void *out, int cubOut, int expectedCallbackId)
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    for (auto it = s_fakeCalls.begin(); it != s_fakeCalls.end(); ++it)
    {
        if (it->handle != handle)
        {
            continue;
        }
        if (it->callbackId != expectedCallbackId || cubOut < 0 || static_cast<size_t>(cubOut) < it->payload.size())
        {
            return false;
        }
        std::memcpy(out, it->payload.data(), it->payload.size());
        s_fakeCalls.erase(it);
        return true;
    }
    return false;
}

std::vector<FakeCall> PendingFakeCalls()
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    return s_fakeCalls;
}

void ForgetFakeCall(SteamAPICall_t handle)
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    for (auto it = s_fakeCalls.begin(); it != s_fakeCalls.end(); ++it)
    {
        if (it->handle == handle)
        {
            s_fakeCalls.erase(it);
            return;
        }
    }
}

// once per RunCallbacks: expires parked calls nobody asked for.
void AgeFakeCalls()
{
    std::lock_guard<std::mutex> lock{ s_fakeCallMutex };
    for (auto it = s_fakeCalls.begin(); it != s_fakeCalls.end();)
    {
        if (++it->framesPending > FakeCallMaxFrames)
        {
            it = s_fakeCalls.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

ISteamRemoteStorage *CreateProxy(ISteamRemoteStorage *original)
{
    return new SteamRemoteStorageProxy{ original };
}

void DestroyProxy(ISteamRemoteStorage *proxy)
{
    // The SDK interface has no virtual destructor; delete the concrete type.
    delete static_cast<SteamRemoteStorageProxy *>(proxy);
}

} // namespace CloudFiles
