// Paths in the core are UTF-8 strings (the GUI passes QString::toStdString()). Handed to a stream as they are,
// Windows reads them in the ANSI code page and a Cyrillic name ends up as mojibake on disk, so every file is
// opened through a std::filesystem::path made from UTF-8.
#pragma once

#include <filesystem>
#include <string>

namespace rs {

inline std::filesystem::path fsPath(const std::string& utf8) {
#if defined(__cpp_char8_t)
  return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
  return std::filesystem::u8path(utf8);
#endif
}

// Files are written to path + ".part" and moved over the final name only when the stream (closed first) is still
// good, so a full disk never destroys the previous file or leaves a broken one. Removes the .part on failure.
inline bool commitPart(const std::string& path, bool streamOk, std::string& err) {
  std::error_code ec;
  if (streamOk) {
    std::filesystem::rename(fsPath(path + ".part"), fsPath(path), ec);  // replaces an existing file
    streamOk = !ec;
  }
  if (!streamOk) {
    std::filesystem::remove(fsPath(path + ".part"), ec);
    err = "write failed: " + path;
  }
  return streamOk;
}

}  // namespace rs
