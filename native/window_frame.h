#pragma once
#include <QColor>
#include <QJsonObject>
#include <QQuickWindow>
#include <windows.h>
#include <dwmapi.h>

inline void applyWindowFrame(QQuickWindow *window, const QJsonObject &appearance, bool darkMode) {
    if (!window) return;
    const auto look = appearance.value("nativeLook").toObject();
    const QColor edge(look.value("windowEdge").toString(darkMode ? "#3a3a3a" : "#d9d9d9"));
    const COLORREF border = RGB(edge.red(), edge.green(), edge.blue());
    const BOOL dark = darkMode;
    const auto corner = look.value("rounded").toBool(true) ? DWMWCP_ROUND : DWMWCP_DONOTROUND;
    const auto handle = reinterpret_cast<HWND>(window->winId());
    DwmSetWindowAttribute(handle, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(handle, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(handle, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}
