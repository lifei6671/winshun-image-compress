#include "shell_menu.h"
#include "application_mode.h"
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <iterator>
#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace {
QString registryId() { return portableEdition() ? QStringLiteral("lifei.image-compress.portable") : QStringLiteral("lifei.image-compress"); }
QString base() { return QStringLiteral("Software\\Classes\\") + registryId(); }
struct Verb { const char *id; const char *title; const char *mode; bool automatic; const char *group; };
const Verb verbs[] = {
    {"01-lossless", "无损压缩图片", "lossless", true, "submenu"},
    {"02-lossy", "智能压缩图片", "smart", true, "submenu"},
    {"03-open", "图片压缩…", "compress", false, "submenu"},
    {"02-jpeg", "转为高质量 JPEG", "jpeg", true, "convert"},
    {"04-convert", "格式转换…", "convert", false, "convert"}
};
const QStringList groups = {QStringLiteral("submenu"), QStringLiteral("convert")};
QString groupKey(const QString &key, const QString &group) {
    return group == "convert" ? key + QStringLiteral(".Convert") : key;
}
QString groupTitle(const QString &group) {
    return (group == "convert" ? QStringLiteral("格式转换") : QStringLiteral("图片压缩"))
        + (portableEdition() ? QStringLiteral("（绿色版）") : QString());
}
QString directKey(const QString &parent, int slot) { return parent + QStringLiteral(".Direct.%1").arg(slot + 1, 2, 10, QLatin1Char('0')); }
QString extensionKey(const char *extension) {
    return QStringLiteral("Software\\Classes\\SystemFileAssociations\\.%1\\shell\\%2")
        .arg(QString::fromLatin1(extension), portableEdition() ? "Lifei.ImageCompress.Portable" : "Lifei.ImageCompress");
}
QStringList ownedKeys() {
    QStringList paths;
    for (const auto &group : groups) {
        for (const auto &parent : ShellMenu::menuKeys()) paths.append(groupKey(parent, group));
        paths.append(groupKey(base(), group));
    }
    paths.append(ShellMenu::directKeys());
    return paths;
}
QString verbTitle(const QString &id, bool direct, bool legacy = false) {
    for (const auto &verb : verbs)
        if (id == QString::fromLatin1(verb.id)) {
            const auto title = legacy && id == "03-open" ? QStringLiteral("图片压缩与格式转换…") : QString::fromUtf8(verb.title);
            return title + (direct && portableEdition() ? QStringLiteral("（绿色版）") : QString());
        }
    return {};
}
QJsonArray enabledItems(const QJsonArray &items, const QString &placement) {
    QJsonArray result;
    for (const auto &entry : items) {
        const auto item = entry.toObject();
        if (item.value("enabled").toBool() && item.value("placement").toString() == placement) result.append(item);
    }
    return result;
}
QString ownerPath(const QString &root) { return QDir::toNativeSeparators(QDir(root).absolutePath()); }
QString quote(const QString &argument) {
    if (!argument.isEmpty() && !argument.contains(' ') && !argument.contains('\t') && !argument.contains('"')) return argument;
    QString result = QStringLiteral("\""); int slashes = 0;
    for (const QChar ch : argument) {
        if (ch == '\\') { ++slashes; continue; }
        if (ch == '"') result += QString(slashes * 2 + 1, '\\') + ch;
        else result += QString(slashes, '\\') + ch;
        slashes = 0;
    }
    return result + QString(slashes * 2, '\\') + '"';
}
#ifdef Q_OS_WIN
struct Key {
    HKEY value = nullptr;
    ~Key() { if (value) RegCloseKey(value); }
};
QString failure(const QString &path, LSTATUS code) {
    return QStringLiteral("无法更新右键菜单：%1（Windows %2）").arg(path).arg(code);
}
bool checkOwner(const QString &path, const QString &owner, QString *error, bool *present = nullptr) {
    Key key;
    const auto opened = RegOpenKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, KEY_QUERY_VALUE, &key.value);
    if (opened == ERROR_FILE_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) { if (error) *error = failure(path, opened); return false; }
    if (present) *present = true;
    DWORD type = 0, size = 0;
    auto result = RegQueryValueExW(key.value, L"ImageCompressOwner", nullptr, &type, nullptr, &size);
    if (result != ERROR_SUCCESS || type != REG_SZ || size > 32768 || size < sizeof(wchar_t)) {
        if (error) *error = QStringLiteral("已有同名菜单且来源不明，未修改：") + path;
        return false;
    }
    std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
    result = RegQueryValueExW(key.value, L"ImageCompressOwner", nullptr, &type, reinterpret_cast<BYTE *>(text.data()), &size);
    if (result != ERROR_SUCCESS) { if (error) *error = failure(path, result); return false; }
    const auto previous = ownerPath(QString::fromWCharArray(text.c_str()));
    // 3.1.2 changed the plugin ID. Adopt only its exact, removed sibling.
    const auto legacy = ownerPath(QDir(owner).filePath("../lifei.image-compress"));
    const bool removedLegacy = !portableEdition() && QFileInfo(owner).fileName() == "lifei6671.image-compress"
        && previous.compare(legacy, Qt::CaseInsensitive) == 0 && !QFileInfo::exists(legacy);
    if (previous.compare(owner, Qt::CaseInsensitive) != 0 && !removedLegacy) {
        if (error) *error = QStringLiteral("右键菜单位置已被其他安装使用：") + path;
        return false;
    }
    return true;
}
QString readValue(const QString &path, const wchar_t *name = nullptr) {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, path.toStdWString().c_str(), name, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS
        || size > 32768) return {};
    std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, path.toStdWString().c_str(), name, RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS)
        return {};
    return QString::fromWCharArray(value.c_str());
}
QJsonArray configuredItems(const QJsonValue &configuration) {
    return ShellMenu::items(configuration.isUndefined()
        ? QJsonValue(QJsonDocument::fromJson(readValue(base(), L"ImageCompressItems").toUtf8()).array()) : configuration);
}
bool put(const QString &path, const QString &name, const QString &value, QString *error) {
    Key key;
    auto code = RegCreateKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key.value, nullptr);
    const auto data = value.toStdWString();
    if (code == ERROR_SUCCESS) code = RegSetValueExW(key.value, name.isEmpty() ? nullptr : name.toStdWString().c_str(), 0, REG_SZ,
        reinterpret_cast<const BYTE *>(data.c_str()), DWORD((data.size() + 1) * sizeof(wchar_t)));
    if (code != ERROR_SUCCESS) { if (error) *error = failure(path, code); return false; }
    return true;
}
void notify() { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }
bool exists(const QString &path) {
    Key key;
    return RegOpenKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, KEY_QUERY_VALUE, &key.value) == ERROR_SUCCESS;
}
bool erase(const QString &path, QString *error) {
    const auto code = RegDeleteTreeW(HKEY_CURRENT_USER, path.toStdWString().c_str());
    if (code == ERROR_SUCCESS || code == ERROR_FILE_NOT_FOUND) return true;
    if (error) *error = failure(path, code);
    return false;
}
QString verbCommand(const QString &id, const QString &executable, bool legacy = false) {
    if (legacy && id == "03-open") return ShellMenu::command(executable, "current", false);
    for (const auto &verb : verbs)
        if (id == QString::fromLatin1(verb.id)) return ShellMenu::command(executable, QString::fromLatin1(verb.mode), verb.automatic);
    return {};
}
bool writeVerb(const QString &path, const QString &id, const QString &executable, const QString &owner, const QString &icon, bool direct, QString *error) {
    return put(path, "ImageCompressOwner", owner, error) && put(path, "MUIVerb", verbTitle(id, direct), error)
        && put(path, "MultiSelectModel", "Document", error) && put(path + "\\command", {}, verbCommand(id, executable), error)
        && (!direct || (put(path, "ImageCompressVerb", id, error) && put(path, "Icon", icon, error)));
}
bool writeAssociation(const QString &path, const QString &executable, const QString &owner, const QString &icon,
                      const QJsonArray &selected, QString *error) {
    for (const auto &group : groups) {
        if (enabledItems(selected, group).isEmpty()) continue;
        const auto key = groupKey(path, group);
        if (!put(key, "ImageCompressOwner", owner, error) || !put(key, "MUIVerb", groupTitle(group), error) ||
            !put(key, "ExtendedSubCommandsKey", groupKey(registryId(), group), error) ||
            !put(key, "MultiSelectModel", "Document", error) || !put(key, "Icon", icon, error)) return false;
    }
    const auto direct = enabledItems(selected, "top");
    for (int slot = 0; slot < direct.size(); ++slot)
        if (!writeVerb(directKey(path, slot), direct[slot].toObject().value("id").toString(),
                       executable, owner, icon, true, error)) return false;
    return true;
}
#endif
}

