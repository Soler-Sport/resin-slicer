// A hint for a parameter: while the cursor is over its field or label, a small window shows an animation of what the
// parameter does and a short description (the print settings, the support sizes, the auto-support presets).
#pragma once

#include <QImage>
#include <QWidget>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>

namespace paramhint {

using Values = std::map<std::string, double>;  // the numbers of the support size, for the support diagram

// Shows the hint of `key` while the cursor is over any of `widgets`. `values` gives the support size for its keys.
void attach(const std::string& key, std::initializer_list<QWidget*> widgets, std::function<Values()> values = {});

// True when `key` has a description (the tests check every key the program attaches).
bool known(const std::string& key);

// The hint window drawn for `key` at the moment `t` (0..1 of the loop), for tests and screenshots.
QImage render(const std::string& key, double t, const Values& values = {});

}  // namespace paramhint
