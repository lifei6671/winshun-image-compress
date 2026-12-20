#include "containers.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCryptographicHash>
#include <QSet>
#include <QtEndian>
#include <zlib.h>
#include <lcms2.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <cstring>
#include <stdexcept>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace codec::container {
[[noreturn]] void fail(const QString &why) { throw std::runtime_error(why.toUtf8().constData()); }
static void need(bool ok, const char *reason) {
    if (!ok)
        fail(QString::fromUtf8(reason));
}
void protect(Image &im, const QString &why) {
    if (im.protectedReason.isEmpty())
        im.protectedReason = why;
}
static quint64 memoryBudget() {
    quint64 memory = 1536ULL << 20;
#ifdef Q_OS_WIN
    MEMORYSTATUSEX s{};
    s.dwLength = sizeof(s);
    if (GlobalMemoryStatusEx(&s))
        memory = std::min<quint64>(memory, s.ullAvailPhys / 2);
#endif
    return memory;
}
void dimensions(qint64 w, qint64 h, qint64 prior, qint64 bytes) {
    need(w > 0 && h > 0 && w <= 36000000 && h <= 36000000 && w * h <= 36000000 && prior + w * h <= 64000000,
         "图像或累计帧尺寸超出预算");
    need(quint64(32 * w * h + 3 * bytes) <= memoryBudget(), "图像超过可用内存预算");
}
void animationDimensions(qint64 w, qint64 h, int frames, qint64 bytes, bool keepFrames) {
    dimensions(w, h, 0, bytes);
    need(frames >= 1 && frames <= 512, "动画帧数应为 1 至 512 帧");
    if (frames == 1)
        return;
    // Bound total decoding work even for streamed frames. Conversion may simultaneously
    // hold the source and the decoded candidate as full RGBA canvases.
    const qint64 canvases = w * h * frames * (keepFrames ? 8 : 4);
    if (quint64(32 * w * h + 3 * bytes + canvases) > memoryBudget())
        fail(QStringLiteral("动画超出内存预算（%1 × %2，%3 帧）").arg(w).arg(h).arg(frames));
}
static quint64 field(QByteArrayView a, qsizetype at, int n) {
    need(at >= 0 && n > 0 && n <= 8 && at <= a.size() - n, "容器字段越界");
    quint64 v = 0;
    for (int i = 0; i < n; ++i)
        v = (v << 8) | quint8(a[at + i]);
    return v;
}
static QByteArray be(quint32 n) {
    char b[4];
    qToBigEndian(n, b);
    return {b, 4};
}
static QByteArray be16(int n) {
    char b[2];
    qToBigEndian(quint16(n), b);
    return {b, 2};
}
QByteArray frameHash(const QImage &frame) {
    const bool high = frame.depth() > 32;
    const QImage p = frame.convertToFormat(high ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(be(p.width()));
    h.addData(be(p.height()));
    for (int y = 0; y < p.height(); ++y)
        h.addData(QByteArrayView(reinterpret_cast<const char *>(p.constScanLine(y)),
                                 qsizetype(p.width()) * (high ? 8 : 4)));
    return h.result();
}
static void setMeta(QByteArray &field, QByteArrayView value) {
    need(field.isEmpty() && !value.empty() && value.size() <= 4 * 1024 * 1024, "元数据重复或超出预算");
    field = value.toByteArray();
}
void inspectExif(Image &im) {
    if (im.exif.isEmpty())
        return;
    QByteArrayView t(im.exif);
    if (t.startsWith(QByteArrayView("Exif\0\0", 6))) {
        im.exif.remove(0, 6);
        t = im.exif;
    }
    const bool little = t.startsWith("II");
    auto get = [&](qsizetype pos, int n) {
        need(pos >= 0 && pos <= t.size() - n, "EXIF 项目越界");
        quint32 v = 0;
        for (int i = 0; i < n; ++i)
            v = (v << 8) | quint8(t[pos + (little ? n - 1 - i : i)]);
        return v;
    };
    try {
        need((little || t.startsWith("MM")) && get(2, 2) == 42, "未知 EXIF 结构");
        const qsizetype p = get(4, 4);
        const int count = get(p, 2);
        need(count <= 4096 && p + 6 + 12LL * count <= t.size(), "EXIF 目录异常");
        double rx = 0, ry = 0;
        int unit = 2;
        for (int i = 0; i < count; ++i) {
            auto x = p + 2 + i * 12;
            if (get(x, 2) == 296 && get(x + 2, 2) == 3 && get(x + 4, 4) == 1)
                unit = get(x + 8, 2);
            if ((get(x, 2) == 282 || get(x, 2) == 283) && get(x + 2, 2) == 5 && get(x + 4, 4) == 1) {
                auto loc = get(x + 8, 4);
                auto den = get(qsizetype(loc) + 4, 4);
                if (den) {
                    auto val = double(get(loc, 4)) / den;
                    if (get(x, 2) == 282)
                        rx = val;
                    else
                        ry = val;
                }
            }
            if (get(x, 2) == 274) {
                need(get(x + 2, 2) == 3 && get(x + 4, 4) == 1, "EXIF 方向字段无效");
                im.orientation = get(x + 8, 2);
                need(im.orientation >= 1 && im.orientation <= 8, "EXIF 方向无效");
            }
        }
        if (!im.dpmX && !im.dpmY && rx > 0 && ry > 0 && (unit == 2 || unit == 3)) {
            auto factor = unit == 2 ? 1000. / 25.4 : 100.;
            if (rx * factor < 2147483647 && ry * factor < 2147483647) {
                im.dpmX = qRound(rx * factor);
                im.dpmY = qRound(ry * factor);
            }
        }
    } catch (const std::exception &e) {
        protect(im, QString::fromUtf8(e.what()));
    }
}
static QByteArray inflateMeta(QByteArrayView data) {
    need(!data.empty() && data.size() < 4 * 1024 * 1024, "压缩元数据过大");
    QByteArray target(4 * 1024 * 1024, Qt::Uninitialized);
    uLongf size = target.size();
    need(uncompress(reinterpret_cast<Bytef *>(target.data()), &size,
                    reinterpret_cast<const Bytef *>(data.data()), uLong(data.size())) == Z_OK,
         "元数据解压失败或超出预算");
    target.resize(size);
    return target;
}
static const QSet<QByteArray> pngDisplay = {"gAMA", "cHRM", "sRGB", "cICP", "mDCV",
                                            "cLLI", "sBIT", "bKGD", "pHYs", "hIST"};
static QByteArray chunk(const QByteArray &type, QByteArrayView data) {
    auto crc = crc32(0, reinterpret_cast<const Bytef *>(type.constData()), 4);
    crc = crc32(crc, reinterpret_cast<const Bytef *>(data.data()), uInt(data.size()));
    return be(data.size()) + type + data.toByteArray() + be(crc);
}
void inspectPng(Image &im) {
    const QByteArrayView raw(im.raw);
    bool end = false;
    int frames = 0;
    int expectedFrames = 0;
    int seq = 0;
    QByteArray common, frameData;
    QSize frameSize;
    int nIDAT = 0;
    bool first = true, idatBelongs = false;
    qsizetype total = 0;
    auto validateFrame = [&] {
        if (frameData.isEmpty()) {
            need(!frameSize.isValid(), "APNG 帧数据缺失");
            return;
        }
        auto header = be(frameSize.width()) + be(frameSize.height()) + raw.sliced(24, 5).toByteArray();
        QImage page = QImage::fromData(
            im.raw.left(8) + chunk("IHDR", header) + common + frameData + chunk("IEND", {}), "PNG");
        need(!page.isNull() && page.size() == frameSize, "APNG 帧损坏");
        frameData.clear();
        frameSize = {};
    };
    for (qsizetype p = 8; p < raw.size();) {
        need(!end && raw.size() - p >= 12, "PNG 尾部或块长度异常");
        const qsizetype len = field(raw, p, 4);
        need(len <= raw.size() - p - 12, "PNG 数据截断");
        auto key = raw.sliced(p + 4, 4).toByteArray();
        auto data = raw.sliced(p + 8, len);
        need(crc32(0, reinterpret_cast<const Bytef *>(raw.data() + p + 4), uInt(len + 4)) ==
                 field(raw, p + 8 + len, 4),
             "PNG 校验失败");
        if (first) {
            need(key == "IHDR" && len == 13, "PNG 缺少 IHDR");
            im.size = QSize(field(data, 0, 4), field(data, 4, 4));
            dimensions(im.size.width(), im.size.height(), 0, raw.size());
            im.depth = quint8(data[8]);
            im.indexed = data[9] == 3;
            first = false;
        }
        if (pngDisplay.contains(key)) {
            need(!im.displayChunks.contains(key) && len <= 1024, "PNG 显示元数据无效");
            im.displayChunks.insert(key, data.toByteArray());
        }
        if (key == "cICP" || key == "mDCV" || key == "cLLI")
            protect(im, "HDR PNG 需保留原始色彩语义");
        if (key == "bKGD" || key == "sBIT" || key == "hIST")
            protect(im, "PNG 有与调色板或位深相关的显示信息");
        if (key == "pHYs") {
            need(len == 9, "PNG 像素密度无效");
            if (data[8] == 1) {
                im.dpmX = field(data, 0, 4);
                im.dpmY = field(data, 4, 4);
            }
        }
        if (key == "iCCP") {
            auto z = data.indexOf('\0');
            need(z > 0 && z < 80 && data.size() > z + 2 && !data[z + 1], "PNG ICC 格式无效");
            setMeta(im.icc, inflateMeta(data.sliced(z + 2)));
        }
        if (key == "eXIf")
            setMeta(im.exif, data);
        if (key == "iTXt" && data.startsWith(QByteArrayView("XML:com.adobe.xmp\0", 18))) {
            auto a = data.indexOf('\0', 20);
            auto b = a >= 0 ? data.indexOf('\0', a + 1) : -1;
            need(b >= 0, "PNG XMP 格式无效");
            setMeta(im.xmp, data[18] ? inflateMeta(data.sliced(b + 1)) : data.sliced(b + 1).toByteArray());
        }
        if (key == "PLTE" || key == "tRNS")
            common += raw.sliced(p, len + 12);
        if (key == "acTL") {
            need(!expectedFrames && len == 8, "APNG 动画信息无效");
            expectedFrames = field(data, 0, 4);
            need(expectedFrames >= 1 && expectedFrames <= 512, "动画帧数超出预算");
            im.loop = field(data, 4, 4);
            protect(im, "保留 APNG 动画与播放语义");
        }
        if (key == "fcTL") {
            need(expectedFrames && len == 26 && field(data, 0, 4) == quint32(seq++), "APNG 帧序号错误");
            validateFrame();
            frameSize = QSize(field(data, 4, 4), field(data, 8, 4));
            dimensions(frameSize.width(), frameSize.height(), total, raw.size());
            total += qint64(frameSize.width()) * frameSize.height();
            need(field(data, 12, 4) + frameSize.width() <= quint32(im.size.width()) &&
                     field(data, 16, 4) + frameSize.height() <= quint32(im.size.height()),
                 "APNG 帧位置越界");
            ++frames;
            idatBelongs = !nIDAT;
        }
        if (key == "IDAT") {
            ++nIDAT;
            if (idatBelongs)
                frameData += raw.sliced(p, len + 12);
        }
        if (key == "fdAT") {
            need(frameSize.isValid() && !idatBelongs && len > 4 && field(data, 0, 4) == quint32(seq++),
                 "APNG 帧数据无效");
            frameData += chunk("IDAT", data.sliced(4));
        }
        if (key == "IEND") {
            need(!len && nIDAT, "PNG 未完成");
            validateFrame();
            end = true;
        }
        p += len + 12;
    }
    need(end && frames == expectedFrames, "PNG 未完成或动画帧数不一致");
    im.frames = qMax(1, frames);
}
QByteArray pngMetadata(const Image &src, const QByteArray &data) {
    QByteArray prefix, postPalette;
    if (!src.icc.isEmpty())
        prefix += chunk("iCCP", QByteArray("ICC\0\0", 5) + qCompress(src.icc, 6).mid(4));
    if (!src.exif.isEmpty())
        prefix += chunk("eXIf", src.exif);
    if (!src.xmp.isEmpty())
        prefix += chunk("iTXt", QByteArray("XML:com.adobe.xmp\0\0\0\0\0", 22) + src.xmp);
    auto display = src.displayChunks;
    if (!display.contains("pHYs") && src.dpmX > 0 && src.dpmY > 0)
        display["pHYs"] = be(src.dpmX) + be(src.dpmY) + char(1);
    for (auto i = display.cbegin(); i != display.cend(); ++i) {
        auto &out = (i.key() == "hIST" || i.key() == "bKGD") ? postPalette : prefix;
        out += chunk(i.key(), i.value());
    }
    QByteArray out = data.left(8);
    bool inserted = false;
    for (qsizetype p = 8; p < data.size();) {
        auto n = qsizetype(field(data, p, 4));
        need(n <= data.size() - p - 12, "生成的 PNG 无效");
        auto key = data.mid(p + 4, 4);
        if (key == "IDAT" && !inserted) {
            out += postPalette;
            inserted = true;
        }
        if (!pngDisplay.contains(key) && key != "iCCP" && key != "iTXt" && key != "eXIf")
            out += data.mid(p, n + 12);
        if (key == "IHDR")
            out += prefix;
        p += n + 12;
    }
    return out;
}
struct Marker {
    int type;
    qsizetype pos, end;
    QByteArrayView data;
};
static QVector<Marker> markers(QByteArrayView raw) {
    QVector<Marker> out;
    qsizetype p = 2;
    while (p < raw.size()) {
        need(quint8(raw[p]) == 255, "JPEG 标记无效");
        auto start = p;
        while (p < raw.size() && quint8(raw[p]) == 255)
            ++p;
        need(p < raw.size(), "JPEG 数据截断");
        const int marker = quint8(raw[p++]);
        if (marker == 0xda || marker == 0xd9)
            break;
        if (marker == 1 || (marker >= 0xd0 && marker <= 0xd7))
            continue;
        const qsizetype len = field(raw, p, 2);
        need(len >= 2 && len <= raw.size() - p, "JPEG 段长度无效");
        need(out.size() < 8192, "JPEG 标记过多");
        out.append({marker, start, p + len, raw.sliced(p + 2, len - 2)});
        p += len;
    }
    return out;
}
static const QByteArray xmpTag("http://ns.adobe.com/xap/1.0/\0", 29);
static bool photoshopResources(QByteArrayView data) {
    if (!data.startsWith(QByteArrayView("Photoshop 3.0\0", 14)))
        return false;
    qsizetype pos = 14;
    while (pos < data.size()) {
        if (data.size() - pos < 12 || data.sliced(pos, 4) != "8BIM")
            return false;
        const auto name = 1 + quint8(data[pos + 6]);
        pos += 6 + ((name + 1) & ~1);
        if (data.size() - pos < 4)
            return false;
        const qsizetype length = field(data, pos, 4);
        pos += 4;
        if (length + (length & 1) > data.size() - pos)
            return false;
        pos += length + (length & 1);
    }
    return true;
}
void inspectJpeg(Image &im) {
    QMap<int, QByteArray> profile;
    int parts = 0;
    qsizetype resourceBytes = 0;
    for (auto m : markers(im.raw)) {
        auto a = m.data;
        if (m.type == 0xe1 && a.startsWith(QByteArrayView("Exif\0\0", 6)))
            setMeta(im.exif, a.sliced(6));
        else if (m.type == 0xe1 && a.startsWith(xmpTag))
            setMeta(im.xmp, a.sliced(xmpTag.size()));
        else if (m.type == 0xe2 && a.startsWith(QByteArrayView("ICC_PROFILE\0", 12))) {
            need(a.size() >= 14, "JPEG ICC 段无效");
            int seq = quint8(a[12]), n = quint8(a[13]);
            need(seq > 0 && seq <= n && (!parts || parts == n) && !profile.contains(seq),
                 "JPEG ICC 顺序错误");
            parts = n;
            profile[seq] = a.sliced(14).toByteArray();
        } else if (m.type == 0xe0 && a.startsWith(QByteArrayView("JFIF\0", 5)) && a.size() >= 12) {
            int u = quint8(a[7]), x = field(a, 8, 2), y = field(a, 10, 2);
            if (u == 1 || u == 2) {
                double k = u == 1 ? 1000. / 25.4 : 100.;
                im.dpmX = qRound(k * x);
                im.dpmY = qRound(k * y);
            } else if (x != y)
                protect(im, "JPEG 含非方形像素比例");
        } else if ((m.type == 0xed && photoshopResources(a)) ||
                   (m.type == 0xee && a.size() > 12 && a.startsWith("Adobe") && quint8(a[11]) == 1)) {
            // Photoshop IRBs carry IPTC, print settings and thumbnails. Extended APP14 describes the
            // YCbCr interpretation. Carry both byte-for-byte through same-size YCbCr JPEG re-encodes.
            resourceBytes += a.size();
            need(resourceBytes <= 4 * 1024 * 1024 && im.jpegResources.size() < 128, "JPEG 附加元数据过大");
            im.jpegResources.append(QByteArray(1, char(m.type)) + a.toByteArray());
        } else if (m.type == 0xee && a.size() == 12 && a.startsWith("Adobe") && quint8(a[11]) <= 2) {
            // libjpeg reads APP14 to determine RGB, inverted CMYK or YCCK.
        } else if (m.type >= 0xe1 && m.type <= 0xef) {
            protect(im, a.startsWith(QByteArrayView("MPF\0", 4)) ? "保留多图 JPEG 及附加图像"
                                                                 : "保留 JPEG 专有显示元数据");
        }
        if (m.type == 0xc0 || m.type == 0xc1 || m.type == 0xc2) {
            need(a.size() >= 6, "JPEG 帧信息无效");
            im.depth = quint8(a[0]);
            if (im.depth != 8)
                protect(im, "保留高位深 JPEG");
        }
    }
    need(parts == profile.size(), "JPEG ICC 缺段");
    for (auto &x : profile) {
        need(im.icc.size() + x.size() <= 4 * 1024 * 1024, "JPEG ICC 过大");
        im.icc += x;
    }
}
static QByteArray app(int marker, const QByteArray &data) {
    need(data.size() <= 65533, "JPEG 元数据大于单段限制");
    return QByteArray(1, char(255)) + char(marker) + be16(data.size() + 2) + data;
}
static QByteArray jpegTags(const Image &src, const QByteArray &encoded) {
    QByteArray tags;
    QSet<int> resourceTypes;
    for (const auto &resource : src.jpegResources) {
        const int type = quint8(resource[0]);
        resourceTypes.insert(type);
        tags += app(type, resource.mid(1));
    }
    if (src.dpmX > 0 && src.dpmY > 0) {
        auto x = qRound(src.dpmX * .0254), y = qRound(src.dpmY * .0254);
        need(x <= 65535 && y <= 65535, "JPEG DPI 超出范围");
        tags += app(0xe0, QByteArray("JFIF\0\1\2\1", 8) + be16(x) + be16(y) + QByteArray(2, 0));
    }
    if (!src.exif.isEmpty())
        tags += app(0xe1, QByteArray("Exif\0\0", 6) + src.exif);
    if (!src.xmp.isEmpty())
        tags += app(0xe1, xmpTag + src.xmp);
    const auto n = (src.icc.size() + 65518) / 65519;
    for (int i = 0; i < n; ++i)
        tags += app(0xe2,
                    QByteArray("ICC_PROFILE\0", 12) + char(i + 1) + char(n) + src.icc.mid(i * 65519, 65519));
    QByteArray out = encoded.left(2) + tags;
    qsizetype last = 2;
    for (auto m : markers(encoded))
        if (resourceTypes.contains(m.type) || (m.type == 0xe0 && src.dpmX > 0) ||
            (m.type == 0xe1 &&
             (m.data.startsWith(QByteArrayView("Exif\0\0", 6)) || m.data.startsWith(xmpTag))) ||
            (m.type == 0xe2 && m.data.startsWith(QByteArrayView("ICC_PROFILE\0", 12)))) {
            out += encoded.mid(last, m.pos - last);
            last = m.end;
        }
    return out + encoded.mid(last);
}

struct Box {
    QByteArray name;
    QByteArrayView value;
};
static QVector<Box> boxes(QByteArrayView raw) {
    QVector<Box> out;
    for (qsizetype p = 0; p < raw.size();) {
        need(raw.size() - p >= 8 && out.size() < 512, "ISO 容器数据块无效或过多");
        auto n = field(raw, p, 4);
        qsizetype hdr = 8;
        if (n == 1) {
            n = field(raw, p + 8, 8);
            hdr = 16;
        }
        if (!n)
            n = raw.size() - p;
        need(n >= quint64(hdr) && n <= quint64(raw.size() - p), "ISO 容器数据块越界");
        out.append({raw.sliced(p + 4, 4).toByteArray(), raw.sliced(p + hdr, n - hdr)});
        p += n;
    }
    return out;
}
static QByteArrayView one(const QVector<Box> &b, const QByteArray &k) {
    QByteArrayView v;
    int matches = 0;
    for (auto &i : b)
        if (i.name == k) {
            v = i.value;
            matches++;
        }
    need(matches == 1, "ISO 容器缺少必需项或存在重复");
    return v;
}
static void allowed(const QVector<Box> &b, const QSet<QByteArray> &keys) {
    for (auto &i : b)
        need(keys.contains(i.name), "保留未知的 ISO 容器或显示结构");
}
static bool validICC(const QByteArray &icc) {
    if (icc.isEmpty())
        return true;
    auto cs = QColorSpace::fromIccProfile(icc);
    if (!cs.isValid() || icc.size() < 132 || icc.size() > 4 * 1024 * 1024 ||
        field(icc, 0, 4) != quint32(icc.size()))
        return false;
    auto model = icc.mid(16, 4);
    if ((model != "RGB " && model != "GRAY") ||
        !QSet<QByteArray>{"mntr", "scnr", "spac"}.contains(icc.mid(12, 4)))
        return false;
    auto profile = cmsOpenProfileFromMem(icc.constData(), cmsUInt32Number(icc.size()));
    if (!profile)
        return false;
    std::unique_ptr<void, decltype(&cmsCloseProfile)> owner(profile, cmsCloseProfile);
    if (model == "RGB " && !cmsIsMatrixShaper(profile))
        return false;
    const QList<cmsTagSignature> channels =
        model == "GRAY" ? QList<cmsTagSignature>{cmsSigGrayTRCTag}
                        : QList<cmsTagSignature>{cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (auto tag : channels) {
        auto curve = static_cast<const cmsToneCurve *>(cmsReadTag(profile, tag));
        if (!curve || !cmsIsToneCurveMonotonic(curve))
            return false;
        if (cmsIsToneCurveLinear(curve))
            continue;
        if (std::abs(cmsEvalToneCurveFloat(curve, 0)) > .015 ||
            std::abs(cmsEvalToneCurveFloat(curve, 1) - 1) > .03)
            return false;
        for (int j = 1; j < 128; j++) {
            double x = j / 128.;
            double y = cmsEvalToneCurveFloat(curve, float(x));
            if (!std::isfinite(y) || y < std::pow(x, 2.8) - .04 || y > std::pow(x, 1.6) + .04)
                return false;
        }
    }
    auto count = field(icc, 128, 4);
    if (count > 512 || 132 + 12 * count > quint64(icc.size()))
        return false;
    QSet<QByteArray> seen;
    for (quint64 i = 0; i < count; ++i) {
        auto p = 132 + 12 * i;
        auto k = icc.mid(p, 4);
        if (seen.contains(k))
            return false;
        seen.insert(k);
        auto pos = field(icc, p + 4, 4), n = field(icc, p + 8, 4);
        if (pos < 132 + 12 * count || n < 8 || pos + n > quint64(icc.size()) || k.startsWith("A2B") ||
            k.startsWith("B2A") || k.startsWith("D2B") || k.startsWith("B2D"))
            return false;
        if (k == "cicp" &&
            (n < 12 || !QSet<int>{1, 2, 4, 5, 6, 7, 8, 13, 14, 15}.contains(quint8(icc[pos + 9]))))
            return false;
        if (k == "lumi" && (n < 20 || !field(icc, pos + 12, 4) || field(icc, pos + 12, 4) > 203 * 65536))
            return false;
    }
    return true;
}
void inspectIso(Image &im) {
    try {
        const auto top = boxes(im.raw);
        allowed(top, {"ftyp", "meta", "mdat", "free", "skip", "wide"});
        one(top, "ftyp");
        auto full = one(top, "meta");
        need(field(full, 0, 4) == 0, "未知 ISO meta 版本");
        const auto meta = boxes(full.sliced(4));
        allowed(meta, {"hdlr", "iloc", "iinf", "pitm", "iprp", "iref", "idat", "free"});
        const auto handler = one(meta, "hdlr");
        need(handler.size() >= 12 && handler.sliced(8, 4) == "pict" && one(meta, "iloc").size() >= 8,
             "ISO 图像目录无效");
        auto primary = one(meta, "pitm");
        int pv = field(primary, 0, 1);
        need(pv <= 1, "未知主图编号");
        int pid = field(primary, 4, 2 + 2 * pv);
        auto info = one(meta, "iinf");
        int ver = field(info, 0, 1);
        need(ver <= 1, "未知图像目录");
        int w = 2 + 2 * ver;
        int count = field(info, 4, w);
        need(count > 0 && count <= 4, "保留多图、网格或辅助图层");
        QMap<int, QByteArray> items;
        const auto coding = im.format == "heic" ? "hvc1" : "av01";
        for (auto e : boxes(info.sliced(4 + w))) {
            auto a = e.value;
            int v = field(a, 0, 1);
            need(e.name == "infe" && (v == 2 || v == 3), "无效图像项目");
            auto iw = v == 2 ? 2 : 4;
            int id = field(a, 4, iw);
            need(id > 0 && !items.contains(id) && field(a, 4 + iw, 2) == 0 && a.size() >= 10 + iw,
                 "未知图像项目");
            auto k = a.sliced(6 + iw, 4).toByteArray();
            need(k == coding || k == "Exif" || k == "mime", "保留派生图像、网格或未知图层");
            if (k == "mime") {
                auto parts = a.sliced(10 + iw).toByteArray().split('\0');
                need(parts.size() >= 3 && parts[1] == "application/rdf+xml", "保留非 XMP 元数据");
                for (int j = 2; j < parts.size(); j++)
                    need(parts[j].isEmpty(), "保留编码的 XMP");
            }
            items[id] = k;
        }
        need(count == items.size() && items.value(pid) == coding, "主图结构异常");
        const auto ip = boxes(one(meta, "iprp"));
        allowed(ip, {"ipco", "ipma"});
        const auto props = boxes(one(ip, "ipco"));
        auto associations = one(ip, "ipma");
        int av = field(associations, 0, 1), flags = field(associations, 1, 3);
        need(av <= 1 && flags <= 1, "未知属性关联");
        qsizetype at = 8;
        auto n = field(associations, 4, 4);
        need(n <= 4, "过多图像属性");
        QMap<int, QVector<Box>> perItem;
        for (int i = 0; i < int(n); i++) {
            int id = field(associations, at, 2 + 2 * av);
            at += 2 + 2 * av;
            int num = field(associations, at++, 1);
            need(items.contains(id) && !perItem.contains(id), "未知图像属性关联");
            auto &v = perItem[id];
            for (int k = 0; k < num; k++) {
                int idx = field(associations, at, 1 + flags) & (flags ? 32767 : 127);
                at += 1 + flags;
                need(idx >= 1 && idx <= props.size(), "图像属性越界");
                v += props[idx - 1];
            }
        }
        need(at == associations.size(), "属性目录未完整解析");
        QSet<QByteArray> expected, found, metaTypes;
        int alphaId = 0;
        QSize alphaSize;
        int alphaDepth = 0;
        for (auto it = items.cbegin(); it != items.cend(); ++it) {
            int id = it.key();
            if (it.value() != coding) {
                need(perItem.value(id).isEmpty() && !metaTypes.contains(it.value()), "重复的描述性元数据");
                metaTypes.insert(it.value());
                expected.insert("cdsc" + be(id) + be(pid));
                continue;
            }
            auto entries = perItem.value(id);
            const bool alpha = id != pid;
            auto config = im.format == "heic" ? "hvcC" : "av1C";
            QSet<QByteArray> keys = {config, "ispe", "pixi", "colr", "clap", "pasp"};
            if (alpha)
                keys.insert("auxC");
            allowed(entries, keys);
            QSet<QByteArray> seen;
            for (auto &e : entries)
                if (e.name != "colr") {
                    need(!seen.contains(e.name), "重复的图像显示属性");
                    seen.insert(e.name);
                }
            auto cfg = one(entries, config);
            int depth = 8, chroma = 0;
            if (im.format == "heic") {
                need(cfg.size() >= 23 && cfg[0] == 1, "HEVC 配置无效");
                chroma = quint8(cfg[16]) & 3;
                depth = 8 + (quint8(cfg[17]) & 7);
                need(depth == 8 + (quint8(cfg[18]) & 7) && (depth == 8 || depth == 10 || depth == 12),
                     "HEVC 位深未知");
            } else {
                need(cfg.size() >= 4 && quint8(cfg[0]) == 129, "AV1 配置无效");
                auto c = quint8(cfg[2]);
                depth = c & 0x40 ? (c & 0x20 ? 12 : 10) : 8;
                chroma = c & 16 ? 0 : (c & 4 ? 1 : (c & 8 ? 2 : 3));
            }
            auto is = one(entries, "ispe");
            need(is.size() == 12 && field(is, 0, 4) == 0, "图层尺寸无效");
            QSize sz(field(is, 4, 4), field(is, 8, 4));
            dimensions(sz.width(), sz.height());
            bool nclx = false, icc = false;
            for (auto &e : entries) {
                auto a = e.value;
                if (e.name == "pasp")
                    need(a.size() == 8 && field(a, 0, 4) > 0 && field(a, 0, 4) == field(a, 4, 4),
                         "保留非方形像素");
                if (e.name == "pixi") {
                    need(a.size() >= 6 && field(a, 0, 4) == 0 && field(a, 4, 1) == quint32(chroma ? 3 : 1) &&
                             a.size() == 5 + a[4],
                         "像素声明无效");
                    for (int j = 5; j < a.size(); ++j)
                        need(quint8(a[j]) == depth, "像素位深不一致");
                }
                if (e.name == "clap") {
                    need(a.size() == 32, "无效图像裁切");
                    int dim[2] = {sz.width(), sz.height()};
                    for (int j = 0; j < 2; ++j) {
                        auto num = field(a, 8 * j, 4), den = field(a, 8 * j + 4, 4),
                             od = field(a, 20 + 8 * j, 4);
                        auto off = qint32(field(a, 16 + 8 * j, 4));
                        need(den && od && num % den == 0, "非整数裁切");
                        int visible = num / den;
                        need(visible > 0 && dim[j] >= visible && dim[j] - visible < 64 &&
                                 qint64(2) * off == qint64(visible - dim[j]) * qint64(od),
                             "保留自定义裁切");
                        if (j == 0)
                            sz.setWidth(visible);
                        else
                            sz.setHeight(visible);
                    }
                }
                if (e.name == "colr") {
                    if (a.startsWith("nclx")) {
                        need(!nclx && a.size() == 11, "无效 NCLX");
                        nclx = true;
                        int p = field(a, 4, 2), t = field(a, 6, 2), m = field(a, 8, 2), f = field(a, 10, 1);
                        need(t != 16 && t != 18 && QSet<int>{0, 1, 5, 6, 9}.contains(m) &&
                                 (m != 0 || chroma == 3) && (f & 127) == 0,
                             "保留 HDR 或未知色彩矩阵");
                        if (!alpha) {
                            im.primaries = p;
                            im.transfer = t;
                            im.matrix = m;
                            im.fullRange = f >> 7;
                        }
                    } else {
                        need(!icc && (a.startsWith("prof") || a.startsWith("rICC")) && a.size() > 4 &&
                                 a.size() <= 4 * 1024 * 1024 + 4,
                             "无效 ICC");
                        icc = true;
                        auto profile = a.sliced(4).toByteArray();
                        need(validICC(profile), "保留 HDR 或无法确认的 ICC");
                        if (!alpha)
                            im.icc = profile;
                    }
                }
            }
            if (alpha) {
                need(!alphaId && !chroma, "未知辅助图层");
                auto aux = one(entries, "auxC");
                need(aux.size() > 4 && field(aux, 0, 4) == 0 &&
                         (aux.sliced(4) == QByteArrayView("urn:mpeg:hevc:2015:auxid:1\0", 27) ||
                          aux.sliced(4) ==
                              QByteArrayView("urn:mpeg:mpegB:cicp:systems:auxiliary:alpha\0", 44)),
                     "辅助图层不是标准透明平面");
                alphaId = id;
                alphaSize = sz;
                alphaDepth = depth;
                expected.insert("auxl" + be(id) + be(pid));
            } else {
                need(icc || (nclx && im.primaries == 1 && im.transfer == 13), "保留未知色域或传递函数");
                im.depth = depth;
                im.size = sz;
            }
        }
        if (alphaId)
            need(alphaDepth == im.depth && alphaSize == im.size, "透明平面位深或尺寸异常");
        im.alpha = alphaId != 0;
        for (auto &x : meta)
            if (x.name == "iref") {
                auto v = x.value;
                int iv = field(v, 0, 1);
                need(v.size() >= 4 && iv <= 1, "未知项目引用版本");
                auto width = 2 + 2 * iv;
                for (auto r : boxes(v.sliced(4))) {
                    auto a = r.value;
                    need((r.name == "cdsc" || r.name == "auxl") && a.size() == 2 + width * 2 &&
                             field(a, width, 2) == 1,
                         "保留未知关联图层");
                    auto key = r.name + be(field(a, 0, width)) + be(field(a, width + 2, width));
                    need(!found.contains(key), "重复项目引用");
                    found.insert(key);
                }
            }
        need(found == expected, "保留有附加图层的容器");
        if (im.depth > 8 &&
            (im.format == "avif" || im.alpha || !im.icc.isEmpty() || im.primaries != 1 || im.transfer != 13 ||
             (im.matrix != 1 && im.matrix != 6) || qint64(im.size.width()) * im.size.height() > 16000000))
            protect(im, "保留高位深或特殊色彩容器");
    } catch (const std::exception &e) {
        protect(im, QString::fromUtf8(e.what()));
    }
}
} // namespace codec::container
namespace codec {
QByteArray jpegMetadata(const Image &source, const QByteArray &jpg) {
    if (source.cmyk)
        container::fail("CMYK JPEG 仅允许系数无损优化或显式转成其他格式");
    return container::jpegTags(source, jpg);
}
} // namespace codec
#include <tiffio.h>
#include <QCryptographicHash>
namespace codec::container {

struct TiffBuffer {
    QByteArray data;
    qint64 pos = 0;
    bool failed = false;
};
static tmsize_t tiffRead(thandle_t ptr, void *dest, tmsize_t n) {
    auto &f = *static_cast<TiffBuffer *>(ptr);
    if (n < 0 || f.pos > f.data.size())
        return -1;
    auto size = qMin<qint64>(n, f.data.size() - f.pos);
    memcpy(dest, f.data.constData() + f.pos, size);
    f.pos += size;
    return size;
}
static tmsize_t tiffWrite(thandle_t ptr, void *data, tmsize_t n) {
    auto &f = *static_cast<TiffBuffer *>(ptr);
    if (n < 0 || n > (128 << 20) - f.pos) {
        f.failed = true;
        return -1;
    }
    if (f.pos + n > f.data.size())
        f.data.resize(f.pos + n);
    memcpy(f.data.data() + f.pos, data, n);
    f.pos += n;
    return n;
}
static toff_t tiffSeek(thandle_t ptr, toff_t offset, int whence) {
    auto &f = *static_cast<TiffBuffer *>(ptr);
    auto base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? f.pos : f.data.size();
    if (qint64(offset) < -base || qint64(offset) > (128 << 20) - base)
        return toff_t(-1);
    f.pos = base + qint64(offset);
    return f.pos;
}
static int tiffClose(thandle_t) { return 0; }
static toff_t tiffSize(thandle_t p) { return static_cast<TiffBuffer *>(p)->data.size(); }
static int noMap(thandle_t, void **, toff_t *) { return 0; }
static void noUnmap(thandle_t, void *, toff_t) {}
using Tiff = std::unique_ptr<TIFF, decltype(&TIFFClose)>;
static Tiff openTiff(TiffBuffer &b, const char *mode) {
    auto *opts = TIFFOpenOptionsAlloc();
    need(opts, "TIFF 内存不足");
    TIFFOpenOptionsSetMaxSingleMemAlloc(opts, 128 << 20);
    TIFF *t = TIFFClientOpenExt("image", mode, &b, tiffRead, tiffWrite, tiffSeek, tiffClose, tiffSize, noMap,
                                noUnmap, opts);
    TIFFOpenOptionsFree(opts);
    need(t, "TIFF 目录损坏");
    return Tiff(t, TIFFClose);
}
static bool simpleIFD(QByteArrayView raw, quint64 off) {
    if (raw.size() < 8 || off > quint64(raw.size() - 2))
        return false;
    bool le = raw.startsWith("II");
    auto value = [&](qsizetype p) {
        return le ? qFromLittleEndian<quint16>(raw.data() + p) : qFromBigEndian<quint16>(raw.data() + p);
    };
    if (value(2) != 42)
        return false;
    int n = value(off);
    if (off + 2 + 12ULL * n + 4 > quint64(raw.size()))
        return false;
    static const QSet<int> plain = {256, 257, 258, 259, 262, 273, 277, 278, 279, 284, 338};
    for (int i = 0; i < n; i++)
        if (!plain.contains(value(off + 2 + 12 * i)))
            return false;
    return true;
}
struct TiffPage {
    uint32_t w = 0, h = 0;
    uint16_t bits = 1, samples = 1, photo = 0, planar = 1, type = SAMPLEFORMAT_UINT, orientation = 1,
             nExtra = 0, *extra = nullptr;
};
static TiffPage tiffPage(TIFF *t) {
    TiffPage p;
    need(TIFFGetField(t, TIFFTAG_IMAGEWIDTH, &p.w) && TIFFGetField(t, TIFFTAG_IMAGELENGTH, &p.h),
         "TIFF 页缺少尺寸");
    TIFFGetFieldDefaulted(t, TIFFTAG_BITSPERSAMPLE, &p.bits);
    TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLESPERPIXEL, &p.samples);
    TIFFGetFieldDefaulted(t, TIFFTAG_PHOTOMETRIC, &p.photo);
    TIFFGetFieldDefaulted(t, TIFFTAG_PLANARCONFIG, &p.planar);
    TIFFGetFieldDefaulted(t, TIFFTAG_SAMPLEFORMAT, &p.type);
    TIFFGetFieldDefaulted(t, TIFFTAG_ORIENTATION, &p.orientation);
    TIFFGetFieldDefaulted(t, TIFFTAG_EXTRASAMPLES, &p.nExtra, &p.extra);
    return p;
}
void readTiff(Image &im) {
    TiffBuffer input{im.raw};
    auto owner = openTiff(input, "rm");
    auto *t = owner.get();
    int pages = 0;
    qint64 total = 0;
    QSet<quint64> offsets;
    do {
        auto at = TIFFCurrentDirOffset(t);
        need(!offsets.contains(at) && pages < 512, "TIFF 页循环或超出预算");
        offsets.insert(at);
        auto p = tiffPage(t);
        dimensions(p.w, p.h, total, im.raw.size());
        total += qint64(p.w) * p.h;
        bool linear = !TIFFIsTiled(t) && p.planar == PLANARCONFIG_CONTIG && p.type == SAMPLEFORMAT_UINT &&
                      (p.bits == 8 || p.bits == 16) &&
                      ((p.photo == PHOTOMETRIC_RGB && (p.samples == 3 || p.samples == 4)) ||
                       (p.photo == PHOTOMETRIC_MINISBLACK && p.samples == 1));
        bool alpha = p.samples == 4 && p.nExtra == 1 && p.extra[0] == EXTRASAMPLE_UNASSALPHA;
        if (p.samples == 4 && !alpha)
            linear = false;
        if (!simpleIFD(im.raw, at) || !linear)
            protect(im, "保留 TIFF 页、标签和高精度像素");
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(be(p.w));
        hash.addData(be(p.h));
        hash.addData(be(p.bits));
        hash.addData(be(p.samples));
        hash.addData(be(p.photo));
        hash.addData(be(p.type));
        hash.addData(be(p.orientation));
        hash.addData(be(p.nExtra));
        for (int k = 0; k < p.nExtra; k++)
            hash.addData(be(p.extra[k]));
        if (!pages) {
            im.size = QSize(p.w, p.h);
            im.orientation = p.orientation;
            im.depth = p.bits;
            im.alpha = alpha;
            uint32_t n = 0;
            void *icc = nullptr;
            if (TIFFGetField(t, TIFFTAG_ICCPROFILE, &n, &icc)) {
                need(n <= 4 * 1024 * 1024, "TIFF ICC 过大");
                im.icc = QByteArray(static_cast<const char *>(icc), n);
            }
            void *xmp = nullptr;
            if (TIFFGetField(t, TIFFTAG_XMLPACKET, &n, &xmp)) {
                need(n <= 4 * 1024 * 1024, "TIFF XMP 过大");
                im.xmp = QByteArray(static_cast<const char *>(xmp), n);
            }
            float x = 0, y = 0;
            uint16_t unit = 0;
            if (TIFFGetField(t, TIFFTAG_XRESOLUTION, &x) && TIFFGetField(t, TIFFTAG_YRESOLUTION, &y) &&
                TIFFGetFieldDefaulted(t, TIFFTAG_RESOLUTIONUNIT, &unit)) {
                auto scale = unit == RESUNIT_INCH ? 1000. / 25.4 : (unit == RESUNIT_CENTIMETER ? 100. : 0.);
                im.dpmX = qRound(x * scale);
                im.dpmY = qRound(y * scale);
            }
            if (linear) {
                im.pixels = QImage(im.size, p.bits == 16 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
                need(!im.pixels.isNull(), "TIFF 像素分配失败");
            }
        }
        if (linear) {
            auto size = TIFFScanlineSize64(t);
            need(size == quint64(p.w) * p.samples * (p.bits / 8) && size <= 128 << 20, "TIFF 扫描行无效");
            QByteArray row(size, Qt::Uninitialized);
            for (uint32_t y = 0; y < p.h; ++y) {
                need(TIFFReadScanline(t, row.data(), y, 0) >= 0, "TIFF 像素解码失败");
                hash.addData(row);
                if (pages)
                    continue;
                if (p.bits == 8) {
                    auto dest = im.pixels.scanLine(y);
                    auto s = reinterpret_cast<const uchar *>(row.constData());
                    for (uint32_t x = 0; x < p.w; x++, s += p.samples, dest += 4) {
                        dest[0] = s[0];
                        dest[1] = s[p.samples == 1 ? 0 : 1];
                        dest[2] = s[p.samples == 1 ? 0 : 2];
                        dest[3] = alpha ? s[3] : 255;
                    }
                } else {
                    auto dest = reinterpret_cast<quint16 *>(im.pixels.scanLine(y));
                    auto s = reinterpret_cast<const quint16 *>(row.constData());
                    for (uint32_t x = 0; x < p.w; x++, s += p.samples, dest += 4) {
                        dest[0] = s[0];
                        dest[1] = s[p.samples == 1 ? 0 : 1];
                        dest[2] = s[p.samples == 1 ? 0 : 2];
                        dest[3] = alpha ? s[3] : 65535;
                    }
                }
            }
        } else {
            auto tiles = TIFFIsTiled(t);
            quint64 max = tiles ? TIFFTileSize64(t) : TIFFStripSize64(t);
            need(max > 0 && max <= 128 << 20, "TIFF 图块超出预算");
            uint32_t n = tiles ? TIFFNumberOfTiles(t) : TIFFNumberOfStrips(t);
            need(n && n <= 4 * 1024 * 1024, "TIFF 数据块数量异常");
            QByteArray buf(max, Qt::Uninitialized);
            for (uint32_t i = 0; i < n; ++i) {
                auto len = tiles ? TIFFReadEncodedTile(t, i, buf.data(), buf.size())
                                 : TIFFReadEncodedStrip(t, i, buf.data(), buf.size());
                need(len > 0, "TIFF 高精度或图块像素损坏");
                hash.addData(QByteArrayView(buf.constData(), len));
            }
            if (!pages) {
                QVector<uint32_t> rgba(qsizetype(p.w) * p.h);
                if (TIFFReadRGBAImageOriented(t, p.w, p.h, rgba.data(), ORIENTATION_TOPLEFT, 1)) {
                    im.pixels = QImage(im.size, QImage::Format_RGBA8888);
                    need(!im.pixels.isNull(), "TIFF 内存不足");
                    for (uint32_t y = 0; y < p.h; ++y) {
                        auto out = im.pixels.scanLine(y);
                        for (uint32_t x = 0; x < p.w; ++x) {
                            auto v = rgba[qsizetype(y) * p.w + x];
                            *out++ = TIFFGetR(v);
                            *out++ = TIFFGetG(v);
                            *out++ = TIFFGetB(v);
                            *out++ = TIFFGetA(v);
                        }
                    }
                }
            }
        }
        im.frameHashes.append(hash.result());
        pages++;
        if (TIFFLastDirectory(t))
            break;
        need(TIFFReadDirectory(t), "TIFF 后续目录损坏");
    } while (true);
    im.frames = pages;
}
QByteArray writeTiff(const Image &src) {
    TiffBuffer dest;
    auto out = openTiff(dest, "wm");
    auto *t = out.get();
    auto tags = [&](uint32_t w, uint32_t h, uint16_t samples, uint16_t depth, uint16_t photo, bool alpha) {
        need(TIFFSetField(t, 256, w) && TIFFSetField(t, 257, h) && TIFFSetField(t, 258, depth) &&
                 TIFFSetField(t, 259, COMPRESSION_ADOBE_DEFLATE) && TIFFSetField(t, 262, photo) &&
                 TIFFSetField(t, 277, samples) && TIFFSetField(t, 284, PLANARCONFIG_CONTIG),
             "TIFF 输出标签失败");
        if (alpha) {
            uint16_t ex = EXTRASAMPLE_UNASSALPHA;
            need(TIFFSetField(t, 338, 1, &ex), "TIFF 透明标签写入失败");
        }
        TIFFSetField(t, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(t, 0));
    };
    if (src.format == "tiff") {
        if (!src.protectedReason.isEmpty())
            return src.raw;
        TiffBuffer input{src.raw};
        auto reader = openTiff(input, "rm");
        for (int i = 0; i < src.frames; ++i) {
            if (i)
                need(TIFFReadDirectory(reader.get()), "TIFF 页缺失");
            auto p = tiffPage(reader.get());
            tags(p.w, p.h, p.samples, p.bits, p.photo, p.nExtra == 1);
            QByteArray row(TIFFScanlineSize(reader.get()), Qt::Uninitialized);
            for (uint32_t y = 0; y < p.h; y++)
                need(TIFFReadScanline(reader.get(), row.data(), y, 0) >= 0 &&
                         TIFFWriteScanline(t, row.data(), y, 0) >= 0,
                     "TIFF 逐页重编码失败");
            need(TIFFWriteDirectory(t), "TIFF 目录写入失败");
        }
    } else {
        bool alpha = src.alpha;
        int depth = src.depth > 8 ? 16 : 8;
        auto q = src.pixels.convertToFormat(
            depth > 8 ? QImage::Format_RGBA64 : (alpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888));
        int samples = alpha ? 4 : 3;
        tags(q.width(), q.height(), samples, depth, PHOTOMETRIC_RGB, alpha);
        if (!src.icc.isEmpty())
            TIFFSetField(t, TIFFTAG_ICCPROFILE, uint32_t(src.icc.size()), src.icc.constData());
        if (!src.xmp.isEmpty())
            TIFFSetField(t, TIFFTAG_XMLPACKET, uint32_t(src.xmp.size()), src.xmp.constData());
        if (src.dpmX && src.dpmY) {
            TIFFSetField(t, TIFFTAG_XRESOLUTION, src.dpmX / 100.);
            TIFFSetField(t, TIFFTAG_YRESOLUTION, src.dpmY / 100.);
            TIFFSetField(t, TIFFTAG_RESOLUTIONUNIT, RESUNIT_CENTIMETER);
        }
        QByteArray row(q.width() * samples * (depth / 8), Qt::Uninitialized);
        for (int y = 0; y < q.height(); y++) {
            auto in = q.constScanLine(y);
            if (depth == 16 && !alpha) {
                for (int x = 0; x < q.width(); x++)
                    memcpy(row.data() + 6 * x, in + 8 * x, 6);
            } else
                memcpy(row.data(), in, row.size());
            need(TIFFWriteScanline(t, row.data(), y, 0) >= 0, "TIFF 写入失败");
        }
        need(TIFFWriteDirectory(t), "TIFF 写入失败");
    }
    out.reset();
    need(!dest.failed, "TIFF 超出输出预算");
    return dest.data;
}
} // namespace codec::container
namespace codec::container {
bool sdrProfile(const QByteArray &icc) { return validICC(icc); }
} // namespace codec::container

namespace codec::container {
void updateExif(Image &im, bool orientation, bool resolution) {
    if (!orientation && !resolution)
        return;
    QByteArray e = im.exif;
    if (e.isEmpty())
        e = QByteArray("II\x2a\0\x08\0\0\0\0\0\0\0\0\0", 14);
    const bool le = e.startsWith("II");
    auto read = [&](qsizetype p, int n) {
        need(p >= 0 && p <= e.size() - n, "EXIF 数据越界");
        quint32 out = 0;
        for (int i = 0; i < n; i++)
            out = (out << 8) | quint8(e[p + (le ? n - i - 1 : i)]);
        return out;
    };
    auto word = [&](quint32 v, int n) {
        QByteArray a(n, 0);
        for (int i = 0; i < n; i++) {
            a[le ? i : n - 1 - i] = char(v);
            v >>= 8;
        }
        return a;
    };
    need(le || e.startsWith("MM"), "不能修改未知 EXIF");
    qsizetype off = read(4, 4);
    auto n = read(off, 2);
    need(n <= 4096 && off + 2 + 12 * qint64(n) + 4 <= e.size(), "EXIF 目录无效");
    if (orientation) {
        for (quint32 i = 0; i < n; i++) {
            auto p = off + 2 + 12 * i;
            if (read(p, 2) == 274 && read(p + 2, 2) == 3 && read(p + 4, 4) == 1)
                e.replace(p + 8, 2, word(1, 2));
        }
    }
    if (resolution) {
        QMap<int, QByteArray> entries;
        for (quint32 i = 0; i < n; i++) {
            auto p = off + 2 + 12 * i;
            int tag = read(p, 2);
            need(!entries.contains(tag), "EXIF 重复标签");
            entries[tag] = e.mid(p, 12);
        }
        auto next = e.mid(off + 2 + 12 * n, 4);
        if (e.size() % 2)
            e += char(0);
        auto addResolution = [&](int tag, int value) {
            int at = e.size();
            e += word(value, 4) + word(100, 4);
            entries[tag] = word(tag, 2) + word(5, 2) + word(1, 4) + word(at, 4);
        };
        addResolution(282, im.dpmX);
        addResolution(283, im.dpmY);
        entries[296] = word(296, 2) + word(3, 2) + word(1, 4) + word(3, 2) + word(0, 2);
        int start = e.size();
        e += word(entries.size(), 2);
        for (auto &entry : entries)
            e += entry;
        e += next;
        e.replace(4, 4, word(start, 4));
    }
    im.exif = e;
}
} // namespace codec::container
