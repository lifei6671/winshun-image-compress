#include "tasks.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QScopeGuard>
#include <windows.h>
#include <algorithm>
#include <stdexcept>

namespace compress {
static QString winError(DWORD n) {
    wchar_t *text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, n, 0, reinterpret_cast<LPWSTR>(&text), 0, nullptr);
    QString result = text ? QString::fromWCharArray(text).trimmed() : QString::number(n);
    if (text)
        LocalFree(text);
    return result;
}
static bool writeJson(const QString &file, const QJsonObject &value) {
    QSaveFile out(file);
    const auto data = QJsonDocument(value).toJson(QJsonDocument::Compact);
    return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.commit();
}
QString publish(const QString &source, const QString &folder, const QString &suffix, bool same,
                const QString &file) {
    QDir dir(folder);
    if (!dir.exists() && !dir.mkpath("."))
        throw std::runtime_error("Cannot create output directory");
    QString pending;
    {
        QTemporaryFile temporary(dir.filePath(".winshun-image-XXXXXX.tmp"));
        if (!temporary.open())
            throw std::runtime_error(temporary.errorString().toUtf8().constData());
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly))
            throw std::runtime_error(input.errorString().toUtf8().constData());
        while (!input.atEnd()) {
            const auto bytes = input.read(1024 * 1024);
            if (bytes.isEmpty() && input.error() != QFileDevice::NoError)
                throw std::runtime_error(input.errorString().toUtf8().constData());
            if (temporary.write(bytes) != bytes.size())
                throw std::runtime_error(temporary.errorString().toUtf8().constData());
        }
        if (!temporary.flush())
            throw std::runtime_error("Cannot flush output file");
        pending = temporary.fileName();
        temporary.setAutoRemove(false);
        // Destroy the QTemporaryFile engine before native rename. Its close()
        // alone keeps a Windows handle open for subsequent reopen operations.
    }
    auto cleanup = qScopeGuard([&] { QFile::remove(pending); });
    const QFileInfo original(source);
    const QString name = original.completeBaseName() + (same ? "-compressed" : "-converted");
    for (int index = 0; index < 10000; ++index) {
        const QString final = dir.filePath(name + (index ? "-" + QString::number(index) : "") + suffix);
        if (QFileInfo(final).absoluteFilePath().compare(original.absoluteFilePath(), Qt::CaseInsensitive) ==
            0)
            continue;
        for (int retry = 0; retry < 5; ++retry) {
            if (MoveFileExW(reinterpret_cast<LPCWSTR>(pending.utf16()),
                            reinterpret_cast<LPCWSTR>(final.utf16()), MOVEFILE_WRITE_THROUGH)) {
                cleanup.dismiss();
                return final;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS ||
                ((err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED) && QFileInfo::exists(final)))
                break;
            if (err == ERROR_SHARING_VIOLATION && retry < 4) {
                Sleep(15 * (retry + 1));
                continue;
            }
            throw std::runtime_error(winError(err).toUtf8().constData());
        }
    }
    throw std::runtime_error("Too many output name conflicts");
}
NativeTask::NativeTask(QObject *parent) : QObject(parent) {
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] {
        timedOut_ = true;
        if (job_)
            TerminateJobObject(job_, 1);
        else
            process_.kill();
    });
    connect(&process_, &QProcess::started, this, [this] {
        HANDLE h = CreateJobObjectW(nullptr, nullptr);
        if (!h) {
            launchFailure_ = winError(GetLastError());
            process_.kill();
            return;
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags =
            JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_JOB_MEMORY;
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        const SIZE_T available =
            GlobalMemoryStatusEx(&memory) ? SIZE_T(memory.ullAvailPhys / 2) : SIZE_T(512) * 1024 * 1024;
        limits.JobMemoryLimit = std::min(SIZE_T(1536) * 1024 * 1024, available);
        HANDLE child = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, DWORD(process_.processId()));
        const bool okay =
            SetInformationJobObject(h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) && child &&
            AssignProcessToJobObject(h, child);
        const DWORD error = GetLastError();
        if (child)
            CloseHandle(child);
        if (!okay) {
            CloseHandle(h);
            launchFailure_ = winError(error);
            process_.kill();
            return;
        }
        job_ = h;
        const QJsonObject msg = {{"source", QFileInfo(source_).absoluteFilePath()},
                                 {"options", options_.json()},
                                 {"remaining", timeout_.interval() - 150}};
        process_.write(QJsonDocument(msg).toJson(QJsonDocument::Compact));
        process_.closeWriteChannel();
    });
    connect(&process_, &QProcess::finished, this, &NativeTask::complete);
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && active_) {
            active_ = false;
            timeout_.stop();
            cleanupJob();
            stage_.reset();
            emit failed(QStringLiteral("无法启动图片工作进程：") + process_.errorString());
        }
    });
}
NativeTask::~NativeTask() {
    timeout_.stop();
    cleanupJob();
    if (process_.state() != QProcess::NotRunning) {
        process_.kill();
        process_.waitForFinished(3000);
    }
}
bool NativeTask::busy() const { return active_; }
void NativeTask::cleanupJob() {
    if (job_) {
        CloseHandle(job_);
        job_ = nullptr;
    }
}
void NativeTask::start(const QString &source, const Options &options) {
    if (active_)
        return;
    try {
        options.validate();
    } catch (const std::exception &e) {
        QTimer::singleShot(0, this, [this, text = QString::fromUtf8(e.what())] { emit failed(text); });
        return;
    }
    stage_ = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/winshun-native-XXXXXX");
    if (!stage_->isValid()) {
        stage_.reset();
        QTimer::singleShot(0, this, [this] { emit failed(QStringLiteral("无法创建临时目录")); });
        return;
    }
    source_ = source;
    options_ = options;
    cancelled_ = timedOut_ = false;
    launchFailure_.clear();
    active_ = true;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("OMP_NUM_THREADS", "2");
    env.insert("RAYON_NUM_THREADS", "2");
    process_.setProcessEnvironment(env);
    // Animation conversion may quantize and verify hundreds of full canvases.
    // Use the suffix only to budget time; the worker still detects the actual format.
    const auto suffix = QFileInfo(source).suffix().toLower();
    const bool animationPair = (suffix == "webp" && options.format == "gif") ||
                               (suffix == "gif" && options.format == "webp");
    timeout_.start((animationPair ? 60 : policy(options).seconds) * 1000);
    process_.start(QCoreApplication::applicationFilePath(), {"--worker", stage_->path()});
}
void NativeTask::cancel() {
    if (!active_)
        return;
    cancelled_ = true;
    if (job_)
        TerminateJobObject(job_, 1);
    else
        process_.kill();
}
void NativeTask::complete(int code, QProcess::ExitStatus status) {
    if (!active_)
        return;
    active_ = false;
    timeout_.stop();
    cleanupJob();
    QString error = launchFailure_;
    Result result;
    try {
        if (cancelled_)
            throw std::runtime_error("已停止");
        if (!error.isEmpty())
            throw std::runtime_error(error.toUtf8().constData());
        const QDir dir(stage_->path());
        QFile err(dir.filePath("error.json"));
        if (err.open(QIODevice::ReadOnly)) {
            const auto message = QJsonDocument::fromJson(err.readAll()).object().value("error").toString();
            throw std::runtime_error(message.toUtf8().constData());
        }
        if (!timedOut_ && (status != QProcess::NormalExit || code != 0))
            throw std::runtime_error("图片编码工作进程异常退出");
        const auto states = dir.entryList({"winner-*.json"}, QDir::Files, QDir::Name);
        if (states.isEmpty())
            throw std::runtime_error("达到处理时限，尚无可验证的结果");
        QFile state(dir.filePath(states.last()));
        if (!state.open(QIODevice::ReadOnly))
            throw std::runtime_error("无法读取编码结果");
        const auto value = QJsonDocument::fromJson(state.readAll()).object();
        const auto temp = value.value("file").toString();
        if (temp != "a" && temp != "b")
            throw std::runtime_error("编码结果文件无效");
        result.source = source_;
        result.before = qint64(value.value("before").toDouble());
        result.after = qint64(value.value("after").toDouble());
        result.note = value.value("note").toString();
        result.metrics = value.value("metrics").toObject();
        if (timedOut_)
            result.note += QStringLiteral("，达到时限，使用已验证结果");
        result.output = publish(
            source_, options_.outputDir.isEmpty() ? QFileInfo(source_).absolutePath() : options_.outputDir,
            value.value("suffix").toString(), value.value("same").toBool(), dir.filePath(temp));
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
    stage_.reset();
    if (!error.isEmpty())
        emit failed(error);
    else
        emit finished(result);
}
int runWorker(const QString &directory, const QJsonObject &request) {
    const QDir stage(directory);
    int generation = 0;
    QString previous;
    try {
        const QString source = request.value("source").toString();
        const auto options = Options::fromJson(request.value("options").toObject());
        const auto deadline =
            QDateTime::currentMSecsSinceEpoch() + std::max(0, request.value("remaining").toInt());
        auto checkpoint = [&](const QByteArray &data, const QString &note, const QString &suffix, bool same,
                              const QJsonObject &metrics) {
            const QString slot = previous == "a" ? "b" : "a";
            QFile bytes(stage.filePath(slot));
            if (!bytes.open(QIODevice::WriteOnly | QIODevice::Truncate) || bytes.write(data) != data.size() ||
                !bytes.flush())
                throw std::runtime_error("无法暂存图片结果");
            bytes.close();
            const auto state = QJsonObject{{"file", slot},
                                           {"before", double(QFileInfo(source).size())},
                                           {"after", double(data.size())},
                                           {"note", note},
                                           {"suffix", suffix},
                                           {"same", same},
                                           {"metrics", metrics}};
            const QString name = QStringLiteral("winner-%1.json").arg(generation++, 4, 10, QChar('0'));
            if (!writeJson(stage.filePath(name), state))
                throw std::runtime_error("无法保存图片验证记录");
            previous = slot;
        };
        process(source, options, checkpoint, deadline);
        return 0;
    } catch (const std::exception &e) {
        writeJson(stage.filePath("error.json"), {{"error", QString::fromUtf8(e.what())}});
        return 1;
    }
}
} // namespace compress
