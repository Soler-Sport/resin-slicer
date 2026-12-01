// Timings for finding what lags on a user's machine: with RS_PROFILE set, each note goes as a line into
// %TEMP%/resin_slicer_profile.txt ("what ms"); without it nothing is measured or written.
#pragma once

#include <QDir>
#include <QElapsedTimer>
#include <QString>
#include <cstdio>

namespace profile {

inline bool on() {
  static const bool set = qEnvironmentVariableIsSet("RS_PROFILE");
  return set;
}

inline void note(const char* what, double ms) {
#ifdef _WIN32
  static FILE* f = on() ? _wfopen(QDir::temp().filePath("resin_slicer_profile.txt").toStdWString().c_str(), L"w") : nullptr;
#else
  static FILE* f = on() ? std::fopen(QDir::temp().filePath("resin_slicer_profile.txt").toLocal8Bit().constData(), "w")
                        : nullptr;
#endif
  if (!f) return;
  std::fprintf(f, "%s %.1f\n", what, ms);
  std::fflush(f);
}

// Notes the time from its making to its end, when profiling is on.
class Scope {
 public:
  explicit Scope(const char* what) : what_(what) {
    if (on()) t_.start();
  }
  ~Scope() {
    if (t_.isValid()) note(what_, t_.nsecsElapsed() / 1e6);
  }

 private:
  const char* what_;
  QElapsedTimer t_;
};

}  // namespace profile
