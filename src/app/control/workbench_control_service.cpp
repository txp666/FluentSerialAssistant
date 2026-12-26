#include "app/control/workbench_control_service.h"

#include "app/control/control_protocol.h"
#include "app/control/session_control.h"
#include "app/core/hex_utils.h"
#include "app/core/protocol_template.h"
#include "app/core/text_encoding.h"
#include "app/serial/serial_controller.h"
#include "app/serial/virtual_serial_pair.h"
#include "app/view/workbench_sessions_page.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonValue>
#include <QtCore/QtGlobal>
#include <QtSerialPort/QSerialPort>

#include <cmath>
#include <optional>
#include <utility>

namespace {

QJsonObject serialConfigToJson(const SerialPortConfig &config)
{
    const auto parityKey = [](QSerialPort::Parity parity) {
        switch (parity) {
        case QSerialPort::EvenParity:
            return QStringLiteral("even");
        case QSerialPort::OddParity:
            return QStringLiteral("odd");
        case QSerialPort::SpaceParity:
            return QStringLiteral("space");
        case QSerialPort::MarkParity:
            return QStringLiteral("mark");
        case QSerialPort::NoParity:
        default:
            return QStringLiteral("none");
        }
    };
    const auto flowKey = [](QSerialPort::FlowControl flowControl) {
        switch (flowControl) {
        case QSerialPort::HardwareControl:
            return QStringLiteral("hardware");
        case QSerialPort::SoftwareControl:
            return QStringLiteral("software");
        case QSerialPort::NoFlowControl:
        default:
            return QStringLiteral("none");
        }
    };

    QJsonObject object;
    object.insert(QStringLiteral("port"), config.portName);
    object.insert(QStringLiteral("baudRate"), config.baudRate);
    object.insert(QStringLiteral("dataBits"), static_cast<int>(config.dataBits));
    object.insert(QStringLiteral("parity"), parityKey(config.parity));
    object.insert(QStringLiteral("stopBits"),
                  config.stopBits == QSerialPort::OneAndHalfStop ? 1.5 : static_cast<int>(config.stopBits));
    object.insert(QStringLiteral("flowControl"), flowKey(config.flowControl));
    object.insert(QStringLiteral("rts"), config.requestToSend);
    object.insert(QStringLiteral("dtr"), config.dataTerminalReady);
    return object;
}

QJsonObject statusToJson(const AppControl::SessionStatus &status)
{
    QJsonObject object;
    object.insert(QStringLiteral("session"), status.id);
    object.insert(QStringLiteral("connected"), status.connected);
    object.insert(QStringLiteral("serial"), serialConfigToJson(status.serialConfig));
    object.insert(QStringLiteral("receivedBytes"), static_cast<double>(status.receivedBytes));
    object.insert(QStringLiteral("transmittedBytes"), static_cast<double>(status.transmittedBytes));
    object.insert(QStringLiteral("recordCount"), status.recordCount);
    object.insert(QStringLiteral("firstRecordId"), status.firstRecordId);
    object.insert(QStringLiteral("nextRecordId"), status.nextRecordId);
    QJsonObject protocol;
    protocol.insert(QStringLiteral("name"), status.protocolName);
    protocol.insert(QStringLiteral("enabled"), status.protocolEnabled);
    object.insert(QStringLiteral("protocol"), protocol);
    return object;
}

QString sessionIdFromParams(const QJsonObject &params)
{
    return params.value(QStringLiteral("session")).toString(QStringLiteral("current")).trimmed();
}

AppControl::SessionControl *resolveSession(WorkbenchSessionsPage *sessions, const QJsonObject &params, QString *error)
{
    const QString sessionId = sessionIdFromParams(params);
    AppControl::SessionControl *session = sessions ? sessions->controlSession(sessionId) : nullptr;
    if (!session && error) {
        *error = QStringLiteral("Session was not found: %1").arg(sessionId);
    }
    return session;
}

bool parseDataBits(const QJsonValue &value, QSerialPort::DataBits *dataBits)
{
    const int bits = value.toInt(8);
    if (bits < 5 || bits > 8) {
        return false;
    }
    *dataBits = static_cast<QSerialPort::DataBits>(bits);
    return true;
}

bool parseParity(const QString &key, QSerialPort::Parity *parity)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized.isEmpty() || normalized == QStringLiteral("none")) {
        *parity = QSerialPort::NoParity;
    } else if (normalized == QStringLiteral("even")) {
        *parity = QSerialPort::EvenParity;
    } else if (normalized == QStringLiteral("odd")) {
        *parity = QSerialPort::OddParity;
    } else if (normalized == QStringLiteral("space")) {
        *parity = QSerialPort::SpaceParity;
    } else if (normalized == QStringLiteral("mark")) {
        *parity = QSerialPort::MarkParity;
    } else {
        return false;
    }
    return true;
}

bool parseStopBits(double value, QSerialPort::StopBits *stopBits)
{
    if (qFuzzyCompare(value, 1.0)) {
        *stopBits = QSerialPort::OneStop;
    } else if (qFuzzyCompare(value, 1.5)) {
        *stopBits = QSerialPort::OneAndHalfStop;
    } else if (qFuzzyCompare(value, 2.0)) {
        *stopBits = QSerialPort::TwoStop;
    } else {
        return false;
    }
    return true;
}

