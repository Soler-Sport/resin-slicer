// The look of the settings windows ("Параметры принтера и печати", the auto-support preset, the support size):
// sections listed on the left, the chosen one on the right, fields with the label above, buttons in a strip below.
#pragma once

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStackedWidget>
#include <QString>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

// Fields with the label above, two to a row; a widget added with wide() takes a whole row.
class FieldGrid {
 public:
  explicit FieldGrid(QWidget* w) : g_(new QGridLayout(w)) {
    g_->setHorizontalSpacing(16);
    g_->setVerticalSpacing(4);
    g_->setColumnStretch(0, 1);
    g_->setColumnStretch(1, 1);
  }
  QLabel* add(const QString& label, QWidget* field) {
    auto* l = new QLabel(label);
    l->setObjectName("fieldLabel");
    g_->addWidget(l, r_, c_);
    g_->addWidget(field, r_ + 1, c_);
    if (++c_ == 2) next();
    return l;
  }
  void wide(QWidget* w) {
    if (c_) next();
    g_->addWidget(w, r_++, 0, 1, 2);
  }
  void stretch() { g_->setRowStretch(r_ + (c_ ? 2 : 0), 1); }

 private:
  void next() {
    c_ = 0;
    r_ += 2;
  }
  QGridLayout* g_;
  int r_ = 0, c_ = 0;
};

// The sections by name on the left and the chosen one on the right; `onPick` hears which one is shown.
inline QWidget* sideNavPages(const std::vector<std::pair<QWidget*, QString>>& sections, int start = 0,
                             std::function<void(int)> onPick = {}) {
  auto* w = new QWidget;
  auto* body = new QHBoxLayout(w);
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  auto* nav = new QListWidget;
  nav->setObjectName("sideNav");
  nav->setFixedWidth(150);
  auto* pages = new QStackedWidget;
  pages->setContentsMargins(16, 12, 16, 12);
  for (const auto& [page, title] : sections) {
    nav->addItem(title);
    pages->addWidget(page);
  }
  QObject::connect(nav, &QListWidget::currentRowChanged, pages, [pages, onPick](int i) {
    pages->setCurrentIndex(i);
    if (onPick) onPick(i);
  });
  nav->setCurrentRow(std::clamp(start, 0, pages->count() - 1));
  body->addWidget(nav);
  body->addWidget(pages, 1);
  return w;
}

// The strip under the sections with the buttons on the right.
inline QWidget* dialogFoot(const std::vector<QPushButton*>& buttons) {
  auto* foot = new QWidget;
  foot->setObjectName("dlgFoot");
  foot->setAttribute(Qt::WA_StyledBackground);
  auto* fl = new QHBoxLayout(foot);
  fl->setContentsMargins(16, 10, 16, 10);
  fl->addStretch();
  for (QPushButton* b : buttons) fl->addWidget(b);
  return foot;
}
