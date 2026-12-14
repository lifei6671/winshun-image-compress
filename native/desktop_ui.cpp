#include "desktop_ui.h"
#include "tasks.h"
#include "application_mode.h"
#include "window_frame.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QProcessEnvironment>
#include <QQuickWindow>
#include <QQuickImageProvider>
#include <QMutex>
#include <QMutexLocker>
#include <QDebug>
#include <QSaveFile>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl/client.h>
#endif

class PreviewImageProvider final : public QQuickImageProvider {
public:
    PreviewImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QUrl setFile(const QString &file) {
        QMutexLocker lock(&mMutex);
        mId = QUuid::createUuid().toString(QUuid::Id128);
        mFile = file;
        return QUrl(QStringLiteral("image://converted/") + mId);
    }
    QImage requestImage(const QString &id, QSize *size, const QSize &) override {
        QString path;
        {
            QMutexLocker lock(&mMutex);
            if (id != mId) return {};
            path = mFile;
        }
        try {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toUtf8().constData());
            // Use the conversion engine's same 128 MiB input bound and codecs.
            const auto pixels = compress::preview(file.read(128 * 1024 * 1024 + 1));
            if (size) *size = pixels.size();
            return pixels;
        } catch (const std::exception &error) {
            qWarning().noquote() << "图片预览失败：" << QString::fromUtf8(error.what());
            return {};
        }
    }
private:
    QMutex mMutex;
    QString mId, mFile;
};

namespace {
const QSet<QString> extensions = {"png", "jpg", "jpeg", "jfif", "webp", "avif", "heic", "heif", "bmp", "tif", "tiff", "gif", "ico", "svg"};
QString detail(const ImageEntry &item) {
    if (!item.error.isEmpty()) return item.error;
    if (item.result) return item.result->note + QStringLiteral("；") + item.result->output;
    return item.path;
}
QStringList collect(const QStringList &paths, int room) {
    QStringList result;
    QSet<QString> seen;
    for (QString value : paths) {
        if (value == "~" || value.startsWith("~/") || value.startsWith("~\\")) value.replace(0, 1, QDir::homePath());
#ifdef Q_OS_WIN
        if (!QFileInfo::exists(value)) {
            const auto input = value.toStdWString();
            const DWORD length = ExpandEnvironmentStringsW(input.c_str(), nullptr, 0);
            if (length) {
                std::wstring expanded(length, L'\0');
                if (ExpandEnvironmentStringsW(input.c_str(), expanded.data(), length)) value = QString::fromWCharArray(expanded.c_str());
            }
        }
#endif
        const QFileInfo requested(value);
        if (!requested.exists()) throw std::runtime_error((QStringLiteral("文件不存在：") + value).toUtf8().constData());
        QStringList candidates;
        if (requested.isDir()) {
            QDirIterator iterator(requested.absoluteFilePath(), QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
            while (iterator.hasNext()) {
                iterator.next();
                if (iterator.fileInfo().isFile() && extensions.contains(iterator.fileInfo().suffix().toLower())) {
                    candidates.append(iterator.filePath());
                    if (candidates.size() > 1000) throw std::runtime_error("每批最多 1000 张，请清空后继续");
                }
            }
            std::sort(candidates.begin(), candidates.end());
        } else if (requested.isFile() && extensions.contains(requested.suffix().toLower())) candidates.append(requested.absoluteFilePath());
        else throw std::runtime_error((QStringLiteral("不支持该文件类型：") + requested.fileName()).toUtf8().constData());
        for (const auto &path : candidates) {
            const QFileInfo info(path);
            const QString absolute = info.absoluteFilePath();
            const QString canonical = info.canonicalFilePath();
            const QString key = (canonical.isEmpty() ? absolute : canonical).toCaseFolded();
            if (seen.contains(key)) continue;
            seen.insert(key);
            result.append(QDir::toNativeSeparators(absolute));
            if (result.size() > room) throw std::runtime_error("每批最多 1000 张，请清空后继续");
        }
    }
    if (result.isEmpty()) throw std::runtime_error("没有找到支持的图片；文件夹仅读取当前层");
    return result;
}
}

ImageRows::ImageRows(QObject *parent) : QAbstractListModel(parent) {}
int ImageRows::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : mEntries.size(); }
QHash<int, QByteArray> ImageRows::roleNames() const {
    return {{RowId,"rowId"},{FileName,"fileName"},{SourcePath,"sourcePath"},{BeforeSize,"beforeSize"},
            {AfterSize,"afterSize"},{StateText,"stateText"},{DetailText,"detailText"},{Failed,"failed"},{Finished,"finished"}};
}
QVariant ImageRows::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.column() != 0 || index.row() < 0 || index.row() >= mEntries.size()) return {};
    const auto &item = mEntries[index.row()];
    switch (role) {
    case RowId: return item.id;
    case FileName: return QFileInfo(item.path).fileName();
    case SourcePath: return item.path;
    case BeforeSize: return item.result ? compress::sizeText(item.result->before) : QStringLiteral("—");
    case AfterSize: return item.result ? compress::sizeText(item.result->after) : QStringLiteral("—");
    case StateText:
        if (item.result) {
            const double saved = item.result->before ? double(item.result->before - item.result->after) / item.result->before * 100 : 0;
            return (saved >= 0 ? QStringLiteral("节省 %1%") : QStringLiteral("增加 %1%")).arg(qAbs(saved), 0, 'f', 1);
        }
        return item.state;
    case DetailText: return detail(item);
    case Failed: return !item.error.isEmpty() && item.error != QStringLiteral("已停止");
    case Finished: return item.result.has_value();
    default: return {};
    }
}
QString ImageRows::append(const QString &path, bool queued) {
    ImageEntry item;
    item.id = QUuid::createUuid().toString(QUuid::Id128);
    item.path = path;
    item.state = queued ? QStringLiteral("排队中") : QStringLiteral("待处理");
    const int at = mEntries.size();
    beginInsertRows({}, at, at);
    mEntries.append(item);
    endInsertRows();
    return item.id;
}
ImageEntry *ImageRows::entry(const QString &id) {
    const auto it = std::find_if(mEntries.begin(), mEntries.end(), [&](const auto &item) { return item.id == id; });
    return it == mEntries.end() ? nullptr : &*it;
}
const ImageEntry *ImageRows::entry(const QString &id) const {
    const auto it = std::find_if(mEntries.cbegin(), mEntries.cend(), [&](const auto &item) { return item.id == id; });
    return it == mEntries.cend() ? nullptr : &*it;
}
void ImageRows::refresh(const QString &id) {
    for (int row = 0; row < mEntries.size(); ++row) if (mEntries[row].id == id) { emit dataChanged(index(row), index(row)); return; }
}
void ImageRows::clear() { beginResetModel(); mEntries.clear(); endResetModel(); }

