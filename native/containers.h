#pragma once

#include "codec_io.h"

namespace codec {
namespace container {

void inspectPng(Image &image);
QByteArray pngMetadata(const Image &source, const QByteArray &encoded);
void inspectJpeg(Image &image);
void inspectIso(Image &image);
void inspectExif(Image &image);
void protect(Image &image, const QString &reason);
void dimensions(qint64 width, qint64 height, qint64 total = 0, qint64 sourceBytes = 0);
void animationDimensions(qint64 width, qint64 height, int frames, qint64 sourceBytes, bool keepFrames);
[[noreturn]] void fail(const QString &reason);
QByteArray frameHash(const QImage &frame);

} // namespace container
} // namespace codec
namespace codec::container {
void readTiff(Image &image);
QByteArray writeTiff(const Image &source);
void updateExif(Image &image, bool resetOrientation, bool writeResolution);
bool sdrProfile(const QByteArray &profile);
} // namespace codec::container
