#pragma once
// Stand-in for the shipping stdafx.h when keyvalue.cpp is compiled on its own.
// The real one pulls in seven generated protobuf headers, none of which
// keyvalue.cpp touches; this carries the standard library it does use plus the
// platform logging header, and nothing else. It is a TEST fixture: if
// keyvalue.cpp ever starts needing something more, this file fails loudly
// rather than the test quietly compiling a different translation unit.
#include <assert.h>

#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "platform.h"
