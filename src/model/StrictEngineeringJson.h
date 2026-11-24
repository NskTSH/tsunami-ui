#pragma once
// STAGED shared raw JSON admission. NOT COMPILED / NOT EXECUTED.
#include <QByteArray>
#include <QJsonObject>
namespace StrictEngineeringJson {
bool wellFormedUtf16(const QString&);
// Rejects duplicate DECODED keys, malformed UTF8/escapes/surrogates and syntax
// before Qt constructs the JSON tree. Failure leaves output unchanged.
bool parseObject(const QByteArray& bytes, qsizetype maximumBytes,
                 QJsonObject& output, QString* error = nullptr);
}
