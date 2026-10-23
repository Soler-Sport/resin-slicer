#include "json.h"

#include <cctype>
#include <cstdlib>

namespace rs {

namespace {

struct Parser {
  const std::string& t;
  size_t p = 0;
  std::string err;

  void ws() {
    while (p < t.size() && std::isspace(static_cast<unsigned char>(t[p]))) ++p;
  }
  bool fail(const char* m) {
    if (err.empty()) err = std::string(m) + " at offset " + std::to_string(p);
    return false;
  }
  bool lit(const char* s) {
    size_t n = 0;
    while (s[n]) ++n;
    if (t.compare(p, n, s) == 0) {
      p += n;
      return true;
    }
    return false;
  }
  bool string(std::string& out) {
    if (p >= t.size() || t[p] != '"') return fail("expected string");
    ++p;
    out.clear();
    while (p < t.size() && t[p] != '"') {
      char c = t[p++];
      if (c == '\\' && p < t.size()) {
        const char e = t[p++];
        switch (e) {
          case 'n': out += '\n'; break;
          case 't': out += '\t'; break;
          case 'r': out += '\r'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'u': {
            unsigned cp = static_cast<unsigned>(std::strtoul(t.substr(p, 4).c_str(), nullptr, 16));
            p += 4;
            if (cp < 0x80) out += static_cast<char>(cp);
            else if (cp < 0x800) {
              out += static_cast<char>(0xC0 | (cp >> 6));
              out += static_cast<char>(0x80 | (cp & 0x3F));
            } else {
              out += static_cast<char>(0xE0 | (cp >> 12));
              out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
              out += static_cast<char>(0x80 | (cp & 0x3F));
            }
            break;
          }
          default: out += e;
        }
      } else {
        out += c;
      }
    }
    if (p >= t.size()) return fail("unterminated string");
    ++p;
    return true;
  }
  bool value(Json& j, int depth) {
    if (depth > 32) return fail("nesting too deep");
    ws();
    if (p >= t.size()) return fail("unexpected end");
    const char c = t[p];
    if (c == '{') {
      ++p;
      j.type = Json::Obj;
      ws();
      if (p < t.size() && t[p] == '}') {
        ++p;
        return true;
      }
      for (;;) {
        ws();
        std::string key;
        if (!string(key)) return false;
        ws();
        if (p >= t.size() || t[p] != ':') return fail("expected ':'");
        ++p;
        Json v;
        if (!value(v, depth + 1)) return false;
        j.o.emplace_back(std::move(key), std::move(v));
        ws();
        if (p < t.size() && t[p] == ',') {
          ++p;
          continue;
        }
        if (p < t.size() && t[p] == '}') {
          ++p;
          return true;
        }
        return fail("expected ',' or '}'");
      }
    }
    if (c == '[') {
      ++p;
      j.type = Json::Arr;
      ws();
      if (p < t.size() && t[p] == ']') {
        ++p;
        return true;
      }
      for (;;) {
        Json v;
        if (!value(v, depth + 1)) return false;
        j.a.push_back(std::move(v));
        ws();
        if (p < t.size() && t[p] == ',') {
          ++p;
          continue;
        }
        if (p < t.size() && t[p] == ']') {
          ++p;
          return true;
        }
        return fail("expected ',' or ']'");
      }
    }
    if (c == '"') {
      j.type = Json::Str;
      return string(j.s);
    }
    if (lit("true")) { j.type = Json::Bool; j.b = true; return true; }
    if (lit("false")) { j.type = Json::Bool; j.b = false; return true; }
    if (lit("null")) { j.type = Json::Null; return true; }
    char* end = nullptr;
    j.n = std::strtod(t.c_str() + p, &end);
    if (end == t.c_str() + p) return fail("unexpected character");
    p = static_cast<size_t>(end - t.c_str());
    j.type = Json::Num;
    return true;
  }
};

}  // namespace

bool parseJson(const std::string& text, Json& out, std::string& err) {
  Parser ps{text};
  out = Json{};
  if (!ps.value(out, 0)) {
    err = ps.err;
    return false;
  }
  ps.ws();
  if (ps.p != text.size()) {
    err = "trailing characters after JSON value";
    return false;
  }
  return true;
}

}  // namespace rs