bool parseFlowControl(const QString &key, QSerialPort::FlowControl *flowControl)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized.isEmpty() || normalized == QStringLiteral("none")) {
        *flowControl = QSerialPort::NoFlowControl;
    } else if (normalized == QStringLiteral("hardware")) {
        *flowControl = QSerialPort::HardwareControl;
    } else if (normalized == QStringLiteral("software")) {
        *flowControl = QSerialPort::SoftwareControl;
    } else {
        return false;
    }
    return true;
}

QByteArray lineEndingBytes(const QString &key, bool *ok)
{
    const QString normalized = key.trimmed().toLower();
    *ok = true;
    if (normalized.isEmpty() || normalized == QStringLiteral("none")) {
        return {};
    }
    if (normalized == QStringLiteral("cr")) {
        return QByteArrayLiteral("\r");
    }
    if (normalized == QStringLiteral("lf")) {
        return QByteArrayLiteral("\n");
    }
    if (normalized == QStringLiteral("crlf")) {
        return QByteArrayLiteral("\r\n");
    }
    *ok = false;
    return {};
}

QJsonObject parseResultToJson(const AppProtocol::ParseResult &result)
{
    QJsonObject object;
    object.insert(QStringLiteral("ok"), result.ok);
    if (!result.ok) {
        object.insert(QStringLiteral("error"), result.errorMessage);
        return object;
    }
    object.insert(QStringLiteral("summary"), result.summary);
    object.insert(QStringLiteral("frameLength"), result.frameLength);
    object.insert(QStringLiteral("lengthValue"), static_cast<double>(result.lengthValue));
    object.insert(QStringLiteral("commandHex"), bytesToHex(result.command));
    object.insert(QStringLiteral("payloadHex"), bytesToHex(result.payload));
    object.insert(QStringLiteral("payloadBase64"), QString::fromLatin1(result.payload.toBase64()));
    object.insert(QStringLiteral("checksumHex"), bytesToHex(result.checksum));
    object.insert(QStringLiteral("checksumChecked"), result.checksumChecked);
    object.insert(QStringLiteral("checksumValid"), result.checksumValid);
    return object;
}

QJsonObject recordSnapshotToJson(const AppControl::RecordSnapshot &snapshot)
{
    QJsonObject record;
    record.insert(QStringLiteral("id"), snapshot.id);
    record.insert(QStringLiteral("time"), snapshot.timestamp.toString(Qt::ISODateWithMs));
    record.insert(QStringLiteral("direction"), snapshot.direction);
    record.insert(QStringLiteral("source"), snapshot.source);
    record.insert(QStringLiteral("length"), snapshot.bytes.size());
    record.insert(QStringLiteral("hex"), bytesToHex(snapshot.bytes));
    record.insert(QStringLiteral("base64"), QString::fromLatin1(snapshot.bytes.toBase64()));
    record.insert(QStringLiteral("text"), snapshot.text);
    if (snapshot.hasProtocolResult) {
        record.insert(QStringLiteral("protocol"), parseResultToJson(snapshot.protocolResult));
    }
    return record;
}

QJsonObject triggerConfigToJson(const AppTrigger::Config &config)
{
    QJsonObject obj;
    obj.insert(QStringLiteral("mode"), AppTrigger::modeKey(config.mode));
    obj.insert(QStringLiteral("pattern"), config.pattern);
    obj.insert(QStringLiteral("caseSensitive"), config.caseSensitive);
    obj.insert(QStringLiteral("field"), config.fieldName);
    if (config.minValue.has_value()) {
        obj.insert(QStringLiteral("minValue"), *config.minValue);
    }
    if (config.maxValue.has_value()) {
        obj.insert(QStringLiteral("maxValue"), *config.maxValue);
    }
    obj.insert(QStringLiteral("idleTimeoutMs"), config.idleTimeoutMs);
    obj.insert(QStringLiteral("preWindowMs"), config.preWindowMs);
    obj.insert(QStringLiteral("postWindowMs"), config.postWindowMs);
    obj.insert(QStringLiteral("singleShot"), config.singleShot);
    obj.insert(QStringLiteral("autoFreeze"), config.autoFreeze);
    obj.insert(QStringLiteral("autoSaveSnapshot"), config.autoSaveSnapshot);
    return obj;
}

QJsonObject triggerStatusToJson(const QString &sessionId, const AppControl::TriggerStatusSnapshot &status)
{
    QJsonObject result;
    result.insert(QStringLiteral("session"), sessionId);
    result.insert(QStringLiteral("armed"), status.armed);
    result.insert(QStringLiteral("capturingPostWindow"), status.capturingPostWindow);
    result.insert(QStringLiteral("hitCount"), status.hitCount);
    result.insert(QStringLiteral("lastSnapshotPath"), status.lastSnapshotPath);
    result.insert(QStringLiteral("config"), triggerConfigToJson(status.config));
    QJsonArray events;
    for (const AppTrigger::TriggerEvent &ev : status.events) {
        QJsonObject evObj;
        evObj.insert(QStringLiteral("eventId"), ev.eventId);
        evObj.insert(QStringLiteral("time"),
                     ev.timestamp.isValid() ? ev.timestamp.toString(Qt::ISODateWithMs) : QString());
        evObj.insert(QStringLiteral("recordId"), ev.recordId);
        evObj.insert(QStringLiteral("mode"), AppTrigger::modeKey(ev.mode));
        evObj.insert(QStringLiteral("reason"), ev.reason);
        evObj.insert(QStringLiteral("snapshotPath"), ev.snapshotPath);
        evObj.insert(QStringLiteral("capturedRecordCount"), ev.capturedRecordCount);
        events.append(evObj);
    }
    result.insert(QStringLiteral("events"), events);
    return result;
}

} // namespace

