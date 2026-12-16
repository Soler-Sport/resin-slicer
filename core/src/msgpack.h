// Minimal MessagePack reader into the same tree the JSON reader gives (maps with string keys become objects, binary
// and extension values become null). Used for the scene of Lychee projects.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "json.h"

namespace rs {

// False with `err` set on truncated or malformed data, on nesting deeper than 64, or on more than `maxNodes` values
// (a few bytes cannot ask for gigabytes: every length is checked against the bytes left).
bool parseMsgpack(const uint8_t* data, size_t size, Json& out, std::string& err, size_t maxNodes = 20000000);

// The tree as MessagePack (whole numbers of up to 32 bits as integers), added to `out`.
void packMsgpack(const Json& j, std::string& out);

}  // namespace rs
