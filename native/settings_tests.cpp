#include "settings_ui.h"
#include "desktop_ui.h"
#include "application_mode.h"
#include "shell_menu.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QGuiApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QQuickWindow>
#include <QQuickItem>
#include <QImage>
#include <QTimer>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <windows.h>
#include <dwmapi.h>
#include <iostream>
#include <stdexcept>
#include <algorithm>

static void require(bool value, const char *message) {
    if (!value) throw std::runtime_error(message);
}
struct MenuRegistrySandbox {
    HKEY key = nullptr;
    std::wstring path;
    MenuRegistrySandbox() {
        path = L"Software\\LifeiMenuSettingsTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        require(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr) == ERROR_SUCCESS,
                "create isolated settings registry");
        if (RegOverridePredefKey(HKEY_CURRENT_USER, key) != ERROR_SUCCESS) {
            RegCloseKey(key); key = nullptr; RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
            throw std::runtime_error("redirect settings registry");
        }
    }
    ~MenuRegistrySandbox() {
        if (!key) return;
        const bool restored = RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) == ERROR_SUCCESS;
        RegCloseKey(key);
        if (restored) RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    }
};
static void requireFonts(QQuickItem *item, const QString &family, int &checked) {
    const QStringList names{"settingsWindowTitle", "settingsHeading", "openToolLabel", "installMenu", "shortcutPrompt", "shortcutKeyText"};
    if (names.contains(item->objectName())) {
        const auto font = item->property("font").value<QFont>();
        require(font.family() == family && QFontInfo(font).family().compare(family, Qt::CaseInsensitive) == 0,
                "settings text uses the loaded host font without fallback");
        ++checked;
    }
    for (auto *child : item->childItems()) requireFonts(child, family, checked);
}
static void requireMetrics(QQuickItem *item, int body, int caption, int display) {
    const auto name = item->objectName();
    const auto font = item->property("font").value<QFont>();
    if (name == "settingsWindowTitle" || name == "shortcutPlaceholder" || name == "shortcutKeyText")
        require(font.pixelSize() == caption, "official caption and keycap sizes");
    if (name == "openToolLabel" || name == "installMenu" || name == "shortcutPrompt" || name == "actionButtonLabel")
        require(font.pixelSize() == body && font.weight() == QFont::Normal, "official body and recording prompt sizes and weight");
    if (name == "settingsHeading")
        require(font.pixelSize() == display && font.weight() == QFont::Bold, "official display size and weight");
    if (name == "shortcutKeyText") require(font.weight() == QFont::Bold, "official shortcut key weight");
    for (auto *child : item->childItems()) requireMetrics(child, body, caption, display);
}
static void requireCaps(QQuickItem *item) {
    if (item->objectName() == "shortcutKeyCap")
        require(item->property("color").value<QColor>().alpha() == 0, "official shortcut caps have no fill");
    if (item->objectName() == "shortcutKeyText")
        require(item->property("color").value<QColor>() == QColor("#b0aba3"), "tactile cap ink when host omits faint token");
    for (auto *child : item->childItems()) requireCaps(child);
}
static int requireAllTextFonts(QQuickItem *item, const QString &family) {
    int checked = 0;
    const auto value = item->property("font");
    if (value.isValid()) {
        const auto font = value.value<QFont>();
        if (font.family() != "Segoe Fluent Icons" && font.family() != "Segoe MDL2 Assets") {
            require(font.family().compare(family, Qt::CaseInsensitive) == 0
                && QFontInfo(font).family().compare(family, Qt::CaseInsensitive) == 0, "all text controls resolve the same official font");
            ++checked;
        }
    }
    for (auto *child : item->childItems()) checked += requireAllTextFonts(child, family);
    return checked;
}
static bool waitForPreview(QGuiApplication &app, QQuickWindow *viewer) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!viewer->property("imageReady").toBool() && elapsed.elapsed() < 4000) {
        QEventLoop frame;
        QTimer::singleShot(20, &frame, &QEventLoop::quit);
        frame.exec();
        app.processEvents();
    }
    return viewer->property("imageReady").toBool();
}
static QQuickItem *findVisual(QQuickItem *item, const QString &name) {
    if (item->objectName() == name) return item;
    for (auto *child : item->childItems()) if (auto *found = findVisual(child, name)) return found;
    return nullptr;
}
static void requireMenuBounds(QQuickItem *item, QQuickItem *preview) {
    if (item->objectName().startsWith("menuItem-") || item->objectName().startsWith("menuDrag-")) {
        const auto point = item->mapToItem(preview, QPointF());
        require(point.x() >= 0 && point.x() + item->width() <= preview->width(), "menu editor stays inside narrow preview");
    }
    for (auto *child : item->childItems()) requireMenuBounds(child, preview);
}
static void requireControlSurfaces(QQuickWindow *window) {
    const auto image = window->grabWindow();
    require(!image.isNull(), "main controls render for contrast check");
    const auto page = window->color();
    for (const auto *name : {"addImages", "clearImages", "startProcessing", "compressionMode", "outputFormat", "outputQuality", "outputFolder"}) {
        const auto *control = window->findChild<QQuickItem *>(name);
        require(control, "main control exists for rendered contrast check");
        if (!control->isVisible()) {
            require(control->objectName() == "compressionMode" || control->objectName() == "outputFormat", "only inactive page controls are hidden");
            continue;
        }
        int difference = 0;
        // A disabled official field can share the page fill; its edge must still read.
        // Sample only the empty upper rim, so text cannot make an absent surface pass.
        for (int dy = 0; dy <= 4; ++dy) {
            const auto point = control->mapToScene(QPointF(12, dy));
            const int x = qRound(point.x() * image.width() / window->width());
            const int y = qRound(point.y() * image.height() / window->height());
            require(image.rect().contains(x, y), "main controls remain within window");
            const auto face = image.pixelColor(x, y);
            difference = std::max(difference, qAbs(face.red() - page.red()) + qAbs(face.green() - page.green()) + qAbs(face.blue() - page.blue()));
        }
        require(difference > 8, "enabled and disabled controls have a visible surface or boundary distinct from the page");
    }
}
static int windowTest(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    MenuRegistrySandbox sandbox;
    QTemporaryDir temp;
    const auto host = qEnvironmentVariable("WS_QT_DIR", QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Programs/WinShun"));
    const auto fontId = QFontDatabase::addApplicationFont(QDir(host).filePath("fonts/AlibabaPuHuiTi-3-55-Regular.ttf"));
    const auto bundled = QFontDatabase::applicationFontFamilies(fontId);
    const auto hostFont = bundled.isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont).family() : bundled.first();
    if (fontId >= 0) QFontDatabase::removeApplicationFont(fontId);
    std::cout << "Host font: " << hostFont.toStdString() << '\n';
    SettingsController settings(temp.path(), QString::fromLocal8Bit(argv[2]));
    const QJsonObject dark{{"theme", "dark"}, {"uiStyle", "tactile"}, {"uiSize", "standard"},
        {"resolvedUiFont", hostFont},
        {"nativeLook", QJsonObject{{"page", "#2a2a2d"}, {"text", "#f3f1ed"}, {"subtext", "#c9c4bc"},
            {"control", "#55555b"}, {"controlHover", "#55555b"}, {"controlBorder", "#66000000"}, {"inputFocused", "#202022"},
            {"accent", "#ffa36b"}, {"divider", "#42000000"}, {"menuBackground", "#3b3b3f"}, {"menuHover", "#55555b"}, {"menuEdge", "#47000000"},
            {"windowEdge", "#6a6a6a"}, {"controlRadius", 6}, {"style", "tactile"}}}};
    settings.applyAppearance(dark);
    settings.setHotkeysSupported(true);
    QString error;
    if (!settings.show(&error)) { std::cerr << error.toStdString() << '\n'; return 1; }
    if (argc > 3 && QString::fromLocal8Bit(argv[3]) == "--both-interactive") {
        DesktopController desktop(nullptr, temp.filePath("desktop"), QString::fromLocal8Bit(argv[2]));
        desktop.applyAppearance(dark);
        if (!desktop.load(&error)) { std::cerr << error.toStdString() << '\n'; return 1; }
        QObject::connect(settings.window(), &QWindow::visibleChanged, &app, [&](bool visible) {
            if (!visible && !desktop.window()->isVisible()) app.quit();
        });
        QObject::connect(&desktop, &DesktopController::closed, &app, [&] { if (!settings.window()->isVisible()) app.quit(); });
        return app.exec();
    }
    if (argc > 3 && QString::fromLocal8Bit(argv[3]) == "--interactive") {
        QObject::connect(settings.window(), &QWindow::visibleChanged, &app, [&](bool visible) { if (!visible) app.quit(); });
        return app.exec();
    }
    int code = 1;
    QTimer::singleShot(150, &app, [&] {
        try {
            auto *window = settings.window();
            const auto handle = reinterpret_cast<HWND>(window->winId());
            require(window->flags().testFlag(Qt::FramelessWindowHint), "use custom title bar");
            require(QMetaObject::invokeMethod(window, "toggleMaximized"), "maximize title action");
            app.processEvents();
            require(IsZoomed(handle) && window->isVisible(), "maximize button");
            require(QMetaObject::invokeMethod(window, "toggleMaximized"), "restore title action");
            app.processEvents();
            require(!IsZoomed(handle) && window->isVisible(), "restore keeps window open");
            window->resize(600, 480);
            settings.beginRecording();
            settings.recordKey(Qt::Key_PageDown, int(Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier));
            app.processEvents();
            require(QFontInfo(QGuiApplication::font()).family() == hostFont, "application font resolves the host family");
            int checked = 0;
            requireFonts(window->contentItem(), hostFont, checked);
            require(checked >= 10, "check title, heading, body, button, prompt and shortcut keycaps");
            requireMetrics(window->contentItem(), 16, 14, 28);
            requireCaps(window->contentItem());
            const auto *recorder = window->findChild<QQuickItem *>("shortcutRecorder");
            const auto *caps = window->findChild<QQuickItem *>("shortcutCaps");
            require(recorder && caps, "shortcut controls");
            const auto capLeft = caps->mapToItem(recorder, QPointF()).x();
            require(capLeft >= 0 && capLeft + caps->width() <= recorder->width(), "long shortcut remains inside recorder");
            require(recorder->mapToScene({0, 0}).x() + recorder->width() <= window->width() - 24, "narrow window keeps shortcut inside content");
            settings.clearShortcut();
            window->resize(720, 540);
            const QStringList sizes{"dense", "compact", "standard", "roomy"};
            for (const auto &theme : {QStringLiteral("dark"), QStringLiteral("light")}) {
                for (int index = 0; index < sizes.size(); ++index) {
                    auto appearance = dark;
                    appearance.insert("theme", theme);
                    appearance.insert("uiSize", sizes[index]);
                    settings.applyAppearance(appearance);
                    settings.beginRecording();
                    // Layout changes are polished on the next Quick frame.
                    QEventLoop layoutFrame;
                    QTimer::singleShot(40, &layoutFrame, &QEventLoop::quit);
                    layoutFrame.exec();
                    const auto step = index < 2 ? 0 : index - 1;
                    requireMetrics(window->contentItem(), 14 + 2 * step, 12 + 2 * step, 24 + 4 * step);
                    require(recorder->height() == 32 + 4 * step, "official recorder height across densities");
                    window->resize(600, 480);
                    QEventLoop narrowFrame;
                    QTimer::singleShot(40, &narrowFrame, &QEventLoop::quit);
                    narrowFrame.exec();
                    auto *preview = window->findChild<QQuickItem *>("menuPreview");
                    require(preview && preview->mapToScene({0, 0}).x() + preview->width() <= window->width() - 24, "menu preview width at minimum window size");
                    requireMenuBounds(preview, preview);
                    settings.cancelRecording();
                }
            }
            settings.applyAppearance(dark);
            window->resize(720, 700);
            auto *menuDrag = window->findChild<QQuickItem *>("menuDragList");
            require(menuDrag, "drag menu list");
            const auto rowHeight = menuDrag->property("rowHeight").toReal();
            const auto submenuY = menuDrag->property("submenuY").toReal();
            const auto originalMenu = settings.menuItems();
            require(QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 2), Q_ARG(QVariant, submenuY + 2 * rowHeight + 10)), "begin drag from last row");
            require(QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, submenuY + 10), Q_ARG(QVariant, 2)), "move drag to first row");
            require(menuDrag->property("dragging").toBool() && settings.menuItems() == originalMenu, "drag preview keeps underlying delegates and draft stable until release");
            require(QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, 10), Q_ARG(QVariant, submenuY + 10)), "drop at first row");
            require(settings.menuItems().first().toMap().value("id") == "03-open", "nonadjacent drag commits new order");
            const auto draggedMenu = settings.menuItems();
            for (int cancellation = 0; cancellation < 3; ++cancellation) {
                QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 0), Q_ARG(QVariant, submenuY + 10));
                QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, submenuY + 2 * rowHeight + 10), Q_ARG(QVariant, 2));
                if (cancellation == 0) QMetaObject::invokeMethod(window, "cancelMenuDrag");
                else if (cancellation == 1) QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, -10), Q_ARG(QVariant, submenuY + 2 * rowHeight));
                else {
                    QMetaObject::invokeMethod(menuDrag, "cancelDrag");
                    QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 0), Q_ARG(QVariant, submenuY + 10));
                    QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, submenuY + 11), Q_ARG(QVariant, 10));
                    require(!menuDrag->property("dragging").toBool(), "click or small movement is not a drag");
                    QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, 10), Q_ARG(QVariant, submenuY + 11));
                }
                require(!menuDrag->property("dragging").toBool() && settings.menuItems() == draggedMenu, "cancel or outside drop preserves order");
            }
            for (int target = 1; target <= 2; ++target) {
                QMetaObject::invokeMethod(menuDrag, "keyboardMove", Q_ARG(QVariant, QStringLiteral("03-open")), Q_ARG(QVariant, 1));
                QEventLoop focusFrame;
                QTimer::singleShot(40, &focusFrame, &QEventLoop::quit);
                focusFrame.exec();
                require(settings.menuItems()[target].toMap().value("id") == "03-open", "repeated keyboard movement reaches next target");
                require(window->activeFocusItem() && window->activeFocusItem()->objectName() == "menuDrag-03-open", "model rebuilding restores the moved handle's focus");
            }
            settings.resetMenuItems();
            const auto convertY = menuDrag->property("convertY").toReal();
            QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 4), Q_ARG(QVariant, convertY + rowHeight + 10));
            QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, convertY + 10), Q_ARG(QVariant, 2));
            QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, 10), Q_ARG(QVariant, convertY + 10));
            require(settings.menuItems()[3].toMap().value("id") == "04-convert", "reorder within conversion submenu");
            settings.resetMenuItems();
            const auto topY = menuDrag->property("topY").toReal();
            QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 0), Q_ARG(QVariant, submenuY + 10));
            QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, topY + 10), Q_ARG(QVariant, 2));
            require(window->findChild<QQuickItem *>("menuDragGhost")->x() == 0, "promoted drag preview aligns with top level");
            require(settings.menuItems().first().toMap().value("placement") == "submenu", "cross-level preview does not commit early");
            QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, 10), Q_ARG(QVariant, topY + 10));
            require(settings.menuItems().first().toMap().value("placement") == "top", "drag promotes item to top level");
            QMetaObject::invokeMethod(menuDrag, "beginDrag", Q_ARG(QVariant, 0), Q_ARG(QVariant, topY + 10));
            const auto mergedY = menuDrag->property("submenuY").toReal() + 5;
            QMetaObject::invokeMethod(menuDrag, "updateDrag", Q_ARG(QVariant, mergedY), Q_ARG(QVariant, 2));
            require(window->findChild<QQuickItem *>("menuDragGhost")->x() == menuDrag->property("submenuIndent").toReal(), "merged drag preview follows submenu indentation");
            QMetaObject::invokeMethod(menuDrag, "finishDrag", Q_ARG(QVariant, 10), Q_ARG(QVariant, mergedY));
            require(settings.menuItems() == originalMenu, "drag merges back and restores original selection and order");
            QMetaObject::invokeMethod(menuDrag, "keyboardPlace", Q_ARG(QVariant, QStringLiteral("01-lossless")), Q_ARG(QVariant, QStringLiteral("top")));
            QMetaObject::invokeMethod(menuDrag, "keyboardPlace", Q_ARG(QVariant, QStringLiteral("02-lossy")), Q_ARG(QVariant, QStringLiteral("top")));
            require(settings.menuItems()[0].toMap().value("placement") == "top" && settings.menuItems()[1].toMap().value("placement") == "top",
                    "keyboard placement promotes items to top level");
            QEventLoop promotedFrame;
            QTimer::singleShot(40, &promotedFrame, &QEventLoop::quit);
            promotedFrame.exec();
            const auto *topHandle = findVisual(window->contentItem(), "menuDrag-01-lossless");
            const auto *subHandle = findVisual(window->contentItem(), "menuDrag-02-jpeg");
            const auto *topKeep = findVisual(window->contentItem(), "menuItem-01-lossless");
            const auto *subKeep = findVisual(window->contentItem(), "menuItem-02-jpeg");
            const auto *topBox = topKeep ? topKeep->property("indicator").value<QQuickItem *>() : nullptr;
            const auto *subBox = subKeep ? subKeep->property("indicator").value<QQuickItem *>() : nullptr;
            require(topHandle && subHandle && topBox && subBox, "mixed menu handles and checkboxes");
            require(subHandle->mapToItem(menuDrag, QPointF()).x() - topHandle->mapToItem(menuDrag, QPointF()).x() == 24, "submenu handles indent by 24 logical pixels");
            require(topBox->mapToItem(menuDrag, QPointF()).x() == subBox->mapToItem(menuDrag, QPointF()).x(), "menu checkboxes keep one right aligned column");
            for (const auto &placement : {QStringLiteral("top"), QStringLiteral("submenu")}) {
                if (placement == "submenu") settings.resetMenuItems();
                const auto beforePlacement = settings.menuItems();
                QMetaObject::invokeMethod(menuDrag, "focusHandle", Q_ARG(QVariant, QStringLiteral("01-lossless")));
                QMetaObject::invokeMethod(menuDrag, "keyboardPlace", Q_ARG(QVariant, QStringLiteral("01-lossless")), Q_ARG(QVariant, placement));
                QEventLoop placementFrame;
                QTimer::singleShot(40, &placementFrame, &QEventLoop::quit);
                placementFrame.exec();
                require(settings.menuItems() == beforePlacement, "placement shortcut within current level preserves order");
                require(window->activeFocusItem() && window->activeFocusItem()->objectName() == "menuDrag-01-lossless",
                        "placement shortcut within current level retains handle focus");
            }
            auto *button = window->findChild<QQuickItem *>("refreshMenu");
            require(button && button->property("bare").toBool(), "flat official button rests without a surface");
            button->setProperty("down", true);
            app.processEvents();
            require(!button->property("bare").toBool() && button->property("contentOffsetY").toReal() == 1,
                    "tactile press exposes key and lowers text");
            button->setProperty("down", false);
            auto fluent = dark;
            fluent.insert("nativeLook", QJsonObject{{"style", "fluent"}});
            settings.applyAppearance(fluent);
            button->setProperty("down", true);
            require(button->property("contentOffsetY").toReal() == 0, "fluent button has no tactile travel");
            button->setProperty("down", false);
            settings.applyAppearance(dark);
            app.processEvents();
            require(window->property("page").value<QColor>() == QColor("#2a2a2d"), "host dark palette");
            if (argc > 3) {
                QDir().mkpath(QString::fromLocal8Bit(argv[3]));
                require(window->grabWindow().save(QString::fromLocal8Bit(argv[3]) + "/dark.png"), "dark window screenshot");
            }
            settings.applyAppearance({{"theme", "light"}, {"nativeLook", QJsonObject{{"page", "#fafafa"}, {"rounded", false}}}});
            app.processEvents();
            require(window->property("page").value<QColor>() == QColor("#fafafa"), "live light palette");
            require(window->property("controlRadius").toInt() == 0, "live square corners");
            const auto defaultFont = settings.uiFont();
            auto changedAppearance = dark;
            changedAppearance.insert("resolvedUiFont", "Segoe UI");
            settings.applyAppearance(changedAppearance);
            app.processEvents();
            checked = 0;
            requireFonts(window->contentItem(), QStringLiteral("Segoe UI"), checked);
            changedAppearance.insert("resolvedUiFont", "Missing Font For Settings Test");
            settings.applyAppearance(changedAppearance);
            require(settings.uiFont() == defaultFont, "missing host font uses the available default family");
            window->close();
            require(!window->isVisible(), "close custom window");
            require(settings.show(&error), "reopen closed settings");
            require(window == settings.window() && window->isVisible(), "reuse settings window");
            DesktopController desktop(nullptr, temp.filePath("desktop"), QString::fromLocal8Bit(argv[2]));
            desktop.applyAppearance(dark);
            require(desktop.load(&error), "load main window with shared chrome");
            auto *mainWindow = desktop.window();
            require(mainWindow->flags().testFlag(Qt::FramelessWindowHint), "main uses shared custom title bar");
            auto *mainChrome = mainWindow->findChild<QQuickItem *>("windowChrome");
            auto *settingsChrome = window->findChild<QQuickItem *>("windowChrome");
            require(mainChrome && settingsChrome, "both windows load the same chrome component");
            for (const auto &size : {QStringLiteral("dense"), QStringLiteral("compact"), QStringLiteral("standard"), QStringLiteral("roomy")}) {
                auto appearance = dark;
                appearance.insert("uiSize", size);
                settings.applyAppearance(appearance);
                desktop.applyAppearance(appearance);
                QEventLoop densityFrame;
                QTimer::singleShot(40, &densityFrame, &QEventLoop::quit);
                densityFrame.exec();
                for (const auto *property : {"titleBarHeight", "fontSize", "fontFamily", "foreground"})
                    require(mainChrome->property(property) == settingsChrome->property(property), "title bar metrics and font match for every density");
                require(mainWindow->color() == window->color(), "title bar backgrounds match host page colour");
                auto *addImages = mainWindow->findChild<QQuickItem *>("addImages");
                auto *installMenu = window->findChild<QQuickItem *>("installMenu");
                require(addImages && installMenu && addImages->height() == installMenu->height()
                    && addImages->property("font").value<QFont>().pixelSize() == installMenu->property("font").value<QFont>().pixelSize(),
                    "both windows use matching button metrics for every density");
                const auto *header = mainWindow->findChild<QQuickItem *>("imageTableHeader");
                require(header && header->height() >= mainWindow->property("controlHeight").toInt() + 8, "table header retains a distinct fixed height at every density");
                require(requireAllTextFonts(mainWindow->contentItem(), hostFont) > 20
                    && requireAllTextFonts(window->contentItem(), hostFont) > 20, "both full text trees are checked");
            }
            for (const auto *name : {"captionMinimize", "captionMaximize", "captionClose"}) {
                const auto *mainButton = mainWindow->findChild<QQuickItem *>(name);
                const auto *settingsButton = window->findChild<QQuickItem *>(name);
                require(mainButton && settingsButton && mainButton->size() == settingsButton->size(), "caption button geometry matches");
            }
            COLORREF mainBorder = 0, settingsBorder = 0;
            const auto mainBorderResult = DwmGetWindowAttribute(reinterpret_cast<HWND>(mainWindow->winId()), DWMWA_BORDER_COLOR, &mainBorder, sizeof(mainBorder));
            const auto settingsBorderResult = DwmGetWindowAttribute(reinterpret_cast<HWND>(window->winId()), DWMWA_BORDER_COLOR, &settingsBorder, sizeof(settingsBorder));
            require((mainBorderResult == S_OK && settingsBorderResult == S_OK && mainBorder == settingsBorder)
                || (mainBorderResult == E_INVALIDARG && settingsBorderResult == E_INVALIDARG), "native border colour matches, or both use the unsupported-attribute fallback");
            const auto *mainContent = mainWindow->findChild<QQuickItem *>("mainContent");
            require(mainContent && mainContent->y() >= mainChrome->property("titleBarHeight").toInt(), "main content starts below title bar");
            QMetaObject::invokeMethod(mainChrome, "toggleMaximized");
            app.processEvents();
            require(mainWindow->visibility() == QWindow::Maximized, "main caption maximizes");
            QMetaObject::invokeMethod(mainChrome, "toggleMaximized");
            app.processEvents();
            require(mainWindow->visibility() == QWindow::Windowed, "main caption restores");
            mainWindow->showMinimized();
            app.processEvents();
            require(mainWindow->visibility() == QWindow::Minimized, "main caption minimizes");
            desktop.show();
            app.processEvents();
            require(mainWindow->visibility() == QWindow::Windowed, "main reopens after minimize");
            const QJsonObject light{{"theme", "light"}, {"resolvedUiFont", "Segoe UI"},
                {"nativeLook", QJsonObject{{"page", "#fafafa"}, {"text", "#222222"}, {"rounded", false}}}};
            settings.applyAppearance(light);
            desktop.applyAppearance(light);
            app.processEvents();
            require(mainWindow->color() == window->color() && mainChrome->property("foreground") == settingsChrome->property("foreground")
                && mainChrome->property("fontFamily") == settingsChrome->property("fontFamily"), "both title bars update to light theme and host font");
            DesktopController restoredAppearance(nullptr, temp.filePath("desktop"), QString::fromLocal8Bit(argv[2]));
            require(restoredAppearance.appearance() == light, "main retains complete host appearance across restart");
            const QJsonObject lightTactile{{"theme", "light"}, {"uiStyle", "tactile"},
                {"nativeLook", QJsonObject{{"page", "#f5f3ef"}, {"text", "#24211c"}, {"control", "#faf8f5"},
                    {"controlBorder", "#33463019"}, {"inputFocused", "#eee9e2"}, {"style", "tactile"}}}};
            for (const auto &appearance : {dark, lightTactile, QJsonObject{{"theme", "dark"}}, QJsonObject{{"theme", "light"}}}) {
                desktop.applyAppearance(appearance);
                desktop.setConverting(false);
                desktop.setMode("smart");
                mainWindow->resize(680, 588);
                QEventLoop renderFrame;
                QTimer::singleShot(40, &renderFrame, &QEventLoop::quit);
                renderFrame.exec();
                requireControlSurfaces(mainWindow);
                desktop.setConverting(true);
                desktop.setOutputFormat("jpg");
                desktop.setMode("smart");
                require(desktop.options().mode == "lossy" && desktop.options().quality == 90, "high quality JPEG preset");
                desktop.setMode("lossy");
                QEventLoop disabledFormatFrame;
                QTimer::singleShot(40, &disabledFormatFrame, &QEventLoop::quit);
                disabledFormatFrame.exec();
                requireControlSurfaces(mainWindow);
                auto *qualityControl = mainWindow->findChild<QQuickItem *>("outputQuality");
                require(qualityControl && qualityControl->isEnabled(), "JPEG quality remains editable");
                auto *presetChoice = mainWindow->findChild<QQuickItem *>("conversionQuality");
                desktop.setOutputFormat("webp");
                require(presetChoice && presetChoice->property("currentText") == QStringLiteral("自定义"),
                        "format change retains the selected quality preset");
                desktop.setQuality(91);
                app.processEvents();
                require(qualityControl->property("value").toInt() == 91, "styled quality input retains backend value binding");
            }
            desktop.applyAppearance(dark);
            settings.applyAppearance(dark);
            desktop.setMode("smart");
            desktop.setConverting(false);
            auto *tabs = mainWindow->findChild<QQuickItem *>("operationTabs");
            auto *modes = mainWindow->findChild<QQuickItem *>("compressionMode");
            auto *formatChoice = mainWindow->findChild<QQuickItem *>("outputFormat");
            auto *action = mainWindow->findChild<QQuickItem *>("startProcessing");
            require(tabs && modes && formatChoice && action && modes->isVisible() && !formatChoice->isVisible()
                    && action->property("text") == QStringLiteral("开始压缩"), "compression hides format controls");
            desktop.setMode("lossy");
            desktop.setQuality(73);
            desktop.setAutoDrop(false);
            desktop.setOutputDir(temp.path());
            require(QMetaObject::invokeMethod(tabs, "setCurrentIndex", Q_ARG(int, 1)), "switch operation tab");
            app.processEvents();
            require(desktop.converting() && !modes->isVisible() && formatChoice->isVisible()
                    && desktop.quality() == 91 && desktop.outputDir().isEmpty() && desktop.autoDrop()
                    && action->property("text") == QStringLiteral("开始转换"), "conversion settings are independent");
            auto *svgSize = mainWindow->findChild<QQuickItem *>("svgSize");
            auto *preset = mainWindow->findChild<QQuickItem *>("svgPreset");
            auto *svgWidth = mainWindow->findChild<QQuickItem *>("svgWidth");
            require(svgSize && preset && svgWidth && !svgSize->isVisible(), "Empty conversion hides SVG size");
            auto *formats = mainWindow->findChild<QQuickItem *>("outputFormat");
            for (const auto &format : QStringList{"gif", "webp"}) {
                desktop.setOutputFormat(format);
                require(formats && formats->property("currentText").toString().toLower() == format &&
                        desktop.options().format == format, "Animation format in dropdown and queued options");
                require(!svgSize->isVisible(), "Empty list hides SVG size for converted formats");
            }
            QFile webp(temp.filePath("animation.webp"));
            require(webp.open(QIODevice::WriteOnly) && webp.write(QByteArray::fromBase64(
                "UklGRiIAAABXRUJQVlA4IBYAAAAwAQCdASoBAAEADsD+JaQAA3AAAAAA")) > 0, "Write WebP fixture");
            webp.close();
            desktop.setOutputFormat("gif");
            require(desktop.addPaths({webp.fileName()}).size() == 1 && !svgSize->isVisible(),
                    "WebP to GIF hides SVG size");
            QFile drawing(temp.filePath("drawing.SVG"));
            require(drawing.open(QIODevice::WriteOnly) &&
                    drawing.write("<svg viewBox='0 0 50 25'><circle r='10'/></svg>") > 0, "Write SVG preview");
            drawing.close();
            require(desktop.addPaths({drawing.fileName()}).size() == 1 && svgSize->isVisible(),
                    "Adding uppercase SVG to a mixed batch reveals SVG size");
            desktop.setOutputFormat("png");
            preset->setProperty("currentIndex", 3);
            QMetaObject::invokeMethod(preset, "activated", Q_ARG(int, 3));
            svgWidth->setProperty("text", "1024");
            QMetaObject::invokeMethod(svgWidth, "textEdited");
            app.processEvents();
            require(svgWidth->isVisible() && desktop.options().svgWidth == 1024 &&
                    desktop.options().svgHeight == 0 && desktop.options("jpeg").svgWidth == 0,
                    "Custom SVG size applies only to current output");
            if (argc > 3)
                require(mainWindow->grabWindow().save(QString::fromLocal8Bit(argv[3]) + "/svg-size.png"),
                        "SVG custom controls screenshot");
            desktop.setConverting(false);
            require(!svgSize->isVisible() && desktop.options().svgWidth == 0 && desktop.options().format == "auto"
                    && desktop.options().quality == 73 && !desktop.autoDrop() && desktop.outputDir() == temp.path()
                    && desktop.count() == 0 && tabs->property("currentIndex").toInt() == 0, "restore independent compression settings");
            require(desktop.addPaths({drawing.fileName()}, false, "compress").size() == 1 &&
                    !svgSize->isVisible(), "Explorer compression imports SVG without raster settings");
            require(desktop.addPaths({webp.fileName()}, false, "convert").size() == 1 && desktop.converting()
                    && desktop.count() == 3 && desktop.options().format == "png" && tabs->property("currentIndex") == 1,
                    "Explorer conversion restores previous selection and files");
            require(svgSize->isVisible() && desktop.options().svgWidth == 1024, "Restore size for mixed batch");
            desktop.clear();
            require(!svgSize->isVisible() && desktop.options().svgWidth == 0, "Clear hides and excludes SVG size");
            desktop.setConverting(false);
            require(desktop.count() == 1, "clearing conversion leaves compression untouched");
            desktop.clear();
            desktop.addPaths({webp.fileName()}, true, "jpeg");
            require(desktop.converting() && desktop.busy() && desktop.options().format == "jpg" &&
                    desktop.options().quality == 90 && desktop.options().mode == "lossy", "JPEG shortcut matches conversion controls");
            desktop.addPaths({webp.fileName()}, true, "smart");
            require(!desktop.converting() && desktop.busy(), "smart shortcut queues in compression");
            desktop.stop();
            require(!desktop.busy(), "stop current page");
            desktop.clear();
            desktop.setConverting(true);
            require(desktop.busy(), "other page queue survives stop and clear");
            desktop.stop();
            desktop.clear();
            desktop.setConverting(false);
            desktop.setMode("smart");
            mainWindow->resize(800, 688);
            auto *combo = mainWindow->findChild<QQuickItem *>("compressionMode");
            auto *popup = combo->property("popup").value<QObject *>();
            require(popup && QMetaObject::invokeMethod(popup, "open"), "open styled combo popup");
            app.processEvents();
            require(popup->property("y").toReal() == combo->height() + 4 && popup->property("padding").toInt() == 6,
                    "combo popup uses official offset and padding");
            QMetaObject::invokeMethod(popup, "close");
            const auto sourcePath = temp.filePath("source.png");
            const auto convertedPath = temp.filePath(QStringLiteral("转换 结果.png"));
            QImage sourceImage(80, 50, QImage::Format_RGB32);
            sourceImage.fill(Qt::red);
            QImage convertedImage(1200, 800, QImage::Format_RGB32);
            convertedImage.fill(Qt::blue);
            require(sourceImage.save(sourcePath) && convertedImage.save(convertedPath), "save preview source and output fixtures");
            const auto ids = desktop.addPaths({sourcePath}, false);
            require(ids.size() == 1, "add preview row");
            auto *rows = static_cast<ImageRows *>(desktop.imageModel());
            rows->entry(ids.first())->result = compress::Result{sourcePath, convertedPath, {}};
            rows->refresh(ids.first());
            const auto otherPath = temp.filePath("other.png");
            require(sourceImage.save(otherPath), "save another row for selection test");
            const auto otherIds = desktop.addPaths({otherPath}, false);
            desktop.select(otherIds.first());
            desktop.openImage(ids.first());
            auto *viewer = mainWindow->findChild<QQuickWindow *>("imagePreviewWindow");
            require(viewer && viewer->isVisible() && waitForPreview(app, viewer), "built-in viewer loads output asynchronously");
            auto *picture = viewer->findChild<QQuickItem *>("previewImage");
            require(picture && picture->property("sourceSize").toSize() == convertedImage.size(), "finished row opens converted output instead of original");
            require(qAbs(picture->width() * viewer->property("pixelRatio").toReal() - convertedImage.width() * viewer->property("imageScale").toReal()) < 1,
                    "preview scale respects physical pixels at current Windows DPI");
            require(viewer->title().contains(QStringLiteral("转换 结果.png")), "preview caption identifies converted file");
            QMetaObject::invokeMethod(viewer, "zoomBy", Q_ARG(QVariant, 2));
            app.processEvents();
            auto *viewport = viewer->findChild<QQuickItem *>("previewViewport");
            require(viewer->property("imageScale").toReal() > 1 && viewport->property("contentWidth").toReal() > viewport->width(), "viewer zoom creates a pannable image");
            viewer->close();
            require(!viewer->isVisible() && picture->property("source").toUrl().isEmpty(), "closing preview releases its image source");
            rows->entry(ids.first())->result.reset();
            desktop.openImage(ids.first());
            require(waitForPreview(app, viewer) && picture->property("sourceSize").toSize() == sourceImage.size(), "unconverted row previews original");
            viewer->close();
            const auto svgIds = desktop.addPaths({drawing.fileName()});
            require(svgIds.size() == 1 && !svgSize->isVisible(), "Original format hides newly imported SVG size");
            desktop.openImage(svgIds.first());
            require(waitForPreview(app, viewer) && picture->property("sourceSize").toSize() == QSize(50,25),
                    "SVG preview in built-in viewer");
            viewer->close();
            desktop.setMode("lossless");
            preset->setProperty("currentIndex", 0);
            QMetaObject::invokeMethod(preset, "activated", Q_ARG(int, 0));
            auto *drawingRow = rows->entry(svgIds.first());
            drawingRow->state = QStringLiteral("失败");
            drawingRow->error = QStringLiteral("SVG 无法无损转为 JPG。请选择「高质量 JPEG」，或将输出格式改为 PNG。");
            rows->refresh(drawingRow->id);
            auto *imageList = mainWindow->findChild<QQuickItem *>("imageList");
            QQuickItem *delegate = nullptr;
            app.processEvents();
            require(imageList && QMetaObject::invokeMethod(imageList, "itemAtIndex",
                    Q_RETURN_ARG(QQuickItem *, delegate), Q_ARG(int, 2)) && delegate, "Failed row delegate");
            auto *reason = findVisual(delegate, "failureReason");
            require(reason && reason->isVisible() && reason->property("text").toString() == drawingRow->error &&
                    !desktop.selectedIds().contains(drawingRow->id) && reason->y() + reason->height() <= delegate->height(),
                    "Unselected failed row shows reason without hover");
            if (argc > 3)
                require(mainWindow->grabWindow().save(QString::fromLocal8Bit(argv[3]) + "/svg-failure.png"),
                        "SVG failure screenshot");
            drawingRow->error.clear();
            drawingRow->state = QStringLiteral("排队中");
            rows->refresh(drawingRow->id);
            app.processEvents();
            require(!reason->isVisible() && delegate->height() == 44, "Retry clears failed row detail");
            rows->entry(ids.first())->result = compress::Result{sourcePath, temp.filePath("missing-output.png"), {}};
            desktop.openImage(ids.first());
            require(!viewer->isVisible() && desktop.notice().contains("missing-output.png"), "missing converted file reports failure without substituting original");
            const auto brokenPath = temp.filePath("broken.png");
            QFile broken(brokenPath);
            require(broken.open(QIODevice::WriteOnly) && broken.write("invalid image") > 0, "write damaged preview fixture");
            broken.close();
            rows->entry(ids.first())->result = compress::Result{sourcePath, brokenPath, {}};
            desktop.openImage(ids.first());
            QElapsedTimer errorWait;
            errorWait.start();
            while (picture->property("status").toInt() != 3 && errorWait.elapsed() < 2000) {
                QEventLoop errorFrame;
                QTimer::singleShot(20, &errorFrame, &QEventLoop::quit);
                errorFrame.exec();
            }
            require(picture->property("status").toInt() == 3 && !viewer->property("imageReady").toBool(), "damaged image visibly fails instead of showing prior pixels");
            viewer->close();
            mainWindow->close();
            app.processEvents();
            require(desktop.isClosing() && !mainWindow->isVisible(), "shared caption close respects main close lifecycle");
            auto closingSettings = std::make_unique<SettingsController>(temp.filePath("shutdown-settings"), QString::fromLocal8Bit(argv[2]));
            closingSettings->applyAppearance(dark);
            closingSettings->setHotkeysSupported(true);
            require(closingSettings->show(&error), "open settings for recording shutdown");
            closingSettings->beginRecording();
            require(closingSettings->recording() && closingSettings->window()->isVisible(), "recording stays active before shutdown");
            int teardownRegistrations = 0;
            QObject::connect(closingSettings.get(), &SettingsController::shortcutsChanged, &app, [&] { ++teardownRegistrations; });
            QPointer<QQuickWindow> closingWindow = closingSettings->window();
            closingSettings.reset();
            require(closingWindow.isNull() && teardownRegistrations == 0, "recording shutdown destroys the window without registering shortcuts again");
            code = 0;
            std::cout << "Native settings frame, palette changes and reopen passed\n";
        } catch (const std::exception &failure) { std::cerr << failure.what() << '\n'; }
        app.quit();
    });
    app.exec();
    return code;
}
int main(int argc, char **argv) {
    if (argc > 2 && QString::fromLocal8Bit(argv[1]) == "--window") return windowTest(argc, argv);
    QCoreApplication app(argc, argv);
    try {
        MenuRegistrySandbox sandbox;
        QTemporaryDir temp;
        require(temp.isValid(), "temporary directory");
        const auto state = temp.filePath("state");
        QDir().mkpath(state);
        QFile original(state + "/plugin-settings.json");
        require(original.open(QIODevice::WriteOnly), "write initial settings");
        original.write("{\"other\":42}");
        original.close();
        SettingsController settings(state, temp.path());
        require(QDir().mkpath(temp.filePath("assets")), "menu asset directory");
        QFile icon(temp.filePath("assets/image-compress-v2.ico"));
        require(icon.open(QIODevice::WriteOnly), "menu icon fixture"); icon.write("fixture"); icon.close();
        const QJsonObject hostLook{{"page", "#ff303034"}, {"rounded", false}, {"controlRadius", 0}};
        settings.applyAppearance({{"theme", "light"}, {"resolvedUiFont", "Test Host Font"}, {"nativeLook", hostLook}});
        require(!settings.dark() && settings.uiFont() == "Test Host Font", "use host theme and font");
        require(settings.appearance().value("nativeLook").toObject() == hostLook, "preserve official native look tokens");
        settings.setHotkeysSupported(true);
        int changes = 0;
        QObject::connect(&settings, &SettingsController::shortcutsChanged, [&] { ++changes; });
        settings.beginRecording();
        require(settings.recording() && settings.activeKeys().isEmpty(), "recording must release registered keys");
        settings.recordKey(Qt::Key_Control, int(Qt::ControlModifier));
        settings.recordKey(Qt::Key_A, 0);
        require(settings.recording() && settings.shortcut().isEmpty(), "modifier or bare letter must not save");
        settings.recordKey(Qt::Key_I, int(Qt::ControlModifier | Qt::AltModifier));
        require(!settings.recording() && settings.shortcut() == "Ctrl+Alt+I", "save recorded shortcut");
        require(settings.activeKeys() == QStringList{"Ctrl+Alt+I"}, "activate saved key");
        require(changes == 2, "register only on start and accepted key");
        settings.registrationFinished({{"Ctrl+Alt+I", 1409}});
        require(settings.shortcutStatus().contains(QStringLiteral("占用")), "show registration conflict");
        SettingsController reloaded(state, temp.path());
        require(reloaded.shortcut() == settings.shortcut(), "persist across restart");
        require(original.open(QIODevice::ReadOnly), "read persisted settings");
        require(QJsonDocument::fromJson(original.readAll()).object().value("other").toInt() == 42, "preserve unrelated settings");
        original.close();
        settings.beginRecording();
        settings.recordKey(Qt::Key_Escape, 0);
        require(!settings.recording() && settings.shortcut() == "Ctrl+Alt+I", "cancel retains saved shortcut");
        settings.clearShortcut();
        require(settings.activeKeys().isEmpty(), "clear releases key");
        SettingsController cleared(state, temp.path());
        require(cleared.shortcut().isEmpty(), "clear persists");
        require(settings.menuItems().size() == 5 && settings.enabledMenuCount() == 5 && !settings.menuDirty(), "default menu preview");
        settings.setMenuItemEnabled("03-open", false);
        settings.moveMenuItemTo("03-open", 0);
        require(settings.menuItems().first().toMap().value("id") == "03-open" && settings.enabledMenuCount() == 4, "direct drop preserves excluded item state");
        const auto movedMenu = settings.menuItems();
        settings.moveMenuItemTo("03-open", -1);
        settings.moveMenuItemTo("03-open", 4);
        settings.moveMenuItemTo("unknown", 1);
        require(settings.menuItems() == movedMenu, "invalid drop targets do not reorder items");
        settings.moveMenuItemTo("03-open", 2);
        settings.resetMenuItems();
        const auto normalized = ShellMenu::items(QJsonArray{QJsonObject{{"id", "unknown"}},
            QJsonObject{{"id", "03-open"}, {"enabled", false}, {"title", "untrusted label"}}, QJsonObject{{"id", "03-open"}}});
        require(normalized.size() == 5 && normalized.first().toObject().value("id") == "03-open"
                && !normalized.first().toObject().value("enabled").toBool()
                && normalized.first().toObject().value("title") != "untrusted label", "normalize duplicate and unknown IDs using fixed catalog");
        settings.setMenuItemEnabled("01-lossless", false);
        settings.moveMenuItem("03-open", -1);
        settings.moveMenuItem("03-open", -1);
        settings.moveMenuItem("03-open", -1);
        settings.moveMenuItem("03-open", -1);
        require(settings.menuDirty() && settings.enabledMenuCount() == 4 && settings.menuItems().first().toMap().value("id") == "03-open", "selection and bounded order editing");
        SettingsController beforeApply(state, temp.path());
        require(beforeApply.enabledMenuCount() == 5, "draft changes do not persist before apply");
        settings.installMenu();
        require(!settings.menuDirty() && settings.menuState() == "ready", "apply installs configured menu");
        SettingsController savedMenu(state, temp.path());
        require(savedMenu.menuItems() == settings.menuItems(), "menu selection and order survive restart");
        require(original.open(QIODevice::ReadOnly), "read merged menu settings");
        require(QJsonDocument::fromJson(original.readAll()).object().value("other").toInt() == 42, "menu save preserves unrelated settings");
        original.close();
        settings.clearShortcut();
        SettingsController afterShortcutSave(state, temp.path());
        require(afterShortcutSave.menuItems() == settings.menuItems(), "shortcut save preserves menu configuration");
        for (const auto &item : settings.menuItems()) settings.setMenuItemEnabled(item.toMap().value("id").toString(), false);
        settings.installMenu();
        require(settings.menuState() == "absent" && !settings.menuDirty(), "all unchecked removes parent and persists");
        settings.resetMenuItems();
        settings.installMenu();
        require(settings.enabledMenuCount() == 5 && settings.menuState() == "ready", "restore defaults brings all commands back");
        settings.uninstallMenu();
        require(settings.menuState() == "absent" && settings.enabledMenuCount() == 5, "remove menu retains choices for reinstall");
        settings.placeMenuItem("03-open", "top", 0);
        settings.installMenu();
        require(settings.menuState() == "ready" && settings.menuItems().first().toMap().value("placement") == "top", "apply mixed menu levels");
        SettingsController mixedReload(state, temp.path());
        require(mixedReload.menuItems() == settings.menuItems(), "hierarchy survives restart");
        const auto mixedItems = settings.menuItems();
        settings.placeMenuItem("03-open", "invalid", 0);
        settings.placeMenuItem("03-open", "submenu", 9);
        require(settings.menuItems() == mixedItems, "invalid hierarchy target preserves draft");
        settings.placeMenuItem("03-open", "convert", 0);
        require(settings.menuItems() == mixedItems, "compression cannot be moved into conversion submenu");
        settings.placeMenuItem("03-open", "submenu", 2);
        settings.installMenu();
        require(settings.menuState() == "ready" && settings.menuItems() == ShellMenu::items().toVariantList(), "merge back restores default layout");
        settings.uninstallMenu();
        require(SettingsController::keySequence(Qt::Key_I, int(Qt::MetaModifier | Qt::ControlModifier)).contains("Win+"), "host spelling");
        require(SettingsController::keySequence(Qt::Key_F8, 0) == "F8", "function key shortcut");
        QFile blocker(temp.filePath("file"));
        require(blocker.open(QIODevice::WriteOnly), "prepare unwritable directory");
        blocker.close();
        SettingsController failed(blocker.fileName(), temp.path());
        failed.setHotkeysSupported(true);
        failed.beginRecording();
        failed.recordKey(Qt::Key_I, int(Qt::ControlModifier));
        require(!failed.recording() && failed.shortcut().isEmpty() && !failed.notice().isEmpty(), "failed save must not change shortcut");
        SettingsController failedMenu(blocker.fileName(), temp.path());
        failedMenu.setMenuItemEnabled("01-lossless", false);
        failedMenu.installMenu();
        require(failedMenu.menuDirty() && failedMenu.menuState() == "absent" && !failedMenu.notice().isEmpty(), "failed settings save must not install registry menu");
        std::cout << "Settings recording, persistence, failure and cancellation passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
