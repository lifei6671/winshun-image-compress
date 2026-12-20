#pragma once

#include "compression.h"
#include <QAbstractListModel>
#include <QJsonObject>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVector>
#include <QUrl>
#include <memory>
#include <optional>

class QQmlApplicationEngine;
class QQuickWindow;
class PreviewImageProvider;
namespace compress { class NativeTask; }

struct ImageEntry {
    QString id, path, state = QStringLiteral("待处理"), error;
    std::optional<compress::Result> result;
};

class ImageRows final : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles { RowId = Qt::UserRole + 1, FileName, SourcePath, BeforeSize,
                 AfterSize, StateText, DetailText, Failed, Finished };
    explicit ImageRows(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QString append(const QString &path, bool queued);
    ImageEntry *entry(const QString &id);
    const ImageEntry *entry(const QString &id) const;
    const QVector<ImageEntry> &entries() const { return mEntries; }
    void refresh(const QString &id);
    void clear();
private:
    QVector<ImageEntry> mEntries;
};

class DesktopController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* imageModel READ imageModel NOTIFY tabChanged)
    Q_PROPERTY(bool converting READ converting WRITE setConverting NOTIFY tabChanged)
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY settingsChanged)
    Q_PROPERTY(QString outputFormat READ outputFormat WRITE setOutputFormat NOTIFY settingsChanged)
    Q_PROPERTY(int quality READ quality WRITE setQuality NOTIFY settingsChanged)
    Q_PROPERTY(QString outputDir READ outputDir WRITE setOutputDir NOTIFY settingsChanged)
    Q_PROPERTY(bool autoDrop READ autoDrop WRITE setAutoDrop NOTIFY settingsChanged)
    Q_PROPERTY(bool dark READ dark NOTIFY appearanceChanged)
    Q_PROPERTY(QJsonObject appearance READ appearance NOTIFY appearanceChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY stateChanged)
    Q_PROPERTY(bool hasSvgInput READ hasSvgInput NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool canClose READ canClose NOTIFY stateChanged)
    Q_PROPERTY(QStringList selectedIds READ selectedIds NOTIFY selectionChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY stateChanged)
public:
    DesktopController(compress::NativeTask *task, const QString &stateDir,
                      const QString &resourceRoot, QObject *parent = nullptr);
    ~DesktopController() override;
    bool load(QString *error = nullptr, bool show = true);
    void show();
    void dispose();
    void applyAppearance(const QJsonObject &appearance);
    QStringList addPaths(const QStringList &, bool autoStart = false,
                         const QString &requestedMode = QStringLiteral("current"));
    QQmlApplicationEngine *qml() const { return mQml.get(); }
    QQuickWindow *window() const;
    bool isClosing() const { return mClosing; }
    QObject *imageModel() { return &mPage->rows; }
    bool converting() const { return mPage == &mConversion; }
    void setConverting(bool);
    QString mode() const { return mPage->mode; }
    QString outputFormat() const;
    int quality() const { return mPage->quality; }
    QString outputDir() const { return mPage->output; }
    bool autoDrop() const { return mPage->autoDrop; }
    bool dark() const { return mDark; }
    QJsonObject appearance() const { return mAppearance; }
    QString notice() const { return mPage->notice; }
    int count() const { return mPage->rows.rowCount(); }
    bool hasSvgInput() const;
    bool busy() const;
    bool canClose() const;
    QStringList selectedIds() const { return mPage->selected; }
    QString summary() const;
    compress::Options options(const QString &requestedMode = QStringLiteral("current")) const;
    void setMode(const QString &);
    void setOutputFormat(const QString &);
    void setQuality(int);
    void setOutputDir(const QString &);
    void setAutoDrop(bool);
public slots:
    void setSvgSize(int scale, int width, int height);
    void dropUrls(const QVariantList &);
    void pickFiles();
    void pickFolder();
    void pickOutput();
    void select(const QString &id, bool extend = false);
    void openFolder();
    void openImage(const QString &id);
    void start();
    void stop();
    void clear();
    void close();
signals:
    void tabChanged();
    void settingsChanged();
    void stateChanged();
    void appearanceChanged();
    void selectionChanged();
    void closed();
    void imagePreviewRequested(const QUrl &source, const QString &title);
private:
    struct Page {
        ImageRows rows;
        QString mode = QStringLiteral("smart"), output, notice;
        QStringList selected;
        int quality = 80;
        bool autoDrop = true;
    };
    struct Work { Page *page; QString id; compress::Options options; };
    compress::Options optionsFor(const QString &requestedMode, bool includeSvg) const;
    void setNotice(const QString &);
    void showDetail();
    void scheduleNext();
    void processNext();
    void complete(const std::optional<compress::Result> &, const QString &error);
    void finishClose();
    void caption();
    void applyUiFont();
    QStringList choosePaths(bool folder, const QString &title, const QString &initial = {});
    QPointer<compress::NativeTask> mTask;
    QString mStateDir, mResourceRoot;
    Page mCompression, mConversion;
    Page *mPage = &mCompression;
    Page *mRunning = nullptr;
    std::unique_ptr<QQmlApplicationEngine> mQml;
    QPointer<QQuickWindow> mWindow;
    QPointer<QQuickWindow> mPreviewWindow;
    PreviewImageProvider *mPreviewProvider = nullptr; // Owned by mQml.
    QQueue<Work> mPending;
    QString mCurrent, mFormat = QStringLiteral("png");
    QString mDefaultFontFamily;
    QJsonObject mAppearance;
    int mSvgScale = 1, mSvgWidth = 0, mSvgHeight = 0;
    bool mDark = true, mClosing = false, mDisposed = false;
    bool mScheduled = false, mClosedEmitted = false;
};
