#pragma once

#include <QByteArray>
#include <QImage>
#include <QMap>
#include <QString>
#include <QVector>
#include <functional>

namespace codec {

struct Image {
    QByteArray raw;
    QString format;
    QImage pixels;
    QSize size;
    int depth = 8;
    int frames = 1;
    int orientation = 1;
    int loop = -1;
    int primaries = -1, transfer = -1, matrix = -1, fullRange = -1;
    bool indexed = false;
    bool alpha = false;
    bool cmyk = false;
    bool embeddedPng = false;
    QString protectedReason;
    QByteArray icc, exif, xmp;
    QVector<QByteArray> jpegResources;
    int dpmX = 0, dpmY = 0;
    QMap<QByteArray, QByteArray> displayChunks;
    QVector<QByteArray> frameHashes;
    QVector<int> delays;
    // Full canvases are only retained for GIF/WebP conversion.
    QVector<QImage> animation;
    bool preserveAnimation = false;
};

struct Plan {
    int quality = 80;
    int colors = 256;
    int minQuality = 55;
    int sampling = 420;
    int speed = 6;
    int threads = 2;
    int method = 4;
    double dither = 0.6;
    bool lossless = false;
    int alphaQuality = 100;
};

QString canonical(QString value);
Image prepare(const Image &source, const QString &target, bool strict);
Image decode(const QByteArray &raw, const QString &animationTarget = {});
QByteArray encode(const Image &source, const QString &target, const Plan &plan = {});
using FrameCheck = std::function<bool(const QImage &, const QImage &)>;
bool compatible(const Image &source, const Image &candidate, bool strict, QString *reason = nullptr,
                const FrameCheck &checkFrame = {});
QImage displayed(const Image &source);
QImage jpegPixels(const Image &source);
QByteArray jpegMetadata(const Image &source, const QByteArray &jpeg);

} // namespace codec
