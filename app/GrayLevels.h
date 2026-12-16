// The "Сглаживание" choice shared by the slice page and the printer settings window:
// off, 2 / 4 / 8 / 16 gray levels, or every level the file format has.
#pragma once

#include <QComboBox>
#include "Lang.h"
#include <QString>

#include "rs/profile.h"

namespace graylevels {

constexpr int kGrayScale = -2;  // item data of the gray scale (as Gray Scale Level of CHITUBOX)

// Item data: -1 off, N gray levels, kGrayScale the gray scale. (A profile asking for every level of the format,
// grayLevels 0, shows as the most levels offered.)
inline void fill(QComboBox* c) {
  c->addItem(lang::tr("gray.off"), -1);
  c->addItem(lang::tr("gray.levels2"), 2);
  c->addItem(lang::tr("gray.levels4"), 4);
  c->addItem(lang::tr("gray.levels8"), 8);
  c->addItem(lang::tr("gray.levels16"), 16);
  c->addItem("Gray Scale", kGrayScale);
}

inline void show(QComboBox* c, const rs::PrintProfile& p) {
  const int i = c->findData(p.grayScale ? kGrayScale : p.antiAlias > 1 ? p.grayLevels : -1);
  c->setCurrentIndex(i >= 0 ? i : c->findData(16));
}

inline void store(const QComboBox* c, rs::PrintProfile& p) {
  const int d = c->currentData().toInt();
  p.grayScale = d == kGrayScale;
  p.antiAlias = d < 0 ? 1 : 2;
  p.grayLevels = d < 0 ? 0 : d;
}

}  // namespace graylevels
