#include "settings_ui.h"
#include "shell_menu.h"
#include "application_mode.h"
#include <QCoreApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QProcessEnvironment>
#include <QQuickWindow>
#include <QSaveFile>
#include <QUrl>
#include <windows.h>
#include "window_frame.h"

SettingsController::SettingsController(const QString &directory, const QString &root, QObject *parent)
    : QObject(parent), mDirectory(directory), mRoot(root) {
    QFile file(QDir(directory).filePath("plugin-settings.json"));
    if (file.exists()) {
        QJsonParseError error;
        if (!file.open(QIODevice::ReadOnly)) mNotice = QStringLiteral("无法读取快捷键设置：") + file.errorString();
        else {
            const auto document = QJsonDocument::fromJson(file.readAll(), &error);
            if (error.error != QJsonParseError::NoError || !document.isObject())
                mNotice = QStringLiteral("快捷键设置文件损坏，请重新设置快捷键");
            else mValues = document.object();
        }
    }
    mMenuDraft = ShellMenu::items(mValues.value("menuItems"));
    refreshMenu();
}
SettingsController::~SettingsController() {
    // QML/window teardown may change focus and visibility. Keep all members
    // alive until it finishes, without starting another hotkey registration.
    blockSignals(true);
    mRecording = false;
    if (mWindow) disconnect(mWindow, nullptr, this, nullptr);
    mQml.reset();
    mWindow = nullptr;
}
QQuickWindow *SettingsController::window() const { return mWindow.data(); }
bool SettingsController::show(QString *error) {
    if (!mQml) {
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
        QGuiApplication::setQuitOnLastWindowClosed(false);
        if (!mFontsPrepared) {
            // The host sends a family name, but application fonts are process-local.
            const auto host = QProcessEnvironment::systemEnvironment().value("WS_QT_DIR",
                QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Programs/WinShun"));
            const auto file = QDir(host).filePath("fonts/AlibabaPuHuiTi-3-55-Regular.ttf");
            const auto families = QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFont(file));
            if (!families.isEmpty()) mBundledFontFamily = families.first();
            mFontsPrepared = true;
        }
        applyUiFont();
        emit appearanceChanged();
        mQml = std::make_unique<QQmlApplicationEngine>();
        const auto imports = qEnvironmentVariable("WS_QT_QML_DIR");
        if (!imports.isEmpty()) mQml->addImportPath(imports);
        mQml->rootContext()->setContextProperty("settings", this);
        mQml->load(QUrl::fromLocalFile(QDir(mRoot).filePath("ui/Settings.qml")));
        if (mQml->rootObjects().isEmpty() || !(mWindow = qobject_cast<QQuickWindow *>(mQml->rootObjects().first()))) {
            if (error) *error = QStringLiteral("无法加载设置界面");
            mQml.reset();
            return false;
        }
        mWindow->setIcon(QIcon(QDir(mRoot).filePath("assets/image-compress.png")));
        connect(mWindow, &QWindow::visibleChanged, this, [this](bool visible) { if (!visible) cancelRecording(); });
        connect(mWindow, &QWindow::activeChanged, this, [this] { if (!mWindow->isActive()) cancelRecording(); });

    }
    refreshMenu();
    applyFrame();
    if (mWindow->windowState() == Qt::WindowMinimized) mWindow->showNormal(); else mWindow->show();
    mWindow->raise();
    mWindow->requestActivate();
    return true;
}
void SettingsController::applyAppearance(const QJsonObject &appearance) {
    mAppearance = appearance;
    mDark = appearance.value("theme").toString("dark") != "light";
    const auto font = appearance.value("resolvedUiFont").toString().trimmed();
    if (!font.isEmpty()) mFontFamily = font;
    if (mFontsPrepared) applyUiFont();
    emit appearanceChanged();
    applyFrame();
}
void SettingsController::applyUiFont() {
    const auto requested = mAppearance.value("resolvedUiFont").toString().trimmed();
    const auto available = QFontDatabase::families();
    if (!requested.isEmpty() && available.contains(requested, Qt::CaseInsensitive)) mFontFamily = requested;
    else if (!mBundledFontFamily.isEmpty()) mFontFamily = mBundledFontFamily;
    else mFontFamily = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    QFont font(mFontFamily);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
    QGuiApplication::setFont(font);
}
void SettingsController::applyFrame() {
    applyWindowFrame(mWindow, mAppearance, mDark);
}
void SettingsController::setHotkeysSupported(bool supported) {
    mSupported = supported;
    if (supported && !shortcut().isEmpty()) {
        mShortcutStatus = QStringLiteral("正在注册快捷键…");
        emit changed();
    } else registrationFinished({});
}
QStringList SettingsController::activeKeys() const {
    return mRecording || shortcut().isEmpty() ? QStringList{} : QStringList{shortcut()};
}
void SettingsController::registrationFinished(const QJsonObject &errors, const QString &failure) {
    if (!mSupported) mShortcutStatus = QStringLiteral("当前 Win顺 不支持全局快捷键，请更新 Win顺");
    else if (mRecording) mShortcutStatus = QStringLiteral("请按组合键，Esc 取消");
    else if (!failure.isEmpty()) mShortcutStatus = failure;
    else if (shortcut().isEmpty()) mShortcutStatus = QStringLiteral("未设置");
    else if (!errors.isEmpty()) {
        const auto code = errors.value(shortcut()).toInt();
        mShortcutStatus = code == ERROR_HOTKEY_ALREADY_REGISTERED ? QStringLiteral("快捷键已被占用，请更换")
            : QStringLiteral("快捷键注册失败（Windows %1），请更换").arg(code);
    } else mShortcutStatus = QStringLiteral("已生效，Win顺 运行时可用");
    emit changed();
}
void SettingsController::beginRecording() {
    if (!mSupported || mRecording) return;
    mRecording = true;
    registrationFinished({});
    emit shortcutsChanged();
}
void SettingsController::cancelRecording() {
    if (!mRecording) return;
    mRecording = false;
    emit changed();
    emit shortcutsChanged();
}
QString SettingsController::keySequence(int key, int modifiers) {
    const auto mods = Qt::KeyboardModifiers(modifiers) & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    if (key == Qt::Key_unknown || key == Qt::Key_Control || key == Qt::Key_Alt || key == Qt::Key_Shift || key == Qt::Key_Meta)
        return {};
    if (!(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && !(key >= Qt::Key_F1 && key <= Qt::Key_F24))
        return {};
    // Win顺 uses Win where Qt's portable spelling uses Meta.
    return QKeySequence(QKeyCombination(mods, Qt::Key(key))).toString(QKeySequence::PortableText).replace("Meta+", "Win+");
}
void SettingsController::recordKey(int key, int modifiers) {
    if (!mRecording) return;
    if (key == Qt::Key_Escape) { cancelRecording(); return; }
    if (!modifiers && (key == Qt::Key_Delete || key == Qt::Key_Backspace)) { clearShortcut(); return; }
    const auto value = keySequence(key, modifiers);
    if (value.isEmpty()) return;
    saveShortcut(value);
}
bool SettingsController::saveShortcut(const QString &value) {
    auto values = mValues;
    values.insert("openShortcut", value);
    if (!saveValues(values)) {
        cancelRecording();
        emit changed();
        return false;
    }
    mRecording = false;
    mNotice.clear();
    mShortcutStatus = QStringLiteral("正在注册快捷键…");
    emit changed();
    emit shortcutsChanged();
    return true;
}
bool SettingsController::saveValues(const QJsonObject &values) {
    QSaveFile file(QDir(mDirectory).filePath("plugin-settings.json"));
    const auto bytes = QJsonDocument(values).toJson(QJsonDocument::Compact);
    if (!QDir().mkpath(mDirectory) || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        mNotice = QStringLiteral("无法保存设置：") + file.errorString();
        return false;
    }
    mValues = values;
    return true;
}
bool SettingsController::menuDirty() const { return mMenuDraft != ShellMenu::items(mValues.value("menuItems")); }
int SettingsController::enabledMenuCount() const {
    int count = 0;
    for (const auto &entry : mMenuDraft) if (entry.toObject().value("enabled").toBool()) ++count;
    return count;
}
void SettingsController::setMenuItemEnabled(const QString &id, bool enabled) {
    for (int i = 0; i < mMenuDraft.size(); ++i) {
        auto item = mMenuDraft[i].toObject();
        if (item.value("id").toString() != id || item.value("enabled").toBool() == enabled) continue;
        item.insert("enabled", enabled);
        mMenuDraft[i] = item;
        emit changed();
        return;
    }
}
void SettingsController::moveMenuItem(const QString &id, int offset) {
    if (offset != -1 && offset != 1) return;
    QString placement;
    for (const auto &entry : mMenuDraft) if (entry.toObject().value("id").toString() == id) placement = entry.toObject().value("placement").toString();
    int position = 0;
    for (const auto &entry : mMenuDraft) {
        const auto item = entry.toObject();
        if (item.value("placement").toString() != placement) continue;
        if (item.value("id").toString() == id) { moveMenuItemTo(id, position + offset); return; }
        ++position;
    }
}
void SettingsController::moveMenuItemTo(const QString &id, int target) {
    for (const auto &entry : mMenuDraft)
        if (entry.toObject().value("id").toString() == id) { placeMenuItem(id, entry.toObject().value("placement").toString(), target); return; }
}
void SettingsController::placeMenuItem(const QString &id, const QString &placement, int position) {
    for (int i = 0; i < mMenuDraft.size(); ++i) {
        if (mMenuDraft[i].toObject().value("id").toString() != id) continue;
        auto updated = mMenuDraft;
        auto item = updated.at(i).toObject();
        if (placement != "top" && placement != item.value("group").toString()) return;
        updated.removeAt(i);
        QList<int> positions;
        for (int j = 0; j < updated.size(); ++j)
            if (updated[j].toObject().value("placement").toString() == placement) positions.append(j);
        if (position < 0 || position > positions.size()) return;
        const int target = position < positions.size() ? positions[position] : positions.isEmpty() ? updated.size() : positions.last() + 1;
        item.insert("placement", placement);
        updated.insert(target, item);
        updated = ShellMenu::items(updated);
        if (updated == mMenuDraft) return;
        mMenuDraft = updated;
        emit changed();
        return;
    }
}
void SettingsController::resetMenuItems() {
    mMenuDraft = ShellMenu::items();
    emit changed();
}
void SettingsController::clearShortcut() { saveShortcut({}); }
void SettingsController::refreshMenu() {
    mMenu = ShellMenu::status(mRoot, QCoreApplication::applicationFilePath(), ShellMenu::items(mValues.value("menuItems")));
    emit changed();
}
void SettingsController::installMenu() {
    refreshMenu();
    if (!canMaintainMenu()) { mNotice = menuStatus(); emit changed(); return; }
    auto values = mValues;
    values.insert("menuItems", mMenuDraft);
    if (!saveValues(values)) { emit changed(); return; }
    QString error;
    mNotice = ShellMenu::install(mRoot, QCoreApplication::applicationFilePath(), &error, mMenuDraft)
        ? enabledMenuCount() > 0 ? QStringLiteral("右键菜单已更新") : QStringLiteral("右键菜单已移除") : error;
    refreshMenu();
}
void SettingsController::uninstallMenu() {
    QString error;
    mNotice = ShellMenu::uninstall(mRoot, &error) ? QStringLiteral("右键菜单已移除") : error;
    refreshMenu();
}
