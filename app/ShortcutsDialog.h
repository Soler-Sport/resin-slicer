// Editor for the keyboard shortcuts: conflict detection, reset to defaults, JSON import / export.
#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QString>
#include <QTableWidget>
#include <vector>

// The extra mouse buttons as keys, so that a shortcut may be one of them (with modifiers): Back and Forward stand for
// the side buttons, Launch0.. for the further ones. 0 for the other buttons.
inline int mouseKey(Qt::MouseButton b) {
  if (b == Qt::BackButton) return Qt::Key_Back;
  if (b == Qt::ForwardButton) return Qt::Key_Forward;
  if (b >= Qt::ExtraButton3 && b <= Qt::ExtraButton12) {
    int n = 0;
    for (unsigned v = b; v > Qt::ExtraButton3; v >>= 1) ++n;
    return Qt::Key_Launch0 + n;
  }
  return 0;
}
// The shortcut a mouse press stands for (empty for the plain buttons).
inline QKeySequence mouseShortcut(const QMouseEvent* e) {
  const int k = mouseKey(e->button());
  return k ? QKeySequence(QKeyCombination(e->modifiers() & ~Qt::KeypadModifier, static_cast<Qt::Key>(k))) : QKeySequence();
}

struct ShortcutRow {
  QString id, title, group;
  QKeySequence def, cur;
};

class ShortcutsDialog : public QDialog {
  Q_OBJECT
 public:
  ShortcutsDialog(std::vector<ShortcutRow> rows, QWidget* parent = nullptr);
  const std::vector<ShortcutRow>& rows() const { return rows_; }

 protected:
  bool eventFilter(QObject* o, QEvent* e) override;  // a side button of the mouse pressed on a field: that is the shortcut

 private:
  void recheck();
  void resetAll();
  void exportJson();
  void importJson();

  std::vector<ShortcutRow> rows_;
  std::vector<QKeySequenceEdit*> edits_;
  QTableWidget* table_;
  QLabel* status_;
  QPushButton* ok_;
};
