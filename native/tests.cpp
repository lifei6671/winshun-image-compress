#include "compression.h"
#include "quality.h"
#include "tasks.h"
#include "codec_io.h"
#include <QDateTime>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QDir>
#include <QJsonDocument>
#include <QImage>
#include <QPainter>
#include <future>
#include <iostream>
#include <set>
#include <stdexcept>

static void require(bool okay, const char *message) {
    if (!okay)
        throw std::runtime_error(message);
}
static void testAnimations(const QTemporaryDir &temp) {
    // Transparent GIF with cropped updates and a restore-previous second frame.
    const auto gif = QByteArray::fromBase64(
        "R0lGODlhCAAGAIEAAAAAAP8AAAAAAAAAACH/C05FVFNDQVBFMi4wAwECAAAh+QQFBAAAACwAAAAACAAGAAAIEgABCBxIsCCAAA"
        "EMIjTIsCGAgAAh+QQNBQAAACwAAAIABAACAIEAAAAAAP8AAAAAAAAICQABAAgQQCDBgAAh+QQFBgAAACwCAAIABAACAIEAAAAA"
        "gAAAAAAAAAAICQABAAgQQCDBgAAh+QQJBwAAACwEAAIABAACAIEAAAAAAAAAAAAAAAAICQABAAgQQCDBgAA7");
    auto convert = [&](const QByteArray &raw, const QString &format, const QString &mode) {
        QFile input(temp.filePath("animation.bin"));
        require(input.open(QIODevice::WriteOnly) && input.write(raw) == raw.size(), "Write animation");
        input.close();
        compress::Options opts;
        opts.mode = mode;
        opts.format = format;
        QByteArray output;
        compress::process(input.fileName(), opts, [&](const QByteArray &data, const QString &,
                              const QString &suffix, bool same, const QJsonObject &) {
            require(same == (format == "auto") && (same || suffix == "." + format), "Animation suffix");
            output = data;
        }, QDateTime::currentMSecsSinceEpoch() + 5000);
        return output;
    };
    const auto webp = convert(gif, "webp", "lossless");
    const auto w = codec::decode(webp, "gif");
    require(w.format == "webp" && w.frames == 4 && w.loop == 3 &&
            w.delays == QVector<int>{40, 50, 60, 70}, "GIF repeats to total WebP plays");
    require(w.animation[1].pixelColor(2, 2) == QColor(Qt::blue) &&
            w.animation[2].pixelColor(2, 2).alpha() == 0 &&
            w.animation[2].pixelColor(0, 2) == QColor(Qt::red), "Restore previous and preserve transparency");
    const auto reversed = codec::decode(convert(webp, "gif", "smart"));
    require(reversed.format == "gif" && reversed.loop == 2 && reversed.delays == w.delays &&
            reversed.frameHashes == w.frameHashes, "Round trip every animation frame");
    require(convert(webp, "auto", "smart") == webp && convert(gif, "auto", "smart") == gif,
            "Original animation protection");
    for (auto format : {"png", "jpg"}) {
        bool rejected = false;
        try { convert(webp, format, "smart"); } catch (const std::exception &) { rejected = true; }
        require(rejected, "No silent animation flattening");
    }
}
static void testSvg(const QTemporaryDir &temp) {
    const QByteArray svg = R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 20">
    <!-- exported drawing -->
    <path fill="#ff0000" d="M 0 0 L 20 0 L 20 20 L 0 20 Z"/>
    <title>  A  B  </title>
</svg>)";
    auto process = [&](const QByteArray &input, const compress::Options &options) {
        QFile file(temp.filePath("drawing.SVG"));
        require(file.open(QIODevice::WriteOnly) && file.write(input) == input.size(), "Write SVG");
        file.close();
        QByteArray output;
        compress::process(file.fileName(), compress::Options::fromJson(options.json()),
            [&](const QByteArray &bytes, const QString &, const QString &suffix, bool same, const QJsonObject &) {
                require((options.format == "auto" && same && suffix == ".svg") ||
                        (!same && suffix == "." + options.format), "SVG conversion naming");
                output = bytes;
            }, QDateTime::currentMSecsSinceEpoch() + 5000);
        return output;
    };
    compress::Options o;
    const auto small = process(svg, o);
    require(small.size() < svg.size() && small.contains("<title>  A  B  </title>") &&
            small.contains("#f00") && !small.contains("exported"), "SVG keeps vector and text");
    const auto original = compress::preview(svg);
    const QByteArray gradient = R"(<linearGradient id="first"><stop stop-color="red"/><stop offset="1" stop-color="blue"/></linearGradient>)";
    const auto gradients = QByteArray("<svg viewBox='0 0 200 100'><defs>") + gradient +
        QByteArray(gradient).replace("first", "second") +
        "</defs><rect width='200' height='100' fill='url(#second)'/></svg>";
    auto dedup = process(gradients, o);
    require(dedup.contains("href=\"#first\"") && compress::preview(gradients) == compress::preview(dedup),
            "Duplicate SVG gradients keep both IDs and their appearance");
    o.format = "png";
    require(compress::preview(gradients).convertToFormat(QImage::Format_RGBA8888) ==
            compress::preview(process(gradients, o)).convertToFormat(QImage::Format_RGBA8888),
            "SVG smart PNG preserves gradients");
    o.format = "auto";
    require(original.size() == QSize(40,20) && original == compress::preview(small) &&
            original.pixelColor(4,3) == QColor(Qt::red) && original.pixelColor(30,3).alpha() == 0,
            "SVG viewBox, preview and alpha");
    o.mode = "lossless";
    const auto strict = process(svg, o);
    require(strict.size() < svg.size() && strict.contains("exported") && strict.contains("M 0 0"),
            "Strict SVG preserves comments and path data");
    o.format = "jpg";
    QString reason;
    try {
        process(svg, o);
    } catch (const std::exception &e) {
        reason = QString::fromUtf8(e.what());
    }
    require(reason.contains("SVG") && reason.contains("JPG") && reason.contains("高质量 JPEG") &&
            reason.contains("PNG"), "Strict SVG to JPG explains compatible choices");
    o.format = "png";
    o.svgScale = 3;
    require(compress::preview(process(svg, o)).size() == QSize(120,60), "SVG scale");
    o.svgScale = 1;
    o.svgWidth = 90;
    require(compress::preview(process(svg, o)).size() == QSize(90,45), "SVG automatic height");
    o.svgHeight = 90;
    const auto square = compress::preview(process(svg, o));
    const auto overflow = process("<svg viewBox='0 0 40 20'><circle cx='20' cy='10' r='40'/></svg>", o);
    require(compress::preview(overflow).pixelColor(45,3).alpha() == 0, "Clip excess SVG geometry");
    require(square.size() == QSize(90,90) && square.pixelColor(10,10).alpha() == 0 &&
            square.pixelColor(10,45) == QColor(Qt::red), "SVG fit inside exact canvas");
    o.svgWidth = 0;
    require(compress::preview(process(svg, o)).size() == QSize(180,90), "SVG automatic width");
    for (const auto &content : {"<script/>", "<image href='file:///C:/x.png'/>", "<animate/>",
                                "<foreignObject/>", "<style>@import 'external';</style>"}) {
        const auto complex = QByteArray("<svg>") + content + "</svg>";
        require(process(complex, {}) == complex, "Complex SVG must remain byte-identical");
        bool rejected = false;
        try { process(complex, o); } catch (const std::exception &) { rejected = true; }
        require(rejected, "Complex SVG must not be flattened");
    }
    for (const auto &invalid : {"<svg>", "<xml/>", "<svg width='100000' height='1'/>",
                                "<!DOCTYPE svg [<!ENTITY a 'A'>]><svg><text>&a;</text></svg>"}) {
        bool rejected = false;
        try { compress::preview(invalid); } catch (const std::exception &) { rejected = true; }
        require(rejected, "Malformed or oversized SVG");
    }
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        compress::Options options;
        options.validate();
        require(compress::Options::fromJson(options.json()).mode == "smart", "Options roundtrip");
        const auto jpeg = compress::Options::fromJson({{"mode", "jpeg"}});
        require(jpeg.mode == "lossy" && jpeg.format == "jpg" && jpeg.quality == 90, "JPEG shortcut");
        for (const auto &bad : QList<QJsonObject>{
                 {{"quality", 0}}, {{"quality", 96}}, {{"mode", "invalid"}}, {{"format", "gifx"}},
                 {{"format", "svg"}}, {{"svgScale", 4}}, {{"svgWidth", -1}}, {{"svgHeight", 32769}},
                 {{"svgWidth", 8000}, {"svgHeight", 8000}}, {{"svgScale", 2}, {"svgWidth", 32}}}) {
            bool rejected = false;
            try {
                compress::Options::fromJson(bad);
            } catch (const std::exception &) {
                rejected = true;
            }
            require(rejected, "Invalid options accepted");
        }
        require(compress::policy(options).attempts == 6 && compress::policy(options).seconds == 12,
                "Smart bounds");
        QImage original(1000, 600, QImage::Format_ARGB32);
        original.fill(Qt::white);
        const auto exact = compress::evaluate(original, original);
        require(exact.meets(compress::policy(options)) && exact.localError == 0 && exact.alphaError == 0,
                "Exact image quality");
        QImage glyph = original;
        {
            QPainter paint(&glyph);
            paint.fillRect(72, 110, 16, 16, Qt::red);
        }
        const auto changed = compress::evaluate(original, glyph);
        require(changed.structure > .98 && !changed.meets(compress::policy(options)),
                "Small colored glyph must fail local gate");
        QImage alpha = original;
        alpha.setPixel(80, 120, qRgba(255, 255, 255, 0));
        require(compress::evaluate(original, alpha).alphaError == 255, "Alpha damage");
        require(compress::analyze(original).kind == "graphic", "Feature classification");
        // Original QR generated by ZXing, payload SAME; duplicate instances are significant.
        const QImage qr = QImage::fromData(
            QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAHQAAAB0AQAAAAB84SuKAAAAtklEQVR4nOWVy43EMAxDnwZ7p"
                                   "zpI/2VNB3QFWti5zO4tvI4RgBCQB31M2zV8rvX6E8IXxFXV1C0EvGZo9Zasnmrey1vifuRn//"
                                   "+PF53zYy55S8SvKug+8pj/gT32dt9Gjvqv8qJYYf3tKcxK9o8ZeTTYYsYBP/"
                                   "foRyjibWnXYIX5Z4aTXBEP6LjIQf7Xff5AhbLzSzXSmyv0314+3xXz1L5DnPFD795FO/"
                                   "EfZ4Tbg3o+//ry9+MX4Y9gT7E5RPcAAAAASUVORK5CYII="));
        require(!qr.isNull(), "QR fixture decoding");
        QImage two(qr.width() * 2 + 40, qr.height() + 20, QImage::Format_RGB32);
        two.fill(Qt::white);
        {
            QPainter paint(&two);
            paint.drawImage(10, 10, qr);
            paint.drawImage(qr.width() + 30, 10, qr);
        }
        QImage one = two;
        {
            QPainter paint(&one);
            paint.fillRect(qr.width() + 30, 10, qr.width(), qr.height(), Qt::white);
        }
        require(compress::evaluate(two, two).qrEqual, "Identical QR counts");
        require(!compress::evaluate(two, one).qrEqual, "Duplicate QR instances must not disappear");
        QTemporaryDir temp;
        require(temp.isValid(), "Temporary directory");
        testSvg(temp);
        testAnimations(temp);
        codec::Image heicSource;
        heicSource.format = "png";
        heicSource.pixels = QImage(32, 32, QImage::Format_RGB32);
        heicSource.pixels.fill(Qt::red);
        heicSource.size = heicSource.pixels.size();
        const auto heicBytes = codec::encode(heicSource, "heic", codec::Plan{});
        const auto disguised = temp.filePath("actually-heic.png");
        {
            QFile file(disguised);
            require(file.open(QIODevice::WriteOnly), "Write HEIC fixture");
            file.write(heicBytes);
        }
        compress::Options strict;
        strict.mode = "lossless";
        QString selectedSuffix;
        auto chosen = [&](const QByteArray &, const QString &, const QString &suffix, bool,
                          const QJsonObject &) { selectedSuffix = suffix; };
        compress::process(disguised, strict, chosen, QDateTime::currentMSecsSinceEpoch() + 5000);
        require(selectedSuffix == ".heic", "HEIC must not preserve misleading extension");
        strict.format = "heif";
        compress::process(disguised, strict, chosen, QDateTime::currentMSecsSinceEpoch() + 5000);
        require(selectedSuffix == ".heif", "Explicit HEIF extension");
        const QString source = temp.filePath("source.png"), candidate = temp.filePath("candidate.bin");
        {
            QFile file(source);
            require(file.open(QIODevice::WriteOnly), "Prepare source");
            file.write("ORIGINAL");
        }
        {
            QFile file(candidate);
            require(file.open(QIODevice::WriteOnly), "Prepare candidate");
            file.write("CANDIDATE");
        }
        const QString existing = temp.filePath("source-compressed.png");
        {
            QFile file(existing);
            require(file.open(QIODevice::WriteOnly), "Prepare existing output");
            file.write("EXISTING");
        }
        const QString folder = temp.path();
        std::vector<std::future<QString>> jobs;
        for (int i = 0; i < 16; ++i)
            jobs.push_back(std::async(std::launch::async, [=] {
                return compress::publish(source, folder, ".png", true, candidate);
            }));
        std::set<QString> outputs;
        for (auto &job : jobs)
            outputs.insert(job.get());
        require(outputs.size() == 16, "Parallel publishers must produce unique outputs");
        {
            QFile file(source);
            file.open(QIODevice::ReadOnly);
            require(file.readAll() == "ORIGINAL", "Original overwritten");
        }
        {
            QFile file(existing);
            file.open(QIODevice::ReadOnly);
            require(file.readAll() == "EXISTING", "Existing output overwritten");
        }
        for (const auto &output : outputs) {
            QFile file(output);
            file.open(QIODevice::ReadOnly);
            require(file.readAll() == "CANDIDATE", "Published content incomplete");
        }
        require(QDir(temp.path()).entryList({".winshun-*"}, QDir::Files | QDir::Hidden).isEmpty(),
                "Publishing temporary files remain");
        std::cout << "Options, quality, local detail, alpha, and 16 concurrent safe publishers passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
