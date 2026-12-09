#pragma once
#include "compression.h"
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QTemporaryDir>
#include <memory>

namespace compress {
class NativeTask : public QObject {
    Q_OBJECT
  public:
    explicit NativeTask(QObject *parent = nullptr);
    ~NativeTask() override;
    bool busy() const;
    void start(const QString &source, const Options &);
    void cancel();
  signals:
    void finished(const compress::Result &);
    void failed(const QString &);

  private:
    QProcess process_;
    QTimer timeout_;
    std::unique_ptr<QTemporaryDir> stage_;
    Options options_;
    QString source_, launchFailure_;
    bool active_ = false, cancelled_ = false, timedOut_ = false;
    void *job_ = nullptr;
    void cleanupJob();
    void complete(int, QProcess::ExitStatus);
};
QString publish(const QString &source, const QString &folder, const QString &suffix, bool same,
                const QString &file);
int runWorker(const QString &stage, const QJsonObject &request);
} // namespace compress
