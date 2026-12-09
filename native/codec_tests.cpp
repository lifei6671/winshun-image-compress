#include "codec_io.h"
#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QFile>
#include <QtEndian>
#include <cstdio>
#include <stdexcept>

using namespace codec;
namespace {
void expect(bool value, const char *msg) {
    if (!value)
        throw std::runtime_error(msg);
}
template <class F> void rejects(F fn) {
    try {
        fn();
    } catch (const std::exception &) {
        return;
    }
    throw std::runtime_error("expected clear rejection");
}
Image sample(bool transparent = false) {
    Image im;
    im.size = {65, 49};
    im.pixels = QImage(im.size, QImage::Format_RGBA8888);
    im.alpha = transparent;
    for (int y = 0; y < im.size.height(); ++y) {
        auto row = im.pixels.scanLine(y);
        for (int x = 0; x < im.size.width(); ++x) {
            row[4 * x] = (x * 3 + y) & 255;
            row[4 * x + 1] = (x + y * 3) & 255;
            row[4 * x + 2] = x ^ y;
            row[4 * x + 3] = transparent ? (5 * x + 3 * y) & 255 : 255;
        }
    }
    return im;
}
Image roundtrip(const Image &src, QString fmt, bool lossless) {
    Plan p;
    p.lossless = lossless;
    p.colors = 96;
    p.minQuality = 30;
    p.quality = 82;
    auto ref = prepare(src, fmt, lossless);
    auto data = encode(ref, fmt, p);
    expect(!data.isEmpty(), "empty encoder output");
    auto out = decode(data);
    expect(out.format == fmt && out.size == ref.size, "codec dimensions/format");
    QString why;
    if (!compatible(ref, out, lossless, &why))
        throw std::runtime_error((fmt + ": " + why).toStdString());
    return out;
}
void stills() {
    auto s = sample();
    expect(!displayed(s).hasAlphaChannel(), "opaque sample uses one display background");
    for (const auto &fmt : QStringList{"png", "jpg", "gif", "webp", "avif", "heic", "tiff", "bmp", "ico"})
        roundtrip(s, fmt, false);
    auto a = sample(true);
    expect(displayed(a).hasAlphaChannel(), "transparent sample requires both display backgrounds");
    for (const auto &fmt : QStringList{"png", "webp", "heic", "tiff", "ico"})
        roundtrip(a, fmt, true);
    auto src = roundtrip(a, "png", true);
    auto q = roundtrip(src, "png", false);
    expect(q.indexed, "indexed PNG");
    auto jpg = roundtrip(a, "jpg", false);
    expect(!jpg.alpha, "JPEG alpha not flattened");
    rejects([&] { roundtrip(a, "jpg", true); });
    rejects([&] { roundtrip(a, "avif", true); });
}
void metadata() {
    auto src = sample();
    src.exif = QByteArray::fromHex("49492a0008000000010012010300010000000600000000000000");
    src.orientation = 6;
    src.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
    src.xmp = "<x:xmpmeta>test</x:xmpmeta>";
    src.dpmX = 11811;
    src.dpmY = 11811;
    // A valid profile may differ in its creation timestamp while describing exactly the same sRGB gamut.
    src.icc[35] = char(11);
    auto encoded = jpegMetadata(src, encode(sample(), "jpg", {}));
    auto jpeg = decode(encoded);
    expect(jpeg.orientation == 6 && jpeg.exif == src.exif && jpeg.xmp == src.xmp && jpeg.icc == src.icc,
           "JPEG metadata read");
    expect(displayed(jpeg).size() == QSize(49, 65), "EXIF display transform");
    auto ref = prepare(jpeg, "heic", false);
    expect(ref.orientation == 1 && ref.size == QSize(49, 65), "rotate once");
    auto heic = decode(encode(ref, "heic", {}));
    QString why;
    expect(compatible(ref, heic, false, &why), "HEIC display properties");
    expect(heic.icc == src.icc, "original RGB ICC bytes");
    expect(heic.orientation == 1 && heic.dpmX == 11811, "HEIC EXIF physical resolution");
    auto nclx = roundtrip(sample(), "heic", true);
    expect(nclx.icc.isEmpty() && nclx.primaries == 1 && nclx.transfer == 13, "untagged HEIC sRGB NCLX");
    auto mapped = roundtrip(nclx, "png", true);
    expect(!mapped.icc.isEmpty() && mapped.pixels.colorSpace() == QColorSpace::SRgb,
           "NCLX mapped to PNG ICC");
    auto protectedXmp = jpeg;
    protectedXmp.xmp = R"(<x xmlns:tiff="http://ns.adobe.com/tiff/1.0/" tiff:Orientation="6"/>)";
    rejects([&] { prepare(protectedXmp, "png", false); });
    protectedXmp.xmp = "<copyright>Orientation manual</copyright>";
    expect(prepare(protectedXmp, "png", false).xmp == protectedXmp.xmp, "preserve unrelated XMP text");
    auto tagged = sample();
    tagged.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
    tagged.xmp = "<copyright>Example</copyright>";
    auto withIconProfile = roundtrip(tagged, "ico", true);
    auto fromIcon = roundtrip(withIconProfile, "png", true);
    expect(fromIcon.icc == tagged.icc && fromIcon.xmp == tagged.xmp, "embedded ICO ICC and XMP");
    Image adobe;
    const auto irb =
        QByteArray("Photoshop 3.0\0", 14) + QByteArray::fromHex("3842494d0404000000000004") + "IPTC";
    adobe.jpegResources = {
        QByteArray(1, char(0xed)) + irb,
        QByteArray::fromHex("ee41646f62650064400000000103001003020306000000000000000000000000")};
    const auto adobeRaw = jpegMetadata(adobe, encode(sample(), "jpg"));
    auto camera = decode(adobeRaw);
    expect(camera.protectedReason.isEmpty() && camera.jpegResources == adobe.jpegResources,
           "ordinary Photoshop and Adobe JPEG");
    auto encodedCamera = roundtrip(camera, "jpg", false);
    expect(encodedCamera.jpegResources == adobe.jpegResources, "IPTC, Photoshop and Adobe bytes preserved");
    rejects([&] { prepare(camera, "png", false); });
    auto png = sample();
    png.format = "png";
    png.displayChunks["gAMA"] = QByteArray::fromHex("0000b18f");
    png.displayChunks["cHRM"] =
        QByteArray::fromHex("00007a26000080840000fa00000080e8000075300000ea6000003a9800001770");
    auto converted = prepare(png, "jpg", false);
    expect(!converted.icc.isEmpty() && converted.displayChunks.isEmpty(), "PNG to JPEG gamma mapping");
    png.displayChunks["sBIT"] = QByteArray(3, 8);
    rejects([&] { prepare(png, "jpg", false); });
}
void cmyk() {
    const auto raw = QByteArray::fromBase64(
        "/9j/7gAOQWRvYmUAZAAAAAAA/"
        "9sAQwADAgICAgIDAgICAwMDAwQGBAQEBAQIBgYFBgkICgoJCAkJCgwPDAoLDgsJCQ0RDQ4PEBAREAoMEhMSEBMPEBAQ/"
        "8AAFAgAAgADBEMRAE0RAFkRAEsRAP/EAB8AAAEFAQEBAQEBAAAAAAAAAAABAgMEBQYHCAkKC//"
        "EALUQAAIBAwMCBAMFBQQEAAABfQECAwAEEQUSITFBBhNRYQcicRQygZGhCCNCscEVUtHwJDNicoIJChYXGBkaJSYnKCkqNDU2Nzg"
        "5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6g4SFhoeIiYqSk5SVlpeYmZqio6Slpqeoqaqys7S1tre4ubrCw8TFxsf"
        "IycrS09TV1tfY2drh4uPk5ebn6Onq8fLz9PX29/j5+v/aAA4EQwBNAFkASwAAPwD9U6/Kqvyqr9U6/9k=");
    auto c = decode(raw);
    expect(c.cmyk && c.protectedReason.isEmpty(), "untagged Adobe CMYK JPEG");
    auto rgb = roundtrip(c, "png", false);
    expect(rgb.pixels.pixelColor(0, 0) == QColor(Qt::red), "CMYK red after Adobe inversion");
    rejects([&] { prepare(c, "png", true); });
    Image tag;
    tag.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
    const auto invalid = decode(jpegMetadata(tag, raw));
    expect(invalid.protectedReason.contains("ICC"), "invalid RGB ICC on CMYK");
    rejects([&] { prepare(invalid, "png", false); });
    // Windows installs this standard print profile on desktop editions. The codec never loads it itself.
    QFile swop(qEnvironmentVariable("WINDIR") + "/System32/spool/drivers/color/RSWOP.icm");
    if (swop.open(QIODevice::ReadOnly)) {
        tag.icc = swop.readAll();
        auto profiled = decode(jpegMetadata(tag, raw));
        auto converted = roundtrip(profiled, "png", false);
        expect(converted.icc.mid(16, 4) == "RGB " && converted.icc != tag.icc, "reprofile CMYK to sRGB");
        auto color = converted.pixels.pixelColor(0, 0);
        expect(color.red() > 165 && color.green() < 100 && color.blue() < 100, "CMYK ICC red");
    }
}
void complex() {
    const auto still = encode(sample(), "gif", {});
    auto aspect = still;
    aspect[12] = char(113);
    auto aspectSource = decode(aspect);
    expect(aspectSource.protectedReason.contains("比例") && encode(aspectSource, "gif") == aspect,
           "GIF nonsquare pixel aspect is retained");
    rejects([&] { roundtrip(aspectSource, "png", true); });
    QByteArray application = QByteArray::fromHex("21ff0b") + "ICCRGBG1012";
    auto icc = QColorSpace(QColorSpace::SRgb).iccProfile();
    for (qsizetype i = 0; i < icc.size(); i += 255) {
        auto block = icc.mid(i, 255);
        application += char(block.size());
        application += block;
    }
    application += char(0);
    auto iccGif = still;
    iccGif.insert(13 + 3 * (2 << (quint8(still[10]) & 7)), application);
    auto iccSource = decode(iccGif);
    expect(iccSource.protectedReason.contains("ICC") && encode(iccSource, "gif") == iccGif,
           "GIF embedded ICC is retained");
    rejects([&] { roundtrip(iccSource, "png", true); });
    const auto clap = QByteArray::fromBase64(
        "AAAAIGZ0eXBhdmlmAAAAAGF2aWZtaWYxbWlhZk1BMUEAAAEUbWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAcGljdAAAAAAAAAAAAAAA"
        "AAAAAAAOcGl0bQAAAAAAAQAAAB5pbG9jAAAAAEQAAAEAAQAAAAEAAAE8AAAAawAAAChpaW5mAAAAAAABAAAAGmluZmUCAAAAAAEA"
        "AGF2MDFDb2xvcgAAAACTaXBycAAAAHNpcGNvAAAAFGlzcGUAAAAAAAAAQAAAADAAAAAQcGl4aQAAAAADCAgIAAAADGF2MUOBIAAA"
        "AAAAE2NvbHJuY2x4AAEADQAGgAAAAChjbGFwAAAAPAAAAAEAAAAsAAAAAf////4AAAAB/////"
        "gAAAAEAAAAYaXBtYQAAAAAAAAABAAEFAQKDBIUAAABzbWRhdBIACgk4FX+9pAQ0GkAyXBlCYwTDzzzzQSAAz8xFIr4Q+"
        "eAj41oC94WmZbb+NDpsyqKcAINHDtyYXjSe8BxIVW18gMmB+bN8yMk/"
        "sR2xwQvAElkoipweDDEpvZZlSMklgtNsRL+Bj03l1V5A");
    const auto cropSource = decode(clap);
    expect(cropSource.protectedReason.contains("裁切") && encode(cropSource, "avif") == clap,
           "AVIF visible 60x44 and coded 64x48 preserved");
    rejects([&] { roundtrip(cropSource, "png", true); });
    const auto gif = QByteArray::fromBase64(
        "R0lGODlhBAADAIEAAP///wAAAAAAAAAAACH/"
        "C05FVFNDQVBFMi4wAwECAAAh+"
        "QQABwAAACwAAAAABAADAAAICAABCBxIUGBAACH5BAENAAEALAAAAAAEAAMAgf8AAAAAAAAAAAAAAAgIAAEIHEhQYEAAOw==");
    auto g = decode(gif);
    expect(g.frames == 2 && g.delays == QVector<int>{70, 130} && g.loop == 2, "GIF duration/loop");
    rejects([&] { encode(g, "jpg", {}); });
    const auto apng =
        QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAQAAAADCAIAAAA7ljmRAAAACGFjVEwAAAACAAAAAh2D8lwAAAAaZ"
                               "mNUTAAAAAAAAAAEAAAAAwAAAAAAAAAAAAcAZAAAAXofcQAAABNJREFUeJxj/P//"
                               "PwMMMMFZ6BwAby0DAzXg6uwAAAAaZmNUTAAAAAEAAAAEAAAAAwAAAAAAAAAAAA0AZAAA0LntBAAAA"
                               "BVmZEFUAAAAAnicY/zPgABMSGxUDgAmdgEFfoRclAAAAABJRU5ErkJggg==");
    auto a = decode(apng);
    expect(a.frames == 2 && !a.protectedReason.isEmpty(), "APNG preservation");
    rejects([&] { encode(a, "webp", {}); });
    const auto tiff = QByteArray::fromBase64(
        "SUkqAAgAAAAKAAABBAABAAAABAAAAAEBBAABAAAAAwAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEBBAAB"
        "AAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAAwAAABcBBAABAAAAJAAAABwBAwABAAAAAQAAALgAAAAIAAgACAD/////////////"
        "//////////////////////////////////"
        "9JSSoACAAAAAkAAAEEAAEAAAADAAAAAQEEAAEAAAACAAAAAgEDAAEAAAAQAAAAAwEDAAEAAAABAAAABgEDAAEAAAABAAAAEQEEAA"
        "EAAAAqAQAAFgEEAAEAAAACAAAAFwEEAAEAAAAMAAAAHAEDAAEAAAABAAAAAAAAAEGcQZxBnEGcQZxBnAAAAAAAAAAAAAA=");
    auto t = decode(tiff);
    expect(t.frames == 2 && t.frameHashes.size() == 2, "mixed-depth TIFF");
    Plan p;
    p.lossless = true;
    auto copy = decode(encode(t, "tiff", p));
    expect(compatible(t, copy, true), "all TIFF samples");
    rejects([&] { encode(t, "png", {}); });
    auto one = encode(sample(), "ico", {});
    auto second = one.mid(6, 16);
    const int off = one.size() + 16;
    qToLittleEndian(quint32(off), second.data() + 12);
    QByteArray ico = one.left(6);
    ico[4] = 2;
    auto first = one.mid(6, 16);
    qToLittleEndian(quint32(38), first.data() + 12);
    ico += first + second + one.mid(22) + one.mid(22);
    auto icons = decode(ico);
    expect(icons.frames == 2 && icons.frameHashes.size() == 2, "ICO sizes");
    rejects([&] { encode(icons, "png", {}); });
    auto damaged = apng;
    damaged[damaged.size() - 15] ^= 1;
    rejects([&] { decode(damaged); });
}
void nativeDepth() {
    auto sixteen = sample(true);
    sixteen.format = "png";
    sixteen.depth = 16;
    sixteen.pixels = sixteen.pixels.convertToFormat(QImage::Format_RGBA64);
    reinterpret_cast<quint16 *>(sixteen.pixels.scanLine(0))[0] = 1973;
    auto png16 = roundtrip(sixteen, "png", true);
    expect(png16.depth == 16, "PNG native 16");
    auto tif16 = roundtrip(png16, "tiff", true);
    expect(tif16.depth == 16, "TIFF native 16");
    auto restored = roundtrip(tif16, "png", true);
    expect(compatible(png16, restored, true), "16 bit roundtrip");
    for (const int depth : {10, 12}) {
        auto ref = sample();
        ref.format = "heic";
        ref.depth = depth;
        ref.pixels = ref.pixels.convertToFormat(QImage::Format_RGBA64);
        auto &q = ref.pixels;
        for (int y = 0; y < q.height(); y++) {
            auto row = reinterpret_cast<quint16 *>(q.scanLine(y));
            for (int x = 0; x < q.width(); x++)
                row[4 * x] = (x * 905 + y * 313) % 65536;
        }
        ref.primaries = 1;
        ref.transfer = 13;
        ref.matrix = 6;
        ref.fullRange = 1;
        auto out = decode(encode(ref, "heic", {}));
        expect(out.depth == depth && out.pixels.format() == QImage::Format_RGBA64 &&
                   out.protectedReason.isEmpty(),
               "HEIC native depth");
        auto redo = decode(encode(out, "heic", {}));
        expect(compatible(out, redo, false), "native-depth HEIC layout");
    }
}
} // namespace
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    int errors = 0;
    auto test = [&](const char *name, auto fn) {
        try {
            fn();
            std::printf("PASS %s\n", name);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "FAIL %s: %s\n", name, e.what());
            ++errors;
        }
    };
    test("common encoders and original alpha", stills);
    test("metadata, orientation and gamma", metadata);
    test("CMYK conversion and invalid ICC protection", cmyk);
    test("animation and pages", complex);
    test("10 and 12 bit HEIC", nativeDepth);
    return errors ? 1 : 0;
}
