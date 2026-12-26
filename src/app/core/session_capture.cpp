#include "app/core/session_capture.h"

#include "app/core/app_i18n.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QJsonValue>
#include <QtCore/QtGlobal>

#include <utility>

namespace {

QString parityToKey(QSerialPort::Parity parity)
{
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
}

QSerialPort::Parity parityFromKey(const QString &key)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized == QStringLiteral("even")) {
        return QSerialPort::EvenParity;
    }
    if (normalized == QStringLiteral("odd")) {
        return QSerialPort::OddParity;
    }
    if (normalized == QStringLiteral("space")) {
        return QSerialPort::SpaceParity;
    }
    if (normalized == QStringLiteral("mark")) {
        return QSerialPort::MarkParity;
    }
    return QSerialPort::NoParity;
}

QString flowControlToKey(QSerialPort::FlowControl flowControl)
{
    switch (flowControl) {
    case QSerialPort::HardwareControl:
        return QStringLiteral("hardware");
    case QSerialPort::SoftwareControl:
        return QStringLiteral("software");
    case QSerialPort::NoFlowControl:
    default:
        return QStringLiteral("none");
    }
}

QSerialPort::FlowControl flowControlFromKey(const QString &key)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized == QStringLiteral("hardware")) {
        return QSerialPort::HardwareControl;
    }
    if (normalized == QStringLiteral("software")) {
        return QSerialPort::SoftwareControl;
    }
    return QSerialPort::NoFlowControl;
}

QSerialPort::DataBits dataBitsFromInt(int bits)
{
    switch (bits) {
    case 5:
        return QSerialPort::Data5;
    case 6:
        return QSerialPort::Data6;
    case 7:
        return QSerialPort::Data7;
    case 8:
    default:
        return QSerialPort::Data8;
    }
}

QSerialPort::StopBits stopBitsFromDouble(double value)
{
    if (qFuzzyCompare(value, 1.5)) {
        return QSerialPort::OneAndHalfStop;
    }
    if (qFuzzyCompare(value, 2.0)) {
        return QSerialPort::TwoStop;
    }
    return QSerialPort::OneStop;
}

QString formatTimestamp(const QDateTime &timestamp)
{
    return timestamp.isValid() ? timestamp.toString(Qt::ISODateWithMs) : QString();
}

QDateTime parseTimestamp(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    QDateTime dt = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(trimmed, Qt::ISODate);
    }
    return dt;
}

QJsonObject serialConfigToJson(const SerialPortConfig &config)
{
    QJsonObject object;
    object.insert(QStringLiteral("port"), config.portName);
    object.insert(QStringLiteral("baudRate"), config.baudRate);
    object.insert(QStringLiteral("dataBits"), static_cast<int>(config.dataBits));
    object.insert(QStringLiteral("parity"), parityToKey(config.parity));
    object.insert(QStringLiteral("stopBits"),
                  config.stopBits == QSerialPort::OneAndHalfStop ? 1.5 : static_cast<int>(config.stopBits));
    object.insert(QStringLiteral("flowControl"), flowControlToKey(config.flowControl));
    object.insert(QStringLiteral("rts"), config.requestToSend);
    object.insert(QStringLiteral("dtr"), config.dataTerminalReady);
    return object;
}

SerialPortConfig serialConfigFromJson(const QJsonObject &object)
{
    SerialPortConfig config;
    config.portName = object.value(QStringLiteral("port")).toString();
    config.baudRate = object.value(QStringLiteral("baudRate")).toInt(115200);
    config.dataBits = dataBitsFromInt(object.value(QStringLiteral("dataBits")).toInt(8));
    config.parity = parityFromKey(object.value(QStringLiteral("parity")).toString(QStringLiteral("none")));
    config.stopBits = stopBitsFromDouble(object.value(QStringLiteral("stopBits")).toDouble(1.0));
    config.flowControl =
        flowControlFromKey(object.value(QStringLiteral("flowControl")).toString(QStringLiteral("none")));
    config.requestToSend = object.value(QStringLiteral("rts")).toBool(false);
    config.dataTerminalReady = object.value(QStringLiteral("dtr")).toBool(false);
    return config;
}

void setError(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
}

} // namespace

namespace AppCapture {

QByteArray serializeHeaderLine(const CaptureHeader &header)
{
    QJsonObject object;
    object.insert(QStringLiteral("type"), QStringLiteral("header"));
    object.insert(QStringLiteral("format"), QStringLiteral("fsacap"));
    object.insert(QStringLiteral("version"), header.version);
    object.insert(QStringLiteral("createdAt"), formatTimestamp(header.createdAt));
    object.insert(QStringLiteral("sessionAlias"), header.sessionAlias);
    object.insert(QStringLiteral("serial"), serialConfigToJson(header.serialConfig));
    object.insert(QStringLiteral("protocolTemplate"), header.protocolTemplateName);
    object.insert(QStringLiteral("protocolEnabled"), header.protocolEnabled);

    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}

QByteArray serializeEntryLine(const CaptureEntry &entry)
{
    QJsonObject object;
    if (entry.kind == EntryKind::Event) {
        object.insert(QStringLiteral("type"), QStringLiteral("event"));
        object.insert(QStringLiteral("offsetMs"), entry.offsetMs);
        object.insert(QStringLiteral("ts"), formatTimestamp(entry.timestamp));
        object.insert(QStringLiteral("event"), entry.eventType);
        object.insert(QStringLiteral("detail"), entry.detail);
    } else {
        object.insert(QStringLiteral("type"), QStringLiteral("record"));
        object.insert(QStringLiteral("offsetMs"), entry.offsetMs);
        object.insert(QStringLiteral("ts"), formatTimestamp(entry.timestamp));
        object.insert(QStringLiteral("dir"), entry.direction);
        object.insert(QStringLiteral("src"), entry.source);
        object.insert(QStringLiteral("stream"), entry.stream);
        object.insert(QStringLiteral("b64"), QString::fromLatin1(entry.bytes.toBase64()));
    }

    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}

bool loadFromFile(const QString &path, CaptureDocument *document, QString *error)
{
    if (!document) {
        setError(error, AppI18n::text("输出文档指针为空"));
        return false;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, file.errorString());
        return false;
    }

