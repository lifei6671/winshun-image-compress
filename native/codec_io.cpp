#include "codec_io.h"
#include "containers.h"

#include <QBuffer>
#include <QHash>
#include <QScopeGuard>
#include <QSet>
#include <QCryptographicHash>
#include <QColorSpace>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QTransform>
#include <QXmlStreamReader>
#include <QtEndian>
#include <avif/avif.h>
#include <libheif/heif.h>
#include <libimagequant.h>
#include <lcms2.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <webp/encode.h>
#include <webp/mux.h>
#include <gif_lib.h>
#include <jpeglib.h>
#include <jerror.h>
#include <csetjmp>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace codec {
using container::dimensions;
using container::fail;
using container::protect;
static void require(bool ok, const char *why) {
    if (!ok)
        fail(QString::fromUtf8(why));
}
template <class T, auto F> using Owner = std::unique_ptr<T, decltype(F)>;
template <class T> static T *checked(T *p) {
    require(p, "编码器内存不足或不可用");
    return p;
}
static const uint8_t *bytes(const QByteArray &a) { return reinterpret_cast<const uint8_t *>(a.constData()); }
static QByteArray copy(const void *p, qsizetype n) {
    return p ? QByteArray(reinterpret_cast<const char *>(p), n) : QByteArray();
}
static int fromWord(quint16 s, int depth) { return (quint32(s) * ((1u << depth) - 1) + 32767) / 65535; }
static quint16 toWord(quint16 s, int depth) {
    return (quint32(s) * 65535 + ((1u << depth) - 1) / 2) / ((1u << depth) - 1);
}
static QByteArray qtSave(const QImage &im, const char *fmt, int q = -1) {
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QImageWriter out(&buffer, fmt);
    if (q >= 0)
        out.setQuality(q);
    if (!out.write(im))
        fail(out.errorString());
    return buffer.data();
}

struct JpegState {
    jpeg_error_mgr base{};
    jmp_buf jump;
    char message[JMSG_LENGTH_MAX]{};
};
static void badJpeg(j_common_ptr c) {
    auto *state = reinterpret_cast<JpegState *>(c->err);
    (*c->err->format_message)(c, state->message);
    longjmp(state->jump, 1);
}
static void jpegWarning(j_common_ptr c, int level) {
    if (level < 0 && c->err->msg_code == JWRN_JPEG_EOF)
        badJpeg(c);
}
static void readJpeg(Image &im) {
    jpeg_decompress_struct c{};
    JpegState state{};
    c.err = jpeg_std_error(&state.base);
    state.base.error_exit = badJpeg;
    state.base.emit_message = jpegWarning;
    if (setjmp(state.jump)) {
        jpeg_destroy_decompress(&c);
        fail(QString::fromLatin1(state.message));
    }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, bytes(im.raw), static_cast<unsigned long>(im.raw.size()));
    jpeg_read_header(&c, TRUE);
    try {
        dimensions(c.image_width, c.image_height, 0, im.raw.size());
    } catch (...) {
        jpeg_destroy_decompress(&c);
        throw;
    }
    im.cmyk = c.num_components == 4;
    bool inverted = c.saw_Adobe_marker || c.jpeg_color_space == JCS_YCCK;
    c.out_color_space = im.cmyk ? JCS_CMYK : JCS_RGB;
    jpeg_start_decompress(&c);
    im.pixels =
        QImage(c.output_width, c.output_height, im.cmyk ? QImage::Format_CMYK8888 : QImage::Format_RGB888);
    if (im.pixels.isNull()) {
        jpeg_destroy_decompress(&c);
        fail("JPEG 内存不足");
    }
    im.size = im.pixels.size();
    while (c.output_scanline < c.output_height) {
        auto out = im.pixels.scanLine(c.output_scanline);
        jpeg_read_scanlines(&c, &out, 1);
        if (im.cmyk && inverted)
            for (unsigned j = 0; j < c.output_width * 4; ++j)
                out[j] = 255 - out[j];
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
}
static QImage cmykToRgb(const Image &im) {
    if (im.icc.isEmpty())
        return im.pixels.convertToFormat(QImage::Format_RGB888);
    Owner<void, cmsCloseProfile> source(cmsOpenProfileFromMem(im.icc.constData(), im.icc.size()),
                                        cmsCloseProfile);
    Owner<void, cmsCloseProfile> destination(cmsCreate_sRGBProfile(), cmsCloseProfile);
    require(source && destination && cmsGetColorSpace(source.get()) == cmsSigCmykData,
            "ICC 与 CMYK 原始色彩空间不匹配");
    Owner<void, cmsDeleteTransform> transform(
        cmsCreateTransform(source.get(), TYPE_CMYK_8, destination.get(), TYPE_RGB_8, INTENT_PERCEPTUAL, 0),
        cmsDeleteTransform);
    require(bool(transform), "无法将 CMYK ICC 转换为 sRGB");
    QImage rgb(im.size, QImage::Format_RGB888);
    require(!rgb.isNull(), "CMYK 转换内存不足");
    for (int y = 0; y < rgb.height(); ++y)
        cmsDoTransform(transform.get(), im.pixels.constScanLine(y), rgb.scanLine(y), rgb.width());
    rgb.setColorSpace(QColorSpace::SRgb);
    return rgb;
}
static QByteArray jpegCoefficients(const QByteArray &raw) {
    jpeg_decompress_struct c{};
    JpegState state{};
    c.err = jpeg_std_error(&state.base);
    state.base.error_exit = badJpeg;
    state.base.emit_message = jpegWarning;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (setjmp(state.jump)) {
        jpeg_destroy_decompress(&c);
        fail(QString::fromLatin1(state.message));
    }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, bytes(raw), static_cast<unsigned long>(raw.size()));
    jpeg_read_header(&c, TRUE);
    auto arrays = jpeg_read_coefficients(&c);
    for (int n = 0; n < c.num_components; ++n) {
        auto &comp = c.comp_info[n];
        quint8 info[] = {quint8(comp.component_id), quint8(comp.h_samp_factor), quint8(comp.v_samp_factor)};
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(info), 3));
        auto table = comp.quant_table;
        if (!table)
            table = c.quant_tbl_ptrs[comp.quant_tbl_no];
        if (!table) {
            jpeg_destroy_decompress(&c);
            fail("JPEG 量化表缺失");
        }
        hash.addData(
            QByteArrayView(reinterpret_cast<const char *>(table->quantval), sizeof(table->quantval)));
        for (JDIMENSION y = 0; y < comp.height_in_blocks; y++) {
            auto block =
                c.mem->access_virt_barray(reinterpret_cast<j_common_ptr>(&c), arrays[n], y, 1, FALSE);
            hash.addData(QByteArrayView(reinterpret_cast<const char *>(block[0]),
                                        qsizetype(comp.width_in_blocks) * sizeof(JBLOCK)));
        }
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    return hash.result();
}
static QByteArray writeJpeg(const QImage &rgb, const Plan &plan) {
    jpeg_compress_struct c{};
    JpegState state{};
    c.err = jpeg_std_error(&state.base);
    state.base.error_exit = badJpeg;
    struct Output {
        unsigned char *data = nullptr;
        unsigned long size = 0;
        ~Output() { free(data); }
    } buffer;
    if (setjmp(state.jump)) {
        jpeg_destroy_compress(&c);
        fail(QString::fromLatin1(state.message));
    }
    jpeg_create_compress(&c);
    jpeg_mem_dest(&c, &buffer.data, &buffer.size);
    c.image_width = rgb.width();
    c.image_height = rgb.height();
    c.input_components = 3;
    c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, qBound(1, plan.quality, 100), TRUE);
    c.comp_info[0].h_samp_factor = plan.sampling == 444 ? 1 : 2;
    c.comp_info[0].v_samp_factor = plan.sampling == 420 ? 2 : 1;
    c.optimize_coding = TRUE;
    jpeg_simple_progression(&c);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) {
        auto row = const_cast<JSAMPROW>(rgb.constScanLine(c.next_scanline));
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    return copy(buffer.data, buffer.size);
}

QString canonical(QString value) {
    value = value.trimmed().toLower();
    if (value.startsWith('.'))
        value.remove(0, 1);
    if (value == "jpeg" || value == "jfif" || value == "mpo")
        return "jpg";
    if (value == "heif")
        return "heic";
    if (value == "tif")
        return "tiff";
    return value;
}
static void qtRead(Image &im, const char *fmt) {
    QBuffer b(&im.raw);
    b.open(QIODevice::ReadOnly);
    QImageReader r(&b, fmt);
    r.setAutoTransform(false);
    auto size = r.size();
    dimensions(size.width(), size.height(), 0, im.raw.size());
    im.pixels = r.read();
    if (im.pixels.isNull())
        fail(r.errorString());
    require(im.pixels.size() == size, "图片解码尺寸不一致");
    im.size = size;
}
static QImage oriented(QImage out, int orientation) {
    switch (orientation) {
    case 2:
        return out.flipped(Qt::Horizontal);
    case 3:
        return out.flipped(Qt::Horizontal | Qt::Vertical);
    case 4:
        return out.flipped(Qt::Vertical);
    case 5:
        return out.flipped(Qt::Vertical).transformed(QTransform().rotate(90));
    case 6:
        return out.transformed(QTransform().rotate(90));
    case 7:
        return out.flipped(Qt::Horizontal).transformed(QTransform().rotate(90));
    case 8:
        return out.transformed(QTransform().rotate(270));
    default:
        return out;
    }
}
QImage displayed(const Image &im) {
    QImage out = im.cmyk ? cmykToRgb(im) : im.pixels;
    if (out.isNull())
        return {};
    if (!im.cmyk && !im.icc.isEmpty())
        out.setColorSpace(QColorSpace::fromIccProfile(im.icc));
    if (out.colorSpace().isValid())
        out = out.convertedToColorSpace(QColorSpace::SRgb);
    if (!im.alpha && out.hasAlphaChannel())
        out = out.convertToFormat(im.depth > 8 ? QImage::Format_RGBX64 : QImage::Format_RGB32);
    return oriented(out, im.orientation);
}
QImage jpegPixels(const Image &im) {
    if (!im.alpha)
        return im.pixels.convertToFormat(QImage::Format_RGB888);
    QImage q(im.pixels.size(), QImage::Format_RGB32);
    q.fill(Qt::white);
    QPainter p(&q);
    p.drawImage(0, 0, im.pixels);
    p.end();
    return q.convertToFormat(QImage::Format_RGB888);
}
static QImage remapped(liq_result *result, liq_image *pic, QSize size) {
    QImage out(size, QImage::Format_Indexed8);
    require(!out.isNull(), "调色板图像内存不足");
    QVector<unsigned char *> rows(out.height());
    for (int i = 0; i < out.height(); ++i)
        rows[i] = out.scanLine(i);
    require(liq_write_remapped_image_rows(result, pic, rows.data()) == LIQ_OK, "调色板映射失败");
    const liq_palette *pal = liq_get_palette(result);
    QList<QRgb> table;
    for (unsigned i = 0; i < pal->count; i++) {
        auto c = pal->entries[i];
        table.append(qRgba(c.r, c.g, c.b, c.a));
    }
    out.setColorTable(table);
    return out;
}
static QImage quantized(const Image &source, const Plan &plan) {
    QImage rgba = source.pixels.convertToFormat(QImage::Format_RGBA8888);
    Owner<liq_attr, liq_attr_destroy> attr(checked(liq_attr_create()), liq_attr_destroy);
    auto ok = [](liq_error e) { require(e == LIQ_OK, "颜色量化未达到参数或画质要求"); };
    ok(liq_set_max_colors(attr.get(), qBound(2, plan.colors, 256)));
    ok(liq_set_quality(attr.get(), qBound(0, plan.minQuality, 100),
                       qBound(qMax(0, plan.minQuality), plan.quality, 100)));
    ok(liq_set_speed(attr.get(), 4));
    Owner<liq_image, liq_image_destroy> pic(
        checked(liq_image_create_rgba(attr.get(), rgba.constBits(), rgba.width(), rgba.height(), 0)),
        liq_image_destroy);
    liq_result *raw = nullptr;
    ok(liq_image_quantize(pic.get(), attr.get(), &raw));
    Owner<liq_result, liq_result_destroy> result(raw, liq_result_destroy);
    ok(liq_set_dithering_level(raw, float(qBound(0., plan.dither, 1.))));
    return remapped(raw, pic.get(), rgba.size());
}

