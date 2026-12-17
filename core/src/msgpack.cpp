#include "msgpack.h"

#include <cmath>
#include <cstring>

namespace rs {

namespace {

struct Reader {
  const uint8_t* d;
  size_t n;
  size_t maxNodes;
  size_t p = 0, nodes = 0;
  std::string err;

  bool fail(const char* m) {
    if (err.empty()) err = std::string(m) + " at offset " + std::to_string(p);
    return false;
  }
  bool need(uint64_t k) { return k <= n - p ? true : fail("truncated MessagePack"); }
  uint64_t be(size_t w) {  // big-endian unsigned of w bytes; the caller checked need(w)
    uint64_t v = 0;
    for (size_t i = 0; i < w; ++i) v = (v << 8) | d[p + i];
    p += w;
    return v;
  }
  bool length(size_t w, uint64_t& len) {
    if (!need(w)) return false;
    len = be(w);
    return true;
  }
  bool str(uint64_t len, std::string& out) {
    if (!need(len)) return false;
    out.assign(reinterpret_cast<const char*>(d + p), static_cast<size_t>(len));
    p += static_cast<size_t>(len);
    return true;
  }
  bool skip(uint64_t len) {
    if (!need(len)) return false;
    p += static_cast<size_t>(len);
    return true;
  }
  bool array(uint64_t count, Json& j, int depth) {
    if (!need(count)) return false;  // every element takes at least a byte
    if (count > maxNodes - nodes) return fail("MessagePack too large");
    j.type = Json::Arr;
    j.a.resize(static_cast<size_t>(count));
    for (Json& e : j.a)
      if (!value(e, depth + 1)) return false;
    return true;
  }
  bool map(uint64_t count, Json& j, int depth) {
    if (count > (n - p) / 2) return fail("truncated MessagePack");
    j.type = Json::Obj;
    j.o.reserve(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
      Json key, v;
      if (!value(key, depth + 1) || !value(v, depth + 1)) return false;
      std::string name;
      if (key.type == Json::Str) name = std::move(key.s);
      else if (key.type == Json::Num) name = std::to_string(static_cast<long long>(key.n));
      j.o.emplace_back(std::move(name), std::move(v));
    }
    return true;
  }
  bool value(Json& j, int depth) {
    if (depth > 64) return fail("MessagePack nested too deep");
    if (++nodes > maxNodes) return fail("MessagePack too large");
    if (!need(1)) return false;
    const uint8_t t = d[p++];
    uint64_t len = 0;
    if (t <= 0x7f) {
      j.type = Json::Num;
      j.n = t;
      return true;
    }
    if (t >= 0xe0) {
      j.type = Json::Num;
      j.n = static_cast<int8_t>(t);
      return true;
    }
    if (t <= 0x8f) return map(t & 15, j, depth);
    if (t <= 0x9f) return array(t & 15, j, depth);
    if (t <= 0xbf) {
      j.type = Json::Str;
      return str(t & 31, j.s);
    }
    switch (t) {
      case 0xc0: j.type = Json::Null; return true;
      case 0xc2: j.type = Json::Bool; j.b = false; return true;
      case 0xc3: j.type = Json::Bool; j.b = true; return true;
      case 0xc4: case 0xc5: case 0xc6:  // bin 8 / 16 / 32
        return length(size_t(1) << (t - 0xc4), len) && skip(len);
      case 0xc7: case 0xc8: case 0xc9:  // ext 8 / 16 / 32: length, type byte, data
        return length(size_t(1) << (t - 0xc7), len) && skip(len + 1);
      case 0xca: {
        if (!need(4)) return false;
        const uint32_t u = static_cast<uint32_t>(be(4));
        float f;
        std::memcpy(&f, &u, 4);
        j.type = Json::Num;
        j.n = f;
        return true;
      }
      case 0xcb: {
        if (!need(8)) return false;
        const uint64_t u = be(8);
        std::memcpy(&j.n, &u, 8);
        j.type = Json::Num;
        return true;
      }
      case 0xcc: case 0xcd: case 0xce: case 0xcf: {
        const size_t w = size_t(1) << (t - 0xcc);
        if (!need(w)) return false;
        j.type = Json::Num;
        j.n = static_cast<double>(be(w));
        return true;
      }
      case 0xd0: case 0xd1: case 0xd2: case 0xd3: {
        const size_t w = size_t(1) << (t - 0xd0);
        if (!need(w)) return false;
        const uint64_t u = be(w);
        j.type = Json::Num;
        j.n = w == 1 ? static_cast<double>(static_cast<int8_t>(u))
              : w == 2 ? static_cast<double>(static_cast<int16_t>(u))
              : w == 4 ? static_cast<double>(static_cast<int32_t>(u))
                       : static_cast<double>(static_cast<int64_t>(u));
        return true;
      }
      case 0xd4: case 0xd5: case 0xd6: case 0xd7: case 0xd8:  // fixext 1 .. 16: type byte, data
        return skip((uint64_t(1) << (t - 0xd4)) + 1);
      case 0xd9: case 0xda: case 0xdb:
        j.type = Json::Str;
        return length(size_t(1) << (t - 0xd9), len) && str(len, j.s);
      case 0xdc: return length(2, len) && array(len, j, depth);
      case 0xdd: return length(4, len) && array(len, j, depth);
      case 0xde: return length(2, len) && map(len, j, depth);
      case 0xdf: return length(4, len) && map(len, j, depth);
      default: return fail("unknown MessagePack type");
    }
  }
};

}  // namespace

bool parseMsgpack(const uint8_t* data, size_t size, Json& out, std::string& err, size_t maxNodes) {
  Reader r{data, size, maxNodes};
  out = Json{};
  if (!r.value(out, 0)) {
    err = r.err;
    return false;
  }
  return true;
}

void packMsgpack(const Json& j, std::string& out) {
  auto number = [&out](uint8_t type, uint64_t v, int bytes) {  // big endian
    out += static_cast<char>(type);
    for (int i = bytes - 1; i >= 0; --i) out += static_cast<char>(v >> (8 * i));
  };
  switch (j.type) {
    case Json::Null: out += static_cast<char>(0xc0); break;
    case Json::Bool: out += static_cast<char>(j.b ? 0xc3 : 0xc2); break;
    case Json::Num:
      // larger ones stay floating point, as Lychee writes its times: a 64-bit integer is a BigInt to JavaScript
      if (std::floor(j.n) == j.n && std::fabs(j.n) < 2147483648.0) {
        number(0xd2, static_cast<uint32_t>(static_cast<int32_t>(j.n)), 4);
      } else {
        uint64_t bits;
        std::memcpy(&bits, &j.n, 8);
        number(0xcb, bits, 8);
      }
      break;
    case Json::Str:
      number(0xdb, j.s.size(), 4);
      out += j.s;
      break;
    case Json::Arr:
      number(0xdd, j.a.size(), 4);
      for (const Json& e : j.a) packMsgpack(e, out);
      break;
    case Json::Obj:
      number(0xdf, j.o.size(), 4);
      for (const auto& [key, e] : j.o) {
        number(0xdb, key.size(), 4);
        out += key;
        packMsgpack(e, out);
      }
      break;
  }
}

}  // namespace rs