    CaptureDocument parsed;
    bool headerParsed = false;
    int lineNumber = 0;

    while (!file.atEnd()) {
        const QByteArray rawLine = file.readLine();
        ++lineNumber;
        const QByteArray trimmed = rawLine.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }

        QJsonParseError parseError;
        const QJsonDocument jsonDoc = QJsonDocument::fromJson(trimmed, &parseError);
        if (parseError.error != QJsonParseError::NoError || !jsonDoc.isObject()) {
            setError(error, AppI18n::text("第 %1 行 JSON 格式无效：%2")
                                .arg(lineNumber)
                                .arg(parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                                  : AppI18n::text("需要 JSON 对象")));
            return false;
        }

        const QJsonObject object = jsonDoc.object();
        const QString type = object.value(QStringLiteral("type")).toString();

        if (!headerParsed) {
            if (type != QStringLiteral("header") ||
                object.value(QStringLiteral("format")).toString() != QStringLiteral("fsacap") ||
                !object.value(QStringLiteral("version")).isDouble() ||
                object.value(QStringLiteral("version")).toInt(-1) != 1) {
                setError(error, AppI18n::text("第 %1 行缺少有效的 fsacap v1 文件头").arg(lineNumber));
                return false;
            }
            const QJsonValue serialValue = object.value(QStringLiteral("serial"));
            if (!serialValue.isUndefined() && !serialValue.isNull() && !serialValue.isObject()) {
                setError(error, AppI18n::text("第 %1 行串口配置格式无效").arg(lineNumber));
                return false;
            }

            parsed.header.version = 1;
            parsed.header.createdAt = parseTimestamp(object.value(QStringLiteral("createdAt")).toString());
            parsed.header.sessionAlias = object.value(QStringLiteral("sessionAlias")).toString();
            parsed.header.serialConfig =
                serialValue.isObject() ? serialConfigFromJson(serialValue.toObject()) : SerialPortConfig{};
            parsed.header.protocolTemplateName = object.value(QStringLiteral("protocolTemplate")).toString();
            parsed.header.protocolEnabled = object.value(QStringLiteral("protocolEnabled")).toBool(false);
            headerParsed = true;
            continue;
        }

        if (type == QStringLiteral("record")) {
            const QJsonValue b64Value = object.value(QStringLiteral("b64"));
            if (!b64Value.isUndefined() && !b64Value.isString()) {
                setError(error, AppI18n::text("第 %1 行记录载荷格式无效").arg(lineNumber));
                return false;
            }
            const QByteArray b64Bytes = b64Value.toString().toLatin1();
            const auto decoded = QByteArray::fromBase64Encoding(b64Bytes, QByteArray::Base64Encoding |
                                                                              QByteArray::AbortOnBase64DecodingErrors);
            if (decoded.decodingStatus != QByteArray::Base64DecodingStatus::Ok) {
                setError(error, AppI18n::text("第 %1 行 Base64 数据无效").arg(lineNumber));
                return false;
            }

            CaptureEntry entry;
            entry.kind = EntryKind::Record;
            entry.offsetMs = object.value(QStringLiteral("offsetMs")).toInteger(0);
            entry.timestamp = parseTimestamp(object.value(QStringLiteral("ts")).toString());
            entry.direction = object.value(QStringLiteral("dir")).toString();
            entry.source = object.value(QStringLiteral("src")).toString();
            entry.stream = object.value(QStringLiteral("stream")).toBool(false);
            entry.bytes = decoded.decoded;
            parsed.entries.append(entry);
            continue;
        }

        if (type == QStringLiteral("event")) {
            CaptureEntry entry;
            entry.kind = EntryKind::Event;
            entry.offsetMs = object.value(QStringLiteral("offsetMs")).toInteger(0);
            entry.timestamp = parseTimestamp(object.value(QStringLiteral("ts")).toString());
            entry.eventType = object.value(QStringLiteral("event")).toString();
            entry.detail = object.value(QStringLiteral("detail")).toString();
            parsed.entries.append(entry);
            continue;
        }

        setError(error, AppI18n::text("第 %1 行记录类型无效：%2").arg(lineNumber).arg(type));
        return false;
    }

    if (file.error() != QFile::NoError) {
        setError(error, file.errorString());
        return false;
    }

    if (!headerParsed) {
        setError(error, AppI18n::text("会话录制文件为空"));
        return false;
    }

    *document = std::move(parsed);
    return true;
}

bool saveToFile(const QString &path, const CaptureHeader &header, const QVector<CaptureEntry> &entries, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setError(error, file.errorString());
        return false;
    }

    const auto writeLine = [&file, error](const QByteArray &line) {
        if (file.write(line) != line.size() || file.error() != QFile::NoError) {
            setError(error, file.errorString());
            return false;
        }
        return true;
    };

    if (!writeLine(serializeHeaderLine(header))) {
        return false;
    }
    for (const CaptureEntry &entry : entries) {
        if (!writeLine(serializeEntryLine(entry))) {
            return false;
        }
    }

    if (!file.flush() || file.error() != QFile::NoError) {
        setError(error, file.errorString());
        return false;
    }
    return true;
}

} // namespace AppCapture
