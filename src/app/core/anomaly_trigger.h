#pragma once

#include "app/core/protocol_template.h"

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <limits>
#include <optional>

namespace AppTrigger {

enum class Mode
{
    ProtocolError,
    TextContains,
    RegexMatch,
    HexContains,
    FieldOutOfRange,
    IdleTimeout
};

struct Config
{
    Mode mode = Mode::ProtocolError;
    QString pattern;
    bool caseSensitive = false;
    QString fieldName;
    std::optional<double> minValue;
    std::optional<double> maxValue;
    int idleTimeoutMs = 3000;
    int preWindowMs = 3000;
    int postWindowMs = 2000;
    bool singleShot = true;
    bool autoFreeze = true;
    bool autoSaveSnapshot = true;
};

struct MatchResult
{
    bool matched = false;
    QString reason;
    double fieldValue = std::numeric_limits<double>::quiet_NaN();
};

struct TriggerEvent
{
    int eventId = 0;
    QDateTime timestamp;
    qint64 recordId = -1;
    Mode mode = Mode::ProtocolError;
    QString reason;
    QString snapshotPath;
    int capturedRecordCount = 0;
};

QString modeKey(Mode mode);
Mode modeFromKey(const QString &key);
bool validateConfig(const Config &config, bool protocolEnabled, QString *error = nullptr);
MatchResult evaluateRecord(const Config &config, const QByteArray &rxBytes, const QString &displayText,
                           const AppProtocol::ProtocolTemplate *activeTemplate);

} // namespace AppTrigger
