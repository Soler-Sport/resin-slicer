// Dark graphite theme with a single amber accent (see the design canvas "Resin Slicer UI").
#pragma once

inline const char* kStyleSheet = R"(
* { font-family: "Inter", "Segoe UI", sans-serif; font-size: 13px; color: #d6dbe3; }
QMainWindow, QDialog, QWidget#root { background: #12151a; }
QWidget#panel { background: #161a20; }
QWidget#bar { background: #0d1014; }
QLabel#muted { color: #8791a1; }
QLabel#caption { color: #8791a1; font-size: 11px; letter-spacing: 1px; }
QLabel#value { font-family: "JetBrains Mono", "Consolas", monospace; }
QLabel#card { background: #1d222a; border: 1px solid #2b323d; border-radius: 8px; padding: 10px 12px;
              font-size: 15px; font-weight: 600; color: #f3f5f8; }
QLabel#warn { background: #2a2318; border: 1px solid #5a4423; border-radius: 8px; padding: 10px 12px; color: #f7c277; }
QLabel#ok { color: #4cc38a; }
QPushButton, QToolButton { background: #1d222a; border: 1px solid #2b323d; border-radius: 6px; padding: 6px 12px; }
QPushButton:hover, QToolButton:hover { background: #222833; border-color: #394253; }
QPushButton:disabled, QToolButton:disabled { color: #5d6675; }
QPushButton#primary { background: #f2a33a; border-color: #f2a33a; color: #1a1305; font-weight: 600; }
QPushButton#primary:hover { background: #f7b255; }
QPushButton#primary:disabled { background: #4a3a1f; border-color: #4a3a1f; color: #8a7448; }
QPushButton#danger { color: #e08a8a; border-color: #4a2b2b; background: transparent; }
QToolButton:checked { background: #2a2318; border-color: #f2a33a; color: #f7c277; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { background: #0f1216; border: 1px solid #2b323d; border-radius: 6px;
                                                  padding: 4px 8px; min-height: 22px; selection-background-color: #f2a33a; selection-color: #1a1305; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #f2a33a; }
QComboBox QAbstractItemView { background: #1d222a; border: 1px solid #2b323d; selection-background-color: #222833; }
QListWidget { background: #161a20; border: 0; outline: 0; }
QListWidget::item { padding: 6px 10px; border-left: 2px solid transparent; }
QListWidget::item:selected { background: #222833; border-left: 2px solid #f2a33a; color: #f3f5f8; }
QTabBar#modes { background: #161a20; }
QTabBar#modes::tab { padding: 8px 18px; color: #aab3c0; border-bottom: 2px solid transparent; }
QTabBar#modes::tab:selected { color: #f3f5f8; border-bottom: 2px solid #f2a33a; }
QTabBar#modes::tab:disabled { color: #5d6675; }
QTabWidget::pane { border: 0; border-top: 1px solid #232831; }
QTabBar::tab { padding: 9px 16px; color: #8791a1; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #f3f5f8; border-bottom: 2px solid #f2a33a; }
QProgressBar { background: #232831; border: 0; border-radius: 3px; height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: #f2a33a; border-radius: 3px; }
QSlider::groove:vertical { background: #232831; width: 4px; border-radius: 2px; }
QSlider::sub-page:vertical { background: #232831; border-radius: 2px; }
QSlider::add-page:vertical { background: #f2a33a; border-radius: 2px; }
QSlider::handle:vertical { background: #f3f5f8; border: 3px solid #f2a33a; width: 14px; height: 14px; margin: 0 -9px; border-radius: 10px; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid #394253; border-radius: 4px; background: #0f1216; }
QCheckBox::indicator:checked { background: #f2a33a; border-color: #f2a33a; }
QSplitter::handle { background: #232831; width: 1px; }
QStatusBar { background: #0d1014; border-top: 1px solid #232831; color: #8791a1; }
QStatusBar::item { border: 0; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { width: 0; border: 0; }
QStatusBar QLabel { color: #8791a1; }
QToolTip { background: #1d222a; color: #d6dbe3; border: 1px solid #2b323d; }
)";