DesktopController::DesktopController(compress::NativeTask *task, const QString &stateDir, const QString &resourceRoot, QObject *parent)
    : QObject(parent), mTask(task), mStateDir(stateDir), mResourceRoot(resourceRoot), mRows(this) {
    QFile file(QDir(mStateDir).filePath("appearance.json"));
    if (file.open(QIODevice::ReadOnly)) {
        mAppearance = QJsonDocument::fromJson(file.readAll()).object();
        if (!mAppearance.isEmpty()) mDark = mAppearance.value("theme").toString("dark") != "light";
    }
    if (mTask) {
        connect(mTask, &compress::NativeTask::finished, this, [this](const compress::Result &value) { complete(value, {}); });
        connect(mTask, &compress::NativeTask::failed, this, [this](const QString &error) { complete(std::nullopt, error); });
    }
}
DesktopController::~DesktopController() { dispose(); }
bool DesktopController::load(QString *error, bool visible) {
    if (mDisposed) { if (error) *error = QStringLiteral("图片窗口已关闭"); return false; }
    if (mQml) { if (visible) show(); return true; }
#ifdef Q_OS_WIN
    if (FAILED(SetCurrentProcessExplicitAppUserModelID(portableEdition() ? L"lifei.ImageCompress.Portable" : L"lifei.WinShun.ImageCompress"))) {
        if (error) *error = QStringLiteral("无法设置图片工具的任务栏标识");
        return false;
    }
#endif
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    QGuiApplication::setApplicationName(QStringLiteral("ImageCompress"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("图片压缩与格式转换"));
    QGuiApplication::setOrganizationName(QStringLiteral("lifei"));
    QGuiApplication::setQuitOnLastWindowClosed(false);
    // PNG is built into QtGui; the shared host does not promise a qico image plugin.
    const QIcon icon(QDir(mResourceRoot).filePath("assets/image-compress.png"));
    QGuiApplication::setWindowIcon(icon);
    const QString fontFile = portableEdition()
        ? QDir(mResourceRoot).filePath("fonts/AlibabaPuHuiTi-3-55-Regular.ttf")
        : QDir(QProcessEnvironment::systemEnvironment().value("WS_QT_DIR",
              QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Programs/WinShun")))
              .filePath("fonts/AlibabaPuHuiTi-3-55-Regular.ttf");
    QString family = QStringLiteral("Microsoft YaHei UI");
    const auto families = QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFont(fontFile));
    if (!families.isEmpty()) family = families.first();
    else if (portableEdition()) {
        if (error) *error = QStringLiteral("无法加载独立版界面字体，请完整解压后重试：") + fontFile;
        return false;
    }
    mDefaultFontFamily = family;
    applyUiFont();
    mQml = std::make_unique<QQmlApplicationEngine>();
    mPreviewProvider = new PreviewImageProvider;
    mQml->addImageProvider(QStringLiteral("converted"), mPreviewProvider);
#ifdef Q_OS_WIN
    // The bootstrap updates the Win32 environment before this DLL is loaded.
    // Read it directly: the CRT environment can predate those updates.
    const DWORD importSize = GetEnvironmentVariableW(L"WS_QT_QML_DIR", nullptr, 0);
    if (importSize) {
        std::wstring importPath(importSize, L'\0');
        const DWORD written = GetEnvironmentVariableW(L"WS_QT_QML_DIR", importPath.data(), importSize);
        if (written && written < importSize)
            mQml->addImportPath(QDir::fromNativeSeparators(QString::fromWCharArray(importPath.c_str())));
    }
#endif
    if (portableEdition())
        mQml->setImportPathList({QDir(mResourceRoot).filePath("runtime/qml"),
                                 QStringLiteral("qrc:/qt/qml"), QStringLiteral("qrc:/qt-project.org/imports")});
    mQml->rootContext()->setContextProperty(QStringLiteral("backend"), this);
    mQml->load(QUrl::fromLocalFile(QDir(mResourceRoot).filePath("ui/Main.qml")));
    if (mQml->rootObjects().isEmpty() || !(mWindow = qobject_cast<QQuickWindow *>(mQml->rootObjects().first()))) {
        if (error) *error = QStringLiteral("无法加载图片工具的 Qt 界面");
        mQml.reset(); mPreviewProvider = nullptr; return false;
    }
    mPreviewWindow = mWindow->findChild<QQuickWindow *>(QStringLiteral("imagePreviewWindow"));
    mWindow->setIcon(icon);
    mWindow->setProperty("font", QVariant::fromValue(QGuiApplication::font()));
    connect(mWindow, &QWindow::visibleChanged, this, [this](bool isVisible) {
        if (!isVisible && mClosing && !mClosedEmitted) { mClosedEmitted = true; emit closed(); }
    });
    if (visible) show();
    return true;
}
QQuickWindow *DesktopController::window() const { return mWindow.data(); }
void DesktopController::show() {
    if (!mWindow || mClosing || mDisposed) return;
    if (mWindow->windowState() == Qt::WindowMinimized) mWindow->showNormal(); else mWindow->show();
    caption(); mWindow->raise(); mWindow->requestActivate();
}
void DesktopController::dispose() {
    if (mDisposed) return;
    mDisposed = true; mClosing = true; mPending.clear();
    if (mTask && mTask->busy()) mTask->cancel();
    mQml.reset(); mWindow = nullptr; mPreviewWindow = nullptr; mPreviewProvider = nullptr;
}
QString DesktopController::outputFormat() const { return mMode == "jpeg" ? QStringLiteral("jpg") : mFormat; }
void DesktopController::setMode(const QString &value) {
    static const QSet<QString> modes = {"smart","lossless","jpeg","high","extreme","lossy"};
    if (!modes.contains(value) || value == mMode) return;
    if (value == "jpeg") mQuality = 90;
    mMode = value; emit settingsChanged();
}
void DesktopController::setOutputFormat(const QString &value) {
    static const QSet<QString> formats = {"auto","png","jpg","webp","avif","heic","tiff"};
    if (!formats.contains(value) || mFormat == value) return;
    mFormat = value; emit settingsChanged();
}
void DesktopController::setQuality(int value) { if (value >= 1 && value <= 95 && value != mQuality) { mQuality = value; emit settingsChanged(); } }
void DesktopController::setOutputDir(const QString &value) { if (value != mOutput) { mOutput = value; emit settingsChanged(); } }
void DesktopController::setAutoDrop(bool value) { if (value != mAuto) { mAuto = value; emit settingsChanged(); } }
bool DesktopController::busy() const { return !mCurrent.isEmpty() || !mPending.isEmpty() || (mTask && mTask->busy()); }
bool DesktopController::canClose() const { return mClosing && !busy(); }
void DesktopController::setNotice(const QString &value) { mNotice = value; emit stateChanged(); }
QString DesktopController::summary() const {
    int finished = 0, errors = 0; qint64 saved = 0;
    for (const auto &item : mRows.entries()) {
        if (item.result) { ++finished; saved += item.result->before - item.result->after; }
        else if (!item.error.isEmpty() && item.error != QStringLiteral("已停止")) ++errors;
    }
    QStringList parts{QStringLiteral("%1 张图片").arg(count())};
    if (finished) parts << QStringLiteral("已完成 %1 张").arg(finished) << (saved >= 0 ? QStringLiteral("节省 ") : QStringLiteral("增加 ")) + compress::sizeText(qAbs(saved));
    if (errors) parts << QStringLiteral("失败 %1 张").arg(errors);
    return parts.join(QStringLiteral("，"));
}
compress::Options DesktopController::options(const QString &requestedMode) const {
    const QString selected = requestedMode == "current" ? mMode : requestedMode;
    compress::Options value;
    value.mode = selected == "jpeg" ? QStringLiteral("lossy") : selected;
    value.format = selected == "jpeg" ? QStringLiteral("jpg") : requestedMode == "current" ? mFormat : QStringLiteral("auto");
    value.quality = requestedMode == "current" ? mQuality : selected == "jpeg" ? 90 : 80;
    value.outputDir = requestedMode == "current" ? mOutput : QString();
    if (requestedMode == "current" && value.format != "auto") {
        value.svgScale = mSvgScale;
        value.svgWidth = mSvgWidth;
        value.svgHeight = mSvgHeight;
    }
    value.validate(); return value;
}
void DesktopController::setSvgSize(int scale, int width, int height) {
    mSvgScale = scale;
    mSvgWidth = width;
    mSvgHeight = height;
}
QStringList DesktopController::addPaths(const QStringList &paths, bool autoStart, const QString &requestedMode) {
    if (mClosing || mDisposed) return {};
    try {
        const auto settings = options(requestedMode);
        const auto files = collect(paths, 1000 - count());
        QStringList ids;
        for (const auto &path : files) {
            const auto id = mRows.append(path, autoStart); ids.append(id);
            if (autoStart) mPending.enqueue({id, settings});
        }
        setNotice({});
        if (autoStart) scheduleNext();
        return ids;
    } catch (const std::exception &error) { setNotice(QString::fromUtf8(error.what())); return {}; }
}
void DesktopController::dropUrls(const QVariantList &values) {
    QStringList paths;
    for (const auto &value : values) {
        const QUrl url = value.canConvert<QUrl>() ? value.toUrl() : QUrl(value.toString());
        if (!url.isLocalFile()) { setNotice(QStringLiteral("请拖入本地图片或文件夹")); return; }
        paths.append(url.toLocalFile());
    }
    addPaths(paths, mAuto);
}
void DesktopController::select(const QString &id, bool extend) {
    if (!mRows.entry(id)) return;
    if (!extend) mSelected = {id};
    else if (mSelected.contains(id)) mSelected.removeAll(id);
    else mSelected.append(id);
    emit selectionChanged(); showDetail();
}
void DesktopController::showDetail() {
    if (mSelected.isEmpty()) return;
    if (const auto *item = mRows.entry(mSelected.first()))
        setNotice(item->error.isEmpty() ? detail(*item) : item->path);
}
void DesktopController::openFolder() {
    const ImageEntry *item = !mSelected.isEmpty() ? mRows.entry(mSelected.first()) : mRows.entries().isEmpty() ? nullptr : &mRows.entries().last();
    if (!item) return;
    const QString directory = QFileInfo(item->result ? item->result->output : item->path).absolutePath();
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(directory))) setNotice(QStringLiteral("无法打开输出文件夹：") + directory);
}
void DesktopController::openImage(const QString &id) {
    const auto *item = mRows.entry(id);
    if (!item || !mPreviewProvider || mDisposed || mClosing) return;
    const QString path = item->result ? item->result->output : item->path;
    if (!QFileInfo(path).isFile()) { setNotice(QStringLiteral("图片文件不存在：") + path); return; }
    emit imagePreviewRequested(mPreviewProvider->setFile(path), QFileInfo(path).fileName());
    caption();
}
void DesktopController::start() {
    if (mClosing || mDisposed) return;
    try {
        const auto settings = options();
        QSet<QString> queued;
        for (const auto &work : mPending) queued.insert(work.id);
        for (const auto &entry : mRows.entries()) {
            const QString id = entry.id;
            if ((!mSelected.isEmpty() && !mSelected.contains(id)) || queued.contains(id) || id == mCurrent) continue;
            auto *item = mRows.entry(id); item->state = QStringLiteral("排队中"); item->error.clear(); item->result.reset();
            mPending.enqueue({id, settings}); mRows.refresh(id);
        }
        emit stateChanged(); scheduleNext();
    } catch (const std::exception &error) { setNotice(QString::fromUtf8(error.what())); }
}
void DesktopController::stop() {
    while (!mPending.isEmpty()) {
        const auto id = mPending.dequeue().id;
        if (auto *item = mRows.entry(id)) item->state = QStringLiteral("已停止");
        mRows.refresh(id);
    }
    if (mTask && mTask->busy()) { setNotice(QStringLiteral("正在停止，将保留已完成的图片")); mTask->cancel(); }
    else setNotice({});
}
void DesktopController::clear() {
    if (busy()) { setNotice(QStringLiteral("请先停止或等待当前任务完成")); return; }
    mRows.clear(); mSelected.clear(); emit selectionChanged(); setNotice({});
}
void DesktopController::scheduleNext() {
    if (mScheduled || mDisposed) return;
    mScheduled = true;
    QTimer::singleShot(0, this, [this] { mScheduled = false; processNext(); });
}
void DesktopController::processNext() {
    if (mDisposed || !mCurrent.isEmpty() || (mTask && mTask->busy())) return;
    if (mClosing) { finishClose(); return; }
    if (mPending.isEmpty()) return;
    const auto work = mPending.dequeue();
    if (!mRows.entry(work.id)) { scheduleNext(); return; }
    mCurrent = work.id;
    mRows.entry(work.id)->state = QStringLiteral("处理中");
    mRows.refresh(work.id); emit stateChanged();
    if (!mTask) { complete(std::nullopt, QStringLiteral("图片处理进程不可用")); return; }
    try { mTask->start(mRows.entry(work.id)->path, work.options); }
    catch (const std::exception &error) { complete(std::nullopt, QString::fromUtf8(error.what())); }
}
void DesktopController::complete(const std::optional<compress::Result> &value, const QString &error) {
    if (mDisposed || mCurrent.isEmpty()) return;
    const auto id = mCurrent; mCurrent.clear();
    if (auto *item = mRows.entry(id)) {
        item->result = value; item->error = error;
        item->state = value ? QStringLiteral("已完成") : error == QStringLiteral("已停止") ? QStringLiteral("已停止") : QStringLiteral("失败");
        mRows.refresh(id);
    }
    showDetail(); emit stateChanged();
    if (mClosing) finishClose(); else scheduleNext();
}
void DesktopController::close() { if (mDisposed) return; mClosing = true; stop(); finishClose(); }
void DesktopController::finishClose() {
    if (!mClosing || busy() || mDisposed) return;
    emit stateChanged();
    if (mWindow && mWindow->isVisible()) mWindow->close();
    else if (!mClosedEmitted) { mClosedEmitted = true; emit closed(); }
}
void DesktopController::applyAppearance(const QJsonObject &appearance) {
    if (mDisposed) return;
    mAppearance = appearance;
    mDark = appearance.value("theme").toString("dark") != "light";
    if (!mDefaultFontFamily.isEmpty()) applyUiFont();
    emit appearanceChanged(); caption();
    QSaveFile file(QDir(mStateDir).filePath("appearance.json"));
    if (!QDir().mkpath(mStateDir) || !file.open(QIODevice::WriteOnly) ||
        file.write(QJsonDocument(mAppearance).toJson(QJsonDocument::Compact)) < 0 || !file.commit())
        setNotice(QStringLiteral("无法保存主题设置：") + file.errorString());
}
void DesktopController::applyUiFont() {
    const auto requested = mAppearance.value("resolvedUiFont").toString().trimmed();
    const auto family = !requested.isEmpty() && QFontDatabase::families().contains(requested, Qt::CaseInsensitive)
        ? requested : mDefaultFontFamily;
    QFont font(family);
    font.setPixelSize(14);
    font.setHintingPreference(QFont::PreferVerticalHinting);
    font.setStyleStrategy(QFont::StyleStrategy(font.styleStrategy() | QFont::NoSubpixelAntialias));
    QGuiApplication::setFont(font);
    if (mWindow) mWindow->setProperty("font", QVariant::fromValue(font));
}
void DesktopController::caption() {
    applyWindowFrame(mWindow, mAppearance, mDark);
    if (mPreviewWindow && mPreviewWindow->isVisible()) applyWindowFrame(mPreviewWindow, mAppearance, mDark);
}
QStringList DesktopController::choosePaths(bool folder, const QString &title, const QString &initial) {
    if (mClosing || mDisposed) return {};
#ifdef Q_OS_WIN
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) { setNotice(QStringLiteral("无法打开文件选择窗口")); return {}; }
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(result)) { setNotice(QStringLiteral("无法打开文件选择窗口")); return {}; }
    FILEOPENDIALOGOPTIONS flags{};
    result = dialog->GetOptions(&flags);
    if (SUCCEEDED(result)) result = dialog->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR |
        (folder ? FOS_PICKFOLDERS : FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST));
    if (SUCCEEDED(result)) result = dialog->SetTitle(title.toStdWString().c_str());
    if (!folder && SUCCEEDED(result)) {
        const COMDLG_FILTERSPEC filters[] = {{L"图片",L"*.png;*.jpg;*.jpeg;*.jfif;*.webp;*.avif;*.heic;*.heif;*.bmp;*.tif;*.tiff;*.gif;*.ico;*.svg"},{L"所有文件",L"*.*"}};
        result = dialog->SetFileTypes(2, filters);
    }
    if (!initial.isEmpty()) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.toStdWString().c_str(), nullptr, IID_PPV_ARGS(&item)))) dialog->SetFolder(item.Get());
    }
    if (SUCCEEDED(result)) result = dialog->Show(mWindow ? reinterpret_cast<HWND>(mWindow->winId()) : nullptr);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    if (folder && SUCCEEDED(result)) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        result = dialog->GetResult(&item);
        PWSTR path = nullptr;
        if (SUCCEEDED(result)) result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
        const QString selected = SUCCEEDED(result) ? QString::fromWCharArray(path) : QString();
        CoTaskMemFree(path);
        if (SUCCEEDED(result)) return {selected};
    }
    Microsoft::WRL::ComPtr<IShellItemArray> items;
    if (SUCCEEDED(result)) result = dialog->GetResults(&items);
    DWORD count = 0;
    if (SUCCEEDED(result)) result = items->GetCount(&count);
    QStringList paths;
    for (DWORD index = 0; SUCCEEDED(result) && index < count; ++index) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        result = items->GetItemAt(index, &item);
        PWSTR path = nullptr;
        if (SUCCEEDED(result)) result = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
        if (SUCCEEDED(result)) paths.append(QString::fromWCharArray(path));
        CoTaskMemFree(path);
    }
    if (FAILED(result)) { setNotice(QStringLiteral("无法读取所选位置")); return {}; }
    return paths;
#else
    Q_UNUSED(folder); Q_UNUSED(title); Q_UNUSED(initial);
    setNotice(QStringLiteral("文件选择窗口仅支持 Windows")); return {};
#endif
}
void DesktopController::pickFiles() { const auto paths = choosePaths(false, QStringLiteral("添加图片")); if (!paths.isEmpty()) addPaths(paths); }
void DesktopController::pickFolder() { const auto paths = choosePaths(true, QStringLiteral("添加图片文件夹")); if (!paths.isEmpty()) addPaths(paths); }
void DesktopController::pickOutput() { const auto paths = choosePaths(true, QStringLiteral("选择输出文件夹"), mOutput); if (!paths.isEmpty()) setOutputDir(paths.first()); }
