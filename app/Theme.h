// Neutral dark theme with a blue accent, laid out like a typical slicer workspace.
#pragma once

inline const char* kStyleSheet = R"(
* { font-family: "Segoe UI", "Inter", sans-serif; font-size: 12px; color: #d0d3d8; }
QMainWindow, QDialog, QWidget#root { background: #1e1e1e; }
QWidget#panel { background: #242424; }
QWidget#bar, QWidget#topbar { background: #181818; }
QWidget#rail { background: #1a1a1a; border-right: 1px solid #2a2a2a; }
QWidget#toolbar { background: #1f1f1f; border-bottom: 1px solid #2a2a2a; }
QWidget#rightPanel { background: #202020; border-left: 1px solid #2a2a2a; }
QWidget#printerBar { background: #181818; border-top: 1px solid #2a2a2a; }
QFrame#floatPanel { background: #262626; border: 1px solid #3a3a3a; border-radius: 6px; }
QWizard#setupCard { background: #262626; border: 1px solid #3a3a3a; border-radius: 6px; }
QFrame#vsep { background: #333333; max-width: 1px; min-width: 1px; }
QFrame#hsep { background: #2e2e2e; max-height: 1px; min-height: 1px; }
QLabel#muted { color: #8a8f98; }
QLabel#caption { color: #8a8f98; font-size: 11px; letter-spacing: 1px; }
QLabel#section { color: #e6e8eb; font-weight: 600; font-size: 12px; }
QLabel#hud { color: #9aa0a8; font-size: 11px; }
QLabel#hudValue { color: #9aa0a8; font-size: 11px; }
QLabel#hudBanner { background: rgba(24, 24, 24, 200); border: 1px solid #3a3a3a; border-radius: 4px; padding: 3px 10px; }
QLabel#value { font-family: "JetBrains Mono", "Consolas", monospace; }
QLabel#card { background: #2a2a2a; border: 1px solid #383838; border-radius: 6px; padding: 10px 12px;
              font-size: 15px; font-weight: 600; color: #f3f5f8; }
QLabel#warn { background: #2a2418; border: 1px solid #5a4423; border-radius: 6px; padding: 10px 12px; color: #f7c277; }
QLabel#ok { color: #4cc38a; }
QPushButton, QToolButton { background: #2b2b2b; border: 1px solid #383838; border-radius: 5px; padding: 5px 12px; }
QPushButton:hover, QToolButton:hover { background: #333333; border-color: #4a4a4a; }
QPushButton:disabled, QToolButton:disabled { color: #5d6168; }
QPushButton#primary { background: #1a8cff; border-color: #1a8cff; color: #ffffff; font-weight: 600; }
QPushButton#primary:hover { background: #3aa0ff; border-color: #3aa0ff; }
QPushButton#primary:disabled { background: #1c3550; border-color: #1c3550; color: #6b86a3; }
QPushButton#danger { color: #e08a8a; border-color: #4a2b2b; background: transparent; }
QToolButton:checked { background: #1a8cff; border-color: #1a8cff; color: #ffffff; }
QToolButton#railBtn { background: transparent; border: 0; border-radius: 6px; padding: 0; }
QToolButton#railBtn:hover { background: #2c2c2c; }
QToolButton#railBtn:checked { background: #1a8cff; }
QToolButton#railBolt { background: #1a8cff; border: 0; border-radius: 6px; padding: 0; }
QToolButton#railBolt:hover { background: #3aa0ff; }
QToolButton#tbBtn { background: transparent; border: 0; border-radius: 4px; padding: 4px 6px; font-size: 11px; color: #c4c8ce; }
QToolButton#tbBtn:hover { background: #2a2a2a; }
QToolButton#tbBtn:disabled { color: #5d6168; }
QToolButton#tbBtn::menu-indicator { image: none; }
QToolButton#segtab { background: transparent; border: 0; border-bottom: 2px solid #2a2a2a; border-radius: 0; padding: 4px 1px; color: #8a8f98; font-size: 11px; }
QToolButton#segtab:hover { color: #d0d3d8; }
QToolButton#segtab:checked { color: #f3f5f8; border-bottom: 2px solid #1a8cff; }
QToolButton#chip { background: #262626; border: 1px solid #383838; border-radius: 10px; padding: 3px 4px; color: #b4b8be; }
QToolButton#chip:hover { border-color: #4a4a4a; color: #ffffff; }
QToolButton#chip:checked { background: #1d2a38; border-color: #1a8cff; color: #ffffff; }
QToolButton#star { background: transparent; border: 0; padding: 2px 4px; color: #e8b84a; font-size: 15px; }
QToolButton#star:hover { color: #ffd36b; }
QToolButton#iconBtn { background: transparent; border: 0; border-radius: 4px; padding: 3px; }
QToolButton#iconBtn:hover { background: #2c2c2c; }
QToolButton#iconBtn:checked { background: #1a8cff; }
QToolButton#rowBtn { background: transparent; border: 0; border-radius: 4px; padding: 3px; }
QToolButton#rowBtn:hover { background: rgba(255, 255, 255, 46); }
QToolButton#winBtn, QToolButton#winClose { background: transparent; border: 0; border-radius: 0; padding: 0; }
QToolButton#winBtn:hover { background: #2c2c2c; }
QToolButton#winClose:hover { background: #c42b1c; }
QToolButton#viewBtn { background: rgba(24, 24, 24, 190); border: 1px solid #3a3a3a; border-radius: 4px; padding: 3px; }
QToolButton#viewBtn:hover { background: rgba(50, 50, 50, 220); }
QToolButton#viewBtn:checked { background: #1a8cff; border-color: #1a8cff; }
QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { background: #181818; border: 1px solid #383838; border-radius: 4px;
                                                  padding: 3px 8px; min-height: 20px; selection-background-color: #1a8cff; selection-color: #ffffff; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #1a8cff; }
QComboBox QAbstractItemView { background: #2a2a2a; border: 1px solid #383838; selection-background-color: #1a8cff; }
QListWidget { background: transparent; border: 0; outline: 0; }
QListWidget::item { padding: 5px 10px; border: 0; }
QListWidget::item:hover { background: #2a2a2a; }
QListWidget::item:selected { background: #1a8cff; color: #ffffff; }
QListWidget#bigList, QTreeWidget#bigTree { background: #2c2c2e; border: 1px solid #4d4d52; border-radius: 8px; padding: 6px;
                                           outline: 0; font-size: 14px; color: #eceef1; }
QListWidget#bigList::item { background: #3a3a3e; border: 1px solid #55555b; border-radius: 8px; margin: 6px; padding: 10px; color: #eceef1; }
QListWidget#bigList::item:hover { background: #46464b; border-color: #7a7a82; }
QListWidget#bigList::item:selected { background: #1a8cff; border-color: #7cc0ff; color: #ffffff; }
QTreeWidget#bigTree::item { padding: 9px 8px; border-radius: 5px; color: #eceef1; }
QTreeWidget#bigTree::item:hover { background: #3c3c40; }
QTreeWidget#bigTree::item:selected { background: #1a8cff; color: #ffffff; }
QTreeWidget#bigTree::item:selected:!has-children { border-top-left-radius: 0; border-bottom-left-radius: 0; }
QTreeWidget#bigTree::branch:selected { background: #1a8cff; border-top-left-radius: 5px; border-bottom-left-radius: 5px; }
QLabel#bigTitle { font-size: 15px; font-weight: 600; color: #ffffff; }
QLineEdit#bigSearch { font-size: 14px; min-height: 28px; background: #2c2c2e; border: 1px solid #55555b; }
QTabBar#modes { background: transparent; }
QTabBar#modes::tab { padding: 8px 26px; color: #b4b8be; border: 0; border-top: 2px solid transparent; }
QTabBar#modes::tab:selected { color: #ffffff; background: #2c2c2c; border-top: 2px solid #1a8cff; }
QTabBar#modes::tab:hover:!selected { color: #ffffff; }
QTabBar#modes::tab:disabled { color: #5d6168; }
QTabBar#printers { background: transparent; }
QTabBar#printers::tab { padding: 5px 14px; margin: 3px 2px; color: #aab0b8; border: 1px solid transparent; border-radius: 3px; }
QTabBar#printers::tab:selected { color: #ffffff; border: 1px solid #1a8cff; }
QTabBar#printers::tab:hover:!selected { color: #ffffff; background: #262626; }
QTabWidget::pane { border: 0; border-top: 1px solid #2a2a2a; }
QTabBar::tab { padding: 9px 16px; color: #8a8f98; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #f3f5f8; border-bottom: 2px solid #1a8cff; }
QProgressBar { background: #2c2c2c; border: 0; border-radius: 3px; height: 6px; text-align: center; color: transparent; }
QProgressBar::chunk { background: #1a8cff; border-radius: 3px; }
QProgressBar#bigProgress { background: #2c2c2c; border: 1px solid #383838; border-radius: 5px; color: #ffffff;
                           font-weight: 600; min-height: 20px; max-height: 20px; text-align: center; }
QProgressBar#bigProgress::chunk { background: #1a8cff; border-radius: 4px; }
QSlider::groove:vertical { background: #2c2c2c; width: 4px; border-radius: 2px; }
QSlider::sub-page:vertical { background: #2c2c2c; border-radius: 2px; }
QSlider::add-page:vertical { background: #1a8cff; border-radius: 2px; }
QSlider::handle:vertical { background: #f3f5f8; border: 3px solid #1a8cff; width: 14px; height: 14px; margin: 0 -9px; border-radius: 10px; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 15px; height: 15px; border: 1px solid #4a4a4a; border-radius: 3px; background: #181818; }
QCheckBox::indicator:checked { background: #1a8cff; border-color: #1a8cff; }
QListView::indicator { width: 16px; height: 16px; border: 1px solid #55555b; border-radius: 3px; background: #181818; }
QListView::indicator:checked { background: #1a8cff; border-color: #1a8cff; }
QListView::indicator:unchecked:selected { background: rgba(255, 255, 255, 45); border-color: #ffffff; }
QToolButton#iconBtn::menu-indicator, QToolButton#rowBtn::menu-indicator { image: none; }
QGroupBox { border: 1px solid #333333; border-radius: 6px; margin-top: 6px; padding: 8px; }
QPushButton#menuBtn::menu-indicator { image: none; width: 0; }
QToolButton#iconBtn::menu-indicator { image: none; width: 0; }
QWidget#dlgStrip { background: #181818; border-bottom: 1px solid #2a2a2a; }
QWidget#dlgFoot { background: #181818; border-top: 1px solid #2a2a2a; }
QListWidget#sideNav { background: #181818; border-right: 1px solid #2a2a2a; padding: 6px 0; }
QListWidget#sideNav::item { padding: 8px 14px; color: #aab0b8; border-left: 2px solid transparent; }
QListWidget#sideNav::item:hover { background: #222222; color: #f3f5f8; }
QListWidget#sideNav::item:selected { background: #262626; color: #f3f5f8; font-weight: 600; border-left: 2px solid #1a8cff; }
QLabel#fieldLabel { color: #8a8f98; font-size: 11px; padding-top: 6px; }
QWidget#paramHint { background: #1f2226; border: 1px solid #3a3f46; border-radius: 8px; }
QLabel#paramHintTitle { color: #e6e8eb; font-weight: 600; }
QLabel#paramHintText { color: #aab0b8; }
QLabel#infoBox { background: #1a1d21; border: 1px solid #2f3338; border-radius: 6px; padding: 10px 12px; color: #aab0b8; }
QSplitter::handle { background: #2a2a2a; width: 1px; }
QStatusBar { background: #181818; border-top: 1px solid #2a2a2a; color: #8a8f98; }
QStatusBar::item { border: 0; }
QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { width: 0; border: 0; }
QStatusBar QLabel { color: #8a8f98; font-size: 11px; }
QMenuBar { background: #181818; border-bottom: 1px solid #2a2a2a; }
QMenuBar::item { padding: 6px 12px; background: transparent; }
QMenuBar::item:selected { background: #2c2c2c; }
QMenu { background: #262626; border: 1px solid #3a3a3a; padding: 4px; }
QMenu::item { padding: 6px 28px 6px 16px; border-radius: 4px; }
QMenu::item:selected { background: #1a8cff; color: #ffffff; }
QMenu::item:disabled { color: #5d6168; }
QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 8px; }
QTableWidget { background: #202020; border: 1px solid #383838; }
QHeaderView::section { background: #181818; color: #8a8f98; border: 0; padding: 6px 8px; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar::handle:vertical { background: #3a3a3a; border-radius: 4px; min-height: 24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
QToolTip { background: #2a2a2a; color: #d0d3d8; border: 1px solid #3a3a3a; }
)";
