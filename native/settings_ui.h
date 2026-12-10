#pragma once
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QVariantList>
#include <QPointer>
#include <QStringList>
#include <memory>

class QQmlApplicationEngine;
class QQuickWindow;

class SettingsController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark NOTIFY appearanceChanged)
    Q_PROPERTY(QJsonObject appearance READ appearance NOTIFY appearanceChanged)
    Q_PROPERTY(QString uiFont READ uiFont NOTIFY appearanceChanged)
    Q_PROPERTY(QString shortcut READ shortcut NOTIFY changed)
    Q_PROPERTY(QString shortcutStatus READ shortcutStatus NOTIFY changed)
    Q_PROPERTY(bool recording READ recording NOTIFY changed)
    Q_PROPERTY(bool hotkeysSupported READ hotkeysSupported NOTIFY changed)
    Q_PROPERTY(QString menuStatus READ menuStatus NOTIFY changed)
    Q_PROPERTY(QString menuState READ menuState NOTIFY changed)
    Q_PROPERTY(QVariantList menuItems READ menuItems NOTIFY changed)
    Q_PROPERTY(bool menuDirty READ menuDirty NOTIFY changed)
    Q_PROPERTY(int enabledMenuCount READ enabledMenuCount NOTIFY changed)
    Q_PROPERTY(bool canMaintainMenu READ canMaintainMenu NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
public:
    SettingsController(const QString &directory, const QString &root, QObject *parent = nullptr);
    ~SettingsController() override;
    bool show(QString *error = nullptr);
    void applyAppearance(const QJsonObject &appearance);
    void setHotkeysSupported(bool supported);
    void registrationFinished(const QJsonObject &errors, const QString &failure = {});
    QStringList activeKeys() const;
    QString shortcut() const { return mValues.value("openShortcut").toString(); }
    QString shortcutStatus() const { return mShortcutStatus; }
    bool dark() const { return mDark; }
    bool recording() const { return mRecording; }
    bool hotkeysSupported() const { return mSupported; }
    QString menuStatus() const { return mMenu.value("message").toString(); }
    QString menuState() const { return mMenu.value("state").toString(); }
    QVariantList menuItems() const { return mMenuDraft.toVariantList(); }
    bool menuDirty() const;
    int enabledMenuCount() const;
    bool canMaintainMenu() const { return mMenu.value("canMaintain").toBool(); }
    QString notice() const { return mNotice; }
    QQuickWindow *window() const;
    QJsonObject appearance() const { return mAppearance; }
    QString uiFont() const { return mFontFamily; }
    static QString keySequence(int key, int modifiers);
public slots:
    void beginRecording();
    void cancelRecording();
    void recordKey(int key, int modifiers);
    void clearShortcut();
    void refreshMenu();
    void installMenu();
    void uninstallMenu();
    void setMenuItemEnabled(const QString &id, bool enabled);
    void moveMenuItem(const QString &id, int offset);
    void moveMenuItemTo(const QString &id, int target);
    void placeMenuItem(const QString &id, const QString &placement, int position);
    void resetMenuItems();
signals:
    void changed();
    void appearanceChanged();
    void shortcutsChanged();
private:
    bool saveShortcut(const QString &value);
    bool saveValues(const QJsonObject &values);
    void applyFrame();
    void applyUiFont();
    QString mDirectory, mRoot, mNotice, mShortcutStatus;
    QString mFontFamily = QStringLiteral("Microsoft YaHei UI");
    QString mBundledFontFamily;
    QJsonObject mValues, mMenu, mAppearance;
    QJsonArray mMenuDraft;
    bool mDark = true, mRecording = false, mSupported = false;
    bool mFontsPrepared = false;
    std::unique_ptr<QQmlApplicationEngine> mQml;
    QPointer<QQuickWindow> mWindow;
};
