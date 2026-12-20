#include "application_mode.h"
#include "shell_menu.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <windows.h>
#include <iostream>
#include <stdexcept>

static void require(bool okay, const char *message) {
    if (!okay)
        throw std::runtime_error(message);
}
// Redirect the process-local HKCU handle. Tests never address the live Explorer menu.
struct RegistrySandbox {
    HKEY key = nullptr;
    std::wstring path;
    RegistrySandbox() {
        path = L"Software\\LifeiImageCompressEditionTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
               std::to_wstring(GetTickCount64());
        require(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key,
                                nullptr) == ERROR_SUCCESS,
                "create sandbox");
        if (RegOverridePredefKey(HKEY_CURRENT_USER, key) != ERROR_SUCCESS) {
            RegCloseKey(key);
            key = nullptr;
            RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
            throw std::runtime_error("redirect HKCU");
        }
    }
    ~RegistrySandbox() {
        if (!key)
            return;
        const bool restored = RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) == ERROR_SUCCESS;
        RegCloseKey(key);
        if (restored)
            RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    }
};
static bool exists(const QString &path) {
    HKEY key = nullptr;
    const auto result = RegOpenKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, KEY_READ, &key);
    if (key)
        RegCloseKey(key);
    return result == ERROR_SUCCESS;
}
static QString read(const QString &path, const wchar_t *name = nullptr) {
    HKEY key = nullptr;
    DWORD type = 0, size = 0;
    require(RegOpenKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS,
            "open test key");
    auto result = RegQueryValueExW(key, name, nullptr, &type, nullptr, &size);
    std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
    if (result == ERROR_SUCCESS)
        result = RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE *>(value.data()), &size);
    RegCloseKey(key);
    require(result == ERROR_SUCCESS && type == REG_SZ, "read test value");
    return QString::fromWCharArray(value.c_str());
}
static void write(const QString &path, const wchar_t *name, const QString &value) {
    HKEY key = nullptr;
    require(RegCreateKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr) == ERROR_SUCCESS, "create registry fixture");
    const auto text = value.toStdWString();
    const auto result = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(text.c_str()), DWORD((text.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    require(result == ERROR_SUCCESS, "write registry fixture");
}
static void removeFixture(const QString &path) {
    require(RegDeleteTreeW(HKEY_CURRENT_USER, path.toStdWString().c_str()) == ERROR_SUCCESS,
            "remove sandbox menu fixture");
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        require(!portableEdition(), "default edition must remain plugin");
        QTemporaryDir scratch;
        require(scratch.isValid(), "scratch");
        const QString plugin = scratch.filePath("plugin"),
                      portable = scratch.filePath(QStringLiteral("绿色版 & portable"));
        for (const auto &root : {plugin, portable}) {
            require(QDir().mkpath(root + "/assets"), "fixture folders");
            for (const auto &name : {"App.exe", "assets/image-compress-v2.ico"}) {
                QFile file(root + "/" + name);
                require(file.open(QIODevice::WriteOnly), "fixture file");
                file.write("fixture");
            }
        }
        RegistrySandbox sandbox;
        QString error;
        configureEdition(app, false);
        const auto pluginKeys = ShellMenu::menuKeys();
        const auto svg = pluginKeys.last();
        const auto svgTop = svg + ".Direct.01";
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(!exists(svg) && !exists(svgTop), "startup does not opt users into menus");
        const auto pluginRoot = ShellMenu::status(plugin, plugin + "/App.exe").value("root").toString();
        require(pluginKeys.size() == 14 && pluginKeys.last().contains("\\.svg\\") && pluginRoot == "Software\\Classes\\lifei.image-compress",
                "plugin namespace unchanged");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error), "install plugin in sandbox");
        require(ShellMenu::status(plugin, plugin + "/App.exe").value("state") == "ready", "installed menu status");
        require(ShellMenu::status(plugin, plugin + "/Moved.exe").value("state") == "stale", "detect outdated command");
        require(!ShellMenu::status(portable, portable + "/App.exe").value("canMaintain").toBool(), "protect another live owner");
        const auto defaults = ShellMenu::items();
        const auto convertRoot = pluginRoot + ".Convert";
        require(read(pluginRoot + "\\shell") == "01-lossless 02-lossy 03-open" &&
                read(convertRoot + "\\shell") == "02-jpeg 04-convert", "separate compression and conversion commands");
        require(read(pluginRoot + "\\shell\\03-open\\command") == ShellMenu::command(plugin + "/App.exe", "compress", false) &&
                read(convertRoot + "\\shell\\04-convert\\command") == ShellMenu::command(plugin + "/App.exe", "convert", false) &&
                read(convertRoot + "\\shell\\02-jpeg\\command") == ShellMenu::command(plugin + "/App.exe", "jpeg", true),
                "each shortcut opens the intended page and only JPEG auto-starts");
        for (const auto &key : pluginKeys)
            require(read(key + ".Convert", L"ExtendedSubCommandsKey") == "lifei.image-compress.Convert" &&
                    read(key + ".Convert", L"MUIVerb") == QStringLiteral("格式转换"), "format submenu for every extension");
        // Recreate the old combined menu with a promoted JPEG action and hidden smart action.
        auto jpegTop = defaults[3].toObject(); jpegTop.insert("placement", "top");
        auto hiddenSmart = defaults[1].toObject(); hiddenSmart.insert("enabled", false);
        auto hiddenConvert = defaults[4].toObject(); hiddenConvert.insert("enabled", false);
        QJsonArray oldMenu{jpegTop, defaults[2], defaults[0], hiddenSmart};
        auto fixture = oldMenu;
        fixture.append(hiddenConvert);
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, fixture), "prepare previous registry layout");
        const auto oldOpen = pluginRoot + "\\shell\\03-open";
        write(pluginRoot, L"ImageCompressItems", QString::fromUtf8(QJsonDocument(oldMenu).toJson(QJsonDocument::Compact)));
        write(oldOpen, L"MUIVerb", QStringLiteral("图片压缩与格式转换…"));
        write(oldOpen + "\\command", nullptr, "different-command");
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(!exists(convertRoot) && read(oldOpen + "\\command") == "different-command", "partial old menu needs explicit repair");
        write(oldOpen + "\\command", nullptr, ShellMenu::command(plugin + "/App.exe", "current", false));
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(ShellMenu::status(plugin, plugin + "/App.exe").value("state") == "ready" &&
                read(pluginRoot + "\\shell") == "03-open 01-lossless" && read(convertRoot + "\\shell") == "04-convert" &&
                read(svgTop, L"ImageCompressVerb") == "02-jpeg", "upgrade keeps order, hidden actions and top-level JPEG");
        auto disabled = defaults[0].toObject();
        disabled.insert("enabled", false);
        const QJsonArray custom{defaults[3], defaults[2], disabled, defaults[1]};
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, custom), "apply item selection and order");
        require(read(pluginRoot + "\\shell") == "03-open 02-lossy" && read(convertRoot + "\\shell") == "02-jpeg 04-convert", "Explorer shell order matches selected preview order");
        require(!exists(pluginRoot + "\\shell\\01-lossless"), "excluded command removed from registry");
        require(ShellMenu::status(plugin, plugin + "/App.exe", custom).value("state") == "ready", "custom menu status");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error), "repair retains registered choices");
        require(read(pluginRoot + "\\shell") == "03-open 02-lossy" && read(convertRoot + "\\shell") == "02-jpeg 04-convert", "repair does not reset order");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, defaults), "restore default menu");
        require(exists(pluginRoot + "\\shell\\01-lossless"), "restore brings excluded item back");
        const auto pluginDirect = ShellMenu::directKeys();
        require(pluginDirect.size() == defaults.size() * pluginKeys.size(), "one slot per action, direct slots for each supported extension");
        const auto shared = pluginKeys.first().left(pluginKeys.first().lastIndexOf('\\'));
        write(shared, nullptr, "Other.Default");
        write(shared + "\\OtherApp\\command", nullptr, "other-app.exe");
        auto openTop = defaults[2].toObject(); openTop.insert("placement", "top");
        auto smartTop = defaults[1].toObject(); smartTop.insert("placement", "top");
        auto hiddenJpeg = defaults[3].toObject(); hiddenJpeg.insert("enabled", false);
        auto hiddenOpen = defaults[2].toObject(); hiddenOpen.insert("enabled", false);
        const QJsonArray prior{smartTop, defaults[0], hiddenJpeg, hiddenOpen};
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, prior), "prior menu selections");
        require(!exists(convertRoot) && !exists(svg + ".Convert"), "legacy hidden open and JPEG leave no conversion submenu");
        removeFixture(svg);
        removeFixture(svgTop);
        const auto savedItems = read(pluginRoot, L"ImageCompressItems");
        write(pluginKeys.first(), L"CustomValue", "preserved");
        ShellMenu::upgradeInstalledMenu(portable, portable + "/App.exe");
        require(!exists(svg) && !exists(svgTop), "other installation cannot claim SVG");
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(ShellMenu::status(plugin, plugin + "/App.exe").value("state") == "ready" &&
                read(svg, L"ExtendedSubCommandsKey") == "lifei.image-compress" &&
                read(svgTop + "\\command") == ShellMenu::command(plugin + "/App.exe", "smart", true) &&
                read(pluginRoot + "\\shell") == "01-lossless" && !exists(svg + ".Direct.02"),
                "upgrade adds only the previously selected SVG actions");
        require(read(pluginRoot, L"ImageCompressItems") == savedItems &&
                read(pluginKeys.first(), L"CustomValue") == "preserved", "upgrade leaves existing menus alone");
        write(svgTop, L"CustomValue", "retained");
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(read(svgTop, L"CustomValue") == "retained", "reopening does not reinstall SVG");
        removeFixture(svg);
        removeFixture(svgTop);
        write(svgTop, L"MUIVerb", "Foreign menu");
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(!exists(svg) && read(svgTop, L"MUIVerb") == "Foreign menu", "existing SVG slot prevents upgrade");
        removeFixture(svgTop);
        removeFixture(pluginKeys.first());
        ShellMenu::upgradeInstalledMenu(plugin, plugin + "/App.exe");
        require(!exists(svg) && !exists(svgTop), "incomplete registrations still require explicit repair");
        const QJsonArray mixed{openTop, smartTop, defaults[0], hiddenJpeg};
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, mixed), "register mixed menu hierarchy");
        require(read(pluginRoot + "\\shell") == "01-lossless" && !exists(pluginRoot + "\\shell\\03-open"), "promoted commands leave submenu");
        for (int extension = 0; extension < pluginKeys.size(); ++extension) {
            require(read(pluginDirect[defaults.size() * extension], L"ImageCompressVerb") == "03-open", "first direct action");
            require(read(pluginDirect[defaults.size() * extension + 1], L"ImageCompressVerb") == "02-lossy", "second direct action");
            require(!exists(pluginDirect[defaults.size() * extension + 2]) && !exists(pluginDirect[defaults.size() * extension + 3]), "unused direct slots absent");
        }
        require(ShellMenu::status(plugin, plugin + "/App.exe", mixed).value("state") == "ready", "mixed hierarchy status");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error), "repair retains mixed hierarchy");
        require(read(pluginDirect.first(), L"ImageCompressVerb") == "03-open", "repair keeps promoted order");
        const QJsonArray swapped{smartTop, openTop, defaults[0], hiddenJpeg};
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, swapped), "reorder direct actions");
        require(read(pluginDirect.first(), L"ImageCompressVerb") == "02-lossy", "direct slot order updated");
        QJsonArray allTop;
        for (const auto &entry : defaults) { auto item = entry.toObject(); item.insert("placement", "top"); allTop.append(item); }
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, allTop), "register only direct actions");
        for (const auto &path : pluginKeys) require(!exists(path), "empty parent menu hidden");
        require(!exists(pluginRoot + "\\shell") && ShellMenu::status(plugin, plugin + "/App.exe", allTop).value("state") == "ready", "direct-only status without empty submenu");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, defaults), "merge all direct actions back");
        for (const auto &path : pluginDirect) require(!exists(path), "stale direct slots removed after merging");
        require(read(shared) == "Other.Default" && read(shared + "\\OtherApp\\command") == "other-app.exe", "other app menu and shared default unchanged");
        write(pluginDirect[3], L"MUIVerb", "Foreign owner");
        const auto beforeConflict = read(pluginRoot + "\\shell");
        require(!ShellMenu::install(plugin, plugin + "/App.exe", &error, mixed), "reject unknown direct-slot owner before modifying menus");
        require(read(pluginRoot + "\\shell") == beforeConflict, "conflict preflight preserves existing registration");
        require(!ShellMenu::uninstall(plugin, &error), "uninstall also protects unknown direct-slot owner");
        require(RegDeleteTreeW(HKEY_CURRENT_USER, pluginDirect[3].toStdWString().c_str()) == ERROR_SUCCESS, "remove isolated conflict fixture");
        const QJsonArray oneTop{openTop, defaults[0], defaults[1], defaults[3]};
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error, oneTop), "plugin direct action coexistence fixture");
        const auto originalCommand = read(pluginRoot + "\\shell\\02-lossy\\command");
        configureEdition(app, true);
        require(portableEdition(), "portable state");
        const auto portableKeys = ShellMenu::menuKeys();
        const auto portableDirect = ShellMenu::directKeys();
        const auto portableRoot = ShellMenu::status(portable, portable + "/App.exe").value("root").toString();
        require(portableRoot == "Software\\Classes\\lifei.image-compress.portable", "portable namespace");
        for (int i = 0; i < pluginKeys.size(); ++i)
            require(pluginKeys[i] != portableKeys[i], "extension namespaces collide");
        for (int i = 0; i < pluginDirect.size(); ++i) require(pluginDirect[i] != portableDirect[i], "direct namespaces collide");
        require(ShellMenu::install(portable, portable + "/App.exe", &error), "install portable in sandbox");
        require(ShellMenu::install(portable, portable + "/App.exe", &error), "idempotent portable install");
        QJsonArray none;
        for (const auto &entry : defaults) {
            auto item = entry.toObject(); item.insert("enabled", false); none.append(item);
        }
        require(ShellMenu::install(portable, portable + "/App.exe", &error, none), "all unchecked removes empty parent menu");
        require(!exists(portableRoot) && exists(pluginRoot), "all unchecked affects only its own edition");
        require(ShellMenu::install(portable, portable + "/App.exe", &error, defaults), "restore portable after all unchecked");
        removeFixture(portableKeys.last());
        removeFixture(portableKeys.last() + ".Convert");
        ShellMenu::upgradeInstalledMenu(portable, portable + "/App.exe");
        require(ShellMenu::status(portable, portable + "/App.exe").value("state") == "ready",
                "restore submenu-only SVG association for portable edition");
        require(read(pluginRoot + "\\shell\\02-lossy\\command") == originalCommand,
                "portable changed plugin verb");
        for (const auto &key : portableKeys) {
            require(exists(key), "portable extension missing");
            require(read(key, L"ExtendedSubCommandsKey") == "lifei.image-compress.portable",
                    "portable submenu target");
        }
        require(read(portableKeys.first(), L"MUIVerb") == QStringLiteral("图片压缩（绿色版）"),
                "portable menu label");
        require(ShellMenu::install(portable, portable + "/App.exe", &error, allTop), "portable direct actions");
        for (const auto &key : portableDirect.mid(portableDirect.size() - defaults.size())) removeFixture(key);
        ShellMenu::upgradeInstalledMenu(portable, portable + "/App.exe");
        require(!exists(portableKeys.last()) &&
                read(portableDirect.last() + "\\command") == ShellMenu::command(portable + "/App.exe", "convert", false) &&
                ShellMenu::status(portable, portable + "/App.exe").value("state") == "ready",
                "direct-only SVG migration keeps action order and omits empty submenu");
        require(read(portableDirect.first(), L"MUIVerb").contains(QStringLiteral("绿色版")), "portable direct label distinguishes edition");
        require(ShellMenu::uninstall(portable, &error), "uninstall portable");
        require(ShellMenu::uninstall(portable, &error), "idempotent portable uninstall");
        require(exists(pluginRoot) && read(pluginRoot + "\\shell\\02-lossy\\command") == originalCommand,
                "portable removal changed plugin");
        for (const auto &key : portableKeys)
            require(!exists(key), "portable extension survived uninstall");
        for (const auto &key : portableDirect) require(!exists(key), "portable direct action survived uninstall");
        require(exists(pluginDirect.first()), "portable uninstall preserves plugin direct actions");
        configureEdition(app, false);
        require(ShellMenu::uninstall(plugin, &error), "uninstall plugin sandbox");
        require(!exists(convertRoot) && !exists(svg + ".Convert"), "conversion registration removed");
        require(!exists(pluginRoot), "plugin sandbox not removed");
        require(ShellMenu::status(plugin, plugin + "/App.exe").value("state") == "absent", "uninstalled menu status");
        const auto legacy = scratch.filePath("lifei.image-compress"), current = scratch.filePath("lifei6671.image-compress");
        require(QDir().mkpath(legacy + "/assets") && QDir().mkpath(current + "/assets"), "migration fixture directories");
        for (const auto &root : {legacy, current}) for (const auto &name : {"App.exe", "assets/image-compress-v2.ico"}) {
            QFile file(root + "/" + name);
            require(file.open(QIODevice::WriteOnly), "migration fixture file");
            file.write("fixture");
        }
        require(ShellMenu::install(legacy, legacy + "/App.exe", &error), "install legacy");
        require(!ShellMenu::install(current, current + "/App.exe", &error), "must not adopt a live legacy installation");
        require(QDir(legacy).removeRecursively(), "remove this test's legacy fixture");
        require(ShellMenu::status(current, current + "/App.exe").value("state") == "stale", "removed legacy is repairable");
        require(ShellMenu::install(current, current + "/App.exe", &error), "repair removed legacy installation");
        require(ShellMenu::status(current, current + "/App.exe").value("state") == "ready", "migrated menu status");
        require(ShellMenu::uninstall(current, &error), "remove migrated menu");
        std::cout << "Edition state and portable/plugin menus coexist without changing live registry\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
