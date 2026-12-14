// A finished slice file (.ctb or .goo) opened for viewing: its header, preview and every layer, without slicing.
#pragma once

#include <QLabel>
#include <QSlider>
#include <QWidget>
#include <functional>
#include <string>
#include <vector>

#include "LayerView.h"

class SliceFileView : public QWidget {
  Q_OBJECT
 public:
  // Reads the file; error() is not empty when it cannot be shown.
  explicit SliceFileView(const QString& path, QWidget* parent = nullptr);
  QString error() const { return error_; }
  static bool isSliceFile(const QString& path) {
    return path.endsWith(".ctb", Qt::CaseInsensitive) || path.endsWith(".goo", Qt::CaseInsensitive);
  }

 private:
  void showLayer(int layerOneBased);

  QString error_;
  int layerCount_ = 0, width_ = 0, height_ = 0, maxLevel_ = 1;
  // decoded gray levels of a layer (0..maxLevel_), its top Z and exposure
  std::function<bool(int, std::vector<uint8_t>&, double&, double&, std::string&)> load_;
  LayerView* view_ = nullptr;
  QSlider* slider_ = nullptr;
  QLabel* layerInfo_ = nullptr;
};
