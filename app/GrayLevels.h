// The "Сглаживание" choice shared by the slice page and the printer settings window:
// off, 2 / 4 / 8 / 16 gray levels, or every level the file format has.
#pragma once

#include <QComboBox>
#include "Lang.h"
#include <QString>

#include "rs/profile.h"

namespace graylevels {

// Item data: -1 off, N gray levels, 0 all levels of the format.
inline void fill(QComboBox* c) {
  c->addItem(lang::tr("выкл"), -1);
  c->addItem(lang::tr("2 уровня"), 2);
  c->addItem(lang::tr("4 уровня"), 4);
  c->addItem(lang::tr("8 уровней"), 8);
  c->addItem(lang::tr("16 уровней"), 16);
  c->addItem(lang::tr("все уровни формата"), 0);
}

inline void show(QComboBox* c, const rs::PrintProfile& p) {
  const int i = c->findData(p.antiAlias > 1 ? p.grayLevels : -1);
  c->setCurrentIndex(i >= 0 ? i : c->findData(0));
}

inline void store(const QComboBox* c, rs::PrintProfile& p) {
  const int d = c->currentData().toInt();
  p.antiAlias = d < 0 ? 1 : 2;
  p.grayLevels = d < 0 ? 0 : d;
}

}  // namespace graylevels