namespace AppControl {

WorkbenchControlService::WorkbenchControlService(WorkbenchSessionsPage *sessions, QObject *parent)
    : QObject(parent), m_sessions(sessions)
{
}

QJsonObject WorkbenchControlService::handleRequest(const QJsonObject &request)
{
    const QJsonValue id = request.value(QStringLiteral("id"));
    if (request.value(QStringLiteral("version")).toInt() != ProtocolVersion) {
        return errorResponse(id, QStringLiteral("UNSUPPORTED_VERSION"),
                             QStringLiteral("Unsupported control protocol version"));
    }
    const QString action = request.value(QStringLiteral("action")).toString().trimmed();
    if (action.isEmpty()) {
        return errorResponse(id, QStringLiteral("INVALID_REQUEST"), QStringLiteral("Action is required"));
    }
    const QJsonValue paramsValue = request.value(QStringLiteral("params"));
    if (!paramsValue.isUndefined() && !paramsValue.isObject()) {
        return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("Params must be an object"));
    }
    const QJsonObject params = paramsValue.toObject();

    if (action == QStringLiteral("app.ping")) {
        QJsonObject result;
        result.insert(QStringLiteral("name"), QStringLiteral("Fluent Serial Assistant"));
        result.insert(QStringLiteral("version"), QStringLiteral(FLUENT_SERIAL_ASSISTANT_VERSION));
        result.insert(QStringLiteral("controlProtocolVersion"), ProtocolVersion);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.ports")) {
        QJsonArray ports;
        for (const SerialPortDescriptor &descriptor : SerialController::availablePorts()) {
            QJsonObject port;
            port.insert(QStringLiteral("name"), descriptor.portName);
            port.insert(QStringLiteral("description"), descriptor.description);
            port.insert(QStringLiteral("manufacturer"), descriptor.manufacturer);
            port.insert(QStringLiteral("serialNumber"), descriptor.serialNumber);
            if (descriptor.hasVendorIdentifier) {
                port.insert(QStringLiteral("vendorId"), descriptor.vendorIdentifier);
            }
            if (descriptor.hasProductIdentifier) {
                port.insert(QStringLiteral("productId"), descriptor.productIdentifier);
            }
            ports.append(port);
        }
        QJsonObject result;
        result.insert(QStringLiteral("ports"), ports);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("session.list")) {
        QJsonArray items;
        if (m_sessions) {
            for (const WorkbenchSessionsPage::ControlSessionEntry &entry : m_sessions->controlSessions()) {
                QJsonObject item = statusToJson(entry.control->controlStatus());
                item.insert(QStringLiteral("title"), entry.title);
                item.insert(QStringLiteral("current"), entry.current);
                items.append(item);
            }
        }
        QJsonObject result;
        result.insert(QStringLiteral("sessions"), items);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("session.select")) {
        const QString sessionId = params.value(QStringLiteral("session")).toString().trimmed();
        if (sessionId.isEmpty()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("Session is required"));
        }
        if (!m_sessions || !m_sessions->selectControlSession(sessionId)) {
            return errorResponse(id, QStringLiteral("SESSION_NOT_FOUND"),
                                 QStringLiteral("Session was not found: %1").arg(sessionId));
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), sessionId);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("virtual.faults")) {
        auto *pair = VirtualSerialPair::instance();
        if (params.contains(QStringLiteral("enablePair"))) {
            if (!params.value(QStringLiteral("enablePair")).isBool()) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                     QStringLiteral("enablePair must be boolean"));
            }
            pair->setEnabled(params.value(QStringLiteral("enablePair")).toBool());
        }
        if (params.contains(QStringLiteral("reset"))) {
            if (!params.value(QStringLiteral("reset")).isBool()) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("reset must be boolean"));
            }
            if (params.value(QStringLiteral("reset")).toBool()) {
                pair->resetFaultConfig();
            }
        }
        VirtualSerialFaultConfig config = pair->faultConfig();
        bool configChanged = false;
        if (params.contains(QStringLiteral("fragmentMaxBytes"))) {
            config.fragmentMaxBytes = qBound(0, params.value(QStringLiteral("fragmentMaxBytes")).toInt(0), 4096);
            configChanged = true;
        }
        if (params.contains(QStringLiteral("delayMs"))) {
            config.delayMs = qBound(0, params.value(QStringLiteral("delayMs")).toInt(0), 5000);
            configChanged = true;
        }
        if (params.contains(QStringLiteral("coalesceWrites"))) {
            if (!params.value(QStringLiteral("coalesceWrites")).isBool()) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                     QStringLiteral("coalesceWrites must be boolean"));
            }
            config.coalesceWrites = params.value(QStringLiteral("coalesceWrites")).toBool();
            configChanged = true;
        }
        if (params.contains(QStringLiteral("corruptEveryNthChunk"))) {
            config.corruptEveryNthChunk =
                qBound(0, params.value(QStringLiteral("corruptEveryNthChunk")).toInt(0), 1000);
            configChanged = true;
        }
        if (configChanged) {
            pair->setFaultConfig(config);
        }

        const VirtualSerialFaultConfig applied = pair->faultConfig();
        QJsonObject result;
        result.insert(QStringLiteral("enabled"), pair->isEnabled());
        result.insert(QStringLiteral("fragmentMaxBytes"), applied.fragmentMaxBytes);
        result.insert(QStringLiteral("delayMs"), applied.delayMs);
        result.insert(QStringLiteral("coalesceWrites"), applied.coalesceWrites);
        result.insert(QStringLiteral("corruptEveryNthChunk"), applied.corruptEveryNthChunk);
        return successResponse(id, result);
    }

    QString sessionError;
    SessionControl *session = resolveSession(m_sessions, params, &sessionError);
    if (!session) {
        return errorResponse(id, QStringLiteral("SESSION_NOT_FOUND"), sessionError);
    }

    if (action == QStringLiteral("session.status")) {
        return successResponse(id, statusToJson(session->controlStatus()));
    }

    if (action == QStringLiteral("serial.connect")) {
        SerialPortConfig config;
        config.portName = params.value(QStringLiteral("port")).toString().trimmed();
        config.baudRate = params.value(QStringLiteral("baudRate")).toInt(115200);
        if (config.portName.isEmpty() || config.baudRate <= 0) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("Port and a positive baudRate are required"));
        }
        if (!parseDataBits(params.value(QStringLiteral("dataBits")), &config.dataBits) ||
            !parseParity(params.value(QStringLiteral("parity")).toString(QStringLiteral("none")), &config.parity) ||
            !parseStopBits(params.value(QStringLiteral("stopBits")).toDouble(1.0), &config.stopBits) ||
            !parseFlowControl(params.value(QStringLiteral("flowControl")).toString(QStringLiteral("none")),
                              &config.flowControl)) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("Invalid serial connection parameters"));
        }
        config.requestToSend = params.value(QStringLiteral("rts")).toBool(false);
        config.dataTerminalReady = params.value(QStringLiteral("dtr")).toBool(false);

        QString error;
        if (!session->controlConnect(config, &error)) {
            return errorResponse(id, QStringLiteral("SERIAL_OPEN_FAILED"), error);
        }
        return successResponse(id, statusToJson(session->controlStatus()));
    }

    if (action == QStringLiteral("serial.disconnect")) {
        session->controlDisconnect();
        return successResponse(id, statusToJson(session->controlStatus()));
    }

    if (action == QStringLiteral("serial.send_text") || action == QStringLiteral("serial.send_hex")) {
        const QString payloadKey =
            action.endsWith(QStringLiteral("text")) ? QStringLiteral("text") : QStringLiteral("hex");
        const QString payloadText = params.value(payloadKey).toString();
        QByteArray payload;
        if (payloadKey == QStringLiteral("hex")) {
            const HexParseResult parsed = parseHexPayload(payloadText);
            if (!parsed.ok) {
                return errorResponse(id, QStringLiteral("INVALID_PAYLOAD"), parsed.errorMessage);
            }
            payload = parsed.bytes;
        } else {
            const QString encoding =
                params.value(QStringLiteral("encoding")).toString(QStringLiteral("utf-8")).trimmed().toLower();
            static const QStringList supportedEncodings = {QStringLiteral("utf-8"), QStringLiteral("gbk"),
                                                           QStringLiteral("ascii"), QStringLiteral("latin1")};
            if (!supportedEncodings.contains(encoding)) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                     QStringLiteral("encoding must be utf-8, gbk, ascii, or latin1"));
            }
            const AppTextEncoding::EncodeResult encoded = AppTextEncoding::encode(payloadText, encoding);
            if (!encoded.ok) {
                return errorResponse(id, QStringLiteral("INVALID_PAYLOAD"), encoded.errorMessage);
            }
            payload = encoded.bytes;
        }
        bool lineEndingOk = false;
        payload.append(lineEndingBytes(params.value(QStringLiteral("lineEnding")).toString(QStringLiteral("none")),
                                       &lineEndingOk));
        if (!lineEndingOk) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("lineEnding must be none, cr, lf, or crlf"));
        }
        if (payload.isEmpty()) {
            return errorResponse(id, QStringLiteral("INVALID_PAYLOAD"), QStringLiteral("Payload is empty"));
        }

        QString error;
        if (!session->controlSendBytes(payload, QStringLiteral("AI"), &error)) {
            return errorResponse(id, QStringLiteral("SERIAL_WRITE_FAILED"), error);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("bytesSent"), payload.size());
        result.insert(QStringLiteral("hex"), bytesToHex(payload));
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.records")) {
        const int limit = qBound(1, params.value(QStringLiteral("limit")).toInt(100), 1000);
        const QString direction = params.value(QStringLiteral("direction")).toString(QStringLiteral("all")).toLower();
        if (direction != QStringLiteral("all") && direction != QStringLiteral("rx") &&
            direction != QStringLiteral("tx")) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("direction must be all, rx, or tx"));
        }

        QJsonArray records;
        for (const RecordSnapshot &snapshot : session->controlRecords(limit, direction)) {
            records.append(recordSnapshotToJson(snapshot));
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("records"), records);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.read_since")) {
        const qint64 afterRecordId = params.value(QStringLiteral("afterRecordId")).toInteger(-1);
        const int limit = qBound(1, params.value(QStringLiteral("limit")).toInt(200), 1000);
        const qint64 maxBytes =
            qBound(qint64(1024), params.value(QStringLiteral("maxBytes")).toInteger(262144), qint64(524288));
        const QString direction = params.value(QStringLiteral("direction")).toString(QStringLiteral("all")).toLower();
        if (direction != QStringLiteral("all") && direction != QStringLiteral("rx") &&
            direction != QStringLiteral("tx")) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("direction must be all, rx, or tx"));
        }

        const ReadSinceResult read = session->controlReadSince(afterRecordId, limit, maxBytes, direction);
        QJsonArray records;
        for (const RecordSnapshot &snapshot : read.records) {
            records.append(recordSnapshotToJson(snapshot));
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("records"), records);
        result.insert(QStringLiteral("firstRecordId"), read.firstRecordId);
        result.insert(QStringLiteral("nextRecordId"), read.nextRecordId);
        result.insert(QStringLiteral("droppedBeforeCursor"), read.droppedBeforeCursor);
        result.insert(QStringLiteral("hasMore"), read.hasMore);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.clear")) {
        const ClearResult cleared = session->controlClearRecords();
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("clearedRecords"), cleared.clearedRecords);
        result.insert(QStringLiteral("firstRecordId"), cleared.firstRecordId);
        result.insert(QStringLiteral("nextRecordId"), cleared.nextRecordId);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.set_lines")) {
        const int pulseMs = qBound(0, params.value(QStringLiteral("pulseMs")).toInt(0), 2000);
        if (pulseMs > 0) {
            return errorResponse(id, QStringLiteral("ASYNC_REQUIRED"),
                                 QStringLiteral("serial.set_lines with pulseMs > 0 requires asynchronous dispatch"));
        }
        if (params.contains(QStringLiteral("dtr")) && !params.value(QStringLiteral("dtr")).isBool()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("dtr must be boolean"));
        }
        if (params.contains(QStringLiteral("rts")) && !params.value(QStringLiteral("rts")).isBool()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("rts must be boolean"));
        }
        std::optional<bool> dtr;
        std::optional<bool> rts;
        if (params.contains(QStringLiteral("dtr"))) {
            dtr = params.value(QStringLiteral("dtr")).toBool();
        }
        if (params.contains(QStringLiteral("rts"))) {
            rts = params.value(QStringLiteral("rts")).toBool();
        }
        if (!dtr.has_value() && !rts.has_value()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                 QStringLiteral("At least one of dtr or rts must be specified"));
        }

        bool ok = false;
        QString lineError;
        session->controlSetLines(dtr, rts, 0, [&ok, &lineError](bool success, const QString &err) {
            ok = success;
            lineError = err;
        });
        if (!ok) {
            return errorResponse(id, QStringLiteral("SERIAL_LINES_FAILED"), lineError);
        }
        QJsonObject result = statusToJson(session->controlStatus());
        result.insert(QStringLiteral("pulsed"), false);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("protocol.list")) {
        QJsonArray protocols;
        for (const ProtocolSnapshot &snapshot : session->controlProtocols()) {
            QJsonObject protocol = AppProtocol::toJson(snapshot.definition);
            protocol.insert(QStringLiteral("selected"), snapshot.selected);
            protocol.insert(QStringLiteral("enabled"), snapshot.enabled);
            protocols.append(protocol);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("protocols"), protocols);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("protocol.select")) {
        const QString name = params.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("Protocol name is required"));
        }
        QString error;
        const bool enabled = params.value(QStringLiteral("enabled")).toBool(true);
        if (!session->controlSelectProtocol(name, enabled, &error)) {
            return errorResponse(id, QStringLiteral("PROTOCOL_NOT_FOUND"), error);
        }
        return successResponse(id, statusToJson(session->controlStatus()));
    }

    if (action == QStringLiteral("protocol.values")) {
        const QString name = params.value(QStringLiteral("name")).toString().trimmed();
        QString error;
        const ProtocolValuesSnapshot snapshot = session->controlProtocolValues(name, &error);
        if (!snapshot.ok) {
            return errorResponse(id, QStringLiteral("PROTOCOL_NOT_FOUND"), error);
        }
        QJsonArray devices;
        for (const ProtocolDeviceValues &dev : snapshot.devices) {
            QJsonObject fieldsObj;
            for (auto it = dev.fields.cbegin(); it != dev.fields.cend(); ++it) {
                fieldsObj.insert(it.key(), it.value());
            }
            QJsonObject devObj;
            devObj.insert(QStringLiteral("address"), dev.address);
            devObj.insert(QStringLiteral("fields"), fieldsObj);
            devObj.insert(QStringLiteral("updatedAt"),
                          dev.updatedAt.isValid() ? dev.updatedAt.toString(Qt::ISODateWithMs) : QString());
            devices.append(devObj);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("template"), snapshot.templateName);
        result.insert(QStringLiteral("format"), snapshot.format);
        result.insert(QStringLiteral("enabled"), snapshot.enabled);
        result.insert(QStringLiteral("validFrames"), snapshot.validFrames);
        result.insert(QStringLiteral("errorFrames"), snapshot.errorFrames);
        result.insert(QStringLiteral("devices"), devices);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("plot.open")) {
        AppPlot::ParserConfig config;
        QString error;
        if (!AppPlot::parserConfigFromJson(params, &config, &error)) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), error);
        }
        if (!session->controlShowPlot(config, params.value(QStringLiteral("clear")).toBool(false), &error)) {
            return errorResponse(id, QStringLiteral("PLOT_CONFIG_FAILED"), error);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("visible"), true);
        result.insert(QStringLiteral("protocol"), AppPlot::protocolKey(config.protocol));
        result.insert(QStringLiteral("fields"), QJsonArray::fromStringList(config.fields));
        if (config.protocol == AppPlot::Protocol::Binary) {
            result.insert(QStringLiteral("binarySource"), AppPlot::binarySourceKey(config.binarySource));
            result.insert(QStringLiteral("binaryFieldCount"), config.binaryFields.size());
        }
        return successResponse(id, result);
    }

    if (action == QStringLiteral("plot.stats")) {
        QJsonArray channels;
        for (const PlotChannelStats &stat : session->controlPlotStats()) {
            QJsonObject channelObj;
            channelObj.insert(QStringLiteral("name"), stat.name);
            channelObj.insert(QStringLiteral("count"), stat.count);
            channelObj.insert(QStringLiteral("latest"), stat.latest);
            channelObj.insert(QStringLiteral("min"), stat.min);
            channelObj.insert(QStringLiteral("max"), stat.max);
            channelObj.insert(QStringLiteral("avg"), stat.avg);
            channelObj.insert(QStringLiteral("peakToPeak"), stat.peakToPeak);
            channels.append(channelObj);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("channels"), channels);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("trigger.configure")) {
        if (params.contains(QStringLiteral("armed")) && !params.value(QStringLiteral("armed")).isBool()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("armed must be boolean"));
        }
        const bool armed = params.value(QStringLiteral("armed")).toBool(true);
        const QString modeKey =
            params.value(QStringLiteral("mode")).toString(QStringLiteral("protocol_error")).trimmed().toLower();
        static const QStringList validModes = {QStringLiteral("protocol_error"), QStringLiteral("text"),
                                               QStringLiteral("regex"),          QStringLiteral("hex"),
                                               QStringLiteral("field_range"),    QStringLiteral("timeout")};
        if (!validModes.contains(modeKey)) {
            return errorResponse(
                id, QStringLiteral("INVALID_PARAMS"),
                QStringLiteral("mode must be protocol_error, text, regex, hex, field_range, or timeout"));
        }

        AppTrigger::Config config;
        config.mode = AppTrigger::modeFromKey(modeKey);
        config.pattern = params.value(QStringLiteral("pattern")).toString();
        config.caseSensitive = params.value(QStringLiteral("caseSensitive")).toBool(false);
        config.fieldName = params.contains(QStringLiteral("field"))
                               ? params.value(QStringLiteral("field")).toString().trimmed()
                               : params.value(QStringLiteral("fieldName")).toString().trimmed();
        if (params.contains(QStringLiteral("minValue")) && !params.value(QStringLiteral("minValue")).isNull()) {
            const QJsonValue val = params.value(QStringLiteral("minValue"));
            if (!val.isDouble() || !std::isfinite(val.toDouble())) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                     QStringLiteral("minValue must be a finite number"));
            }
            config.minValue = val.toDouble();
        }
        if (params.contains(QStringLiteral("maxValue")) && !params.value(QStringLiteral("maxValue")).isNull()) {
            const QJsonValue val = params.value(QStringLiteral("maxValue"));
            if (!val.isDouble() || !std::isfinite(val.toDouble())) {
                return errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                     QStringLiteral("maxValue must be a finite number"));
            }
            config.maxValue = val.toDouble();
        }
        config.idleTimeoutMs = qBound(100, params.value(QStringLiteral("idleTimeoutMs")).toInt(3000), 600000);
        config.preWindowMs = qBound(0, params.value(QStringLiteral("preWindowMs")).toInt(3000), 600000);
        config.postWindowMs = qBound(0, params.value(QStringLiteral("postWindowMs")).toInt(2000), 600000);
        config.singleShot = params.value(QStringLiteral("singleShot")).toBool(true);
        config.autoFreeze = params.value(QStringLiteral("autoFreeze")).toBool(true);
        config.autoSaveSnapshot = params.value(QStringLiteral("autoSaveSnapshot")).toBool(true);

        const QString snapshotDir = params.value(QStringLiteral("snapshotDir")).toString().trimmed();
        QString error;
        if (!session->controlConfigureTrigger(armed, config, snapshotDir, &error)) {
            return errorResponse(id, QStringLiteral("TRIGGER_CONFIG_FAILED"), error);
        }
        return successResponse(id, triggerStatusToJson(session->controlStatus().id, session->controlTriggerStatus()));
    }

    if (action == QStringLiteral("trigger.status")) {
        return successResponse(id, triggerStatusToJson(session->controlStatus().id, session->controlTriggerStatus()));
    }

    if (action == QStringLiteral("capture.save")) {
        const QString path = params.value(QStringLiteral("path")).toString().trimmed();
        if (path.isEmpty()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("path is required"));
        }
        const CaptureSaveResult saved = session->controlSaveCapture(path);
        if (!saved.ok) {
            return errorResponse(id, QStringLiteral("CAPTURE_SAVE_FAILED"), saved.errorMessage);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("path"), saved.path);
        result.insert(QStringLiteral("recordCount"), saved.recordCount);
        result.insert(QStringLiteral("bytesWritten"), saved.bytesWritten);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("capture.load")) {
        const QString path = params.value(QStringLiteral("path")).toString().trimmed();
        if (path.isEmpty()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("path is required"));
        }
        if (params.contains(QStringLiteral("instantReplay")) &&
            !params.value(QStringLiteral("instantReplay")).isBool()) {
            return errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("instantReplay must be boolean"));
        }
        const bool instantReplay = params.value(QStringLiteral("instantReplay")).toBool(true);
        const CaptureLoadResult loaded = session->controlLoadCapture(path, instantReplay);
        if (!loaded.ok) {
            return errorResponse(id, QStringLiteral("CAPTURE_LOAD_FAILED"), loaded.errorMessage);
        }
        QJsonObject result;
        result.insert(QStringLiteral("session"), session->controlStatus().id);
        result.insert(QStringLiteral("path"), loaded.path);
        result.insert(QStringLiteral("recordCount"), loaded.recordCount);
        result.insert(QStringLiteral("eventCount"), loaded.eventCount);
        result.insert(QStringLiteral("replayedRecords"), loaded.replayedRecords);
        result.insert(QStringLiteral("protocolTemplate"), loaded.protocolTemplateName);
        result.insert(QStringLiteral("protocolEnabled"), loaded.protocolEnabled);
        return successResponse(id, result);
    }

    if (action == QStringLiteral("serial.wait_for") || action == QStringLiteral("macro.run")) {
        return errorResponse(id, QStringLiteral("ASYNC_REQUIRED"),
                             QStringLiteral("Action requires asynchronous dispatch: %1").arg(action));
    }

    return errorResponse(id, QStringLiteral("UNKNOWN_ACTION"), QStringLiteral("Unknown action: %1").arg(action));
}

