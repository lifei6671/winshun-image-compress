#include "compression.h"
#include "tasks.h"
#include "desktop_ui.h"
#include "shell_menu.h"
#include "settings_ui.h"
#include "application_mode.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QQmlContext>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <atomic>
#include <memory>
#include <vector>
#include <windows.h>

static void output(const QJsonObject &value) {
    const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Compact) + "\n";
    const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD done = 0;
    if (handle && handle != INVALID_HANDLE_VALUE)
        WriteFile(handle, bytes.constData(), DWORD(bytes.size()), &done, nullptr);
}
static QByteArray input() {
    QByteArray all;
    char buffer[16384];
    DWORD length = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, sizeof(buffer), &length, nullptr) && length) {
        all.append(buffer, qsizetype(length));
        if (all.size() > 2 * 1024 * 1024)
            throw std::runtime_error("Input request exceeds limit");
    }
    return all;
}
static QString value(const QStringList &args, const QString &name, const QString &fallback = {}) {
    const int at = args.indexOf(name);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : fallback;
}
static QString dataDirectory() {
    if (portableEdition())
        return QCoreApplication::applicationDirPath() + "/data";
    const QString declared = qEnvironmentVariable("WS_DATA_DIR");
    return declared.isEmpty() ? QCoreApplication::applicationDirPath() + ".data" : declared;
}
static QStringList paths(const QString &text) {
    QStringList result;
    const QRegularExpression quoted(QStringLiteral("\"([^\"\\r\\n]+)\""));
    auto it = quoted.globalMatch(text);
    while (it.hasNext())
        result.append(it.next().captured(1));
    if (!result.isEmpty()) {
        QString rest = text;
        rest.remove(quoted);
        if (rest.trimmed().isEmpty())
            return result;
    }
    result.clear();
    for (const auto &line : text.split(QRegularExpression("[\\r\\n]+"), Qt::SkipEmptyParts))
        result.append(line.trimmed());
    return result;
}
static bool jsonFile(const QString &name, const QJsonObject &object) {
    QSaveFile file(name);
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}
static void launch(const QString &directory, const QStringList &files, const QJsonObject &appearance = {}) {
    QStringList args = {"--ui", "--data-dir", directory};
    if (!appearance.isEmpty())
        args << "--appearance" << QString::fromUtf8(QJsonDocument(appearance).toJson(QJsonDocument::Compact));
    args << "--";
    args.append(files);
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), args))
        throw std::runtime_error("Cannot open image compression window");
}
class Protocol : public QObject {
  public:
    QString directory = dataDirectory();
    QJsonObject appearance;
    HANDLE thread = nullptr;
    std::atomic_bool stopping = false;
    std::unique_ptr<SettingsController> settings;
    QTimer hotkeyTimeout;
    QString hotkeyRequest, activeShortcut;
    int nextRequest = 0;
    explicit Protocol(QObject *parent) : QObject(parent) {
        hotkeyTimeout.setSingleShot(true);
        hotkeyTimeout.setInterval(10000);
        connect(&hotkeyTimeout, &QTimer::timeout, this, [this] {
            hotkeyRequest.clear();
            activeShortcut.clear();
            if (settings) settings->registrationFinished({}, QStringLiteral("快捷键注册超时，请重新设置"));
        });
        thread = CreateThread(
            nullptr, 0,
            [](LPVOID data) -> DWORD {
                auto *self = static_cast<Protocol *>(data);
                QByteArray pending;
                char buffer[8192];
                DWORD length = 0;
                while (!self->stopping &&
                       ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, sizeof(buffer), &length, nullptr) &&
                       length) {
                    pending.append(buffer, qsizetype(length));
                    if (pending.size() > 2 * 1024 * 1024)
                        break;
                    int at;
                    while ((at = pending.indexOf('\n')) >= 0) {
                        const QByteArray line = pending.left(at).trimmed();
                        pending.remove(0, at + 1);
                        if (line.isEmpty())
                            continue;
                        QJsonParseError error;
                        const auto document = QJsonDocument::fromJson(line, &error);
                        const auto request = document.object();
                        if (error.error != QJsonParseError::NoError || !document.isObject()) {
                            QMetaObject::invokeMethod(
                                self,
                                [] {
                                    output({{"jsonrpc", "2.0"},
                                            {"id", QJsonValue::Null},
                                            {"error",
                                             QJsonObject{{"code", -32700}, {"message", "Invalid JSON"}}}});
                                },
                                Qt::QueuedConnection);
                        } else
                            QMetaObject::invokeMethod(
                                self, [self, request] { self->handle(request); }, Qt::QueuedConnection);
                    }
                }
                if (!self->stopping)
                    QMetaObject::invokeMethod(self, [] { QCoreApplication::quit(); }, Qt::QueuedConnection);
                return 0;
            },
            this, 0, nullptr);
        if (!thread)
            QTimer::singleShot(0, this, [] { QCoreApplication::exit(2); });
    }
    ~Protocol() override {
        stopping = true;
        if (thread) {
            DWORD result;
            do {
                CancelSynchronousIo(thread);
                result = WaitForSingleObject(thread, 50);
            } while (result == WAIT_TIMEOUT);
            CloseHandle(thread);
        }
        hotkeyTimeout.stop();
        if (settings) {
            disconnect(settings.get(), nullptr, this, nullptr);
            settings.reset();
        }
    }
    void registerShortcuts() {
        activeShortcut.clear();
        hotkeyTimeout.stop();
        hotkeyRequest.clear();
        if (!settings) return;
        if (!settings->hotkeysSupported()) {
            settings->registrationFinished({});
            return;
        }
        QJsonArray keys;
        for (const auto &key : settings->activeKeys()) keys.append(key);
        output({{"jsonrpc", "2.0"}, {"method", "winshun/hotkeys"}, {"params", QJsonObject{{"keys", keys}}}});
        hotkeyRequest = QStringLiteral("image-hotkeys-%1").arg(++nextRequest);
        output({{"jsonrpc", "2.0"}, {"id", hotkeyRequest}, {"method", "winshun/tool"},
                {"params", QJsonObject{{"name", "register_hotkeys"}, {"arguments", QJsonObject{{"keys", keys}}}}}});
        hotkeyTimeout.start();
    }
    void handle(const QJsonObject &request) {
        if (!request.contains("method")) {
            if (!hotkeyRequest.isEmpty() && request.value("id").toString() == hotkeyRequest) {
                hotkeyTimeout.stop();
                hotkeyRequest.clear();
                const auto result = request.value("result").toObject();
                if (request.contains("error") || !result.value("errors").isObject())
                    settings->registrationFinished({}, QStringLiteral("Win顺 无法注册快捷键，请重新设置"));
                else {
                    const auto errors = result.value("errors").toObject();
                    settings->registrationFinished(errors);
                    if (errors.isEmpty() && !settings->recording()) activeShortcut = settings->shortcut();
                }
            }
            return;
        }
        const QString method = request.value("method").toString();
        const auto params = request.value("params").toObject();
        QJsonValue result = QJsonObject{};
        try {
            if (method == "initialize") {
                directory = params.value("dataDir").toString(dataDirectory());
                appearance = params.value("appearance").toObject();
                if (appearance.isEmpty())
                    appearance = {{"theme", params.value("theme").toString("dark")}};
                settings = std::make_unique<SettingsController>(directory, QCoreApplication::applicationDirPath());
                settings->applyAppearance(appearance);
                settings->setHotkeysSupported(params.value("capabilities").toObject().value("hostHotkeys").toBool());
                connect(settings.get(), &SettingsController::shortcutsChanged, this, &Protocol::registerShortcuts);
                QTimer::singleShot(0, this, [this] { registerShortcuts(); });
                result = QJsonObject{{"protocolVersion", "1"}, {"name", "lifei6671.image-compress"}};
            } else if (method == "query") {
                QJsonArray files;
                for (const auto &path : paths(params.value("text").toString()))
                    files.append(path);
                const QJsonObject action = {
                    {"id", "open"}, {"title", QStringLiteral("打开工具")}, {"key", "Enter"}};
                const QJsonObject item = {{"id", "open"},
                                          {"title", QStringLiteral("图片压缩与格式转换")},
                                          {"subtitle", QStringLiteral("拖入图片自动压缩，保留原图")},
                                          {"data", QJsonObject{{"paths", files}}},
                                          {"favorite", params.value("text").toString().isEmpty()},
                                          {"actions", QJsonArray{action}}};
                result = QJsonObject{{"items", QJsonArray{item}}};
            } else if (method == "showSettings") {
                if (!settings) throw std::runtime_error("Plugin has not been initialized");
                QString error;
                if (!settings->show(&error)) throw std::runtime_error(error.toUtf8().constData());
            } else if (method == "hotkey") {
                if (!activeShortcut.isEmpty() && params.value("key").toString() == activeShortcut)
                    launch(directory, {}, appearance);
            } else if (method == "action") {
                QStringList files;
                QJsonArray items = params.value("files").toArray();
                if (items.isEmpty())
                    items = params.value("item").toObject().value("data").toObject().value("paths").toArray();
                for (const auto &item : items)
                    if (item.isString())
                        files.append(item.toString());
                if (files.isEmpty())
                    files = paths(params.value("text").toString());
                launch(directory, files, appearance);
                result = QJsonObject{{"effects", QJsonArray{QJsonObject{{"type", "hide"}}}}};
            } else if (method == "appearance") {
                appearance = params;
                if (settings) settings->applyAppearance(appearance);
                const QDir inbox(directory + "/inbox");
                if (inbox.exists()) {
                    const QString name =
                        QString::number(QDateTime::currentMSecsSinceEpoch()) + "-appearance.json";
                    jsonFile(inbox.filePath(name), {{"paths", QJsonArray{}},
                                                    {"mode", "current"},
                                                    {"auto", false},
                                                    {"created", QDateTime::currentSecsSinceEpoch()},
                                                    {"appearance", appearance},
                                                    {"appearanceOnly", true}});
                }
            } else if (method == "shutdown") {
                QTimer::singleShot(0, this, [] { QCoreApplication::quit(); });
            }
            if (request.contains("id"))
                output({{"jsonrpc", "2.0"}, {"id", request.value("id")}, {"result", result}});
        } catch (const std::exception &e) {
            if (request.contains("id"))
                output({{"jsonrpc", "2.0"},
                        {"id", request.value("id")},
                        {"error", QJsonObject{{"code", -32000}, {"message", QString::fromUtf8(e.what())}}}});
        }
    }
};
static int processCli(QCoreApplication &app, const QStringList &args) {
    compress::Options options;
    QJsonObject values = {{"mode", value(args, "--mode", "smart")},
                          {"format", value(args, "--format", "auto")},
                          {"outputDir", value(args, "--output-dir")}};
    if (args.contains("--quality"))
        values.insert("quality", value(args, "--quality").toInt());
    for (const auto &key : {QStringLiteral("scale"), QStringLiteral("width"), QStringLiteral("height")}) {
        const QString flag = "--svg-" + key;
        if (!args.contains(flag)) continue;
        const int n = value(args, flag).toInt();
        values.insert("svg" + key.left(1).toUpper() + key.mid(1), n > 0 ? n : -1);
    }
    try {
        options = compress::Options::fromJson(values);
    } catch (const std::exception &e) {
        output({{"error", QString::fromUtf8(e.what())}});
        return 2;
    }
    compress::NativeTask task;
    QObject::connect(&task, &compress::NativeTask::finished, &app, [&](const compress::Result &r) {
        output({{"source", r.source},
                {"output", r.output},
                {"before", double(r.before)},
                {"after", double(r.after)},
                {"note", r.note},
                {"metrics", r.metrics}});
        app.exit(0);
    });
    QObject::connect(&task, &compress::NativeTask::failed, &app, [&](const QString &error) {
        output({{"error", error}});
        app.exit(1);
    });
    QTimer::singleShot(0, &app, [&] { task.start(value(args, "--process"), options); });
    return app.exec();
}
static int gui(QGuiApplication &app, const QStringList &args) {
    const QString directory = value(args, "--data-dir", dataDirectory());
    if (!QDir().mkpath(directory + "/inbox"))
        throw std::runtime_error(portableEdition() ? "无法创建 data 目录，请将绿色版解压到可写文件夹。"
                                                   : "Cannot create plugin state directory");
    const QString identity = QString::fromLatin1(
        QCryptographicHash::hash(QDir::cleanPath(directory).toLower().toUtf8(), QCryptographicHash::Sha256)
            .toHex()
            .left(24));
    const QString mutexName = "Local\\LifeiNativeImageCompress-" + identity;
    HANDLE lock = CreateMutexW(nullptr, FALSE, reinterpret_cast<LPCWSTR>(mutexName.utf16()));
    if (!lock)
        throw std::runtime_error("Cannot create window instance lock");
    bool existing = GetLastError() == ERROR_ALREADY_EXISTS;
    QStringList files;
    const int sep = args.indexOf("--");
    if (sep >= 0)
        files = args.mid(sep + 1);
    const auto appearance = QJsonDocument::fromJson(value(args, "--appearance", "{}").toUtf8()).object();
    const QString name = QString::number(QDateTime::currentMSecsSinceEpoch()) + "-" +
                         QString::number(GetCurrentProcessId()) + ".json";
    QJsonArray selected;
    for (const auto &f : files)
        selected.append(f);
    const QString request = directory + "/inbox/" + name;
    if (!jsonFile(request, {{"paths", selected},
                            {"mode", value(args, "--mode", "current")},
                            {"auto", args.contains("--auto")},
                            {"created", QDateTime::currentSecsSinceEpoch()},
                            {"appearance", appearance},
                            {"appearanceOnly", false}})) {
        CloseHandle(lock);
        throw std::runtime_error("Cannot enqueue window request");
    }
    if (existing) {
        CloseHandle(lock);
        lock = nullptr;
        const qint64 until = QDateTime::currentMSecsSinceEpoch() + 65000;
        while (QFileInfo::exists(request) && QDateTime::currentMSecsSinceEpoch() < until) {
            lock = CreateMutexW(nullptr, FALSE, reinterpret_cast<LPCWSTR>(mutexName.utf16()));
            if (!lock)
                throw std::runtime_error("Cannot acquire window lock");
            if (GetLastError() != ERROR_ALREADY_EXISTS) {
                existing = false;
                break;
            }
            CloseHandle(lock);
            lock = nullptr;
            Sleep(100);
        }
        if (existing) {
            if (QFileInfo::exists(request)) {
                QFile::remove(request);
                throw std::runtime_error("Image window did not acknowledge request");
            }
            return 0;
        }
    }
    compress::NativeTask task;
    DesktopController controller(&task, directory, QCoreApplication::applicationDirPath());
    if (!appearance.isEmpty()) controller.applyAppearance(appearance);
    QString error;
    if (!controller.load(&error, true)) {
        CloseHandle(lock);
        throw std::runtime_error(error.toUtf8().constData());
    }
    ShellMenu::extendInstalledMenuToSvg(app.applicationDirPath(), app.applicationFilePath());
    auto receive = [&] {
        if (controller.isClosing())
            return;
        QDir inbox(directory + "/inbox");
        const auto names = inbox.entryList({"*.json"}, QDir::Files, QDir::Time | QDir::Reversed);
        for (const auto &name : names) {
            QFile file(inbox.filePath(name));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            if (file.size() > 1024 * 1024) {
                file.close();
                QFile::remove(file.fileName());
                continue;
            }
            QJsonParseError parse;
            const auto doc = QJsonDocument::fromJson(file.readAll(), &parse);
            file.close();
            const auto item = doc.object();
            const auto created = qint64(item.value("created").toDouble());
            if (parse.error == QJsonParseError::NoError && doc.isObject() &&
                QDateTime::currentSecsSinceEpoch() - created <= 300 && created > 0) {
                const auto look = item.value("appearance").toObject();
                if (!look.isEmpty())
                    controller.applyAppearance(look);
                QStringList paths;
                for (const auto &path : item.value("paths").toArray())
                    if (path.isString())
                        paths.append(path.toString());
                if (!paths.isEmpty())
                    controller.addPaths(paths, item.value("auto").toBool(),
                                        item.value("mode").toString("current"));
                if (!item.value("appearanceOnly").toBool())
                    controller.show();
            }
            QFile::remove(file.fileName());
        }
    };
    QTimer inboxTimer;
    QObject::connect(&inboxTimer, &QTimer::timeout, &controller, receive);
    inboxTimer.start(100);
    QTimer::singleShot(0, &controller, receive);
    QObject::connect(&controller, &DesktopController::closed, &app, &QCoreApplication::quit);
    const int code = app.exec();
    controller.dispose();
    CloseHandle(lock);
    return code;
}
static int selfTest(QGuiApplication &app, const QString &directory) {
    QDir().mkpath(directory);
    compress::NativeTask task;
    DesktopController controller(&task, directory + "/window", QCoreApplication::applicationDirPath());
    QString error;
    if (!controller.load(&error, true))
        throw std::runtime_error(error.toUtf8().constData());
    QObject *root = controller.qml()->rootObjects().value(0);
    if (!root)
        throw std::runtime_error("No QML window");
    auto *modes = root->findChild<QObject *>("compressionMode");
    auto *spin = root->findChild<QObject *>("outputQuality");
    if (!modes || !spin)
        throw std::runtime_error("QML controls are missing");
    auto *backend = controller.qml()->rootContext()->contextProperty("backend").value<QObject *>();
    if (!backend)
        throw std::runtime_error("QML backend is missing");
    for (const auto &mode : QStringList{"smart", "high", "lossless", "lossy", "jpeg", "lossy"}) {
        backend->setProperty("mode", mode);
        app.processEvents();
        auto *editor = spin->property("contentItem").value<QObject *>();
        const bool numeric = mode == "lossy" || mode == "jpeg";
        if (!editor || editor->property("visible").toBool() != numeric)
            throw std::runtime_error("Quality mode display did not switch");
    }
    backend->setProperty("mode", "high");
    backend->setProperty("outputDir", directory);
    QImage image(320, 220, QImage::Format_ARGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.fillRect(21, 36, 180, 120, QColor("#2356b2"));
    painter.end();
    const QString input = directory + "/self-test.png";
    if (!image.save(input))
        throw std::runtime_error("Cannot prepare self test");
    QObject::connect(&task, &compress::NativeTask::finished, &app, [&](const compress::Result &result) {
        if (auto *window = qobject_cast<QQuickWindow *>(root))
            window->grabWindow().save(directory + "/window.png");
        output({{"self_test", "passed"},
                {"ui_font_family", QFontInfo(QGuiApplication::font()).family()},
                {"output", result.output},
                {"before", double(result.before)},
                {"after", double(result.after)}});
        app.exit(0);
    });
    QObject::connect(&task, &compress::NativeTask::failed, &app, [&](const QString &message) {
        output({{"error", message}});
        app.exit(1);
    });
    QTimer::singleShot(0, &app, [&] { controller.addPaths({input}, true, "current"); });
    QTimer::singleShot(25000, &app, [&] {
        output({{"error", "Self test timed out"}});
        app.exit(1);
    });
    const int status = app.exec();
    controller.dispose();
    return status;
}
static QString nativeEnvironment(const wchar_t *name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size)
        return {};
    std::vector<wchar_t> data(size);
    const DWORD length = GetEnvironmentVariableW(name, data.data(), size);
    return QString::fromWCharArray(data.data(), int(length));
}
extern "C" __declspec(dllexport) int __cdecl imageCompressMain(int argc, wchar_t **wide) {
    // The /MT bootstrap and Qt's /MD runtime have separate CRT environment caches.
    for (const auto *name :
         {L"WS_QT_DIR", L"WS_QT_QML_DIR", L"QT_PLUGIN_PATH", L"QML_IMPORT_PATH", L"QML2_IMPORT_PATH",
          L"QT_QPA_PLATFORM_PLUGIN_PATH", L"QML_DISK_CACHE_PATH", L"QT_DISABLE_SHADER_DISK_CACHE",
          L"QSG_RHI_DISABLE_SHADER_DISK_CACHE", L"PATH"}) {
        const QString key = QString::fromWCharArray(name), value = nativeEnvironment(name);
        if (!value.isEmpty())
            qputenv(key.toLatin1().constData(), value.toUtf8());
    }
#ifdef Q_OS_WIN
    for (const auto *name : {L"QSG_RHI_PIPELINE_CACHE_SAVE", L"QSG_RHI_PIPELINE_CACHE_LOAD"}) {
        const auto key = QString::fromWCharArray(name).toLatin1();
        const auto current = nativeEnvironment(name);
        if (current.isEmpty())
            qunsetenv(key.constData());
        else
            qputenv(key.constData(), current.toUtf8());
    }
#endif
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &, const QString &message) {
        const QByteArray bytes = message.toUtf8() + "\n";
        DWORD written = 0;
        const HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
        if (handle && handle != INVALID_HANDLE_VALUE)
            WriteFile(handle, bytes.constData(), DWORD(bytes.size()), &written, nullptr);
        if (type == QtFatalMsg)
            std::abort();
    });
    std::vector<QByteArray> storage;
    storage.reserve(argc);
    for (int i = 0; i < argc; ++i)
        storage.push_back(QString::fromWCharArray(wide[i]).toUtf8());
    std::vector<char *> argv;
    argv.reserve(argc + 1);
    for (auto &text : storage)
        argv.push_back(text.data());
    argv.push_back(nullptr);
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args.append(QString::fromWCharArray(wide[i]));
    try {
        if (args.contains("--runtime-info")) {
            QCoreApplication app(argc, argv.data());
            configureEdition(app, args.contains("--portable"));
            QJsonObject modules;
            for (const auto *name : {L"Qt6Core.dll", L"Qt6Gui.dll", L"Qt6Qml.dll", L"Qt6Quick.dll"}) {
                wchar_t path[32768]{};
                const auto handle = GetModuleHandleW(name);
                if (handle && GetModuleFileNameW(handle, path, 32768))
                    modules.insert(QString::fromWCharArray(name), QString::fromWCharArray(path));
            }
            output({{"portable", portableEdition()},
                    {"data_dir", dataDirectory()},
                    {"qt_modules", modules},
                    {"qml_dir", qEnvironmentVariable("WS_QT_QML_DIR")},
                    {"menu", ShellMenu::status(app.applicationDirPath(), app.applicationFilePath())}});
            return 0;
        }
        if (args.contains("--worker")) {
            QCoreApplication app(argc, argv.data());
            configureEdition(app, args.contains("--portable"));
            return compress::runWorker(value(args, "--worker"), QJsonDocument::fromJson(input()).object());
        }
        if (args.contains("--process")) {
            QCoreApplication app(argc, argv.data());
            configureEdition(app, args.contains("--portable"));
            return processCli(app, args);
        }
        if (args.contains("--install-menu") || args.contains("--uninstall-menu")) {
            QCoreApplication app(argc, argv.data());
            configureEdition(app, args.contains("--portable"));
            QString error;
            QJsonValue menuItems(QJsonValue::Undefined);
            if (args.contains("--install-menu")) {
                QFile file(QDir(dataDirectory()).filePath("plugin-settings.json"));
                if (file.exists()) {
                    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read menu settings");
                    const auto document = QJsonDocument::fromJson(file.readAll());
                    if (!document.isObject()) throw std::runtime_error("Invalid menu settings JSON");
                    menuItems = document.object().value("menuItems");
                }
            }
            const bool okay =
                args.contains("--install-menu")
                    ? ShellMenu::install(app.applicationDirPath(), app.applicationFilePath(), &error, menuItems)
                    : ShellMenu::uninstall(app.applicationDirPath(), &error);
            output({{"success", okay}, {"error", error}});
            return okay ? 0 : 1;
        }
        if (args.contains("--ui") || args.contains("--self-test")) {
            qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
            QGuiApplication app(argc, argv.data());
            configureEdition(app, args.contains("--portable"));
            app.setApplicationName("ImageCompress");
            app.setOrganizationName("lifei");
            qRegisterMetaType<compress::Result>();
            return args.contains("--self-test") ? selfTest(app, value(args, "--self-test")) : gui(app, args);
        }
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
        QGuiApplication app(argc, argv.data());
        QGuiApplication::setQuitOnLastWindowClosed(false);
        configureEdition(app, args.contains("--portable"));
        ShellMenu::extendInstalledMenuToSvg(app.applicationDirPath(), app.applicationFilePath());
        Protocol protocol(&app);
        return app.exec();
    } catch (const std::exception &e) {
        const auto message = QString::fromUtf8(e.what());
        output({{"error", message}});
        if (args.contains("--portable") && args.contains("--ui") &&
            GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE)
            MessageBoxW(nullptr, reinterpret_cast<LPCWSTR>(message.utf16()), L"图片压缩",
                        MB_OK | MB_ICONERROR);
        return 1;
    }
}
