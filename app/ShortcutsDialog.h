// Editor for the keyboard shortcuts: conflict detection, reset to defaults, JSON import / export.
#pragma once

#include <QDialog>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPushButton>
#include <QString>
#include <QTableWidget>
#include <vector>

struct ShortcutRow {
  QString id, title, group;
  QKeySequence def, cur;
};

class ShortcutsDialog : public QDialog {
  Q_OBJECT
 public:
  ShortcutsDialog(std::vector<ShortcutRow> rows, QWidget* parent = nullptr);
  const std::vector<ShortcutRow>& rows() const { return rows_; }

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
