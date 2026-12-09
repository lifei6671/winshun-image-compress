#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace ShellMenu {
QString command(const QString &executable, const QString &mode, bool automatic);
QStringList menuKeys();
QJsonObject status(const QString &resourceRoot, const QString &executable);
bool install(const QString &resourceRoot, const QString &executable, QString *error = nullptr);
bool uninstall(const QString &resourceRoot, QString *error = nullptr);
}
