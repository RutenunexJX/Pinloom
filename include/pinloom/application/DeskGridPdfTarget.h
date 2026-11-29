#pragma once

#include <QJsonObject>

namespace Pinloom {
QJsonObject resolveDeskGridPdfTarget(const QJsonObject &parameters, const QString &defaultLibrary);
}
