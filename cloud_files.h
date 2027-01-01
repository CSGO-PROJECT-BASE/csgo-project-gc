#pragma once

// Steam Cloud, answered locally (C2, 2026-09-11).
//
// The game keeps a few small files in Steam Cloud through ISteamRemoteStorage:
// the weapon-shuffle lists (cfg/csgo_saved_item_shuffles.txt), and whatever
// else cl_cloud_settings covers. Under the override app id there is no cloud
// -- FileWriteAsync fails, the client logs "Remote Storage unavailable,
// failing to save shuffle file to cloud." and the shuffle feature never gets
// off the ground. This proxy stores those files on disk under csgo_gc/cloud/
// and answers the calls the way Steam would, including the asynchronous
// write/read completions, which are delivered through the steam hook's fake
// call-result plumbing (see FakeCalls below). Workshop and UGC calls are
// passed to the real interface untouched.

struct SteamNetworkingIdentity;
#include <steam/steam_api.h>

#include <cstddef>
#include <cstdint>
#include <vector>

class ISteamRemoteStorage;

namespace CloudFiles
{

// A SteamAPICall_t the real Steam client has never heard of, with a result
// payload waiting for whoever asked. The steam hook delivers it to the
// CCallResult the game registers for the handle (RegisterCallResult hook), or
// answers a poll through the SteamUtils proxy -- whichever the game does.
struct FakeCall
{
    SteamAPICall_t handle = 0;
    int callbackId = 0;
    std::vector<uint8_t> payload;
    unsigned framesPending = 0;  // frames since creation; parked calls expire
};

bool IsFakeCall(SteamAPICall_t handle);
// Copies the payload for a poll (SteamUtils::GetAPICallResult). Returns false
// when the handle is unknown or the caller's expectations do not match.
bool ReadFakeCallResult(SteamAPICall_t handle, void *out, int cubOut, int expectedCallbackId);
// Every fake call not yet delivered, oldest first; the hook decides delivery.
std::vector<FakeCall> PendingFakeCalls();
void ForgetFakeCall(SteamAPICall_t handle);
void AgeFakeCalls();  // once per RunCallbacks: expires parked calls nobody asked for

// Builds the proxy over the real interface. Caller owns the result and frees
// it with DestroyProxy (the SDK interface has no virtual destructor).
ISteamRemoteStorage *CreateProxy(ISteamRemoteStorage *original);
void DestroyProxy(ISteamRemoteStorage *proxy);

} // namespace CloudFiles
