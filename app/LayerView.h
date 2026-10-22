// Shows one rasterised layer the way the printer's LCD would display it.
#pragma once

#include <QImage>
#include <QWidget>

class LayerView : public QWidget {
  Q_OBJECT
 public:
  explicit LayerView(QWidget* parent = nullptr);
  void setImage(const QImage& img) {
    img_ = img;
    update();
  }
  void setCaption(const QString& s) {
    caption_ = s;
    update();
  }
  QSize sizeHint() const override { return {760, 320}; }

 protected:
  void paintEvent(QPaintEvent*) override;

 private:
  QImage img_;
  QString caption_;
};