void WorkbenchControlService::handleRequest(const QJsonObject &request, ResponseCallback respond)
{
    if (!respond) {
        return;
    }

    const QJsonValue id = request.value(QStringLiteral("id"));
    if (request.value(QStringLiteral("version")).toInt() != ProtocolVersion) {
        respond(errorResponse(id, QStringLiteral("UNSUPPORTED_VERSION"),
                              QStringLiteral("Unsupported control protocol version")));
        return;
    }
    const QString action = request.value(QStringLiteral("action")).toString().trimmed();
    if (action.isEmpty()) {
        respond(errorResponse(id, QStringLiteral("INVALID_REQUEST"), QStringLiteral("Action is required")));
        return;
    }
    const QJsonValue paramsValue = request.value(QStringLiteral("params"));
    if (!paramsValue.isUndefined() && !paramsValue.isObject()) {
        respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("Params must be an object")));
        return;
    }
    const QJsonObject params = paramsValue.toObject();

    if (action == QStringLiteral("serial.wait_for")) {
        QString sessionError;
        SessionControl *session = resolveSession(m_sessions, params, &sessionError);
        if (!session) {
            respond(errorResponse(id, QStringLiteral("SESSION_NOT_FOUND"), sessionError));
            return;
        }
        WaitForRequest waitReq;
        waitReq.pattern = params.value(QStringLiteral("pattern")).toString();
        waitReq.mode = params.value(QStringLiteral("mode")).toString(QStringLiteral("text")).trimmed().toLower();
        waitReq.direction =
            params.value(QStringLiteral("direction")).toString(QStringLiteral("rx")).trimmed().toLower();
        waitReq.afterRecordId = params.value(QStringLiteral("afterRecordId")).toInteger(-1);
        waitReq.field = params.value(QStringLiteral("field")).toString().trimmed();
        waitReq.address = params.value(QStringLiteral("address")).toString().trimmed();
        waitReq.timeoutMs = qBound(50, params.value(QStringLiteral("timeoutMs")).toInt(5000), 60000);

        if (params.contains(QStringLiteral("minValue")) && !params.value(QStringLiteral("minValue")).isNull()) {
            const QJsonValue val = params.value(QStringLiteral("minValue"));
            if (!val.isDouble() || !std::isfinite(val.toDouble())) {
                respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                      QStringLiteral("minValue must be a finite number")));
                return;
            }
            waitReq.minValue = val.toDouble();
        }
        if (params.contains(QStringLiteral("maxValue")) && !params.value(QStringLiteral("maxValue")).isNull()) {
            const QJsonValue val = params.value(QStringLiteral("maxValue"));
            if (!val.isDouble() || !std::isfinite(val.toDouble())) {
                respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                      QStringLiteral("maxValue must be a finite number")));
                return;
            }
            waitReq.maxValue = val.toDouble();
        }

        const QString sessionId = session->controlStatus().id;
        session->controlWaitFor(waitReq, [id, sessionId, respond = std::move(respond)](const WaitForResult &waitRes) {
            if (!waitRes.ok) {
                respond(errorResponse(id,
                                      waitRes.errorCode.isEmpty() ? QStringLiteral("WAIT_FAILED") : waitRes.errorCode,
                                      waitRes.errorMessage));
                return;
            }
            QJsonObject result;
            result.insert(QStringLiteral("session"), sessionId);
            result.insert(QStringLiteral("matched"), waitRes.matched);
            result.insert(QStringLiteral("timedOut"), waitRes.timedOut);
            result.insert(QStringLiteral("elapsedMs"), waitRes.elapsedMs);
            result.insert(QStringLiteral("nextRecordId"), waitRes.nextRecordId);
            if (waitRes.hasRecord) {
                result.insert(QStringLiteral("record"), recordSnapshotToJson(waitRes.record));
            }
            if (waitRes.fieldValue.has_value()) {
                result.insert(QStringLiteral("fieldValue"), *waitRes.fieldValue);
            }
            respond(successResponse(id, result));
        });
        return;
    }

    if (action == QStringLiteral("serial.set_lines")) {
        const int pulseMs = qBound(0, params.value(QStringLiteral("pulseMs")).toInt(0), 2000);
        if (pulseMs <= 0) {
            respond(handleRequest(request));
            return;
        }
        QString sessionError;
        SessionControl *session = resolveSession(m_sessions, params, &sessionError);
        if (!session) {
            respond(errorResponse(id, QStringLiteral("SESSION_NOT_FOUND"), sessionError));
            return;
        }
        if (params.contains(QStringLiteral("dtr")) && !params.value(QStringLiteral("dtr")).isBool()) {
            respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("dtr must be boolean")));
            return;
        }
        if (params.contains(QStringLiteral("rts")) && !params.value(QStringLiteral("rts")).isBool()) {
            respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"), QStringLiteral("rts must be boolean")));
            return;
        }
        std::optional<bool> dtr;
        std::optional<bool> rts;
        if (params.contains(QStringLiteral("dtr"))) {
            dtr = params.value(QStringLiteral("dtr")).toBool();
        }
        if (params.contains(QStringLiteral("rts"))) {
            rts = params.value(QStringLiteral("rts")).toBool();
        }
        if (!dtr.has_value() && !rts.has_value()) {
            respond(errorResponse(id, QStringLiteral("INVALID_PARAMS"),
                                  QStringLiteral("At least one of dtr or rts must be specified")));
            return;
        }

        session->controlSetLines(dtr, rts, pulseMs,
                                 [id, session, respond = std::move(respond)](bool ok, const QString &error) {
                                     if (!ok) {
                                         respond(errorResponse(id, QStringLiteral("SERIAL_LINES_FAILED"), error));
                                         return;
                                     }
                                     QJsonObject result = statusToJson(session->controlStatus());
                                     result.insert(QStringLiteral("pulsed"), true);
                                     respond(successResponse(id, result));
                                 });
        return;
    }

    if (action == QStringLiteral("macro.run")) {
        QString sessionError;
        SessionControl *session = resolveSession(m_sessions, params, &sessionError);
        if (!session) {
            respond(errorResponse(id, QStringLiteral("SESSION_NOT_FOUND"), sessionError));
            return;
        }
        const int loops = qBound(1, params.value(QStringLiteral("loops")).toInt(1), 100);
        const QString sessionId = session->controlStatus().id;
        session->controlRunMacro(loops, [id, sessionId, respond = std::move(respond)](const MacroRunReport &report) {
            if (!report.ok) {
                respond(errorResponse(
                    id, report.errorCode.isEmpty() ? QStringLiteral("MACRO_RUN_FAILED") : report.errorCode,
                    report.errorMessage));
                return;
            }
            QJsonArray resultsArray;
            for (const MacroStepReport &step : report.results) {
                QJsonObject stepObj;
                stepObj.insert(QStringLiteral("loop"), step.loop);
                stepObj.insert(QStringLiteral("step"), step.step);
                stepObj.insert(QStringLiteral("name"), step.name);
                stepObj.insert(QStringLiteral("status"), step.status);
                stepObj.insert(QStringLiteral("message"), step.message);
                stepObj.insert(QStringLiteral("elapsedMs"), step.elapsedMs);
                stepObj.insert(QStringLiteral("txHex"), step.txHex);
                stepObj.insert(QStringLiteral("rxHex"), step.rxHex);
                resultsArray.append(stepObj);
            }
            QJsonObject result;
            result.insert(QStringLiteral("session"), sessionId);
            result.insert(QStringLiteral("passed"), report.passed);
            result.insert(QStringLiteral("message"), report.message);
            result.insert(QStringLiteral("totalSteps"), report.totalSteps);
            result.insert(QStringLiteral("failedSteps"), report.failedSteps);
            result.insert(QStringLiteral("results"), resultsArray);
            respond(successResponse(id, result));
        });
        return;
    }

    respond(handleRequest(request));
}

} // namespace AppControl
