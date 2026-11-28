#pragma once
#include <QString>

namespace app::style {
inline QString sheet() {
    return QStringLiteral(R"QSS(
QMainWindow, QDialog { background: #f2f5fa; }
QWidget { color: #1f2937; font-size: 13px; }
QWidget#Sidebar { background: #ffffff; border-right: 1px solid #e3e9f2; }
QLabel#Brand { font-size: 18px; font-weight: 700; color: #172554; }
QLabel#BrandSub { font-size: 11px; color: #7c8799; }
QLabel#PageTitle { font-size: 22px; font-weight: 700; color: #111827; }
QLabel#PageSub { font-size: 12px; color: #6b7280; }
QFrame#Card { background: #ffffff; border: 1px solid #e3e9f2; border-radius: 12px; }
QLabel#CardTitle { font-size: 12px; color: #6b7280; font-weight: 600; }
QLabel#AccountName { font-size: 17px; font-weight: 700; color: #111827; }
QLabel#AccountMeta { font-size: 12px; color: #6b7280; }
QLabel#StatusTitle { font-size: 20px; font-weight: 700; color: #111827; }
QLabel#StatusHint { font-size: 12px; color: #6b7280; }
QLabel#Muted { font-size: 12px; color: #6b7280; }
QLabel#ErrorText { font-size: 12px; color: #b91c1c; }
QLabel#Chip { background: #eef4ff; color: #1d4ed8; border-radius: 9px; padding: 2px 9px;
              font-size: 11px; font-weight: 600; }
QPushButton { background: #ffffff; border: 1px solid #d7dfec; border-radius: 8px;
              padding: 7px 14px; color: #263244; }
QPushButton:hover { background: #f5f8ff; border-color: #b9c8e4; }
QPushButton:pressed { background: #eaf0fb; }
QPushButton:disabled { color: #9aa4b5; background: #f7f9fc; border-color: #e5ebf4; }
QPushButton#Primary { background: #2f6bff; border: 1px solid #2f6bff; color: #ffffff;
                      font-weight: 600; padding: 9px 20px; }
QPushButton#Primary:hover { background: #2559db; border-color: #2559db; }
QPushButton#Primary:disabled { background: #a9bdf0; border-color: #a9bdf0; color: #f4f7ff; }
QPushButton#Danger { color: #b91c1c; border-color: #f0c6c6; }
QPushButton#Danger:hover { background: #fdf2f2; border-color: #e6a8a8; }
QPushButton#NavButton { text-align: left; border: none; background: transparent;
                        padding: 10px 12px; border-radius: 8px; color: #46536a;
                        font-size: 13px; }
QPushButton#NavButton:hover { background: #f3f6fc; }
QPushButton#NavButton:checked { background: #e9f0ff; color: #1d4ed8; font-weight: 600; }
QPushButton#Link { border: none; background: transparent; color: #2f6bff; padding: 0; }
QPushButton#Link:hover { text-decoration: underline; }
/* 渠道标签（添加账号对话框内的官服/B服切换） */
QPushButton#TabButton { border: none; border-bottom: 2px solid transparent;
                        background: transparent; padding: 8px 20px 9px 20px;
                        color: #5b6577; font-size: 14px; font-weight: 500; }
QPushButton#TabButton:hover { color: #1f2937; }
QPushButton#TabButton:checked { color: #1d4ed8; font-weight: 600;
                                border-bottom: 2px solid #2f6bff; }
QLineEdit { background: #ffffff; border: 1px solid #d7dfec; border-radius: 8px;
            padding: 7px 10px; selection-background-color: #2f6bff; }
QLineEdit:focus { border-color: #2f6bff; }
QLineEdit:disabled { background: #f7f9fc; color: #8a94a6; }
QPlainTextEdit { background: #fbfcfe; border: 1px solid #e8edf5; border-radius: 8px;
                 padding: 6px; font-family: "Consolas", "Microsoft YaHei UI"; font-size: 12px;
                 color: #38445a; }
QTableWidget { background: #ffffff; border: 1px solid #e3e9f2; border-radius: 10px;
               gridline-color: #eef2f8; selection-background-color: #e9f0ff;
               selection-color: #1f2937; }
QTableWidget::item { padding: 8px 6px; }
QHeaderView::section { background: #f7f9fd; color: #6b7280; border: none;
                       border-bottom: 1px solid #e3e9f2; padding: 8px 6px;
                       font-weight: 600; font-size: 12px; }
QCheckBox { spacing: 8px; }
QCheckBox::indicator { width: 16px; height: 16px; border: 1px solid #c6d1e2; border-radius: 4px;
                       background: #ffffff; }
QCheckBox::indicator:checked { background: #2f6bff; border-color: #2f6bff; }
QCheckBox:disabled { color: #8a94a6; }
QToolTip { background: #1f2937; color: #ffffff; border: none; padding: 5px; }
)QSS");
}
} // namespace app::style
