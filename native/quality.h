#pragma once
#include <QImage>
#include <QJsonObject>
#include <QString>
#include "compression.h"

namespace compress {
struct Features {
    QString kind;
    int colors = 0;
    double gradient = 0, edges = 0;
    bool transparent = false;
};
struct Quality {
    double structure = 0, detail = 0, localError = 0;
    int alphaError = 0;
    bool qrEqual = true;
    QPoint worst;
    bool meets(const Policy &) const;
    QJsonObject json() const;
};
Features analyze(const QImage &);
Quality evaluate(const QImage &reference, const QImage &candidate);
double perceptual(const QImage &reference, const QImage &candidate, const QString &scratch, qint64 deadline);
double blockSsim(const QImage &, const QImage &);
} // namespace compress
