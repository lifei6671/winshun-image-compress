#include "quality.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSet>
#include <QHash>
#include <QList>
#include <QPointF>
#include <QImageWriter>
#include <climits>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <ZXing/ReadBarcode.h>
#include <ZXing/ReaderOptions.h>

namespace compress {
static QImage rgb(const QImage &im) { return im.convertToFormat(QImage::Format_ARGB32); }

Features analyze(const QImage &source) {
    const QImage im = rgb(source.scaled(192, 192, Qt::KeepAspectRatio, Qt::FastTransformation));
    QSet<QRgb> colors;
    double edges = 0, smooth = 0, flat = 0, total = 0;
    bool transparent = false;
    for (int y = 0; y < im.height(); ++y) {
        const auto *row = reinterpret_cast<const QRgb *>(im.constScanLine(y));
        for (int x = 0; x < im.width(); ++x) {
            colors.insert(row[x]);
            transparent |= qAlpha(row[x]) != 255;
            for (const QPoint offset : {QPoint(1, 0), QPoint(0, 1)}) {
                const int xx = (x + offset.x()) % im.width(), yy = (y + offset.y()) % im.height();
                const int diff = std::abs(qGray(row[x]) - qGray(im.pixel(xx, yy)));
                ++total;
                edges += diff >= 35;
                smooth += diff >= 1 && diff <= 8;
                flat += diff == 0;
            }
        }
    }
    const double f = flat / total;
    return {colors.size() <= 128 || f > .65  ? QStringLiteral("graphic")
            : f > .32 || colors.size() < 600 ? QStringLiteral("mixed")
                                             : QStringLiteral("photo"),
            int(colors.size()), smooth / total, edges / total, transparent};
}

static double ssimRegion(const QImage &a, const QImage &b, int ox, int oy, int w, int h) {
    double meanA = 0, meanB = 0, sqA = 0, sqB = 0, cross = 0;
    const double count = w * h;
    for (int y = oy; y < oy + h; ++y) {
        const auto *ar = reinterpret_cast<const QRgb *>(a.constScanLine(y));
        const auto *br = reinterpret_cast<const QRgb *>(b.constScanLine(y));
        for (int x = ox; x < ox + w; ++x) {
            const double x1 = qGray(ar[x]), x2 = qGray(br[x]);
            meanA += x1;
            meanB += x2;
            sqA += x1 * x1;
            sqB += x2 * x2;
            cross += x1 * x2;
        }
    }
    meanA /= count;
    meanB /= count;
    const double variance =
        std::max(0., sqA / count - meanA * meanA) + std::max(0., sqB / count - meanB * meanB);
    return (2 * meanA * meanB + 6.5025) * (2 * (cross / count - meanA * meanB) + 58.5225) /
           ((meanA * meanA + meanB * meanB + 6.5025) * (variance + 58.5225));
}
double blockSsim(const QImage &left, const QImage &right) {
    if (left.size() != right.size() || left.isNull())
        return 0;
    const QImage a = rgb(left), b = rgb(right);
    double sum = 0;
    int count = 0;
    for (int y = 0; y < a.height(); y += 8)
        for (int x = 0; x < a.width(); x += 8) {
            sum += ssimRegion(a, b, x, y, std::min(8, a.width() - x), std::min(8, a.height() - y));
            ++count;
        }
    return sum / count;
}
static QImage composite(const QImage &source, int background) {
    if (!source.hasAlphaChannel())
        return source.convertToFormat(QImage::Format_RGB32);
    QImage image = rgb(source);
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const auto p = line[x];
            const int alpha = qAlpha(p);
            const auto channel = [=](int c) { return (c * alpha + background * (255 - alpha) + 127) / 255; };
            line[x] = qRgb(channel(qRed(p)), channel(qGreen(p)), channel(qBlue(p)));
        }
    }
    return image;
}
static QHash<QByteArray, int> qrCodes(const QImage &im) {
    const QImage gray = im.convertToFormat(QImage::Format_Grayscale8);
    ZXing::ReaderOptions options;
    options.setFormats(ZXing::BarcodeFormat::QRCode);
    const auto codes = ZXing::ReadBarcodes(ZXing::ImageView(gray.constBits(), gray.width(), gray.height(),
                                                            ZXing::ImageFormat::Lum, gray.bytesPerLine()),
                                           options);
    QHash<QByteArray, int> values;
    for (const auto &code : codes)
        if (code.isValid()) {
            const auto bytes = code.bytes();
            ++values[QByteArray(reinterpret_cast<const char *>(bytes.data()), qsizetype(bytes.size()))];
        }
    return values;
}
Quality evaluate(const QImage &ref, const QImage &candidate) {
    Quality out;
    if (ref.isNull() || ref.size() != candidate.size())
        return out;
    const QImage original = rgb(ref), other = rgb(candidate);
    int maxAlpha = 0;
    for (int y = 0; y < ref.height(); ++y) {
        const auto *a = reinterpret_cast<const QRgb *>(original.constScanLine(y));
        const auto *b = reinterpret_cast<const QRgb *>(other.constScanLine(y));
        for (int x = 0; x < ref.width(); ++x)
            maxAlpha = std::max(maxAlpha, std::abs(qAlpha(a[x]) - qAlpha(b[x])));
    }
    out.structure = out.detail = 1;
    out.alphaError = maxAlpha;
    const bool alpha = ref.hasAlphaChannel();
    for (int bg : alpha ? QList<int>{0, 255} : QList<int>{255}) {
        const QImage a = composite(original, bg), b = composite(other, bg);
        const QSize preview = a.size().scaled(192, 192, Qt::KeepAspectRatio);
        out.structure = std::min(out.structure, blockSsim(a.scaled(preview), b.scaled(preview)));
        const int width = std::min(64, a.width()), height = std::min(64, a.height());
        for (QPointF at :
             {QPointF(0, 0), QPointF(.25, .75), QPointF(.5, .5), QPointF(.75, .25), QPointF(1, 1)}) {
            const QRect box(qRound((a.width() - width) * at.x()), qRound((a.height() - height) * at.y()),
                            width, height);
            out.detail = std::min(out.detail, blockSsim(a.copy(box), b.copy(box)));
        }
        for (int y = 0; y < a.height(); y += 8)
            for (int x = 0; x < a.width(); x += 8) {
                const int ww = std::min(8, a.width() - x), hh = std::min(8, a.height() - y);
                double r = 0, g = 0, blue = 0;
                for (int yy = y; yy < y + hh; ++yy) {
                    const auto *ar = reinterpret_cast<const QRgb *>(a.constScanLine(yy));
                    const auto *br = reinterpret_cast<const QRgb *>(b.constScanLine(yy));
                    for (int xx = x; xx < x + ww; ++xx) {
                        r += std::abs(qRed(ar[xx]) - qRed(br[xx]));
                        g += std::abs(qGreen(ar[xx]) - qGreen(br[xx]));
                        blue += std::abs(qBlue(ar[xx]) - qBlue(br[xx]));
                    }
                }
                const double error = std::max({r, g, blue}) / (ww * hh);
                if (error > out.localError) {
                    out.localError = error;
                    out.worst = {x, y};
                }
            }
        const auto codes = qrCodes(a);
        out.qrEqual &= codes.isEmpty() || codes == qrCodes(b);
    }
    return out;
}
bool Quality::meets(const Policy &p) const {
    return structure >= p.structure && detail >= p.detail && localError <= p.localError &&
           alphaError <= p.alphaError && qrEqual;
}
QJsonObject Quality::json() const {
    return {{"structure", structure},
            {"detail", detail},
            {"local_error", localError},
            {"alpha_error", alphaError},
            {"qr_equal", qrEqual}};
}
double perceptual(const QImage &ref, const QImage &candidate, const QString &scratch, qint64 deadline) {
    QDir dir(scratch);
    const bool alpha = ref.hasAlphaChannel();
    double result = 100;
    for (int bg : alpha ? QList<int>{0, 255} : QList<int>{255}) {
        QImage a = composite(ref, bg), b = composite(candidate, bg);
        if (qint64(a.width()) * a.height() > 4000000) {
            const double scale = std::sqrt(4000000. / (qint64(a.width()) * a.height()));
            const QSize size(qRound(a.width() * scale), qRound(a.height() * scale));
            a = a.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            b = b.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        const QString first = dir.filePath(QStringLiteral("reference.png")),
                      second = dir.filePath(QStringLiteral("candidate.png"));
        auto saveProxy = [](const QImage &image, const QString &path) {
            QImageWriter writer(path, "PNG");
            writer.setCompression(1);
            return writer.write(image);
        };
        if (!saveProxy(a, first) || !saveProxy(b, second))
            throw std::runtime_error("Cannot prepare perceptual comparison");
        QProcess proc;
        proc.start(QCoreApplication::applicationDirPath() + "/bin/ssimulacra2/ssimulacra2.exe",
                   {first, second});
        if (!proc.waitForStarted(1000))
            throw std::runtime_error("SSIMULACRA2 unavailable");
        const auto left = deadline - QDateTime::currentMSecsSinceEpoch();
        if (left <= 0 || !proc.waitForFinished(int(std::min<qint64>(left, INT_MAX)))) {
            proc.kill();
            proc.waitForFinished();
            throw std::runtime_error("Perceptual assessment timed out");
        }
        bool okay = false;
        const double score = QString::fromUtf8(proc.readAllStandardOutput()).trimmed().toDouble(&okay);
        if (proc.exitCode() != 0 || !okay || !std::isfinite(score))
            throw std::runtime_error("Invalid perceptual score");
        result = std::min(result, score);
    }
    return result;
}
} // namespace compress
