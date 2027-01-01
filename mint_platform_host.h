#pragma once

#include <functional>
#include <string>

// Installed once by the launcher so the shared roll library's diagnostics land
// in the host's own log. See mint_platform_host.cpp.
namespace GcMintHost
{

using LogSink = std::function<void(const std::string &line)>;

void SetLogSink(LogSink sink);

} // namespace GcMintHost
