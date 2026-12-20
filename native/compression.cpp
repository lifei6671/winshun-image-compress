#include "compression.h"
#include "quality.h"
#include "codec_io.h"
#include "containers.h"
#include <QtEndian>
#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QJsonArray>
#include <QProcess>
#include <QPainter>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <climits>
#include <stdexcept>

namespace compress {
static void fail(const QString &message) { throw std::runtime_error(message.toUtf8().constData()); }
QJsonObject Options::json() const {
    return {{"mode", mode}, {"format", format}, {"quality", quality}, {"outputDir", outputDir},
            {"svgScale", svgScale}, {"svgWidth", svgWidth}, {"svgHeight", svgHeight}};
}
Options Options::fromJson(const QJsonObject &v) {
    Options out;
    out.mode = v.value("mode").toString("smart");
    out.format = v.value("format").toString("auto");
    out.quality = v.value("quality").toInt(80);
    out.outputDir = v.value("outputDir").toString();
    out.svgScale = v.value("svgScale").toInt(1);
    out.svgWidth = v.value("svgWidth").toInt();
    out.svgHeight = v.value("svgHeight").toInt();
    if (out.mode == "jpeg") {
        out.mode = "lossy";
        out.format = "jpg";
        if (!v.contains("quality"))
            out.quality = 90;
    }
    out.validate();
    return out;
}
void Options::validate() const {
    if (!QStringList{"smart", "high", "extreme", "lossy", "lossless"}.contains(mode))
        fail(QStringLiteral("不支持此压缩方式"));
    if (!QStringList{"auto", "png", "jpg", "jpeg", "webp", "avif", "heic", "heif", "tiff", "gif", "bmp",
                     "ico"}
             .contains(format))
        fail(QStringLiteral("不支持此输出格式"));
    if (quality < 1 || quality > 95)
        fail(QStringLiteral("质量应为 1 至 95"));
    if (svgScale < 1 || svgScale > 3 || svgWidth < 0 || svgHeight < 0 ||
        svgWidth > 32768 || svgHeight > 32768 || qint64(svgWidth) * svgHeight > 36000000)
        fail(QStringLiteral("SVG 倍率应为 1 至 3，单边最多 32768 像素，总像素不超过 3600 万"));
    if (svgScale != 1 && (svgWidth || svgHeight))
        fail(QStringLiteral("SVG 倍率与自定义尺寸不能同时设置"));
}
Policy policy(const Options &o) {
    if (o.mode == "lossless")
        return {95, 1, 18, 1, 1, 0, 0, 100};
    if (o.mode == "high")
        return {90, 6, 18, .985, .951, 22, 3, 80};
    if (o.mode == "extreme")
        return {61, 6, 12, .93, .84, 54, 18, 48};
    if (o.mode == "lossy") {
        const int q = o.quality;
        return {q,
                5,
                12,
                .92 + .00065 * q,
                .81 + .0015 * q,
                qRound(58 - .36 * q),
                std::max(2, qRound(23 - .2 * q)),
                35 + .45 * q};
    }
    return {};
}
QString sizeText(qint64 n) {
    const QStringList units = {"B", "KB", "MB", "GB"};
    double value = double(n);
    int i = 0;
    while (value >= 1024 && i < 3) {
        value /= 1024;
        ++i;
    }
    return QString::number(value, 'f', i ? 1 : 0) + " " + units[i];
}
static QByteArray tool(const QString &name, const QStringList &args, const QByteArray &input,
                       qint64 deadline) {
    if (QDateTime::currentMSecsSinceEpoch() >= deadline)
        fail(QStringLiteral("已到处理时限"));
    const QString exe = QCoreApplication::applicationDirPath() + "/bin/" + name;
    QProcess proc;
    proc.start(exe, args);
    if (!proc.waitForStarted(1000))
        fail(QStringLiteral("无法启动编码器：") + name);
    if (!input.isEmpty())
        proc.write(input);
    proc.closeWriteChannel();
    const qint64 remaining = deadline - QDateTime::currentMSecsSinceEpoch();
    if (remaining <= 0 || !proc.waitForFinished(int(std::min<qint64>(remaining, INT_MAX)))) {
        proc.kill();
        proc.waitForFinished();
        fail(QStringLiteral("编码器达到处理时限：") + name);
    }
    const auto bytes = proc.readAllStandardOutput();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0 || bytes.isEmpty())
        fail(QStringLiteral("编码器失败：") + QString::fromUtf8(proc.readAllStandardError()).left(300));
    return bytes;
}
static bool xmlInput(QByteArrayView data) {
    if (data.startsWith("\xef\xbb\xbf"))
        data = data.sliced(3);
    return data.trimmed().startsWith('<');
}
static codec::Image renderSvg(const QByteArray &raw, const Options &options, qint64 deadline) {
    const auto bytes = tool("svg-tool.exe", {"render", QString::number(options.svgScale),
        QString::number(options.svgWidth), QString::number(options.svgHeight)}, raw, deadline);
    if (bytes.size() < 8)
        fail(QStringLiteral("SVG 渲染结果不完整"));
    const int w = qFromLittleEndian<qint32>(bytes.constData());
    const int h = qFromLittleEndian<qint32>(bytes.constData() + 4);
    codec::container::dimensions(w, h, 0, raw.size());
    if (bytes.size() != 8 + qint64(w) * h * 4)
        fail(QStringLiteral("SVG 渲染尺寸不匹配"));
    codec::Image image;
    image.format = "svg";
    image.size = QSize(w, h);
    QImage view(reinterpret_cast<const uchar *>(bytes.constData() + 8), w, h, w * 4,
                QImage::Format_RGBA8888_Premultiplied);
    image.pixels = view.convertToFormat(QImage::Format_RGBA8888);
    if (image.pixels.isNull())
        fail(QStringLiteral("SVG 转换内存不足"));
    image.alpha = true;
    return image;
}
QImage preview(const QByteArray &raw) {
    if (raw.size() > 128 * 1024 * 1024)
        fail(QStringLiteral("源文件超过 128 MiB"));
    if (xmlInput(raw))
        return renderSvg(raw, {}, QDateTime::currentMSecsSinceEpoch() + 12000).pixels;
    return codec::displayed(codec::decode(raw));
}
static QJsonObject nativeErrors(const QImage &reference, const QImage &candidate, int depth,
                                const Options &options) {
    const QImage a = reference.convertToFormat(QImage::Format_RGBA64),
                 b = candidate.convertToFormat(QImage::Format_RGBA64);
    if (a.size() != b.size())
        return {};
    double squared = 0, worst = 0;
    int peak = 0;
    for (int y = 0; y < a.height(); y += 8)
        for (int x = 0; x < a.width(); x += 8) {
            double absSum = 0;
            int count = 0;
            for (int yy = y; yy < std::min(y + 8, a.height()); ++yy) {
                const auto *ar = reinterpret_cast<const QRgba64 *>(a.constScanLine(yy));
                const auto *br = reinterpret_cast<const QRgba64 *>(b.constScanLine(yy));
                for (int xx = x; xx < std::min(x + 8, a.width()); ++xx) {
                    const int diffs[] = {int(ar[xx].red()) - br[xx].red(),
                                         int(ar[xx].green()) - br[xx].green(),
                                         int(ar[xx].blue()) - br[xx].blue()};
                    for (int value : diffs) {
                        squared += double(value) * value;
                        absSum += std::abs(value);
                        peak = std::max(peak, std::abs(value));
                        ++count;
                    }
                }
            }
            worst = std::max(worst, absSum / count);
        }
    const double rmse = std::sqrt(squared / (3. * a.width() * a.height()));
    QString mode = options.mode;
    if (mode == "lossy")
        mode = options.quality >= 88 ? "high" : options.quality < 65 ? "extreme" : "smart";
    const double scale = 65535. / 255;
    const double r = mode == "high" ? 1.8 : mode == "extreme" ? 6.5 : 3.6;
    const double w = mode == "high" ? 5 : mode == "extreme" ? 17 : 10;
    const double p = mode == "high" ? 36 : mode == "extreme" ? 95 : 65;
    if (rmse > r * scale || worst > w * scale || peak > p * scale)
        return {};
    return {{"native_depth", depth},
            {"rmse_255", rmse / scale},
            {"worst_block_255", worst / scale},
            {"peak_255", peak / scale}};
}
class Search {
  public:
    codec::Image source, reference;
    QImage displayReference;
    QString target, retainedSuffix;
    QByteArray best;
    QString note;
    Options options;
    Policy settings;
    Checkpoint checkpoint;
    qint64 deadline;
    QTemporaryDir scratch;
    int attempts = 0;
    double encodeMs = 0, qualityMs = 0;
    QJsonObject score;
    Features features;
    QString failure;
    bool same() const { return source.format == target; }
    QJsonObject metrics() const {
        return {{"attempts", attempts},
                {"encode_s", encodeMs / 1000},
                {"quality_s", qualityMs / 1000},
                {"score", score},
                {"kind", features.kind}};
    }
    QString suffix() const {
        if (target == "heic") {
            if (options.format == "heif")
                return ".heif";
            if (same() && options.format == "auto" &&
                QStringList{"heic", "heif"}.contains(retainedSuffix.toLower()))
                return "." + retainedSuffix;
            return ".heic";
        }
        return target == "jpg" ? ".jpg" : "." + target;
    }
    void retain(const QByteArray &data, const QString &description, QJsonObject quality = {}) {
        best = data;
        note = description;
        score = quality;
        checkpoint(best, note, suffix(), same(), metrics());
    }
    bool available() const {
        return attempts < settings.attempts && QDateTime::currentMSecsSinceEpoch() < deadline;
    }
    bool attempt(const std::function<QByteArray()> &encode, const QString &label, bool strict = false) {
        if (!available())
            return false;
        ++attempts;
        try {
            QElapsedTimer elapsed;
            elapsed.start();
            QByteArray data;
            try {
                data = encode();
            } catch (...) {
                encodeMs += elapsed.elapsed();
                throw;
            }
            encodeMs += elapsed.elapsed();
            if (data.isEmpty() || (!best.isEmpty() && data.size() >= best.size()))
                return false;
            elapsed.restart();
            QJsonObject report;
            try {
                const bool lossyAnimation = !strict && reference.frames > 1;
                const auto decoded = codec::decode(data, lossyAnimation ? source.format : QString());
                QString reason;
                auto checkFrame = [&](const QImage &a, const QImage &b) {
                    return evaluate(a, b).meets(settings);
                };
                if (!codec::compatible(reference, decoded, strict, &reason, checkFrame)) {
                    failure = reason;
                    qualityMs += elapsed.elapsed();
                    return false;
                }
                if (reference.frames > 1) {
                    report.insert("frames", reference.frames);
                } else if (!strict) {
                    const QImage &ref = displayReference;
                    const QImage out = codec::displayed(decoded);
                    auto checked = evaluate(ref, out);
                    if (!checked.meets(settings)) {
                        qualityMs += elapsed.elapsed();
                        return false;
                    }
                    report = checked.json();
                    if (source.depth > 8) {
                        const auto native =
                            nativeErrors(reference.pixels, decoded.pixels, reference.depth, options);
                        if (native.isEmpty()) {
                            qualityMs += elapsed.elapsed();
                            return false;
                        }
                        report.insert("native_precision", native);
                    }
                    if (std::min(ref.width(), ref.height()) >= 8) {
                        const double value = perceptual(ref, out, scratch.path(), deadline);
                        report.insert("ssimulacra2", value);
                        if (value < settings.perceptual) {
                            qualityMs += elapsed.elapsed();
                            return false;
                        }
                        if (std::min(ref.width(), ref.height()) >= 128) {
                            const QPoint at = checked.worst;
                            const QRect box(std::clamp(at.x() - 60, 0, ref.width() - 128),
                                            std::clamp(at.y() - 60, 0, ref.height() - 128), 128, 128);
                            const double detail =
                                perceptual(ref.copy(box), out.copy(box), scratch.path(), deadline);
                            report.insert("ssimulacra2_detail", detail);
                            if (detail < settings.perceptual - 8) {
                                qualityMs += elapsed.elapsed();
                                return false;
                            }
                        }
                    }
                }
            } catch (...) {
                qualityMs += elapsed.elapsed();
                throw;
            }
            qualityMs += elapsed.elapsed();
            retain(data, label, report);
            return true;
        } catch (const std::exception &e) {
            failure = QString::fromUtf8(e.what());
            return false;
        }
    }
    codec::Plan plan() const {
        codec::Plan p;
        p.quality = settings.quality;
        p.threads = 2;
        return p;
    }
    void animation() {
        auto p = plan();
        p.method = 2;
        if (target == "gif") {
            // prepare() already chose the palette and timing. Verify every resulting pixel.
            p.lossless = true;
            if (attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("GIF 动画转换"), true)
                && available()) {
                const auto gif = best;
                attempt([&] { return tool("gifsicle/gifsicle.exe", {"-O2", "--careful", "-"}, gif, deadline); },
                        QStringLiteral("GIF 动画转换与优化"), true);
            }
            return;
        }
        if (options.mode == "extreme" || options.mode == "lossy") {
            if (attempt([&] { return codec::encode(reference, target, p); },
                        QStringLiteral("WebP 动画，质量 %1").arg(p.quality)))
                return;
        }
        p.lossless = true;
        attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("WebP 动画无损转换"), true);
    }
    void lossless() {
        if (target == "jpg" && !same()) {
            if (source.format == "svg")
                fail(QStringLiteral("SVG 无法无损转为 JPG。请选择「高质量 JPEG」，或将输出格式改为 PNG。"));
            fail(QStringLiteral("其他格式无法无损转为 JPG。请将画质改为「高质量 JPEG」。"));
        }
        auto p = plan();
        p.lossless = true;
        if (same() && target == "png") {
            attempt(
                [&] {
                    return tool("oxipng/oxipng.exe",
                                {"-q", "-o", "1", "--threads", "2", "--nx", "--stdout", "-"}, source.raw,
                                deadline);
                },
                QStringLiteral("PNG 无损优化"), true);
        } else if (same() && target == "jpg") {
            attempt(
                [&] {
                    return tool("jpegtran.exe", {"-copy", "all", "-optimize", "-progressive"}, source.raw,
                                deadline);
                },
                QStringLiteral("JPEG 系数无损优化"), true);
        } else if (same() && target == "gif") {
            attempt(
                [&] {
                    return tool("gifsicle/gifsicle.exe", {"-O2", "--careful", "-"}, source.raw, deadline);
                },
                QStringLiteral("GIF 帧无损优化"), true);
        } else if (!(same() && (target == "heic" || target == "ico" || target == "avif"))) {
            attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("逐像素验证无损编码"),
                    true);
        }
    }
    void png() {
        // A small vector gradient can pass the global quality thresholds after
        // quantization while showing visible bands. Preserve the rendered pixels.
        if (source.format == "svg" && (options.mode == "smart" || options.mode == "high")) {
            lossless();
            if (!best.isEmpty() && available()) {
                const auto rendered = best;
                attempt([&] {
                    return tool("oxipng/oxipng.exe", {"-q", "-o", "1", "--threads", "2", "--stdout", "-"},
                                rendered, deadline);
                }, QStringLiteral("SVG 渲染，PNG 无损优化"), true);
            }
            return;
        }
        if (same())
            lossless();
        else {
            auto p = plan();
            p.lossless = true;
            attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("PNG 保真转换"));
        }
        if (source.indexed && same())
            return;
        const int quality = settings.quality;
        const bool small = features.colors <= 128;
        auto p = plan();
        p.colors = small ? std::max(2, features.colors) : (quality < 75 ? 192 : 256);
        p.dither = small ? 0 : features.gradient > .3 ? .68 : .35;
        p.minQuality = std::max(1, quality - (features.kind == "photo" ? 42 : 32));
        const bool accepted = attempt([&] { return codec::encode(reference, target, p); },
                                      QStringLiteral("PNG 调色板 %1 色").arg(p.colors));
        if (!small && available()) {
            if (accepted) {
                p.colors = std::max(16, p.colors / 2);
                p.dither = std::max(0., p.dither - .28);
            } else {
                p.colors = 256;
                p.dither =
                    features.kind == "photo" && features.gradient > .3 ? .28 : std::min(1., p.dither + .25);
                p.minQuality = std::max(1, p.minQuality - 8);
            }
            attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("PNG 自适应量化"));
        }
        if (!best.isEmpty() && best != source.raw && available()) {
            const QByteArray winner = best;
            attempt(
                [&] {
                    return tool("oxipng/oxipng.exe", {"-q", "-o", "1", "--threads", "2", "--stdout", "-"},
                                winner, deadline);
                },
                note + QStringLiteral("，Oxipng"));
        }
    }
    void jpeg() {
        auto p = plan();
        p.sampling = features.kind == "graphic" ? 444 : features.kind == "mixed" ? 422 : 420;
        auto encodeMoz = [&] {
            QImage work = codec::jpegPixels(reference);
            QByteArray ppm;
            QBuffer buffer(&ppm);
            buffer.open(QIODevice::WriteOnly);
            if (!work.save(&buffer, "PPM"))
                fail(QStringLiteral("无法准备 JPEG 输入"));
            const QString sample = p.sampling == 444   ? "1x1,1x1,1x1"
                                   : p.sampling == 422 ? "2x1,1x1,1x1"
                                                       : "2x2,1x1,1x1";
            return codec::jpegMetadata(
                reference, tool("mozjpeg/cjpeg.exe",
                                {"-quality", QString::number(p.quality), "-sample", sample, "-progressive"},
                                ppm, deadline));
        };
        const bool accepted =
            attempt(encodeMoz, QStringLiteral("MozJPEG，质量 %1，%2").arg(p.quality).arg(p.sampling));
        if (options.mode == "lossy" && accepted)
            return;
        if (!accepted)
            attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("JPEG 兼容编码"));
        p.quality = std::clamp(p.quality + (accepted ? -8 : 7), 1, 95);
        if (!accepted)
            p.sampling = 444;
        attempt(encodeMoz, QStringLiteral("MozJPEG 自适应，质量 %1").arg(p.quality));
        if (best.isEmpty()) {
            p.quality = 95;
            p.sampling = 444;
            attempt(encodeMoz, QStringLiteral("MozJPEG 高质量 4:4:4"));
        }
    }
    void modern() {
        auto p = plan();
        const auto pixels = qint64(source.pixels.width()) * source.pixels.height();
        p.sampling = features.kind == "photo" ? 420 : features.kind == "mixed" ? 422 : 444;
        p.threads = pixels >= 1000000 ? 2 : 1;
        p.speed = pixels > 4000000 ? 9 : options.mode == "high" ? 5 : 7;
        p.method = pixels > 1500000 ? 3 : 5;
        if (target == "webp" && (features.kind != "photo" || features.transparent)) {
            p.lossless = true;
            attempt([&] { return codec::encode(reference, target, p); }, QStringLiteral("WebP 像素保真编码"),
                    true);
            p.lossless = false;
        }
        if (target == "avif")
            p.quality = std::max(32, p.quality - 20);
        if (target == "heic")
            p.quality = options.mode == "smart"     ? 58
                        : options.mode == "high"    ? 76
                        : options.mode == "extreme" ? 42
                                                    : options.quality;
        const bool accepted = attempt([&] { return codec::encode(reference, target, p); },
                                      QStringLiteral("%1，质量 %2").arg(target.toUpper()).arg(p.quality));
        if (options.mode == "lossy" && accepted)
            return;
        p.quality = std::clamp(p.quality + (accepted ? -10 : 13), 1, 95);
        if (!accepted)
            p.sampling = 444;
        attempt([&] { return codec::encode(reference, target, p); },
                QStringLiteral("%1 自适应，质量 %2").arg(target.toUpper()).arg(p.quality));
        if (best.isEmpty()) {
            p.quality = 95;
            p.sampling = 444;
            if (target == "webp")
                p.lossless = true;
            attempt([&] { return codec::encode(reference, target, p); },
                    QStringLiteral("%1 高质量回退").arg(target.toUpper()));
        }
    }
};
void process(const QString &path, const Options &options, const Checkpoint &checkpoint, qint64 deadline) {
    options.validate();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        fail(QStringLiteral("无法读取图片：") + file.errorString());
    if (file.size() > 128 * 1024 * 1024)
        fail(QStringLiteral("源文件超过 128 MiB"));
    const QByteArray raw = file.read(128 * 1024 * 1024 + 1);
    if (raw.size() > 128 * 1024 * 1024)
        fail(QStringLiteral("源文件超过 128 MiB"));
    Search search;
    search.options = options;
    search.settings = policy(options);
    search.checkpoint = checkpoint;
    search.deadline = deadline;
    search.retainedSuffix = QFileInfo(path).suffix();
    const bool svg = xmlInput(raw);
    if (svg && options.format == "auto") {
        const auto result = tool("svg-tool.exe", {"optimize", options.mode}, raw, deadline);
        const bool protectedSvg = result == "P";
        const bool smaller = !protectedSvg && result != "S" && result.size() < raw.size();
        const QString note = smaller ? QStringLiteral("SVG 矢量优化")
            : protectedSvg ? QStringLiteral("含动态内容、外部引用或嵌入资源，保留原始 SVG")
                           : QStringLiteral("保留原始 SVG");
        checkpoint(smaller ? result : raw, note, ".svg", true, {{"kind", "svg"}});
        return;
    }
    search.source = svg ? renderSvg(raw, options, deadline) : codec::decode(raw, options.format);
    search.target = options.format == "auto" ? search.source.format : codec::canonical(options.format);
    if (search.same())
        search.retain(raw, QStringLiteral("保留原始内容"));
    if (search.same() && search.source.preserveAnimation)
        return;
    if (!search.source.protectedReason.isEmpty()) {
        if (!search.same())
            fail(QStringLiteral("无法安全转换：") + search.source.protectedReason);
        search.note = QStringLiteral("保留原始内容：") + search.source.protectedReason;
        checkpoint(search.best, search.note, search.suffix(), true, search.metrics());
        return;
    }
    search.reference = codec::prepare(search.source, search.target, options.mode == "lossless");
    search.source.animation.clear();
    if (search.source.frames > 1) {
        if (search.same())
            search.lossless();
        else if (!search.reference.animation.isEmpty())
            search.animation();
        else
            fail(QStringLiteral("动画或多页图片仅支持原格式"));
    } else if (options.mode == "lossless") {
        search.lossless();
    } else {
        search.displayReference = codec::displayed(search.reference);
        if (search.target == "jpg" && search.displayReference.hasAlphaChannel()) {
            QImage white(search.displayReference.size(), QImage::Format_RGB32);
            white.fill(Qt::white);
            QPainter painter(&white);
            painter.drawImage(0, 0, search.displayReference);
            painter.end();
            search.displayReference = white;
        }
        search.features = analyze(search.reference.pixels);
        if (search.target == "png")
            search.png();
        else if (search.target == "jpg")
            search.jpeg();
        else if (QStringList{"webp", "avif", "heic"}.contains(search.target))
            search.modern();
        else
            search.lossless();
    }
    if (search.best.isEmpty())
        fail(QStringLiteral("没有满足像素、显示语义及画质要求的候选结果：") + search.failure);
    if (search.best == raw && !search.failure.isEmpty())
        search.note = QStringLiteral("保留原始内容：") + search.failure;
    checkpoint(search.best, search.note, search.suffix(), search.same(), search.metrics());
}
} // namespace compress
