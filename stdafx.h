#pragma once

#include <assert.h>

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// might as well
#include "base_gcmessages.pb.h"
#include "cstrike15_gcmessages.pb.h"
#include "econ_gcmessages.pb.h"
#include "engine_gcmessages.pb.h"
#include "gcsdk_gcmessages.pb.h"
#include "gcsystemmsgs.pb.h"
#include "steammessages.pb.h"

// used in many files for logging
#include "platform.h"

// Profiling zones (perf sweep, 20 Oct 2026). Nothing unless the build was
// configured with -DCSGC_TRACY=ON (build-game-tracy.bat).
#include "profile.h"
