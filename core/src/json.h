// Minimal JSON reader for the printer catalog (objects, arrays, strings, numbers, booleans, null).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace rs {

struct Json {
  enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;

  const Json* find(const std::string& key) const {
    for (const auto& kv : o)
      if (kv.first == key) return &kv.second;
    return nullptr;
  }
  double num(const std::string& key, double def) const {
    const Json* j = find(key);
    return j && j->type == Num ? j->n : def;
  }
  bool boolean(const std::string& key, bool def) const {
    const Json* j = find(key);
    return j && j->type == Bool ? j->b : def;
  }
  std::string str(const std::string& key, const std::string& def) const {
    const Json* j = find(key);
    return j && j->type == Str ? j->s : def;
  }
};

bool parseJson(const std::string& text, Json& out, std::string& err);

}  // namespace rs
