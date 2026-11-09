// Number fields take both "." and "," as the decimal separator: the key is turned into the separator of the field's
// locale (a comma in Russian, a dot in English) before the field sees it, so "0.05" can be typed whatever the system
// language is. Installed once on the application (main), it covers every QDoubleSpinBox of every window.
#pragma once

#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLocale>
#include <QObject>

class DecimalKeys : public QObject {
 public:
  using QObject::QObject;

  // The number field a key event is for: the spin box itself or its inner line edit.
  static QDoubleSpinBox* field(QObject* o) {
    if (auto* s = qobject_cast<QDoubleSpinBox*>(o)) return s;
    return o ? qobject_cast<QDoubleSpinBox*>(o->parent()) : nullptr;
  }

  bool eventFilter(QObject* o, QEvent* e) override {
    if (e->type() != QEvent::KeyPress) return false;
    auto* k = static_cast<QKeyEvent*>(e);
    const QString text = k->text();
    if (text != "." && text != ",") return false;
    QDoubleSpinBox* s = field(o);
    if (!s || s->decimals() == 0) return false;
    const QString point = s->locale().decimalPoint();
    if (text == point) return false;
    QKeyEvent swapped(QEvent::KeyPress, k->key(), k->modifiers(), point, k->isAutoRepeat(), k->count());
    QApplication::sendEvent(o, &swapped);
    return true;
  }
};
