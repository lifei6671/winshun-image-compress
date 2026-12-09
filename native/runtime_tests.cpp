#include "tasks.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QImage>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTimer>
#include <windows.h>
#include <iostream>
#include <stdexcept>

static void require(bool okay, const char *message) {
    if (!okay)
        throw std::runtime_error(message);
}
static QByteArray stdinBytes() {
    QByteArray result;
    char buffer[4096];
    DWORD count = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer, sizeof(buffer), &count, nullptr) && count)
        result.append(buffer, int(count));
    return result;
}
static int worker(const QString &stage) {
    const auto request = QJsonDocument::fromJson(stdinBytes()).object();
    const QString behavior = qEnvironmentVariable("NATIVE_TASK_TEST");
    if (behavior == "crash")
        return 9;
    if (behavior == "hang" || behavior == "validated-hang") {
        // Start a real descendant only after NativeTask's stdin job token arrives.
        const auto command = L"\"" + QCoreApplication::applicationFilePath().toStdWString() + L"\" --child";
        std::wstring commandCopy = command;
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(nullptr, commandCopy.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &start, &child))
            return 10;
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        QSaveFile pid(request.value("source").toString() + ".child");
        if (!pid.open(QIODevice::WriteOnly))
            return 11;
        const auto marker = QByteArray::number(child.dwProcessId);
        if (pid.write(marker) != marker.size() || !pid.commit())
            return 11;
        if (behavior == "validated-hang") {
            const int result = compress::runWorker(stage, request);
            if (result)
                return result;
        }
        Sleep(30000);
        return 12;
    }
    return compress::runWorker(stage, request);
}
static bool childStopped(const QString &source) {
    QFile pid(source + ".child");
    if (!pid.open(QIODevice::ReadOnly))
        return false;
    bool valid = false;
    const DWORD id = pid.readAll().trimmed().toUInt(&valid);
    if (!valid || !id)
        return false;
    const HANDLE child = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (!child)
        return GetLastError() == ERROR_INVALID_PARAMETER;
    const bool dead = WaitForSingleObject(child, 3000) == WAIT_OBJECT_0;
    CloseHandle(child);
    return dead;
}
struct Outcome {
    QString error;
    compress::Result result;
    bool success = false;
};
static Outcome execute(const QString &source, const QString &behavior, bool cancelWhenReady = false) {
    qputenv("NATIVE_TASK_TEST", behavior.toUtf8());
    compress::NativeTask task;
    QEventLoop loop;
    Outcome out;
    QObject::connect(&task, &compress::NativeTask::finished, &loop, [&](const compress::Result &r) {
        out.success = true;
        out.result = r;
        loop.quit();
    });
    QObject::connect(&task, &compress::NativeTask::failed, &loop, [&](const QString &error) {
        out.error = error;
        loop.quit();
    });
    compress::Options options;
    options.mode = "smart";
    options.format = "auto";
    if (cancelWhenReady)
        QFile::remove(source + ".child");
    task.start(source, options);
    QTimer readiness;
    QElapsedTimer launching;
    launching.start();
    if (cancelWhenReady) {
        readiness.setInterval(20);
        QObject::connect(&readiness, &QTimer::timeout, &task, [&] {
            if (QFileInfo::exists(source + ".child") || launching.elapsed() >= 5000) {
                readiness.stop();
                task.cancel();
            }
        });
        readiness.start();
    }
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] {
        task.cancel();
        out.error = "Test guard expired";
    });
    guard.start(18000);
    loop.exec();
    require(!task.busy(), "Task did not reset busy state");
    return out;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.contains("--child")) {
        Sleep(30000);
        return 0;
    }
    if (args.contains("--worker"))
        return worker(args.value(args.indexOf("--worker") + 1));
    try {
        QTemporaryDir temp;
        require(temp.isValid(), "Temporary folder");
        const auto source = temp.filePath("protected-source.png");
        QImage image(256, 164, QImage::Format_RGB32);
        image.fill(Qt::white);
        require(image.save(source), "Write fixture");
        QFile original(source);
        require(original.open(QIODevice::ReadOnly), "Read fixture");
        const auto bytes = original.readAll();
        original.close();
        auto failed = execute(source, "crash");
        require(!failed.success && !failed.error.isEmpty(), "Abnormal worker must fail");
        auto cancelled = execute(source, "hang", true);
        require(!cancelled.success && cancelled.error == QStringLiteral("已停止"), "Cancellation result");
        require(childStopped(source), "Cancel left a descendant process");
        require(QDir(temp.path()).entryList({"*-compressed*"}, QDir::Files).isEmpty(),
                "Cancelled task published output");
        QElapsedTimer elapsed;
        elapsed.start();
        auto timeout = execute(source, "validated-hang");
        require(timeout.success && timeout.result.note.contains(QStringLiteral("达到时限")),
                "Timeout must publish validated checkpoint");
        require(elapsed.elapsed() >= 10000 && elapsed.elapsed() < 17000, "Hard timeout budget");
        require(childStopped(source), "Timeout left a descendant process");
        QFile result(timeout.result.output);
        require(result.open(QIODevice::ReadOnly), "Timeout output missing");
        require(result.readAll() == bytes, "Retained checkpoint bytes changed");
        original.open(QIODevice::ReadOnly);
        require(original.readAll() == bytes, "Original bytes modified");
        auto corrupt = temp.filePath("broken.png");
        QFile broken(corrupt);
        broken.open(QIODevice::WriteOnly);
        broken.write("not a PNG");
        broken.close();
        failed = execute(corrupt, "");
        require(!failed.success && !failed.error.isEmpty(), "Corrupt input must fail");
        qunsetenv("NATIVE_TASK_TEST");
        std::cout << "Real Job cancellation, descendants, timeout checkpoint, abnormal worker and damaged "
                     "source passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
