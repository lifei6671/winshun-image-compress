#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QImage>
#include <QMetaType>
#include <QString>
#include <functional>

namespace compress {
struct Options {
    QString mode = QStringLiteral("smart");
    QString format = QStringLiteral("auto");
    int quality = 80;
    QString outputDir;
    int svgScale = 1, svgWidth = 0, svgHeight = 0;
    QJsonObject json() const;
    static Options fromJson(const QJsonObject &);
    void validate() const;
};
struct Result {
    QString source, output, note;
    qint64 before = 0, after = 0;
    QJsonObject metrics;
};
struct Policy {
    int quality = 80, attempts = 6, seconds = 12;
    double structure = .967, detail = .915;
    int localError = 34, alphaError = 8;
    double perceptual = 65;
};
Policy policy(const Options &);
using Checkpoint =
    std::function<void(const QByteArray &, const QString &, const QString &, bool, const QJsonObject &)>;
void process(const QString &source, const Options &, const Checkpoint &, qint64 deadline);
QString sizeText(qint64);
QImage preview(const QByteArray &raw);
} // namespace compress
Q_DECLARE_METATYPE(compress::Result)