static heif_error writeHeif(heif_context *, const void *data, size_t n, void *dest) {
    auto *raw = static_cast<QByteArray *>(dest);
    if (n > (128u << 20) || quint64(raw->size()) + n > (128u << 20))
        return {heif_error_Encoding_error, heif_suberror_Unspecified, "output exceeds budget"};
    raw->append(static_cast<const char *>(data), qsizetype(n));
    return {heif_error_Ok, heif_suberror_Unspecified, "ok"};
}
static void check(heif_error status) {
    if (status.code != heif_error_Ok)
        fail(QString::fromUtf8(status.message));
}
static void readHeic(Image &im) {
    container::inspectIso(im);
    Owner<heif_context, heif_context_free> ctx(checked(heif_context_alloc()), heif_context_free);
    heif_context_set_max_decoding_threads(ctx.get(), 2);
    check(heif_context_read_from_memory_without_copy(ctx.get(), im.raw.constData(), im.raw.size(), nullptr));
    int count = heif_context_get_number_of_top_level_images(ctx.get());
    require(count > 0 && count <= 512, "HEIC 图像数量无效");
    im.frames = count;
    heif_item_id primary;
    check(heif_context_get_primary_image_ID(ctx.get(), &primary));
    QVector<heif_item_id> ids(count);
    require(heif_context_get_list_of_top_level_image_IDs(ctx.get(), ids.data(), count) == count,
            "HEIC 图像目录无效");
    qint64 total = 0;
    for (auto id : ids) {
        heif_image_handle *h = nullptr;
        check(heif_context_get_image_handle(ctx.get(), id, &h));
        Owner<heif_image_handle, heif_image_handle_release> handle(h, heif_image_handle_release);
        int w = heif_image_handle_get_width(h), ht = heif_image_handle_get_height(h),
            d = heif_image_handle_get_luma_bits_per_pixel(h);
        dimensions(w, ht, total, im.raw.size());
        total += qint64(w) * ht;
        require(d >= 1 && d <= 16, "HEIC 未知位深");
        bool alpha = heif_image_handle_has_alpha_channel(h);
        heif_image *image = nullptr;
        auto chroma = d > 8 ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RGBA;
        check(heif_decode_image(h, &image, heif_colorspace_RGB, chroma, nullptr));
        Owner<heif_image, heif_image_release> pixels(image, heif_image_release);
        if (id != primary)
            continue;
        if (im.protectedReason.isEmpty() && (im.depth != d || im.size != QSize(w, ht) || im.alpha != alpha))
            protect(im, "HEIC 解码与容器标记不一致");
        im.size = QSize(w, ht);
        im.depth = d;
        im.alpha = alpha;
        QStringList reasons;
        heif_image_tiling tiles{};
        if (heif_image_handle_get_image_tiling(h, 1, &tiles).code == heif_error_Ok &&
            (tiles.num_columns > 1 || tiles.num_rows > 1))
            reasons << QString("%1×%2 网格").arg(tiles.num_columns).arg(tiles.num_rows);
        if (heif_image_handle_has_content_light_level(h) || heif_image_has_content_light_level(image))
            reasons << "亮度元数据（CLLI）";
        if (heif_image_handle_has_mastering_display_colour_volume(h) ||
            heif_image_has_mastering_display_colour_volume(image) ||
            heif_image_handle_has_ambient_viewing_environment(h) ||
            heif_image_handle_has_nominal_diffuse_white_luminance(h))
            reasons << "HDR 显示元数据";
        if (heif_image_handle_get_number_of_thumbnails(h) > 0)
            reasons << "缩略图";
        if (heif_image_handle_get_number_of_auxiliary_images(h, LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA) > 0 ||
            heif_image_handle_get_number_of_depth_images(h) > 0)
            reasons << "辅助或深度图层";
        if (!reasons.empty())
            im.protectedReason = "HEIC 含" + reasons.join("、");

        if (d > 8 && qint64(w) * ht > 16000000)
            protect(im, "HEIC 超过原位深评估预算");
        int stride = 0;
        auto data = heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
        require(data && stride >= w * (d > 8 ? 8 : 4), "HEIC 像素缓冲不完整");
        im.pixels = QImage(w, ht, d > 8 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
        require(!im.pixels.isNull(), "像素分配失败");
        for (int y = 0; y < ht; ++y) {
            auto row = data + qsizetype(y) * stride;
            if (d <= 8) {
                memcpy(im.pixels.scanLine(y), row, w * 4);
                continue;
            }
            auto dest = reinterpret_cast<quint16 *>(im.pixels.scanLine(y));
            for (int x = 0; x < w * 4; x++) {
                auto value = qFromLittleEndian<quint16>(row + x * 2);
                require(value < (1u << d), "HEIC 解码码值超出位深");
                dest[x] = toWord(value, d);
            }
        }
        size_t ic = heif_image_handle_get_raw_color_profile_size(h);
        require(ic <= 4 * 1024 * 1024, "ICC 超出预算");
        if (ic) {
            QByteArray profile(ic, Qt::Uninitialized);
            check(heif_image_handle_get_raw_color_profile(h, profile.data()));
            if (!im.icc.isEmpty() && im.icc != profile)
                protect(im, "ICC 配置不一致");
            im.icc = profile;
        }
        int nm = heif_image_handle_get_number_of_metadata_blocks(h, nullptr);
        require(nm >= 0 && nm <= 512, "HEIC 元数据目录过大");
        QVector<heif_item_id> md(nm);
        heif_image_handle_get_list_of_metadata_block_IDs(h, nullptr, md.data(), nm);
        for (auto key : md) {
            auto k = QByteArray(heif_image_handle_get_metadata_type(h, key));
            size_t length = heif_image_handle_get_metadata_size(h, key);
            require(length <= 4 * 1024 * 1024, "HEIC 元数据超出预算");
            QByteArray a(qsizetype(length), Qt::Uninitialized);
            check(heif_image_handle_get_metadata(h, key, a.data()));
            if (k == "Exif" && length >= 4) {
                auto off = qFromBigEndian<quint32>(a.constData());
                require(off <= length - 4, "HEIC EXIF 偏移无效");
                im.exif = a.mid(4 + off);
            } else if (k == "mime" && QByteArray(heif_image_handle_get_metadata_content_type(h, key)) ==
                                          "application/rdf+xml")
                im.xmp = a;
            else
                protect(im, "保留附加 HEIC 元数据");
        }
    }
    if (count > 1)
        protect(im, "保留所有 HEIC 图像与图层");
}
static QByteArray writeHeic(const Image &src, const Plan &p) {
    Owner<heif_context, heif_context_free> ctx(checked(heif_context_alloc()), heif_context_free);
    heif_encoder *encRaw = nullptr;
    check(heif_context_get_encoder_for_format(ctx.get(), heif_compression_HEVC, &encRaw));
    Owner<heif_encoder, heif_encoder_release> encoder(encRaw, heif_encoder_release);
    check(heif_encoder_set_lossless(encoder.get(), p.lossless));
    if (!p.lossless)
        check(heif_encoder_set_lossy_quality(encoder.get(), p.quality));
    check(
        heif_encoder_set_parameter_string(encoder.get(), "preset", p.speed >= 7 ? "ultrafast" : "veryfast"));
    const auto samp = QByteArray::number(p.lossless ? 444 : p.sampling);
    check(heif_encoder_set_parameter_string(encoder.get(), "chroma", samp.constData()));
    auto threads = QByteArray::number(qBound(1, p.threads, 2));
    check(heif_encoder_set_parameter_string(encoder.get(), "x265:pools", threads.constData()));
    check(heif_encoder_set_parameter_string(encoder.get(), "x265:frame-threads", "1"));
    int d = src.format == "heic" ? src.depth : 8;
    require(d == 8 || d == 10 || d == 12, "HEIC 不支持此位深");
    bool alpha = src.alpha;
    auto chroma = d > 8 ? (alpha ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RRGGBB_LE)
                        : (alpha ? heif_chroma_interleaved_RGBA : heif_chroma_interleaved_RGB);
    auto q = src.pixels.convertToFormat(d > 8   ? QImage::Format_RGBA64
                                        : alpha ? QImage::Format_RGBA8888
                                                : QImage::Format_RGB888);
    heif_image *image = nullptr;
    check(heif_image_create(q.width(), q.height(), heif_colorspace_RGB, chroma, &image));
    Owner<heif_image, heif_image_release> owned(image, heif_image_release);
    check(heif_image_add_plane(image, heif_channel_interleaved, q.width(), q.height(), d));
    int stride = 0;
    auto output = heif_image_get_plane(image, heif_channel_interleaved, &stride);
    require(output, "HEIC 编码缓冲不可用");
    int channels = alpha ? 4 : 3;
    for (int y = 0; y < q.height(); y++) {
        auto target = output + qsizetype(y) * stride;
        auto input = q.constScanLine(y);
        if (d == 8) {
            memcpy(target, input, q.width() * channels);
            continue;
        }
        auto s = reinterpret_cast<const quint16 *>(input);
        for (int x = 0; x < q.width(); ++x)
            for (int z = 0; z < channels; ++z)
                qToLittleEndian(quint16(fromWord(s[x * 4 + z], d)), target + (x * channels + z) * 2);
    }
    if (!src.icc.isEmpty())
        check(heif_image_set_raw_color_profile(image, "prof", src.icc.constData(), src.icc.size()));
    Owner<heif_color_profile_nclx, heif_nclx_color_profile_free> color(
        checked(heif_nclx_color_profile_alloc()), heif_nclx_color_profile_free);
    bool preserve = src.format == "heic" && src.primaries >= 0 && !p.lossless;
    color->color_primaries = heif_color_primaries(preserve ? src.primaries : 1);
    color->transfer_characteristics = heif_transfer_characteristics(preserve ? src.transfer : 13);
    color->matrix_coefficients = heif_matrix_coefficients(p.lossless ? 0 : (preserve ? src.matrix : 6));
    color->full_range_flag = preserve ? src.fullRange : 1;
    check(heif_image_set_nclx_color_profile(image, color.get()));
    Owner<heif_encoding_options, heif_encoding_options_free> opts(checked(heif_encoding_options_alloc()),
                                                                  heif_encoding_options_free);
    opts->output_nclx_profile = color.get();
    opts->save_two_colr_boxes_when_ICC_and_nclx_available =
        !(src.format == "heic" && src.primaries < 0 && !src.icc.isEmpty());
    heif_image_handle *h = nullptr;
    check(heif_context_encode_image(ctx.get(), image, encoder.get(), opts.get(), &h));
    Owner<heif_image_handle, heif_image_handle_release> handle(h, heif_image_handle_release);
    if (!src.exif.isEmpty())
        check(heif_context_add_exif_metadata(ctx.get(), h, src.exif.constData(), int(src.exif.size())));
    if (!src.xmp.isEmpty())
        check(heif_context_add_XMP_metadata(ctx.get(), h, src.xmp.constData(), int(src.xmp.size())));
    QByteArray out;
    heif_writer writer{1, writeHeif};
    check(heif_context_write(ctx.get(), &writer, &out));
    return out;
}

static void check(avifResult r) {
    if (r != AVIF_RESULT_OK)
        fail(QString::fromUtf8(avifResultToString(r)));
}
static void readAvif(Image &im) {
    container::inspectIso(im);
    Owner<avifDecoder, avifDecoderDestroy> dec(checked(avifDecoderCreate()), avifDecoderDestroy);
    dec->maxThreads = 2;
    dec->imageSizeLimit = 36000000;
    dec->imageCountLimit = 512;
    check(avifDecoderSetIOMemory(dec.get(), bytes(im.raw), im.raw.size()));
    check(avifDecoderParse(dec.get()));
    im.frames = dec->imageCount;
    require(im.frames > 0 && im.frames <= 512, "AVIF 帧数无效");
    qint64 total = 0;
    for (int i = 0; i < im.frames; i++) {
        auto a = dec->image;
        dimensions(a->width, a->height, total, im.raw.size());
        total += qint64(a->width) * a->height;
        check(avifDecoderNextImage(dec.get()));
        if (i)
            continue;
        if (a->transformFlags & AVIF_TRANSFORM_CLAP) {
            avifCropRect crop{};
            avifDiagnostics diagnostics{};
            const bool fullFrame =
                avifCropRectFromCleanApertureBox(&crop, &a->clap, a->width, a->height, &diagnostics) &&
                !crop.x && !crop.y && crop.width == a->width && crop.height == a->height;
            if (!fullFrame)
                protect(im, "保留 AVIF 裁切窗口与窗口外原始像素");
        }
        im.size = QSize(a->width, a->height);
        im.alpha = a->alphaPlane;
        im.depth = a->depth;
        require(a->icc.size <= 4 * 1024 * 1024 && a->exif.size <= 4 * 1024 * 1024 &&
                    a->xmp.size <= 4 * 1024 * 1024,
                "AVIF 元数据超出预算");
        im.icc = copy(a->icc.data, a->icc.size);
        im.exif = copy(a->exif.data, a->exif.size);
        im.xmp = copy(a->xmp.data, a->xmp.size);
        if (a->gainMap || a->clli.maxCLL || a->clli.maxPALL || a->alphaPremultiplied ||
            a->transformFlags & (AVIF_TRANSFORM_IROT | AVIF_TRANSFORM_IMIR))
            protect(im, "保留 AVIF 旋转、增益图或特殊显示语义");
        avifRGBImage rgb{};
        avifRGBImageSetDefaults(&rgb, a);
        rgb.format = AVIF_RGB_FORMAT_RGBA;
        rgb.depth = im.depth > 8 ? 16 : 8;
        im.pixels = QImage(im.size, rgb.depth == 16 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
        require(!im.pixels.isNull(), "AVIF 图像内存不足");
        rgb.pixels = im.pixels.bits();
        rgb.rowBytes = im.pixels.bytesPerLine();
        check(avifImageYUVToRGB(a, &rgb));
    }
    if (im.frames > 1)
        protect(im, "保留 AVIF 动画");
}
static QByteArray writeAvif(const Image &src, const Plan &p) {
    require(!p.lossless, "AVIF 不支持此严格无损转换");
    QImage q = src.pixels.convertToFormat(src.alpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888);
    auto format = p.sampling == 444   ? AVIF_PIXEL_FORMAT_YUV444
                  : p.sampling == 422 ? AVIF_PIXEL_FORMAT_YUV422
                                      : AVIF_PIXEL_FORMAT_YUV420;
    Owner<avifImage, avifImageDestroy> a(checked(avifImageCreate(q.width(), q.height(), 8, format)),
                                         avifImageDestroy);
    a->colorPrimaries = AVIF_COLOR_PRIMARIES_BT709;
    a->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
    a->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
    a->yuvRange = AVIF_RANGE_FULL;
    if (!src.icc.isEmpty())
        check(avifImageSetProfileICC(a.get(), bytes(src.icc), src.icc.size()));
    if (!src.exif.isEmpty())
        check(avifImageSetMetadataExif(a.get(), bytes(src.exif), src.exif.size()));
    if (!src.xmp.isEmpty())
        check(avifImageSetMetadataXMP(a.get(), bytes(src.xmp), src.xmp.size()));
    avifRGBImage rgb{};
    avifRGBImageSetDefaults(&rgb, a.get());
    rgb.format = src.alpha ? AVIF_RGB_FORMAT_RGBA : AVIF_RGB_FORMAT_RGB;
    rgb.pixels = q.bits();
    rgb.rowBytes = q.bytesPerLine();
    check(avifImageRGBToYUV(a.get(), &rgb));
    Owner<avifEncoder, avifEncoderDestroy> enc(checked(avifEncoderCreate()), avifEncoderDestroy);
    enc->quality = p.quality;
    enc->qualityAlpha = 100;
    enc->speed = qBound(0, p.speed, 10);
    enc->maxThreads = qBound(1, p.threads, 2);
    avifRWData output = AVIF_DATA_EMPTY;
    auto result = avifEncoderWrite(enc.get(), a.get(), &output);
    auto data = copy(output.data, output.size);
    avifRWDataFree(&output);
    check(result);
    return data;
}

static void readWebp(Image &im, bool keepFrames) {
    require(im.raw.size() >= 12 &&
                qFromLittleEndian<quint32>(im.raw.constData() + 4) == quint64(im.raw.size() - 8),
            "WebP RIFF 长度错误");
    for (qsizetype at = 12; at < im.raw.size();) {
        require(im.raw.size() - at >= 8, "WebP 附加块截断");
        auto tag = im.raw.mid(at, 4);
        auto n = qFromLittleEndian<quint32>(im.raw.constData() + at + 4);
        require(quint64(n) + (n & 1) <= quint64(im.raw.size() - at - 8), "WebP 块长度越界");
        if (!QSet<QByteArray>{"VP8 ", "VP8L", "VP8X", "ALPH", "ICCP", "EXIF", "XMP ", "ANIM", "ANMF"}
                 .contains(tag))
            protect(im, "保留未知 WebP 扩展");
        at += 8 + quint64(n) + (n & 1);
    }
    WebPData data{bytes(im.raw), size_t(im.raw.size())};
    Owner<WebPDemuxer, WebPDemuxDelete> dm(checked(WebPDemux(&data)), WebPDemuxDelete);
    im.size =
        QSize(WebPDemuxGetI(dm.get(), WEBP_FF_CANVAS_WIDTH), WebPDemuxGetI(dm.get(), WEBP_FF_CANVAS_HEIGHT));
    im.frames = WebPDemuxGetI(dm.get(), WEBP_FF_FRAME_COUNT);
    container::animationDimensions(im.size.width(), im.size.height(), im.frames, im.raw.size(), keepFrames);
    const auto flags = WebPDemuxGetI(dm.get(), WEBP_FF_FORMAT_FLAGS);
    im.alpha = flags & ALPHA_FLAG;
    auto readChunk = [&](const char *name) {
        WebPChunkIterator ci;
        QByteArray result;
        if (WebPDemuxGetChunk(dm.get(), name, 1, &ci)) {
            auto length = ci.chunk.size;
            bool ok = length <= 4 * 1024 * 1024 && ci.num_chunks == 1;
            if (ok)
                result = copy(ci.chunk.bytes, length);
            WebPDemuxReleaseChunkIterator(&ci);
            require(ok, "WebP 元数据重复或过大");
        }
        return result;
    };
    im.icc = readChunk("ICCP");
    im.exif = readChunk("EXIF");
    im.xmp = readChunk("XMP ");
    if (flags & ANIMATION_FLAG) {
        // A partial frame may leave transparent canvas even without an ALPH chunk.
        im.alpha = true;
        im.preserveAnimation = true;
        if (im.frames == 1)
            protect(im, "保留单帧 WebP 的播放设置");
        im.loop = WebPDemuxGetI(dm.get(), WEBP_FF_LOOP_COUNT);
        WebPAnimDecoderOptions opts;
        require(WebPAnimDecoderOptionsInit(&opts), "WebP 解码器不兼容");
        opts.color_mode = MODE_RGBA;
        Owner<WebPAnimDecoder, WebPAnimDecoderDelete> dec(checked(WebPAnimDecoderNew(&data, &opts)),
                                                          WebPAnimDecoderDelete);
        int previous = 0;
        while (WebPAnimDecoderHasMoreFrames(dec.get())) {
            uint8_t *raw = nullptr;
            int ts = 0;
            require(WebPAnimDecoderGetNext(dec.get(), &raw, &ts), "WebP 动画损坏");
            require(ts >= previous, "WebP 动画总时长超限");
            im.delays.append(ts - previous);
            previous = ts;
            const QImage frame(raw, im.size.width(), im.size.height(), im.size.width() * 4,
                               QImage::Format_RGBA8888);
            im.frameHashes.append(container::frameHash(frame));
            if (keepFrames || im.pixels.isNull()) {
                // The decoder reuses this buffer on the next call.
                auto owned = frame.copy();
                require(!owned.isNull(), "WebP 动画内存不足");
                if (im.pixels.isNull())
                    im.pixels = owned;
                if (keepFrames)
                    im.animation.append(owned);
            }
        }
        require(im.delays.size() == im.frames, "WebP 动画少帧");
    } else {
        im.pixels = QImage(im.size, QImage::Format_RGBA8888);
        require(!im.pixels.isNull() && WebPDecodeRGBAInto(data.bytes, data.size, im.pixels.bits(),
                                                          im.pixels.sizeInBytes(), im.pixels.bytesPerLine()),
                "WebP 解码失败");
    }
}
static QByteArray assembleWebp(WebPMux *mux) {
    WebPData out{};
    require(WebPMuxAssemble(mux, &out) == WEBP_MUX_OK, "WebP 容器写入失败");
    auto cleanup = qScopeGuard([&] { WebPDataClear(&out); });
    require(out.size <= (128u << 20), "WebP 输出超过 128 MiB");
    return copy(out.bytes, out.size);
}
static QByteArray writeWebp(const Image &im, const Plan &p) {
    auto q = im.pixels.convertToFormat(QImage::Format_RGBA8888);
    WebPConfig config;
    require(WebPConfigInit(&config), "WebP 不兼容");
    config.quality = p.quality;
    config.lossless = p.lossless;
    config.method = qBound(0, p.method, 6);
    config.exact = 1;
    config.alpha_quality = qBound(0, p.alphaQuality, 100);
    WebPPicture pic;
    require(WebPPictureInit(&pic), "WebP 不兼容");
    pic.width = q.width();
    pic.height = q.height();
    pic.use_argb = p.lossless;
    WebPMemoryWriter wr;
    WebPMemoryWriterInit(&wr);
    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &wr;
    bool ok = WebPPictureImportRGBA(&pic, q.constBits(), q.bytesPerLine()) && WebPEncode(&config, &pic);
    QByteArray data = copy(wr.mem, wr.size);
    WebPPictureFree(&pic);
    WebPMemoryWriterClear(&wr);
    require(ok, "WebP 编码失败");
    if (im.icc.isEmpty() && im.exif.isEmpty() && im.xmp.isEmpty())
        return data;
    WebPData bits{bytes(data), size_t(data.size())};
    Owner<WebPMux, WebPMuxDelete> mux(checked(WebPMuxCreate(&bits, 1)), WebPMuxDelete);
    auto set = [&](const char *code, const QByteArray &b) {
        WebPData c{bytes(b), size_t(b.size())};
        if (!b.isEmpty())
            require(WebPMuxSetChunk(mux.get(), code, &c, 1) == WEBP_MUX_OK, "WebP 元数据写入失败");
    };
    set("ICCP", im.icc);
    set("EXIF", im.exif);
    set("XMP ", im.xmp);
    return assembleWebp(mux.get());
}
static QByteArray writeAnimatedWebp(const Image &im, const Plan &p) {
    Owner<WebPMux, WebPMuxDelete> mux(checked(WebPMuxNew()), WebPMuxDelete);
    WebPMuxAnimParams params{0, im.loop};
    require(WebPMuxSetAnimationParams(mux.get(), &params) == WEBP_MUX_OK, "WebP 循环设置失败");
    // Explicit ANMF chunks keep identical consecutive frames and their individual delays.
    qsizetype total = 0;
    for (int i = 0; i < im.frames; ++i) {
        Image frame;
        frame.pixels = im.animation[i];
        const auto encoded = writeWebp(frame, p);
        total += encoded.size();
        require(total <= (128 << 20), "WebP 动画超过 128 MiB");
        WebPMuxFrameInfo info{};
        info.id = WEBP_CHUNK_ANMF;
        info.bitstream = {bytes(encoded), size_t(encoded.size())};
        info.duration = im.delays[i];
        info.blend_method = WEBP_MUX_NO_BLEND;
        require(WebPMuxPushFrame(mux.get(), &info, 1) == WEBP_MUX_OK, "WebP 动画写帧失败");
    }
    return assembleWebp(mux.get());
}
namespace {
quint32 little(QByteArrayView a, qsizetype p, int width) {
    require(p >= 0 && p <= a.size() - width, "格式字段超出边界");
    quint32 v = 0;
    for (int i = width - 1; i >= 0; i--)
        v = (v << 8) | quint8(a[p + i]);
    return v;
}
void setLittle(QByteArray &a, int pos, quint32 value, int bits) {
    for (int i = 0; i < bits; ++i)
        a[pos + i] = char(value >> (8 * i));
}
void readIcon(Image &im) {
    QByteArrayView a(im.raw);
    int n = little(a, 4, 2);
    require(n > 0 && n <= 512 && 6 + n * 16 <= a.size(), "ICO 目录损坏");
    im.frames = n;
    qint64 total = 0;
    for (int i = 0; i < n; i++) {
        int pos = 6 + 16 * i;
        int w = quint8(a[pos]) ? quint8(a[pos]) : 256, h = quint8(a[pos + 1]) ? quint8(a[pos + 1]) : 256;
        dimensions(w, h, total, im.raw.size());
        total += w * h;
        auto len = little(a, pos + 8, 4), offset = little(a, pos + 12, 4);
        require(offset >= quint32(6 + 16 * n) && quint64(offset) + len <= quint64(a.size()),
                "ICO 图层超出边界");
        auto img = a.sliced(offset, len);
        QImage frame;
        if (img.startsWith(QByteArrayView("\x89PNG\r\n\x1a\n", 8))) {
            Image layer = decode(img.toByteArray());
            require(layer.frames == 1 && layer.size == QSize(w, h), "ICO 的 PNG 图层尺寸异常");
            if (n == 1) {
                layer.raw = im.raw;
                layer.format = "ico";
                layer.embeddedPng = true;
                im = std::move(layer);
                return;
            }
            frame = layer.pixels;
        } else {
            int header = little(img, 0, 4);
            if (header >= 108)
                protect(im, "保留 ICO 位图层的扩展色彩信息");
            require(header >= 40 && header <= 124 && img.size() >= header &&
                        little(img, 4, 4) == quint32(w) && little(img, 8, 4) == quint32(h * 2),
                    "不支持或损坏的图标位图");
            int depth = little(img, 14, 2), compression = little(img, 16, 4);
            require((depth == 1 || depth == 4 || depth == 8 || depth == 16 || depth == 24 || depth == 32) &&
                        (compression == 0 || compression == 3),
                    "图标像素存储不受支持");
            auto palette = little(img, 32, 4);
            if (n == 1) {
                im.dpmX = qMax(0, qint32(little(img, 24, 4)));
                im.dpmY = qMax(0, qint32(little(img, 28, 4)));
            }
            if (!palette && depth <= 8)
                palette = 1u << depth;
            require(palette <= 256, "ICO 调色板无效");
            int data = header + (header == 40 && compression == 3 ? 12 : 0) + palette * 4,
                span = ((w * depth + 31) / 32) * 4, maskStride = ((w + 31) / 32) * 4;
            qsizetype mask = data + h * span;
            require(mask <= img.size() && (depth == 32 || mask + maskStride * h <= img.size()),
                    "图标像素数据不足");
            QByteArray bmp(14, '\0');
            bmp[0] = 'B';
            bmp[1] = 'M';
            bmp += img.first(mask).toByteArray();
            setLittle(bmp, 2, bmp.size(), 4);
            setLittle(bmp, 10, data + 14, 4);
            setLittle(bmp, 22, h, 4);
            frame = QImage::fromData(bmp, "BMP").convertToFormat(QImage::Format_RGBA8888);
            require(frame.size() == QSize(w, h), "ICO 位图解码失败");
            bool hasAlpha = false;
            if (depth == 32 && compression == 0) {
                for (int y = 0; y < h && !hasAlpha; y++)
                    for (int x = 0; x < w; x++)
                        if (quint8(img[data + y * span + 4 * x + 3])) {
                            hasAlpha = true;
                            break;
                        }
            }
            for (int y = 0; y < h; ++y) {
                auto dst = frame.scanLine(y);
                int sy = h - 1 - y;
                for (int x = 0; x < w; ++x) {
                    if (hasAlpha)
                        dst[x * 4 + 3] = quint8(img[data + sy * span + 4 * x + 3]);
                    else if (mask + maskStride * h <= img.size())
                        dst[x * 4 + 3] =
                            quint8(img[mask + sy * maskStride + x / 8]) & (128 >> (x % 8)) ? 0 : 255;
                }
            }
        }
        im.frameHashes.append(container::frameHash(frame));
        if (im.pixels.isNull() || frame.width() * frame.height() > im.pixels.width() * im.pixels.height())
            im.pixels = frame;
    }
    im.size = im.pixels.size();
    im.alpha = im.pixels.hasAlphaChannel();
    if (n > 1)
        protect(im, "保留 ICO 多尺寸图层");
}
QByteArray writeIcon(const Image &im) {
    int w = im.pixels.width(), h = im.pixels.height();
    require(w > 0 && w <= 256 && h > 0 && h <= 256, "ICO 单图尺寸须在 1 至 256 像素之间");
    QByteArray png = container::pngMetadata(im, qtSave(im.pixels, "PNG"));
    QByteArray o(22, 0);
    setLittle(o, 2, 1, 2);
    setLittle(o, 4, 1, 2);
    o[6] = char(w);
    o[7] = char(h);
    setLittle(o, 10, 1, 2);
    setLittle(o, 12, 32, 2);
    setLittle(o, 14, png.size(), 4);
    setLittle(o, 18, 22, 4);
    return o + png;
}
void readGif(Image &im, bool keepFrames) {
    QByteArrayView b(im.raw);
    require(b.size() >= 13, "GIF 文件截断");
    int w = little(b, 6, 2), h = little(b, 8, 2);
    im.size = {w, h};
    const auto aspect = quint8(b[12]);
    if (aspect != 0 && aspect != 49)
        protect(im, "保留 GIF 非方形像素比例");
    qsizetype pos = 13 + (quint8(b[10]) & 128 ? 3 * (2 << (quint8(b[10]) & 7)) : 0);
    bool end = false, firstFull = false;
    int count = 0;
    auto skipSub = [&] {
        while (true) {
            require(pos < b.size(), "GIF 子块截断");
            int size = quint8(b[pos++]);
            if (!size)
                return;
            require(size <= b.size() - pos, "GIF 子块长度无效");
            pos += size;
        }
    };
    while (pos < b.size()) {
        auto tag = quint8(b[pos++]);
        if (tag == 0x3b) {
            end = true;
            break;
        }
        if (tag == 0x21) {
            require(pos < b.size(), "GIF 扩展截断");
            int kind = quint8(b[pos++]);
            if (kind == 0xff) {
                require(pos < b.size(), "GIF 应用扩展截断");
                const auto application = b.mid(pos + 1, quint8(b[pos]));
                const bool loopExtension = application == "NETSCAPE2.0" || application == "ANIMEXTS1.0";
                if (!loopExtension || b.size() - pos < 17 || quint8(b[pos + 12]) != 3 ||
                    quint8(b[pos + 13]) != 1 || b[pos + 16] != 0)
                    protect(im,
                            application == "ICCRGBG1012" ? "保留 GIF 的 ICC 色彩配置" : "保留 GIF 应用扩展");
            } else if (kind != 0xf9 && kind != 0xfe)
                protect(im, "保留 GIF 扩展");
            skipSub();
            continue;
        }
        require(tag == 0x2c && pos <= b.size() - 9, "GIF 图像描述符无效");
        int x = little(b, pos, 2), y = little(b, pos + 2, 2), fw = little(b, pos + 4, 2),
            fh = little(b, pos + 6, 2), flags = quint8(b[pos + 8]);
        require(++count <= 512, "GIF 动画超过 512 帧");
        require(fw > 0 && fh > 0 && x + fw <= w && y + fh <= h, "GIF 帧尺寸无效");
        if (count == 1)
            firstFull = x == 0 && y == 0 && w == fw && h == fh;
        pos += 9 + (flags & 128 ? 3 * (2 << (flags & 7)) : 0);
        require(pos < b.size(), "GIF 图像缺失");
        ++pos;
        skipSub();
    }
    require(end && count > 0, "GIF 缺少结尾或帧");
    container::animationDimensions(w, h, count, im.raw.size(), keepFrames);
    QBuffer stream(&im.raw);
    stream.open(QIODevice::ReadOnly);
    auto input = [](GifFileType *file, GifByteType *dst, int length) -> int {
        return int(static_cast<QBuffer *>(file->UserData)->read(reinterpret_cast<char *>(dst), length));
    };
    int error = 0;
    auto file = DGifOpen(&stream, input, &error);
    require(file, "无法读取 GIF");
    auto close = [](GifFileType *f) {
        int e;
        DGifCloseFile(f, &e);
    };
    std::unique_ptr<GifFileType, decltype(close)> owner(file, close);
    require(DGifSlurp(file) != GIF_ERROR && file->ImageCount == count, "GIF 图像或动画损坏");
    im.frames = count;
    auto loop = [&](const ExtensionBlock *e, int n) {
        for (int j = 0; j + 1 < n; j++)
            if (e[j].Function == APPLICATION_EXT_FUNC_CODE && e[j].ByteCount == 11 &&
                (!memcmp(e[j].Bytes, "NETSCAPE2.0", 11) || !memcmp(e[j].Bytes, "ANIMEXTS1.0", 11)) &&
                e[j + 1].ByteCount == 3 && e[j + 1].Bytes[0] == 1)
                im.loop = int(e[j + 1].Bytes[1]) | (int(e[j + 1].Bytes[2]) << 8);
    };
    loop(file->ExtensionBlocks, file->ExtensionBlockCount);
    QImage canvas(w, h, QImage::Format_RGBA8888), previous;
    require(!canvas.isNull(), "GIF 画布分配失败");
    QRgb background = qRgba(0, 0, 0, 0);
    bool firstOpaque = true;
    for (int i = 0; i < count; i++) {
        auto &page = file->SavedImages[i];
        auto &rect = page.ImageDesc;
        auto pal = rect.ColorMap ? rect.ColorMap : file->SColorMap;
        require(pal && page.RasterBits, "GIF 缺少颜色表或索引");
        GraphicsControlBlock control{DISPOSAL_UNSPECIFIED, false, 0, NO_TRANSPARENT_COLOR};
        DGifSavedExtensionToGCB(file, i, &control);
        if (control.UserInputFlag)
            protect(im, "保留 GIF 等待用户输入的播放语义");
        loop(page.ExtensionBlocks, page.ExtensionBlockCount);
        if (!i) {
            if (control.TransparentColor == NO_TRANSPARENT_COLOR && file->SColorMap &&
                file->SBackGroundColor < file->SColorMap->ColorCount) {
                auto c = file->SColorMap->Colors[file->SBackGroundColor];
                background = qRgb(c.Red, c.Green, c.Blue);
            }
            canvas.fill(background);
        }
        if (control.DisposalMode == DISPOSE_PREVIOUS)
            previous = canvas;
        for (int y = 0; y < rect.Height; y++) {
            auto dst = canvas.scanLine(rect.Top + y) + 4 * rect.Left;
            for (int x = 0; x < rect.Width; x++, dst += 4) {
                int idx = page.RasterBits[y * rect.Width + x];
                require(idx < pal->ColorCount, "GIF 调色板索引无效");
                if (idx == control.TransparentColor)
                    continue;
                auto c = pal->Colors[idx];
                dst[0] = c.Red;
                dst[1] = c.Green;
                dst[2] = c.Blue;
                dst[3] = 255;
            }
        }
        if (!i) {
            im.pixels = canvas;
            for (int y = 0; y < h && firstOpaque; y++) {
                auto row = canvas.constScanLine(y);
                for (int x = 0; x < w; x++)
                    if (row[x * 4 + 3] != 255) {
                        firstOpaque = false;
                        break;
                    }
            }
            im.alpha = !firstOpaque;
        }
        im.frameHashes.append(container::frameHash(canvas));
        im.delays.append(control.DelayTime * 10);
        if (keepFrames && count > 1)
            im.animation.append(canvas);
        if (control.DisposalMode == DISPOSE_PREVIOUS) {
            canvas = previous;
            previous = {};
        } else if (control.DisposalMode == DISPOSE_BACKGROUND) {
            auto color = control.TransparentColor == NO_TRANSPARENT_COLOR ? background : qRgba(0, 0, 0, 0);
            QPainter painter(&canvas);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.fillRect(rect.Left, rect.Top, rect.Width, rect.Height, QColor::fromRgba(color));
        }
    }
    if (count > 1 && im.loop != -1 && (!firstFull || !firstOpaque))
        im.preserveAnimation = true;
    if (count == 1 && (im.loop != -1 || im.delays[0] != 0))
        protect(im, "保留单帧 GIF 的播放设置");
}
int gifOutput(GifFileType *h, const GifByteType *p, int n) {
    auto *out = static_cast<QByteArray *>(h->UserData);
    if (n < 0 || out->size() + n > (128 << 20))
        return 0;
    out->append(reinterpret_cast<const char *>(p), n);
    return n;
}
// Try an exact palette first. GIF transparency is a single index, with no hidden RGB.
QImage gifPalette(const QImage &pixels, bool strict, bool animated, bool reserveTransparency = false) {
    Image frame;
    frame.pixels = pixels.convertToFormat(QImage::Format_ARGB32);
    QImage indexed(pixels.size(), QImage::Format_Indexed8);
    require(!frame.pixels.isNull() && !indexed.isNull(), "GIF 画布内存不足");
    QHash<QRgb, int> indices;
    QList<QRgb> colors;
    if (reserveTransparency) {
        indices.insert(0, 0);
        colors.append(0);
    }
    bool overflow = false, transparent = false;
    for (int y = 0; y < pixels.height(); ++y) {
        auto row = reinterpret_cast<QRgb *>(frame.pixels.scanLine(y));
        auto dst = indexed.scanLine(y);
        for (int x = 0; x < pixels.width(); ++x) {
            const auto c = row[x];
            require(!strict || qAlpha(c) == 255 || c == 0, "GIF 无法无损保留半透明或透明像素的隐藏颜色");
            row[x] = qAlpha(c) < 128 ? 0 : c | 0xff000000u;
            transparent |= !row[x];
            if (overflow)
                continue;
            int index = indices.value(row[x], -1);
            if (index < 0) {
                if (colors.size() == 256) {
                    require(!strict, "GIF 每帧最多 256 色，无法严格无损转换");
                    if (animated)
                        return {}; // Quantize the animation together, never one frame at a time.
                    overflow = true;
                    continue;
                }
                index = int(colors.size());
                colors.append(row[x]);
                indices.insert(row[x], index);
            }
            dst[x] = uchar(index);
        }
    }
    if (!overflow) {
        indexed.setColorTable(colors);
        return indexed;
    }
    Plan plan;
    plan.minQuality = 0;
    plan.quality = 100;
    plan.colors = transparent ? 255 : 256;
    indexed = quantized(frame, plan);
    // Keep the actual transparency mask independent of palette reduction and dithering.
    if (transparent) {
        const int alpha = indexed.colorCount();
        indexed.setColor(alpha, 0);
        for (int i = 0; i < alpha; ++i)
            indexed.setColor(i, indexed.color(i) | 0xff000000u);
        for (int y = 0; y < pixels.height(); ++y) {
            const auto row = reinterpret_cast<const QRgb *>(frame.pixels.constScanLine(y));
            auto dst = indexed.scanLine(y);
            for (int x = 0; x < pixels.width(); ++x)
                if (!row[x])
                    dst[x] = uchar(alpha);
        }
    }
    return indexed;
}

// Compare composited canvases: clearing the previous frame can change pixels
// outside the rectangle stored in the current WebP chunk.
QRect changedCanvas(const QImage &before, const QImage &after) {
    QRect bounds;
    for (int y = 0; y < after.height(); ++y) {
        const auto a = reinterpret_cast<const quint32 *>(before.constScanLine(y));
        const auto b = reinterpret_cast<const quint32 *>(after.constScanLine(y));
        int left = 0, right = after.width() - 1;
        while (left <= right && a[left] == b[left])
            ++left;
        if (left > right)
            continue;
        while (a[right] == b[right])
            --right;
        bounds |= QRect(left, y, right - left + 1, 1);
    }
    return bounds;
}

// Only perturb colors with a noticeable quantization error. The Bayer matrix
// stays anchored to the canvas, even when the update rectangle moves.
bool ditherGif(QImage &opaque, const QImage &indexed, QPoint origin) {
    static constexpr int bayer[4][4] = {
        {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}
    };
    const auto palette = indexed.colorTable();
    bool adjusted = false;
    for (int y = 0; y < opaque.height(); ++y) {
        auto row = opaque.scanLine(y);
        const auto nearest = indexed.constScanLine(y);
        for (int x = 0; x < opaque.width(); ++x) {
            const int rank = bayer[(origin.y() + y) & 3][(origin.x() + x) & 3];
            if (rank >= 8)
                continue;
            const auto color = palette[nearest[x]];
            auto pixel = row + 4 * x;
            const int error[] = {pixel[0] - qRed(color), pixel[1] - qGreen(color), pixel[2] - qBlue(color)};
            if (std::abs(error[0]) + std::abs(error[1]) + std::abs(error[2]) < 7)
                continue;
            adjusted = true;
            for (int c = 0; c < 3; ++c) {
                const int offset = std::clamp(error[c] * (8 - rank) / 6, -6, 6);
                pixel[c] = uchar(std::clamp(pixel[c] + offset, 0, 255));
            }
        }
    }
    return adjusted;
}

// Use one palette for the entire timeline. Sample every frame, but bound the histogram
// independently of the number of full canvases held by the decoder.
void quantizeAnimation(const QVector<QImage> &frames, QVector<QImage> &indexed) {
    Owner<liq_attr, liq_attr_destroy> attr(checked(liq_attr_create()), liq_attr_destroy);
    auto ok = [](liq_error e) { require(e == LIQ_OK, "GIF 动画调色板生成失败"); };
    ok(liq_set_max_colors(attr.get(), 255)); // One extra index for skipped pixels.
    ok(liq_set_speed(attr.get(), 6));
    auto image = [&](const QImage &q) {
        require(!q.isNull(), "GIF 动画调色板内存不足");
        return Owner<liq_image, liq_image_destroy>(
            checked(liq_image_create_rgba(attr.get(), q.constBits(), q.width(), q.height(), 0)),
            liq_image_destroy);
    };
    Owner<liq_histogram, liq_histogram_destroy> hist(checked(liq_histogram_create(attr.get())),
                                                   liq_histogram_destroy);
    const auto &first = frames.first();
    const double scale = std::min(1., std::sqrt(2000000. / frames.size() / first.width() / first.height()));
    const QSize size(qMax(1, qRound(first.width() * scale)), qMax(1, qRound(first.height() * scale)));
    for (const auto &frame : frames) {
        auto sample = frame.scaled(size).convertToFormat(QImage::Format_RGBX8888);
        auto pic = image(sample);
        ok(liq_histogram_add_image(hist.get(), attr.get(), pic.get()));
    }
    liq_result *raw = nullptr;
    ok(liq_histogram_quantize(hist.get(), attr.get(), &raw));
    Owner<liq_result, liq_result_destroy> result(raw, liq_result_destroy);
    // Error diffusion can change an entire scanline when only one source pixel changed.
    ok(liq_set_dithering_level(raw, 0));
    for (int i = 0; i < frames.size(); ++i) {
        const auto &frame = frames[i];
        const QRect rect = i ? changedCanvas(frames[i - 1], frame) : frame.rect();
        if (rect.isEmpty()) {
            indexed[i] = indexed[i - 1];
            continue;
        }
        auto opaque = frame.copy(rect).convertToFormat(QImage::Format_RGBX8888);
        auto map = [&] {
            auto pic = image(opaque);
            return remapped(raw, pic.get(), rect.size());
        };
        auto patch = map();
        if (ditherGif(opaque, patch, rect.topLeft()))
            patch = map();
        const int alpha = patch.colorCount();
        if (!i) {
            patch.setColor(alpha, 0);
            indexed[i] = std::move(patch);
        } else {
            indexed[i] = indexed[i - 1];
        }
        for (int y = rect.top(); y <= rect.bottom(); ++y) {
            const auto src = frame.constScanLine(y);
            auto dst = indexed[i].scanLine(y);
            if (i)
                memcpy(dst + rect.left(), patch.constScanLine(y - rect.top()), rect.width());
            for (int x = rect.left(); x <= rect.right(); ++x)
                if (src[4 * x + 3] < 128)
                    dst[x] = uchar(alpha);
        }
    }
}

// Preserve exact colors when possible, including GIFs with more than 256 colors
// across the whole animation that still fit per-frame palettes.
void indexGifFrames(const Image &src, Image &ref, bool strict, bool transparent) {
    QList<QRgb> colors;
    QHash<QRgb, int> indices;
    for (int i = 0; i < src.frames; ++i) {
        auto q = gifPalette(src.animation[i], strict, true, transparent);
        if (q.isNull()) {
            quantizeAnimation(src.animation, ref.animation);
            return;
        }
        ref.animation[i] = q;
        for (QRgb color : q.colorTable()) {
            if (colors.size() <= 256 && !indices.contains(color)) {
                indices.insert(color, int(colors.size()));
                colors.append(color);
            }
        }
    }
    if (colors.size() > 256)
        return;
    if (!transparent && colors.size() < 256)
        colors.append(0);
    for (auto &q : ref.animation) {
        uchar map[256];
        for (int j = 0; j < q.colorCount(); ++j)
            map[j] = uchar(indices.value(q.color(j)));
        for (int y = 0; y < q.height(); ++y) {
            auto row = q.scanLine(y);
            for (int x = 0; x < q.width(); ++x)
                row[x] = map[row[x]];
        }
        q.setColorTable(colors);
    }
}

// A transparent GIF pixel skips drawing. To erase an opaque pixel, the preceding
// rectangle must include it and request disposal to background.
QRect gifChanges(QImage &frame, const QImage *previous, const QImage &next, int alpha,
                 bool &clearAfter) {
    int left = frame.width(), right = -1, top = frame.height(), bottom = -1;
    clearAfter = false;
    for (int y = 0; y < frame.height(); ++y) {
        auto row = frame.scanLine(y);
        const auto before = previous ? previous->constScanLine(y) : nullptr;
        const auto after = next.constScanLine(y);
        for (int x = 0; x < frame.width(); ++x) {
            const bool erase = row[x] != alpha && after[x] == alpha;
            clearAfter |= erase;
            const bool unchanged = before ? row[x] == before[x] : row[x] == alpha;
            if (unchanged && alpha >= 0)
                row[x] = uchar(alpha);
            if (unchanged && !erase)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = y;
        }
    }
    // Keep a timed frame even if its entire canvas matches the previous one.
    return right < 0 ? QRect(0, 0, 1, 1) : QRect(QPoint(left, top), QPoint(right, bottom));
}

QByteArray writeGif(const Image &im, const Plan &p) {
    const bool animated = im.frames > 1;
    const bool shared = animated && std::all_of(im.animation.begin(), im.animation.end(), [&](const QImage &q) {
        return q.colorTable() == im.animation.first().colorTable();
    });
    bool cleared = true;
    QByteArray out;
    int error = 0;
    auto handle = EGifOpen(&out, gifOutput, &error);
    require(handle, "无法初始化 GIF");
    auto close = qScopeGuard([&] { EGifCloseFile(handle, &error); });
    EGifSetGifVersion(handle, true);
    auto put = [](int status) { require(status != GIF_ERROR, "GIF 写入失败"); };
    for (int i = 0; i < im.frames; ++i) {
        QImage q = animated ? im.animation[i] : im.pixels;
        if (!animated && q.format() != QImage::Format_Indexed8)
            q = gifPalette(q, p.lossless, false);
        require(q.format() == QImage::Format_Indexed8, "GIF 帧缺少调色板");
        int size = 2;
        while (size < q.colorCount())
            size *= 2;
        Owner<ColorMapObject, GifFreeMapObject> map(checked(GifMakeMapObject(size, nullptr)), GifFreeMapObject);
        int alpha = NO_TRANSPARENT_COLOR;
        for (int j = 0; j < q.colorCount(); ++j) {
            auto c = q.color(j);
            map->Colors[j] = {GifByteType(qRed(c)), GifByteType(qGreen(c)), GifByteType(qBlue(c))};
            if (!qAlpha(c))
                alpha = j;
        }
        if (!i) {
            put(EGifPutScreenDesc(handle, q.width(), q.height(), 8, 0, animated && !shared ? nullptr : map.get()));
            if (animated && im.loop >= 0) {
                const GifByteType loop[] = {1, GifByteType(im.loop), GifByteType(im.loop >> 8)};
                put(EGifPutExtensionLeader(handle, APPLICATION_EXT_FUNC_CODE));
                put(EGifPutExtensionBlock(handle, 11, "NETSCAPE2.0"));
                put(EGifPutExtensionBlock(handle, 3, loop));
                put(EGifPutExtensionTrailer(handle));
            }
        }
        auto rect = q.rect();
        if (shared) {
            const QImage *previous = cleared ? nullptr : &im.animation[i - 1];
            const auto changes = gifChanges(q, previous, im.animation[(i + 1) % im.frames], alpha, cleared);
            if (i)
                rect = changes;
        }
        if (animated || alpha >= 0) {
            GraphicsControlBlock g{animated ? (cleared ? DISPOSE_BACKGROUND : DISPOSE_DO_NOT) : DISPOSAL_UNSPECIFIED,
                                   false, animated ? im.delays[i] / 10 : 0, alpha};
            GifByteType extension[4];
            EGifGCBToExtension(&g, extension);
            put(EGifPutExtension(handle, GRAPHICS_EXT_FUNC_CODE, 4, extension));
        }
        put(EGifPutImageDesc(handle, rect.x(), rect.y(), rect.width(), rect.height(), false,
                             animated && !shared ? map.get() : nullptr));
        for (int y = rect.top(); y <= rect.bottom(); ++y)
            put(EGifPutLine(handle, q.scanLine(y) + rect.left(), rect.width()));
    }
    close.dismiss();
    put(EGifCloseFile(handle, &error));
    return out;
}
} // namespace

Image decode(const QByteArray &raw, const QString &animationTarget) {
    require(!raw.isEmpty() && raw.size() <= 128 * 1024 * 1024, "空文件或文件超过 128 MiB");
    Image im;
    im.raw = raw;
    QByteArrayView a(raw);
    if (a.startsWith(QByteArrayView("\x89PNG\r\n\x1a\n", 8))) {
        im.format = "png";
        container::inspectPng(im);
        qtRead(im, "PNG");
        im.alpha = im.pixels.hasAlphaChannel();
    } else if (a.startsWith(QByteArrayView("\xff\xd8", 2))) {
        im.format = "jpg";
        container::inspectJpeg(im);
        readJpeg(im);
    } else if (a.size() >= 16 && a.sliced(4, 4) == "ftyp") {
        auto n = qFromBigEndian<quint32>(raw.constData());
        require(n >= 16 && n <= 4096 && n <= raw.size(), "ISO 品牌块无效");
        QSet<QByteArray> brands;
        for (int i = 8; i + 4 <= int(n); i += 4)
            if (i != 12)
                brands.insert(raw.mid(i, 4));
        if (brands.contains("avif") || brands.contains("avis")) {
            im.format = "avif";
            readAvif(im);
        } else {
            im.format = "heic";
            readHeic(im);
        }
    } else if (a.size() > 12 && a.startsWith("RIFF") && a.sliced(8, 4) == "WEBP") {
        im.format = "webp";
        readWebp(im, animationTarget == "gif");
    } else if (a.startsWith("GIF87a") || a.startsWith("GIF89a")) {
        im.format = "gif";
        readGif(im, animationTarget == "webp");
    } else if (a.startsWith(QByteArrayView("II*\0", 4)) || a.startsWith(QByteArrayView("MM\0*", 4)) ||
               a.startsWith(QByteArrayView("II+\0", 4)) || a.startsWith(QByteArrayView("MM\0+", 4))) {
        im.format = "tiff";
        container::readTiff(im);
    } else if (a.startsWith(QByteArrayView("\0\0\1\0", 4))) {
        im.format = "ico";
        readIcon(im);
    } else if (a.startsWith("BM")) {
        im.format = "bmp";
        qtRead(im, "BMP");
        im.alpha = im.pixels.hasAlphaChannel();
        if (raw.size() >= 54 && little(a, 14, 4) >= 40) {
            im.dpmX = qMax(0, qint32(little(a, 38, 4)));
            im.dpmY = qMax(0, qint32(little(a, 42, 4)));
        }
        if (raw.size() >= 18 && little(a, 14, 4) >= 108)
            protect(im, "保留扩展 BMP 色彩元数据");
    } else
        fail("不支持实际文件格式");
    container::inspectExif(im);
    if (im.cmyk && !im.icc.isEmpty()) {
        Owner<void, cmsCloseProfile> profile(cmsOpenProfileFromMem(im.icc.constData(), im.icc.size()),
                                             cmsCloseProfile);
        if (!profile || cmsGetColorSpace(profile.get()) != cmsSigCmykData)
            protect(im, "ICC 与 CMYK 原始色彩空间不匹配");
    } else if (!im.icc.isEmpty()) {
        auto cs = QColorSpace::fromIccProfile(im.icc);
        if (!cs.isValid())
            protect(im, "无法解读 ICC 色彩配置");
        else
            im.pixels.setColorSpace(cs);
    }
    auto xmp = im.xmp.toLower();
    if (xmp.contains("gainmap") || xmp.contains("hdrgm:") || xmp.contains("hdrgainmap"))
        protect(im, "保留增益图元数据");
    return im;
}
static Image prepareAnimation(const Image &src, const QString &target, bool strict) {
    require(src.animation.size() == src.frames && src.delays.size() == src.frames,
            "动画仅支持 GIF 与 WebP 互转");
    if (!src.protectedReason.isEmpty())
        fail(src.protectedReason);
    Image ref = src;
    // NETSCAPE counts repeats after the first play. WebP counts total plays.
    // GIF without the extension plays once. Both formats use zero for infinite.
    if (src.format == "gif" && target == "webp") {
        require(src.loop < 65535, "WebP 无法保留此 GIF 循环次数");
        ref.loop = src.loop < 0 ? 1 : src.loop == 0 ? 0 : src.loop + 1;
        return ref;
    }
    require(src.format == "webp" && target == "gif", "动画仅支持 GIF 与 WebP 互转");
    require(src.icc.isEmpty() && src.exif.isEmpty() && src.xmp.isEmpty(),
            "GIF 无法完整保留 WebP 动画的 ICC、EXIF 或 XMP 元数据");
    ref.loop = src.loop == 1 ? -1 : src.loop == 0 ? 0 : src.loop - 1;
    // Even an opaque frame must clear to transparent before the next frame.
    // Many GIF players only use a transparent background if the first GCE declares one.
    const bool transparent = std::any_of(src.animation.begin(), src.animation.end(), [](const QImage &q) {
        for (int y = 0; y < q.height(); ++y) {
            const auto row = q.constScanLine(y);
            for (int x = 0; x < q.width(); ++x)
                if (row[4 * x + 3] < 128)
                    return true;
        }
        return false;
    });
    int remainder = 0;
    for (int i = 0; i < src.frames; ++i) {
        const int ms = src.delays[i];
        require(ms <= 655350, "动画帧时长超出 GIF 上限");
        require(!strict || ms % 10 == 0, "GIF 帧时长精度为 10 毫秒，无法严格无损转换");
        // Round cumulative timestamps so e.g. 33 ms frames do not all become 30 ms.
        const int rounded = ms ? qBound(10, ((ms + remainder + 5) / 10) * 10, 655350) : 0;
        remainder = qBound(-5, remainder + ms - rounded, 5);
        ref.delays[i] = rounded;
    }
    indexGifFrames(src, ref, strict, transparent);
    if (!strict) {
        for (int i = 0; i < src.frames; ++i)
            ref.frameHashes[i] = container::frameHash(ref.animation[i]);
        ref.pixels = ref.animation.first().convertToFormat(QImage::Format_RGBA8888);
    }
    return ref;
}
Image prepare(const Image &src, const QString &targetName, bool strict) {
    const QString target = canonical(targetName);
    Image ref = src;
    if (target != "jpg" && !src.jpegResources.isEmpty())
        fail("输出不能等价保存 JPEG 附加的 Photoshop 或 Adobe 元数据");
    if (src.cmyk && target != src.format) {
        if (!src.protectedReason.isEmpty())
            fail(src.protectedReason);
        require(!strict, "严格无损转换不能丢弃原始 CMYK 色版");
        if (target == "heic" && !src.icc.isEmpty())
            fail("无法确认 CMYK ICC 到 HEIC 的 SDR 语义");
        ref.pixels = cmykToRgb(src);
        ref.cmyk = false;
        if (!src.icc.isEmpty())
            ref.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
        return prepare(ref, target, false);
    }
    if (src.format == target)
        return ref;
    if (src.frames > 1 && (src.format == "gif" || src.format == "webp"))
        return prepareAnimation(src, target, strict);
    if (strict) {
        const bool srgbNclx =
            (src.format == "heic" || src.format == "avif") && src.primaries == 1 && src.transfer == 13;
        const auto srgbChunk = src.displayChunks.value("sRGB");
        if (src.icc.isEmpty() &&
            (srgbNclx || ((target != "png" && target != "ico") && srgbChunk == QByteArray(1, 0)))) {
            ref.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
            ref.pixels.setColorSpace(QColorSpace::SRgb);
        }
        return ref;
    }
    if (!src.protectedReason.isEmpty())
        fail(src.protectedReason);
    require(src.frames == 1, "复合图像仅支持原格式");
    if (src.depth > 8) {
        if (src.depth == 16 && (src.format == "png" || src.embeddedPng || src.format == "tiff") &&
            (target == "png" || target == "tiff"))
            return ref;
        fail("跨格式转换不能验证该位深或动态范围");
    }
    if (ref.displayChunks.contains("pHYs")) {
        auto p = ref.displayChunks.value("pHYs");
        if (!p[8] && qFromBigEndian<quint32>(p.constData()) != qFromBigEndian<quint32>(p.constData() + 4))
            fail("输出不能承载非方形像素");
    }
    const bool rotate = src.orientation != 1;
    bool tagged = !src.icc.isEmpty() || src.displayChunks.contains("gAMA") ||
                  src.displayChunks.contains("cHRM") || src.displayChunks.contains("sRGB");
    if (!src.icc.isEmpty()) {
        auto color = QColorSpace::fromIccProfile(src.icc);
        require(color.isValid(), "无法解释 ICC 配置");
        if (target == "heic" && !container::sdrProfile(src.icc))
            fail("无法验证转换到 HEIC 的 SDR 配置");
    }
    if (src.icc.isEmpty() && !src.displayChunks.contains("sRGB") &&
        (src.displayChunks.contains("gAMA") || src.displayChunks.contains("cHRM"))) {
        auto chroma = src.displayChunks.value("cHRM");
        if (!chroma.isEmpty()) {
            const quint32 prim[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
            require(chroma.size() == 32, "PNG 原色字段无效");
            for (int i = 0; i < 8; i++)
                require(std::abs(int(qFromBigEndian<quint32>(chroma.constData() + 4 * i)) - int(prim[i])) <=
                            250,
                        "PNG 原色不能安全转换");
        }
        auto gamma = src.displayChunks.value("gAMA");
        if (!gamma.isEmpty()) {
            require(gamma.size() == 4, "PNG gamma 字段无效");
            double g = qFromBigEndian<quint32>(gamma.constData()) / 100000.;
            require(g >= .1 && g <= 5, "PNG gamma 不受支持");
            ref.pixels = src.pixels.convertToFormat(QImage::Format_RGBA8888);
            quint8 lut[256];
            for (int i = 0; i < 256; ++i) {
                double linear = std::pow(i / 255., 1 / g);
                lut[i] = qBound(0,
                                qRound(255 * (linear <= .0031308 ? 12.92 * linear
                                                                 : 1.055 * std::pow(linear, 1 / 2.4) - .055)),
                                255);
            }
            for (int y = 0; y < ref.pixels.height(); y++) {
                auto row = ref.pixels.scanLine(y);
                for (int x = 0; x < ref.pixels.width(); x++)
                    for (int c = 0; c < 3; c++) {
                        auto &v = row[x * 4 + c];
                        v = lut[v];
                    }
            }
        }
        ref.pixels.setColorSpace(QColorSpace::SRgb);
    } else if (!src.icc.isEmpty() && src.icc.mid(16, 4) != "RGB ") {
        ref.pixels.setColorSpace(QColorSpace::fromIccProfile(src.icc));
        ref.pixels = ref.pixels.convertedToColorSpace(QColorSpace::SRgb);
    }
    if (src.format == "heic" || src.format == "avif")
        tagged = tagged || (src.primaries == 1 && src.transfer == 13);
    if (tagged && (src.icc.isEmpty() || src.icc.mid(16, 4) != "RGB ")) {
        ref.icc = QColorSpace(QColorSpace::SRgb).iccProfile();
        ref.pixels.setColorSpace(QColorSpace::SRgb);
    }
    ref.displayChunks.remove("gAMA");
    ref.displayChunks.remove("cHRM");
    ref.displayChunks.remove("sRGB");
    ref.displayChunks.remove("pHYs");
    require(ref.displayChunks.isEmpty(), "输出不能承载 PNG 特殊显示信息");
    if (rotate) {
        if (src.xmp.contains("Orientation") || src.xmp.contains('\0')) {
            QXmlStreamReader xml(src.xmp);
            while (!xml.atEnd()) {
                if (xml.readNext() != QXmlStreamReader::StartElement)
                    continue;
                if (xml.name() == QStringLiteral("Orientation"))
                    fail("无法同步 XMP 与 EXIF 的图像方向");
                for (const auto &attr : xml.attributes())
                    if (attr.name() == QStringLiteral("Orientation"))
                        fail("无法同步 XMP 与 EXIF 的图像方向");
            }
            require(!xml.hasError(), "无法验证 XMP 内的图像方向");
        }
        ref.pixels = oriented(ref.pixels, ref.orientation);
        ref.size = ref.pixels.size();
        if (src.orientation >= 5)
            std::swap(ref.dpmX, ref.dpmY);
        ref.orientation = 1;
    }
    if (target == "jpg" && ref.alpha) {
        ref.pixels = jpegPixels(ref);
        ref.alpha = false;
    }
    // WebP, AVIF and HEIC use EXIF for physical resolution. Keep all other TIFF offsets stable.
    const bool addDpi =
        ref.dpmX > 0 && ref.dpmY > 0 && (target == "webp" || target == "heic" || target == "avif" || rotate);
    container::updateExif(ref, rotate, addDpi);
    if (target == "gif")
        ref.pixels = gifPalette(ref.pixels, false, false);
    return ref;
}
QByteArray encode(const Image &src, const QString &name, const Plan &p) {
    auto target = canonical(name);
    bool same = target == src.format;
    if (!src.protectedReason.isEmpty()) {
        if (same)
            return src.raw;
        fail(src.protectedReason);
    }
    if (src.frames > 1 && !(same && target == "tiff")) {
        if (same)
            return src.raw;
        if (src.animation.size() == src.frames && src.delays.size() == src.frames) {
            if (src.format == "gif" && target == "webp")
                return writeAnimatedWebp(src, p);
            if (src.format == "webp" && target == "gif")
                return writeGif(src, p);
        }
        fail("多帧、多页或多尺寸输入仅支持原格式");
    }
    require(!src.pixels.isNull(), "缺少可编码的像素");
    if (src.depth > 8 && target != src.format &&
        !(src.depth == 16 && (src.format == "png" || src.embeddedPng || src.format == "tiff") &&
          (target == "png" || target == "tiff")))
        fail("指定转换无法验证原位深显示语义");
    if (target == "png") {
        QImage q = (p.lossless || src.depth > 8) ? src.pixels : quantized(src, p);
        return container::pngMetadata(src, qtSave(q, "PNG"));
    }
    if (target == "heic") {
        if (same && p.lossless)
            return src.raw;
        if (src.orientation != 1)
            fail("HEIC 的图像方向无法安全表示");
        if (src.depth > 8 && !same)
            fail("HEIC 无法安全转换原位深");
        if (!container::sdrProfile(src.icc))
            fail("无法验证此 ICC 的 SDR 传递曲线");
        return writeHeic(src, p);
    }
    if (target == "avif") {
        if (same && p.lossless)
            return src.raw;
        return writeAvif(src, p);
    }
    if (target == "webp")
        return writeWebp(src, p);
    if (target == "jpg") {
        if (same && src.cmyk)
            return src.raw;
        if (p.lossless) {
            if (same)
                return src.raw;
            fail("JPEG 无法从其他格式严格无损转换");
        }
        return jpegMetadata(src, writeJpeg(jpegPixels(src), p));
    }
    if (target == "tiff")
        return container::writeTiff(src);
    if (target == "ico")
        return same ? src.raw : writeIcon(src);
    if (target == "gif")
        return same ? src.raw : writeGif(src, p);
    if (target == "bmp") {
        auto q = src.pixels.convertToFormat(src.alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
        q.setDotsPerMeterX(src.dpmX);
        q.setDotsPerMeterY(src.dpmY);
        return qtSave(q, "BMP");
    }
    fail("不支持该输出格式");
}
bool compatible(const Image &s, const Image &t, bool strict, QString *reason, const FrameCheck &checkFrame) {
    auto no = [&](const char *msg) {
        if (reason)
            *reason = QString::fromUtf8(msg);
        return false;
    };
    if (!s.raw.isEmpty() && s.raw == t.raw)
        return true;
    if (!s.protectedReason.isEmpty() || (!t.protectedReason.isEmpty() && t.format != "tiff"))
        return no("容器显示语义未经验证");
    if (s.size != t.size || s.frames != t.frames || s.orientation != t.orientation)
        return no("尺寸、帧数或方向变化");
    if (s.cmyk != t.cmyk)
        return no("CMYK 色版不一致");
    if (s.jpegResources != t.jpegResources)
        return no("JPEG 附加元数据不一致");
    if (s.icc != t.icc || s.exif != t.exif || s.xmp != t.xmp)
        return no("ICC、EXIF 或 XMP 不一致");
    const bool sourcePng = s.format == "png" || s.embeddedPng;
    const bool targetPng = t.format == "png" || t.embeddedPng;
    if (sourcePng && targetPng && s.displayChunks != t.displayChunks)
        return no("PNG 显示块变化");
    if (sourcePng && !targetPng) {
        auto chunks = s.displayChunks;
        const auto phys = chunks.value("pHYs");
        if (phys.size() == 9 && phys[8] == 0 &&
            qFromBigEndian<quint32>(phys.constData()) != qFromBigEndian<quint32>(phys.constData() + 4))
            return no("输出不能严格保留非方形像素比例");
        chunks.remove("pHYs");
        if (chunks.value("sRGB") == QByteArray(1, 0) && !t.icc.isEmpty() &&
            t.pixels.colorSpace() == QColorSpace::SRgb)
            chunks.remove("sRGB");
        if (!chunks.isEmpty())
            return no("输出不能承载 PNG 显示标记");
    }
    if (s.format == "heic" && t.format == "heic" &&
        (s.depth != t.depth || s.alpha != t.alpha || s.primaries != t.primaries || s.transfer != t.transfer ||
         s.matrix != t.matrix || s.fullRange != t.fullRange))
        return no("HEIC 码值位深或色彩矩阵变化");
    if ((s.dpmX || s.dpmY) && (std::abs(s.dpmX - t.dpmX) > 20 || std::abs(s.dpmY - t.dpmY) > 20))
        return no("物理密度变化");
    if (s.dpmX && s.dpmY && t.dpmX && t.dpmY &&
        std::abs(double(s.dpmX) / s.dpmY - double(t.dpmX) / t.dpmY) > .001 * double(s.dpmX) / s.dpmY)
        return no("非方形像素比例变化");
    if (s.frames > 1) {
        if (s.loop != t.loop || s.delays != t.delays)
            return no("动画循环或帧时长变化");
        if (s.frameHashes != t.frameHashes) {
            if (strict || !checkFrame || s.format != "gif" || t.format != "webp" ||
                s.animation.size() != s.frames || t.animation.size() != t.frames)
                return no("动画帧或多页内容变化");
            for (int i = 0; i < s.frames; ++i)
                if (!checkFrame(s.animation[i], t.animation[i]))
                    return no("WebP 动画帧未达到画质要求");
        }
    }
    if (s.depth > 8 && s.depth != t.depth)
        return no("原位深变化");
    if (!strict)
        return true;
    if (s.format == "jpg" && t.format == "jpg" && jpegCoefficients(s.raw) != jpegCoefficients(t.raw))
        return no("JPEG 量化系数或采样方式变化");
    if (s.format == "tiff" && t.format == "tiff" && s.frameHashes != t.frameHashes)
        return no("TIFF 页原位深像素或标签变化");
    if (s.pixels.isNull() || t.pixels.isNull())
        return no("缺少严格比较的像素");
    auto fmt = s.depth > 8 || t.depth > 8 ? QImage::Format_RGBA64 : QImage::Format_RGBA8888;
    auto left = s.pixels.convertToFormat(fmt), right = t.pixels.convertToFormat(fmt);
    for (int y = 0; y < left.height(); y++)
        if (memcmp(left.constScanLine(y), right.constScanLine(y),
                   size_t(left.width()) * (fmt == QImage::Format_RGBA64 ? 8 : 4)))
            return no("解码样本不一致");
    return true;
}
} // namespace codec
