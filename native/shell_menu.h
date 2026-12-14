#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace ShellMenu {
QString command(const QString &executable, const QString &mode, bool automatic);
QStringList menuKeys();
QStringList directKeys();
void extendInstalledMenuToSvg(const QString &resourceRoot, const QString &executable);
QJsonArray items(const QJsonValue &configuration = {});
QJsonObject status(const QString &resourceRoot, const QString &executable, const QJsonValue &configuration = QJsonValue(QJsonValue::Undefined));
bool install(const QString &resourceRoot, const QString &executable, QString *error = nullptr, const QJsonValue &configuration = QJsonValue(QJsonValue::Undefined));
bool uninstall(const QString &resourceRoot, QString *error = nullptr);
}
