#include "shell_menu.h"
#include "application_mode.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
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
struct Verb { const char *id; const char *title; const char *mode; bool automatic; };
const Verb verbs[] = {{"01-lossless","无损压缩图片","lossless",true}, {"02-lossy","智能压缩图片","smart",true},
                      {"02-jpeg","转为高质量 JPEG","jpeg",true}, {"03-open","图片压缩与格式转换…","current",false}};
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
bool checkOwner(const QString &path, const QString &owner, QString *error) {
    Key key;
    const auto opened = RegOpenKeyExW(HKEY_CURRENT_USER, path.toStdWString().c_str(), 0, KEY_QUERY_VALUE, &key.value);
    if (opened == ERROR_FILE_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) { if (error) *error = failure(path, opened); return false; }
    DWORD type = 0, size = 0;
    auto result = RegQueryValueExW(key.value, L"ImageCompressOwner", nullptr, &type, nullptr, &size);
    if (result != ERROR_SUCCESS || type != REG_SZ || size > 32768 || size < sizeof(wchar_t)) {
        if (error) *error = QStringLiteral("已有同名菜单且来源不明，未修改：") + path;
        return false;
    }
    std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
    result = RegQueryValueExW(key.value, L"ImageCompressOwner", nullptr, &type, reinterpret_cast<BYTE *>(text.data()), &size);
    if (result != ERROR_SUCCESS) { if (error) *error = failure(path, result); return false; }
    if (ownerPath(QString::fromWCharArray(text.c_str())).compare(owner, Qt::CaseInsensitive) != 0) {
        if (error) *error = QStringLiteral("右键菜单位置已被其他安装使用：") + path;
        return false;
    }
    return true;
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
#endif
}

namespace ShellMenu {
QString command(const QString &executable, const QString &mode, bool automatic) {
    return quote(QDir::toNativeSeparators(QFileInfo(executable).absoluteFilePath())) + QStringLiteral(" --ui --mode ") + quote(mode)
           + (automatic ? QStringLiteral(" --auto") : QString()) + QStringLiteral(" -- \"%1\"");
}
QStringList menuKeys() {
    QStringList paths;
    for (const auto &extension : {"png","jpg","jpeg","jfif","webp","avif","heic","heif","bmp","tif","tiff","gif","ico"})
        paths.append(QStringLiteral("Software\\Classes\\SystemFileAssociations\\.%1\\shell\\%2").arg(QString::fromLatin1(extension), portableEdition() ? "Lifei.ImageCompress.Portable" : "Lifei.ImageCompress"));
    return paths;
}
QJsonObject status(const QString &resourceRoot, const QString &executable) {
    QJsonArray commands;
    for (const auto &verb : verbs) commands.append(command(executable, QString::fromLatin1(verb.mode), verb.automatic));
    return {{"root",base()},{"owner",ownerPath(resourceRoot)},{"verbs",commands}};
}
bool install(const QString &resourceRoot, const QString &executable, QString *error) {
#ifdef Q_OS_WIN
    const QString icon = QDir::toNativeSeparators(QDir(resourceRoot).filePath("assets/image-compress-v2.ico"));
    if (!QFileInfo(resourceRoot).isDir() || !QFileInfo(executable).isFile() || !QFileInfo(icon).isFile()) {
        if (error) *error = QStringLiteral("图片工具或图标不存在，无法安装右键菜单");
        return false;
    }
    const auto owner = ownerPath(resourceRoot);
    auto paths = menuKeys(); paths.prepend(base());
    for (const auto &path : paths) if (!checkOwner(path, owner, error)) return false;
    if (!put(base(),"ImageCompressOwner",owner,error)) return false;
    for (const auto &verb : verbs) {
        const auto path = base() + "\\shell\\" + QString::fromLatin1(verb.id);
        if (!put(path,"MUIVerb",QString::fromUtf8(verb.title),error) || !put(path,"MultiSelectModel","Document",error) ||
            !put(path+"\\command",{},command(executable,QString::fromLatin1(verb.mode),verb.automatic),error)) return false;
    }
    for (const auto &path : menuKeys()) {
        if (!put(path,"ImageCompressOwner",owner,error) || !put(path,"MUIVerb",portableEdition() ? QStringLiteral("图片压缩（绿色版）") : QStringLiteral("图片压缩"),error) ||
            !put(path,"ExtendedSubCommandsKey",registryId(),error) || !put(path,"MultiSelectModel","Document",error) || !put(path,"Icon",icon,error)) return false;
    }
    notify(); return true;
#else
    Q_UNUSED(resourceRoot); Q_UNUSED(executable); if (error) *error = QStringLiteral("右键菜单仅支持 Windows"); return false;
#endif
}
bool uninstall(const QString &resourceRoot, QString *error) {
#ifdef Q_OS_WIN
    auto paths = menuKeys(); paths.append(base());
    const auto owner = ownerPath(resourceRoot);
    // Complete ownership preflight before removing any registry tree.
    for (const auto &path : paths) if (!checkOwner(path, owner, error)) return false;
    for (const auto &path : paths) {
        const auto code = RegDeleteTreeW(HKEY_CURRENT_USER, path.toStdWString().c_str());
        if (code != ERROR_SUCCESS && code != ERROR_FILE_NOT_FOUND) { if (error) *error = failure(path,code); return false; }
    }
    notify(); return true;
#else
    Q_UNUSED(resourceRoot); if (error) *error = QStringLiteral("右键菜单仅支持 Windows"); return false;
#endif
}
}
