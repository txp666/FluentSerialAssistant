#pragma once

#include "app/core/anomaly_trigger.h"
#include "app/core/plot_value_parser.h"
#include "app/core/protocol_template.h"
#include "app/serial/serial_controller.h"

#include <QtCore/QDateTime>
#include <QtCore/QList>
#include <QtCore/QMap>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <functional>
#include <optional>

namespace AppControl {

struct SessionStatus
{
    QString id;
    bool connected = false;
    SerialPortConfig serialConfig;
    qint64 receivedBytes = 0;
    qint64 transmittedBytes = 0;
    int recordCount = 0;
    qint64 firstRecordId = 0;
    qint64 nextRecordId = 0;
    QString protocolName;
    bool protocolEnabled = false;
};

struct RecordSnapshot
{
    qint64 id = -1;
    QDateTime timestamp;
    QString direction;
    QString source;
    QByteArray bytes;
    QString text;
    bool hasProtocolResult = false;
    AppProtocol::ParseResult protocolResult;
};

struct ReadSinceResult
{
    QList<RecordSnapshot> records;
    qint64 firstRecordId = 0;
    qint64 nextRecordId = 0;
    bool droppedBeforeCursor = false;
    bool hasMore = false;
};

struct WaitForRequest
{
    QString pattern;
    QString mode = QStringLiteral("text");
    QString direction = QStringLiteral("rx");
    qint64 afterRecordId = -1;
    QString field;
    QString address;
    std::optional<double> minValue;
    std::optional<double> maxValue;
    int timeoutMs = 5000;
};

struct WaitForResult
{
    bool ok = true;
    QString errorCode;
    QString errorMessage;
    bool matched = false;
    bool timedOut = false;
    int elapsedMs = 0;
    qint64 nextRecordId = 0;
    bool hasRecord = false;
    RecordSnapshot record;
    std::optional<double> fieldValue;
};

struct ProtocolSnapshot
{
    AppProtocol::ProtocolTemplate definition;
    bool selected = false;
    bool enabled = false;
};

struct ProtocolDeviceValues
{
    QString address;
    QMap<QString, double> fields;
    QDateTime updatedAt;
};

struct ProtocolValuesSnapshot
{
    bool ok = false;
    QString templateName;
    QString format;
    bool enabled = false;
    qint64 validFrames = 0;
    qint64 errorFrames = 0;
    QVector<ProtocolDeviceValues> devices;
};

struct PlotChannelStats
{
    QString name;
    qint64 count = 0;
    double latest = 0.0;
    double min = 0.0;
    double max = 0.0;
    double avg = 0.0;
    double peakToPeak = 0.0;
};

struct ClearResult
{
    int clearedRecords = 0;
    qint64 firstRecordId = 0;
    qint64 nextRecordId = 0;
};

struct MacroStepReport
{
    int loop = 0;
    int step = 0;
    QString name;
    QString status;
    QString message;
    int elapsedMs = 0;
    QString txHex;
    QString rxHex;
};

struct MacroRunReport
{
    bool ok = true;
    QString errorCode;
    QString errorMessage;
    bool passed = false;
    QString message;
    int totalSteps = 0;
    int failedSteps = 0;
    QVector<MacroStepReport> results;
};

struct TriggerStatusSnapshot
{
    bool armed = false;
    bool capturingPostWindow = false;
    AppTrigger::Config config;
    int hitCount = 0;
    QString lastSnapshotPath;
    QVector<AppTrigger::TriggerEvent> events;
};

struct CaptureSaveResult
{
    bool ok = false;
    QString errorMessage;
    QString path;
    int recordCount = 0;
    qint64 bytesWritten = 0;
};

struct CaptureLoadResult
{
    bool ok = false;
    QString errorMessage;
    QString path;
    int recordCount = 0;
    int eventCount = 0;
    int replayedRecords = 0;
    QString protocolTemplateName;
    bool protocolEnabled = false;
};

class SessionControl
{
  public:
    virtual ~SessionControl() = default;

    virtual SessionStatus controlStatus() const = 0;
    virtual bool controlConnect(const SerialPortConfig &config, QString *error) = 0;
    virtual void controlDisconnect() = 0;
    virtual bool controlSendBytes(const QByteArray &data, const QString &source, QString *error) = 0;
    virtual QList<RecordSnapshot> controlRecords(int limit, const QString &direction) const = 0;
    virtual ReadSinceResult controlReadSince(qint64 afterRecordId, int limit, qint64 maxBytes,
                                             const QString &direction) const = 0;
    virtual void controlWaitFor(const WaitForRequest &request, std::function<void(const WaitForResult &)> callback) = 0;
    virtual QList<ProtocolSnapshot> controlProtocols() const = 0;
    virtual bool controlSelectProtocol(const QString &name, bool enabled, QString *error) = 0;
    virtual ProtocolValuesSnapshot controlProtocolValues(const QString &templateName, QString *error) const = 0;
    virtual bool controlShowPlot(const AppPlot::ParserConfig &config, bool clear, QString *error) = 0;
    virtual QVector<PlotChannelStats> controlPlotStats() const = 0;
    virtual void controlSetLines(std::optional<bool> dtr, std::optional<bool> rts, int pulseMs,
                                 std::function<void(bool ok, const QString &error)> callback) = 0;
    virtual ClearResult controlClearRecords() = 0;
    virtual void controlRunMacro(int loops, std::function<void(const MacroRunReport &)> callback) = 0;
    virtual bool controlConfigureTrigger(bool armed, const AppTrigger::Config &config, const QString &snapshotDir,
                                         QString *error) = 0;
    virtual TriggerStatusSnapshot controlTriggerStatus() const = 0;
    virtual CaptureSaveResult controlSaveCapture(const QString &path) const = 0;
    virtual CaptureLoadResult controlLoadCapture(const QString &path, bool instantReplay) = 0;
};

} // namespace AppControl