namespace ShellMenu {
QJsonArray items(const QJsonValue &configuration) {
    QJsonArray result;
    QSet<QString> seen;
    const auto append = [&](const Verb &verb, bool enabled, const QString &placement) {
        const auto id = QString::fromLatin1(verb.id);
        if (seen.contains(id)) return;
        seen.insert(id);
        const auto group = QString::fromLatin1(verb.group);
        result.append(QJsonObject{{"id", id}, {"title", QString::fromUtf8(verb.title)}, {"enabled", enabled},
                                  {"group", group}, {"placement", placement == "top" ? placement : group}});
    };
    for (const auto &entry : configuration.toArray()) {
        const auto row = entry.toObject();
        for (const auto &verb : verbs)
            if (row.value("id").toString() == QString::fromLatin1(verb.id)) append(verb, row.value("enabled").toBool(true), row.value("placement").toString());
    }
    // A previously hidden combined window shortcut stays hidden in both groups.
    bool openEnabled = true;
    for (const auto &entry : result)
        if (entry.toObject().value("id") == "03-open") openEnabled = entry.toObject().value("enabled").toBool();
    for (const auto &verb : verbs) append(verb, QString::fromLatin1(verb.id) != "04-convert" || openEnabled, {});
    QJsonArray grouped;
    for (const auto &placement : {QStringLiteral("top"), QStringLiteral("submenu"), QStringLiteral("convert")})
        for (const auto &entry : result) if (entry.toObject().value("placement").toString() == placement) grouped.append(entry);
    return grouped;
}
QString command(const QString &executable, const QString &mode, bool automatic) {
    return quote(QDir::toNativeSeparators(QFileInfo(executable).absoluteFilePath())) + QStringLiteral(" --ui --mode ") + quote(mode)
           + (automatic ? QStringLiteral(" --auto") : QString()) + QStringLiteral(" -- \"%1\"");
}
QStringList menuKeys() {
    QStringList paths;
    for (const auto &extension : {"png","jpg","jpeg","jfif","webp","avif","heic","heif","bmp","tif","tiff","gif","ico","svg"})
        paths.append(extensionKey(extension));
    return paths;
}
QStringList directKeys() {
    QStringList paths;
    for (const auto &parent : menuKeys())
        for (int slot = 0; slot < int(std::size(verbs)); ++slot) paths.append(directKey(parent, slot));
    return paths;
}
static QJsonObject inspect(const QString &resourceRoot, const QString &executable,
                           const QJsonValue &configuration, bool beforeSvg, bool legacy = false) {
    const auto selected =
#ifdef Q_OS_WIN
        legacy ? configuration.toArray() : configuredItems(configuration);
#else
        items(configuration);
#endif
    QJsonArray commands;
    QStringList order;
    for (const auto &entry : selected) {
        const auto item = entry.toObject();
        if (!item.value("enabled").toBool()) continue;
        order.append(item.value("id").toString());
        for (const auto &verb : verbs)
            if (item.value("id").toString() == QString::fromLatin1(verb.id)) commands.append(command(executable, QString::fromLatin1(verb.mode), verb.automatic));
    }
    QJsonObject result{{"root",base()},{"owner",ownerPath(resourceRoot)},{"verbs",commands}};
#ifdef Q_OS_WIN
    const auto direct = enabledItems(selected, "top");
    bool any = false, complete = true;
    const auto paths = ownedKeys();
    for (const auto &path : paths) {
        bool present = false;
        QString error;
        if (!checkOwner(path, ownerPath(resourceRoot), &error, &present)) {
            result.insert("state", "conflict");
            result.insert("message", error);
            result.insert("canMaintain", false);
            return result;
        }
        any = any || present;
    }
    complete = exists(base()) && !order.isEmpty();
    for (const auto &group : groups) {
        const auto root = groupKey(base(), group);
        const auto shellPath = root + "\\shell";
        const auto children = enabledItems(selected, group);
        QStringList childOrder;
        for (const auto &entry : children) childOrder.append(entry.toObject().value("id").toString());
        if (children.isEmpty()) {
            complete = complete && !exists(group == "convert" ? root : shellPath);
            continue;
        }
        Key shell;
        DWORD count = 0;
        complete = complete && readValue(shellPath) == childOrder.join(' ')
            && RegOpenKeyExW(HKEY_CURRENT_USER, shellPath.toStdWString().c_str(), 0, KEY_QUERY_VALUE, &shell.value) == ERROR_SUCCESS
            && RegQueryInfoKeyW(shell.value, nullptr, nullptr, nullptr, &count, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS
            && count == DWORD(children.size());
        for (const auto &id : childOrder) {
            const auto path = shellPath + "\\" + id;
            complete = complete && readValue(path + "\\command") == verbCommand(id, executable, legacy)
                && readValue(path, L"MUIVerb") == verbTitle(id, false, legacy);
        }
    }
    const auto icon = QDir::toNativeSeparators(QDir(resourceRoot).filePath("assets/image-compress-v2.ico"));
    for (const auto &path : menuKeys()) {
        if (beforeSvg && path == extensionKey("svg")) continue;
        for (const auto &group : groups) {
            const auto key = groupKey(path, group);
            complete = complete && (enabledItems(selected, group).isEmpty() ? !exists(key) :
                readValue(key, L"ExtendedSubCommandsKey") == groupKey(registryId(), group)
                && readValue(key, L"MUIVerb") == groupTitle(group) && readValue(key, L"Icon") == icon);
        }
        for (int slot = 0; slot < int(std::size(verbs)); ++slot) {
            const auto key = directKey(path, slot);
            if (slot >= direct.size()) { complete = complete && !exists(key); continue; }
            const auto id = direct[slot].toObject().value("id").toString();
            complete = complete && readValue(key, L"ImageCompressVerb") == id && readValue(key, L"MUIVerb") == verbTitle(id, true, legacy)
                && readValue(key, L"Icon") == icon && readValue(key + "\\command") == verbCommand(id, executable, legacy);
        }
    }
    result.insert("state", complete ? "ready" : any ? "stale" : "absent");
    result.insert("message", complete ? QStringLiteral("已安装") : any ? QStringLiteral("需要修复") : QStringLiteral("未安装"));
    result.insert("canMaintain", true);
#else
    result.insert("state", "unsupported");
    result.insert("message", QStringLiteral("仅支持 Windows"));
    result.insert("canMaintain", false);
#endif
    return result;
}
QJsonObject status(const QString &resourceRoot, const QString &executable, const QJsonValue &configuration) {
    return inspect(resourceRoot, executable, configuration, false);
}
void upgradeInstalledMenu(const QString &resourceRoot, const QString &executable) {
#ifdef Q_OS_WIN
    // Only upgrade an intact menu at the original installation path.
    const auto owner = ownerPath(resourceRoot);
    if (readValue(base(), L"ImageCompressOwner").compare(owner, Qt::CaseInsensitive) != 0) return;
    const auto svg = extensionKey("svg");
    bool beforeSvg = !exists(svg) && !exists(groupKey(svg, "convert"));
    for (int slot = 0; beforeSvg && slot < int(std::size(verbs)); ++slot)
        beforeSvg = !exists(directKey(svg, slot));

    const auto stored = QJsonDocument::fromJson(readValue(base(), L"ImageCompressItems").toUtf8()).array();
    QString error;
    if (stored.size() == 4) {
        QSet<QString> previous{"01-lossless", "02-lossy", "02-jpeg", "03-open"};
        for (const auto &entry : stored) {
            const auto item = entry.toObject();
            if (!previous.remove(item.value("id").toString()) || !item.value("enabled").isBool()
                || (item.value("placement") != "top" && item.value("placement") != "submenu")) return;
        }
        if (inspect(resourceRoot, executable, stored, beforeSvg, true).value("state") == "ready"
            && !install(resourceRoot, executable, &error, stored)) qWarning().noquote() << error;
        return;
    }
    if (!beforeSvg) return;
    const auto selected = items(stored);
    if (inspect(resourceRoot, executable, selected, true).value("state") != "ready") return;
    const auto icon = QDir::toNativeSeparators(QDir(resourceRoot).filePath("assets/image-compress-v2.ico"));
    if (!writeAssociation(svg, executable, owner, icon, selected, &error)) {
        qWarning().noquote() << error;
        return;
    }
    notify();
#endif
}
bool install(const QString &resourceRoot, const QString &executable, QString *error, const QJsonValue &configuration) {
#ifdef Q_OS_WIN
    const auto selected = configuredItems(configuration);
    if (enabledItems(selected, "submenu").isEmpty() && enabledItems(selected, "convert").isEmpty()
        && enabledItems(selected, "top").isEmpty()) return uninstall(resourceRoot, error);
    const QString icon = QDir::toNativeSeparators(QDir(resourceRoot).filePath("assets/image-compress-v2.ico"));
    if (!QFileInfo(resourceRoot).isDir() || !QFileInfo(executable).isFile() || !QFileInfo(icon).isFile()) {
        if (error) *error = QStringLiteral("图片工具或图标不存在，无法安装右键菜单");
        return false;
    }
    const auto owner = ownerPath(resourceRoot);
    const auto paths = ownedKeys();
    for (const auto &path : paths) if (!checkOwner(path, owner, error)) return false;
    for (const auto &path : paths) if (path != base() && !erase(path, error)) return false;
    if (!put(base(),"ImageCompressOwner",owner,error)) return false;
    if (!erase(base() + "\\shell", error) ||
        !put(base(), "ImageCompressItems", QString::fromUtf8(QJsonDocument(selected).toJson(QJsonDocument::Compact)), error)) return false;
    for (const auto &group : groups) {
        const auto children = enabledItems(selected, group);
        if (children.isEmpty()) continue;
        const auto root = groupKey(base(), group);
        const auto shellPath = root + "\\shell";
        QStringList order;
        for (const auto &entry : children) order.append(entry.toObject().value("id").toString());
        if (!put(root, "ImageCompressOwner", owner, error) || !put(shellPath, {}, order.join(' '), error)) return false;
        for (const auto &id : order)
            if (!writeVerb(shellPath + "\\" + id, id, executable, owner, icon, false, error)) return false;
    }
    for (const auto &path : menuKeys())
        if (!writeAssociation(path, executable, owner, icon, selected, error)) return false;
    notify(); return true;
#else
    Q_UNUSED(resourceRoot); Q_UNUSED(executable); if (error) *error = QStringLiteral("右键菜单仅支持 Windows"); return false;
#endif
}
bool uninstall(const QString &resourceRoot, QString *error) {
#ifdef Q_OS_WIN
    const auto paths = ownedKeys();
    const auto owner = ownerPath(resourceRoot);
    // Complete ownership preflight before removing any registry tree.
    for (const auto &path : paths) if (!checkOwner(path, owner, error)) return false;
    for (const auto &path : paths) {
        if (!erase(path, error)) return false;
    }
    notify(); return true;
#else
    Q_UNUSED(resourceRoot); if (error) *error = QStringLiteral("右键菜单仅支持 Windows"); return false;
#endif
}
}
