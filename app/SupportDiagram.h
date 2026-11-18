// A support drawn from the side with the numbers of its size: the part the field under the cursor changes is
// lit up and measured, so it is clear what a parameter does before it is changed.
#pragma once

#include <QString>
#include <QWidget>
#include <map>
#include <string>

class SupportDiagram : public QWidget {
 public:
  explicit SupportDiagram(QWidget* parent = nullptr);
  void setValue(const std::string& key, double value);  // the keys of the size fields (contactD, columnD, ...)
  void setFocusKey(const std::string& key);             // the parameter to show; empty: none
  QSize sizeHint() const override { return {200, 150}; }

 protected:
  void paintEvent(QPaintEvent*) override;

 private:
  double v(const char* key, double fallback) const;
  std::map<std::string, double> values_;
  std::string focus_;
};
