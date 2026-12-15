#pragma once

namespace vcs {

inline constexpr auto workspaceStyle = R"(
    QWidget { background: #202126; color: #f1f2f6; }
    QToolTip { background: #383a43; color: #fff; border: 1px solid #545764; padding: 5px; }
    QPushButton, QToolButton {
        background: #34363e; border: 1px solid #434650;
        border-radius: 9px; padding: 5px 9px; min-height: 18px;
    }
    QToolButton { padding: 2px 6px; }
    QWidget#topBar QToolButton { padding: 5px 10px; }
    QPushButton:hover, QToolButton:hover { background: #40444f; border-color: #626779; }
    QPushButton:pressed, QToolButton:pressed { background: #292c33; }
    QToolButton:checked { background: #2d476a; border-color: #436799; color: #f3f8ff; }
    QPushButton:disabled, QToolButton:disabled { color: #89909e; background: #2a2b31; border-color: #343640; }
    QPushButton#windowAssistant { background: #2960a5; border-color: #407bc5; }
    QPushButton#windowAssistant:hover { background: #356fba; }
    QPushButton#windowAssistant:disabled { background: #2a2b31; border-color: #343640; }
    QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QAbstractItemView {
        background: #191b21; border: 1px solid #373b46; border-radius: 8px;
        selection-background-color: #315b8e; selection-color: #ffffff;
    }
    QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { padding: 4px 7px; min-height: 18px; }
    QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #6aa5ed; }
    QListWidget { padding: 3px; }
    QListWidget::item { padding: 3px 5px; border-radius: 6px; }
    QListWidget#loadedSources::item { padding: 6px; }
    QListWidget::item:hover { background: #282e39; }
    QListWidget::item:selected { background: #315b8e; }
    QTabWidget::pane { border: 1px solid #333641; border-radius: 9px; }
    QTabBar::tab { background: #26282f; border-radius: 7px; padding: 6px 9px; margin: 1px 2px 4px 0; }
    QTabBar::tab:selected { background: #434957; color: white; }
    QMenu { background: #2d3039; border: 1px solid #4d5360; border-radius: 8px; padding: 4px; }
    QMenu::item { border-radius: 5px; padding: 6px 18px; }
    QMenu::item:selected { background: #315b8e; }
    QSlider::groove:horizontal { height: 4px; background: #3b3e48; border-radius: 2px; }
    QSlider::sub-page:horizontal { background: #498de2; border-radius: 2px; }
    QSlider::handle:horizontal { width: 12px; margin: -4px 0; border-radius: 6px; background: #a9d1ff; }
    QScrollBar:vertical { background: transparent; width: 8px; margin: 2px 0; }
    QScrollBar::handle:vertical { background: #535867; min-height: 20px; border-radius: 4px; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QScrollBar:horizontal { background: transparent; height: 8px; margin: 0 2px; }
    QScrollBar::handle:horizontal { background: #535867; min-width: 20px; border-radius: 4px; }
    QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
    QSplitter::handle { background: #2b2d35; }
)";

} // namespace vcs
