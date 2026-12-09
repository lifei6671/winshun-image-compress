#include "application_mode.h"
#include "shell_menu.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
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
        const auto pluginRoot = ShellMenu::status(plugin, plugin + "/App.exe").value("root").toString();
        require(pluginKeys.size() == 13 && pluginRoot == "Software\\Classes\\lifei.image-compress",
                "plugin namespace unchanged");
        require(ShellMenu::install(plugin, plugin + "/App.exe", &error), "install plugin in sandbox");
        const auto originalCommand = read(pluginRoot + "\\shell\\02-lossy\\command");
        configureEdition(app, true);
        require(portableEdition(), "portable state");
        const auto portableKeys = ShellMenu::menuKeys();
        const auto portableRoot = ShellMenu::status(portable, portable + "/App.exe").value("root").toString();
        require(portableRoot == "Software\\Classes\\lifei.image-compress.portable", "portable namespace");
        for (int i = 0; i < pluginKeys.size(); ++i)
            require(pluginKeys[i] != portableKeys[i], "extension namespaces collide");
        require(ShellMenu::install(portable, portable + "/App.exe", &error), "install portable in sandbox");
        require(ShellMenu::install(portable, portable + "/App.exe", &error), "idempotent portable install");
        require(read(pluginRoot + "\\shell\\02-lossy\\command") == originalCommand,
                "portable changed plugin verb");
        for (const auto &key : portableKeys) {
            require(exists(key), "portable extension missing");
            require(read(key, L"ExtendedSubCommandsKey") == "lifei.image-compress.portable",
                    "portable submenu target");
        }
        require(read(portableKeys.first(), L"MUIVerb") == QStringLiteral("图片压缩（绿色版）"),
                "portable menu label");
        require(ShellMenu::uninstall(portable, &error), "uninstall portable");
        require(ShellMenu::uninstall(portable, &error), "idempotent portable uninstall");
        require(exists(pluginRoot) && read(pluginRoot + "\\shell\\02-lossy\\command") == originalCommand,
                "portable removal changed plugin");
        for (const auto &key : portableKeys)
            require(!exists(key), "portable extension survived uninstall");
        configureEdition(app, false);
        require(ShellMenu::uninstall(plugin, &error), "uninstall plugin sandbox");
        require(!exists(pluginRoot), "plugin sandbox not removed");
        std::cout << "Edition state and portable/plugin menus coexist without changing live registry\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
