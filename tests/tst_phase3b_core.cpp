#include "app/core/anomaly_trigger.h"
#include "app/core/app_i18n.h"
#include "app/core/checksum_utils.h"
#include "app/core/protocol_template.h"
#include "app/core/session_capture.h"

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPair>
#include <QtCore/QTemporaryDir>
#include <QtTest/QTest>

#include <cmath>
#include <limits>

namespace {

AppProtocol::ProtocolTemplate binaryMotorTemplate()
{
    AppProtocol::ProtocolTemplate item = AppProtocol::defaultTemplate();
    item.name = QStringLiteral("BinaryMotor");
    item.payloadFields = {
        {QStringLiteral("Angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0.0},
        {QStringLiteral("Speed"), 2, AppPlot::BinaryType::UInt16, AppPlot::ByteOrder::LittleEndian, 1.0, 0.0},
    };
    return item;
}

QByteArray buildBinaryMotorFrame(qint16 rawAngle, quint16 speed)
{
    QByteArray frame = QByteArray::fromHex("AA550410");
    frame.append(static_cast<char>(rawAngle & 0xFF));
    frame.append(static_cast<char>((static_cast<quint16>(rawAngle) >> 8) & 0xFF));
    frame.append(static_cast<char>(speed & 0xFF));
    frame.append(static_cast<char>((speed >> 8) & 0xFF));
    frame += AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian).bytes;
    return frame;
}

QByteArray buildNmeaFrame(const QByteArray &body)
{
    quint8 cs = 0;
    const qsizetype start = body.startsWith('$') ? 1 : 0;
    for (qsizetype i = start; i < body.size(); ++i) {
        cs ^= static_cast<quint8>(body.at(i));
    }
    return body + '*' + QStringLiteral("%1").arg(cs, 2, 16, QLatin1Char('0')).toUpper().toLatin1() + "\r\n";
}

} // namespace

class Phase3bCoreTest : public QObject
{
    Q_OBJECT

  private slots:
    void captureHeaderAndEntrySerializationFormat()
    {
        AppCapture::CaptureHeader header;
        header.version = 1;
        header.createdAt = QDateTime::fromString(QStringLiteral("2026-12-26T01:50:24.123Z"), Qt::ISODateWithMs);
        header.sessionAlias = QStringLiteral("Motor Bench");
        header.serialConfig.portName = QStringLiteral("COM7");
        header.serialConfig.baudRate = 921600;
        header.serialConfig.dataBits = QSerialPort::Data7;
        header.serialConfig.parity = QSerialPort::EvenParity;
        header.serialConfig.stopBits = QSerialPort::OneAndHalfStop;
        header.serialConfig.flowControl = QSerialPort::HardwareControl;
        header.serialConfig.requestToSend = true;
        header.serialConfig.dataTerminalReady = true;
        header.protocolTemplateName = QStringLiteral("BinaryMotor");
        header.protocolEnabled = true;

        const QByteArray headerLine = AppCapture::serializeHeaderLine(header);
        QVERIFY(headerLine.endsWith('\n'));
        QCOMPARE(headerLine.count('\n'), 1);

        QJsonParseError parseError;
        const QJsonDocument headerDoc = QJsonDocument::fromJson(headerLine.trimmed(), &parseError);
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        QVERIFY(headerDoc.isObject());
        const QJsonObject h = headerDoc.object();
        QCOMPARE(h.value(QStringLiteral("type")).toString(), QStringLiteral("header"));
        QCOMPARE(h.value(QStringLiteral("format")).toString(), QStringLiteral("fsacap"));
        QCOMPARE(h.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(h.value(QStringLiteral("createdAt")).toString(), QStringLiteral("2026-12-26T01:50:24.123Z"));
        QCOMPARE(h.value(QStringLiteral("sessionAlias")).toString(), QStringLiteral("Motor Bench"));
        QCOMPARE(h.value(QStringLiteral("protocolTemplate")).toString(), QStringLiteral("BinaryMotor"));
        QCOMPARE(h.value(QStringLiteral("protocolEnabled")).toBool(), true);
        const QJsonObject serial = h.value(QStringLiteral("serial")).toObject();
        QCOMPARE(serial.value(QStringLiteral("port")).toString(), QStringLiteral("COM7"));
        QCOMPARE(serial.value(QStringLiteral("baudRate")).toInt(), 921600);
        QCOMPARE(serial.value(QStringLiteral("dataBits")).toInt(), 7);
        QCOMPARE(serial.value(QStringLiteral("parity")).toString(), QStringLiteral("even"));
        QCOMPARE(serial.value(QStringLiteral("stopBits")).toDouble(), 1.5);
        QCOMPARE(serial.value(QStringLiteral("flowControl")).toString(), QStringLiteral("hardware"));
        QCOMPARE(serial.value(QStringLiteral("rts")).toBool(), true);
        QCOMPARE(serial.value(QStringLiteral("dtr")).toBool(), true);

        AppCapture::CaptureEntry record;
        record.kind = AppCapture::EntryKind::Record;
        record.offsetMs = 125;
        record.timestamp = header.createdAt.addMSecs(125);
        record.direction = QStringLiteral("rx");
        record.source = QStringLiteral("COM7");
        record.stream = true;
        record.bytes = QByteArray::fromHex("AA5500FF");

        const QByteArray recordLine = AppCapture::serializeEntryLine(record);
        QVERIFY(recordLine.endsWith('\n'));
        QCOMPARE(recordLine.count('\n'), 1);
        const QJsonObject r = QJsonDocument::fromJson(recordLine.trimmed(), &parseError).object();
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        QCOMPARE(r.value(QStringLiteral("type")).toString(), QStringLiteral("record"));
        QCOMPARE(r.value(QStringLiteral("offsetMs")).toInteger(), qint64(125));
        QCOMPARE(r.value(QStringLiteral("dir")).toString(), QStringLiteral("rx"));
        QCOMPARE(r.value(QStringLiteral("src")).toString(), QStringLiteral("COM7"));
        QCOMPARE(r.value(QStringLiteral("stream")).toBool(), true);
        QCOMPARE(QByteArray::fromBase64(r.value(QStringLiteral("b64")).toString().toLatin1()), record.bytes);

        AppCapture::CaptureEntry event;
        event.kind = AppCapture::EntryKind::Event;
        event.offsetMs = 5400;
        event.timestamp = header.createdAt.addMSecs(5400);
        event.eventType = QStringLiteral("trigger");
        event.detail = QStringLiteral("CRC error");

        const QByteArray eventLine = AppCapture::serializeEntryLine(event);
        QVERIFY(eventLine.endsWith('\n'));
        QCOMPARE(eventLine.count('\n'), 1);
        const QJsonObject e = QJsonDocument::fromJson(eventLine.trimmed(), &parseError).object();
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        QCOMPARE(e.value(QStringLiteral("type")).toString(), QStringLiteral("event"));
        QCOMPARE(e.value(QStringLiteral("offsetMs")).toInteger(), qint64(5400));
        QCOMPARE(e.value(QStringLiteral("event")).toString(), QStringLiteral("trigger"));
        QCOMPARE(e.value(QStringLiteral("detail")).toString(), QStringLiteral("CRC error"));
    }

    void captureFileRoundTrip()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = tempDir.filePath(QStringLiteral("session.fsacap"));

        AppCapture::CaptureHeader header;
        header.version = 1;
        header.createdAt = QDateTime::fromString(QStringLiteral("2026-12-26T08:00:00.000Z"), Qt::ISODateWithMs);
        header.sessionAlias = QStringLiteral("Lab Bus");
        header.serialConfig.portName = QStringLiteral("VirtualA");
        header.serialConfig.baudRate = 115200;
        header.serialConfig.dataBits = QSerialPort::Data8;
        header.serialConfig.parity = QSerialPort::OddParity;
        header.serialConfig.stopBits = QSerialPort::TwoStop;
        header.serialConfig.flowControl = QSerialPort::SoftwareControl;
        header.serialConfig.requestToSend = false;
        header.serialConfig.dataTerminalReady = true;
        header.protocolTemplateName = QStringLiteral("Motors");
        header.protocolEnabled = true;

        QByteArray allBytes;
        allBytes.reserve(256);
        for (int b = 0; b < 256; ++b) {
            allBytes.append(static_cast<char>(b));
        }

        QVector<AppCapture::CaptureEntry> entries;
        AppCapture::CaptureEntry e0;
        e0.kind = AppCapture::EntryKind::Event;
        e0.offsetMs = 0;
        e0.timestamp = header.createdAt;
        e0.eventType = QStringLiteral("connected");
        e0.detail = QStringLiteral("VirtualA @ 115200");
        entries.append(e0);

        AppCapture::CaptureEntry e1;
        e1.kind = AppCapture::EntryKind::Record;
        e1.offsetMs = 15;
        e1.timestamp = header.createdAt.addMSecs(15);
        e1.direction = QStringLiteral("tx");
        e1.source = QStringLiteral("manual");
        e1.stream = false;
        e1.bytes = QByteArrayLiteral("PING\r\n");
        entries.append(e1);

        AppCapture::CaptureEntry e2;
        e2.kind = AppCapture::EntryKind::Record;
        e2.offsetMs = 42;
        e2.timestamp = header.createdAt.addMSecs(42);
        e2.direction = QStringLiteral("rx");
        e2.source = QStringLiteral("VirtualA");
        e2.stream = true;
        e2.bytes = allBytes;
        entries.append(e2);

        AppCapture::CaptureEntry e3;
        e3.kind = AppCapture::EntryKind::Event;
        e3.offsetMs = 120;
        e3.timestamp = header.createdAt.addMSecs(120);
        e3.eventType = QStringLiteral("trigger");
        e3.detail = QStringLiteral("Speed = 2500 越限");
        entries.append(e3);

        QString error;
        QVERIFY2(AppCapture::saveToFile(path, header, entries, &error), qPrintable(error));

        AppCapture::CaptureDocument loaded;
        QVERIFY2(AppCapture::loadFromFile(path, &loaded, &error), qPrintable(error));

        QCOMPARE(loaded.header.version, 1);
        QCOMPARE(loaded.header.createdAt, header.createdAt);
        QCOMPARE(loaded.header.sessionAlias, header.sessionAlias);
        QCOMPARE(loaded.header.serialConfig.portName, header.serialConfig.portName);
        QCOMPARE(loaded.header.serialConfig.baudRate, header.serialConfig.baudRate);
        QCOMPARE(loaded.header.serialConfig.dataBits, header.serialConfig.dataBits);
        QCOMPARE(loaded.header.serialConfig.parity, header.serialConfig.parity);
        QCOMPARE(loaded.header.serialConfig.stopBits, header.serialConfig.stopBits);
        QCOMPARE(loaded.header.serialConfig.flowControl, header.serialConfig.flowControl);
        QCOMPARE(loaded.header.serialConfig.requestToSend, header.serialConfig.requestToSend);
        QCOMPARE(loaded.header.serialConfig.dataTerminalReady, header.serialConfig.dataTerminalReady);
        QCOMPARE(loaded.header.protocolTemplateName, header.protocolTemplateName);
        QCOMPARE(loaded.header.protocolEnabled, header.protocolEnabled);

        QCOMPARE(loaded.entries.size(), 4);
        QCOMPARE(loaded.entries.at(0).kind, AppCapture::EntryKind::Event);
        QCOMPARE(loaded.entries.at(0).eventType, QStringLiteral("connected"));
        QCOMPARE(loaded.entries.at(0).detail, e0.detail);
        QCOMPARE(loaded.entries.at(1).kind, AppCapture::EntryKind::Record);
        QCOMPARE(loaded.entries.at(1).direction, QStringLiteral("tx"));
        QCOMPARE(loaded.entries.at(1).bytes, e1.bytes);
        QCOMPARE(loaded.entries.at(2).kind, AppCapture::EntryKind::Record);
        QCOMPARE(loaded.entries.at(2).direction, QStringLiteral("rx"));
        QCOMPARE(loaded.entries.at(2).stream, true);
        QCOMPARE(loaded.entries.at(2).bytes, allBytes);
        QCOMPARE(loaded.entries.at(3).kind, AppCapture::EntryKind::Event);
        QCOMPARE(loaded.entries.at(3).offsetMs, qint64(120));
        QCOMPARE(loaded.entries.at(3).eventType, QStringLiteral("trigger"));
        QCOMPARE(loaded.entries.at(3).detail, e3.detail);
    }

    void captureLoadReportsMalformedFilesWithLineNumbers()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const auto writeRaw = [&tempDir](const QString &name, const QByteArray &content) -> QString {
            const QString path = tempDir.filePath(name);
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(content) != content.size()) {
                return {};
            }
            file.close();
            return path;
        };

        AppCapture::CaptureDocument doc;
        QString error;

        QVERIFY(!AppCapture::loadFromFile(tempDir.filePath(QStringLiteral("missing.fsacap")), &doc, &error));
        QVERIFY(!error.isEmpty());

        const QString emptyPath = writeRaw(QStringLiteral("empty.fsacap"), "\n   \n");
        QVERIFY(!AppCapture::loadFromFile(emptyPath, &doc, &error));
        QVERIFY(!error.isEmpty());

        const QString badHeaderPath =
            writeRaw(QStringLiteral("bad_header.fsacap"), "{\"type\":\"header\",\"format\":\"other\",\"version\":1}\n");
        QVERIFY(!AppCapture::loadFromFile(badHeaderPath, &doc, &error));
        QVERIFY(error.contains(QLatin1Char('1')));

        const QString wrongVersionPath = writeRaw(QStringLiteral("wrong_version.fsacap"),
                                                  "{\"type\":\"header\",\"format\":\"fsacap\",\"version\":2}\n");
        QVERIFY(!AppCapture::loadFromFile(wrongVersionPath, &doc, &error));
        QVERIFY(error.contains(QLatin1Char('1')));

        const QByteArray validHeader = AppCapture::serializeHeaderLine(AppCapture::CaptureHeader{});

        const QString badJsonLine3 = writeRaw(QStringLiteral("bad_json.fsacap"), validHeader + "\n{not valid json\n");
        QVERIFY(!AppCapture::loadFromFile(badJsonLine3, &doc, &error));
        QVERIFY(error.contains(QLatin1Char('3')));

        const QString unknownTypeLine2 =
            writeRaw(QStringLiteral("unknown_type.fsacap"), validHeader + "{\"type\":\"mystery\",\"offsetMs\":1}\n");
        QVERIFY(!AppCapture::loadFromFile(unknownTypeLine2, &doc, &error));
        QVERIFY(error.contains(QLatin1Char('2')));

        const QString badB64Line2 =
            writeRaw(QStringLiteral("bad_b64.fsacap"),
                     validHeader + "{\"type\":\"record\",\"offsetMs\":1,\"dir\":\"rx\",\"b64\":\"!!!not_b64!!!\"}\n");
        QVERIFY(!AppCapture::loadFromFile(badB64Line2, &doc, &error));
        QVERIFY(error.contains(QLatin1Char('2')));
    }

    void triggerModeKeysRoundTrip()
    {
        const QVector<QPair<AppTrigger::Mode, QString>> cases = {
            {AppTrigger::Mode::ProtocolError, QStringLiteral("protocol_error")},
            {AppTrigger::Mode::TextContains, QStringLiteral("text")},
            {AppTrigger::Mode::RegexMatch, QStringLiteral("regex")},
            {AppTrigger::Mode::HexContains, QStringLiteral("hex")},
            {AppTrigger::Mode::FieldOutOfRange, QStringLiteral("field_range")},
            {AppTrigger::Mode::IdleTimeout, QStringLiteral("timeout")},
        };
        for (const auto &item : cases) {
            QCOMPARE(AppTrigger::modeKey(item.first), item.second);
            QCOMPARE(AppTrigger::modeFromKey(item.second), item.first);
            QCOMPARE(AppTrigger::modeFromKey(item.second.toUpper()), item.first);
        }
        QCOMPARE(AppTrigger::modeFromKey(QStringLiteral("unknown")), AppTrigger::Mode::ProtocolError);
    }

    void triggerValidateConfigEnforcesModeRequirements()
    {
        QString error;

        AppTrigger::Config proto;
        proto.mode = AppTrigger::Mode::ProtocolError;
        QVERIFY(!AppTrigger::validateConfig(proto, false, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(AppTrigger::validateConfig(proto, true, &error));

        AppTrigger::Config text;
        text.mode = AppTrigger::Mode::TextContains;
        QVERIFY(!AppTrigger::validateConfig(text, false, &error));
        text.pattern = QStringLiteral("ERROR");
        QVERIFY(AppTrigger::validateConfig(text, false, &error));

        AppTrigger::Config regex;
        regex.mode = AppTrigger::Mode::RegexMatch;
        QVERIFY(!AppTrigger::validateConfig(regex, false, &error));
        regex.pattern = QStringLiteral("[unclosed");
        QVERIFY(!AppTrigger::validateConfig(regex, false, &error));
        regex.pattern = QStringLiteral("ERR\\d+");
        QVERIFY(AppTrigger::validateConfig(regex, false, &error));

        AppTrigger::Config hex;
        hex.mode = AppTrigger::Mode::HexContains;
        QVERIFY(!AppTrigger::validateConfig(hex, false, &error));
        hex.pattern = QStringLiteral("ZZ 11");
        QVERIFY(!AppTrigger::validateConfig(hex, false, &error));
        hex.pattern = QStringLiteral("AA 55");
        QVERIFY(AppTrigger::validateConfig(hex, false, &error));

        AppTrigger::Config field;
        field.mode = AppTrigger::Mode::FieldOutOfRange;
        field.fieldName = QStringLiteral("Speed");
        field.minValue = 0.0;
        field.maxValue = 100.0;
        QVERIFY(!AppTrigger::validateConfig(field, false, &error));
        QVERIFY(AppTrigger::validateConfig(field, true, &error));

        field.fieldName = QStringLiteral("   ");
        QVERIFY(!AppTrigger::validateConfig(field, true, &error));
        field.fieldName = QStringLiteral("Speed");

        field.minValue.reset();
        field.maxValue.reset();
        QVERIFY(!AppTrigger::validateConfig(field, true, &error));

        field.minValue = 50.0;
        QVERIFY(AppTrigger::validateConfig(field, true, &error));

        field.minValue.reset();
        field.maxValue = 200.0;
        QVERIFY(AppTrigger::validateConfig(field, true, &error));

        field.minValue = 250.0;
        field.maxValue = 200.0;
        QVERIFY(!AppTrigger::validateConfig(field, true, &error));

        AppTrigger::Config timeout;
        timeout.mode = AppTrigger::Mode::IdleTimeout;
        timeout.idleTimeoutMs = 49;
        QVERIFY(!AppTrigger::validateConfig(timeout, false, &error));
        timeout.idleTimeoutMs = 50;
        QVERIFY(AppTrigger::validateConfig(timeout, false, &error));
    }

    void triggerEvaluateProtocolErrorBinaryAndNmeaText()
    {
        AppTrigger::Config config;
        config.mode = AppTrigger::Mode::ProtocolError;

        // Binary CRC16-Modbus template
        const AppProtocol::ProtocolTemplate binTpl = binaryMotorTemplate();
        const QByteArray goodBin = buildBinaryMotorFrame(1234, 500);
        QVERIFY(!AppTrigger::evaluateRecord(config, goodBin, {}, &binTpl).matched);
        QVERIFY(!AppTrigger::evaluateRecord(config, goodBin, {}, nullptr).matched);

        QByteArray badCrc = goodBin;
        badCrc[badCrc.size() - 1] = static_cast<char>(badCrc.at(badCrc.size() - 1) ^ 0x01);
        const AppTrigger::MatchResult crcHit = AppTrigger::evaluateRecord(config, badCrc, {}, &binTpl);
        QVERIFY(crcHit.matched);
        QCOMPARE(crcHit.reason, AppI18n::text("协议校验错误"));

        const QByteArray badHeader = QByteArray::fromHex("FFFF041001020304");
        const AppTrigger::MatchResult headerHit = AppTrigger::evaluateRecord(config, badHeader, {}, &binTpl);
        QVERIFY(headerHit.matched);
        QVERIFY(!headerHit.reason.isEmpty());

        // Text NMEA *XX checksum template
        const AppProtocol::ProtocolTemplate txtTpl = AppProtocol::defaultTextTemplate();
        const QByteArray goodNmea = buildNmeaFrame("$MOTOR,01,1500,12.5,42.0");
        QVERIFY(!AppTrigger::evaluateRecord(config, goodNmea, QString::fromUtf8(goodNmea), &txtTpl).matched);

        QByteArray badNmea = goodNmea;
        const qsizetype csPos = badNmea.lastIndexOf('*') + 1;
        badNmea[csPos] = (badNmea.at(csPos) == '0') ? '1' : '0';
        const AppTrigger::MatchResult nmeaHit =
            AppTrigger::evaluateRecord(config, badNmea, QString::fromUtf8(badNmea), &txtTpl);
        QVERIFY(nmeaHit.matched);
        QCOMPARE(nmeaHit.reason, AppI18n::text("协议校验错误"));
    }

    void triggerEvaluateTextRegexHexAndTimeout()
    {
        // TextContains
        AppTrigger::Config text;
        text.mode = AppTrigger::Mode::TextContains;
        text.pattern = QStringLiteral("FAULT");
        text.caseSensitive = false;
        QVERIFY(AppTrigger::evaluateRecord(text, {}, QStringLiteral("motor fault detected"), nullptr).matched);
        text.caseSensitive = true;
        QVERIFY(!AppTrigger::evaluateRecord(text, {}, QStringLiteral("motor fault detected"), nullptr).matched);
        QVERIFY(AppTrigger::evaluateRecord(text, {}, QStringLiteral("motor FAULT detected"), nullptr).matched);

        // RegexMatch
        AppTrigger::Config regex;
        regex.mode = AppTrigger::Mode::RegexMatch;
        regex.pattern = QStringLiteral("ERR-\\d{3}");
        regex.caseSensitive = false;
        const auto reHit = AppTrigger::evaluateRecord(regex, {}, QStringLiteral("status: err-404 timeout"), nullptr);
        QVERIFY(reHit.matched);
        QVERIFY(reHit.reason.contains(QStringLiteral("err-404")));
        regex.caseSensitive = true;
        QVERIFY(!AppTrigger::evaluateRecord(regex, {}, QStringLiteral("status: err-404 timeout"), nullptr).matched);
        QVERIFY(AppTrigger::evaluateRecord(regex, {}, QStringLiteral("status: ERR-404 timeout"), nullptr).matched);

        // HexContains
        AppTrigger::Config hex;
        hex.mode = AppTrigger::Mode::HexContains;
        hex.pattern = QStringLiteral("DE AD 00 BE EF");
        const QByteArray payload = QByteArray::fromHex("0102DEAD00BEEF03");
        const auto hexHit = AppTrigger::evaluateRecord(hex, payload, {}, nullptr);
        QVERIFY(hexHit.matched);
        QVERIFY(hexHit.reason.contains(QStringLiteral("DE AD 00 BE EF")));
        QVERIFY(!AppTrigger::evaluateRecord(hex, QByteArray::fromHex("0102DEAD01BEEF"), {}, nullptr).matched);

        // IdleTimeout is driven by WorkbenchPage timer, evaluateRecord always returns false.
        AppTrigger::Config timeout;
        timeout.mode = AppTrigger::Mode::IdleTimeout;
        QVERIFY(!AppTrigger::evaluateRecord(timeout, payload, QStringLiteral("anything"), nullptr).matched);
    }

    void triggerEvaluateFieldOutOfRangeBinaryAndText()
    {
        // Binary protocol field range
        const AppProtocol::ProtocolTemplate binTpl = binaryMotorTemplate();
        const QByteArray normalBin = buildBinaryMotorFrame(2500, 1200); // Angle = 25.00, Speed = 1200
        const QByteArray lowBin = buildBinaryMotorFrame(-1500, 1200);   // Angle = -15.00
        const QByteArray highBin = buildBinaryMotorFrame(2500, 3500);   // Speed = 3500

        AppTrigger::Config angleCfg;
        angleCfg.mode = AppTrigger::Mode::FieldOutOfRange;
        angleCfg.fieldName = QStringLiteral("angle"); // case-insensitive match
        angleCfg.minValue = -10.0;
        angleCfg.maxValue = 90.0;

        QVERIFY(!AppTrigger::evaluateRecord(angleCfg, normalBin, {}, &binTpl).matched);
        const auto lowHit = AppTrigger::evaluateRecord(angleCfg, lowBin, {}, &binTpl);
        QVERIFY(lowHit.matched);
        QVERIFY(qAbs(lowHit.fieldValue - (-15.0)) < 1e-6);
        QVERIFY(lowHit.reason.contains(QStringLiteral("Angle")));
        QVERIFY(lowHit.reason.contains(QStringLiteral("-15")));

        // Corrupt CRC must not produce false field-out-of-range triggers.
        QByteArray corruptLow = lowBin;
        corruptLow[corruptLow.size() - 1] = static_cast<char>(corruptLow.at(corruptLow.size() - 1) ^ 0xFF);
        QVERIFY(!AppTrigger::evaluateRecord(angleCfg, corruptLow, {}, &binTpl).matched);

        AppTrigger::Config speedCfg;
        speedCfg.mode = AppTrigger::Mode::FieldOutOfRange;
        speedCfg.fieldName = QStringLiteral("Speed");
        speedCfg.maxValue = 3000.0;
        QVERIFY(!AppTrigger::evaluateRecord(speedCfg, normalBin, {}, &binTpl).matched);
        const auto highHit = AppTrigger::evaluateRecord(speedCfg, highBin, {}, &binTpl);
        QVERIFY(highHit.matched);
        QVERIFY(qAbs(highHit.fieldValue - 3500.0) < 1e-6);

        // Text protocol field range
        AppProtocol::ProtocolTemplate txtTpl = AppProtocol::defaultTextTemplate();
        txtTpl.textFields[0].scale = 0.1;                                       // Speed * 0.1
        const QByteArray txtFrame = buildNmeaFrame("$MOTOR,01,1500,12.5,85.5"); // Speed=150.0, Current=12.5, Temp=85.5

        AppTrigger::Config txtSpeed;
        txtSpeed.mode = AppTrigger::Mode::FieldOutOfRange;
        txtSpeed.fieldName = QStringLiteral("Speed");
        txtSpeed.minValue = 0.0;
        txtSpeed.maxValue = 200.0;
        QVERIFY(!AppTrigger::evaluateRecord(txtSpeed, txtFrame, QString::fromUtf8(txtFrame), &txtTpl).matched);

        txtSpeed.maxValue = 120.0;
        const auto txtSpeedHit = AppTrigger::evaluateRecord(txtSpeed, txtFrame, QString::fromUtf8(txtFrame), &txtTpl);
        QVERIFY(txtSpeedHit.matched);
        QVERIFY(qAbs(txtSpeedHit.fieldValue - 150.0) < 1e-6);

        AppTrigger::Config txtCurrent;
        txtCurrent.mode = AppTrigger::Mode::FieldOutOfRange;
        txtCurrent.fieldName = QStringLiteral("Current");
        txtCurrent.minValue = 15.0;
        const auto txtCurrentHit =
            AppTrigger::evaluateRecord(txtCurrent, txtFrame, QString::fromUtf8(txtFrame), &txtTpl);
        QVERIFY(txtCurrentHit.matched);
        QVERIFY(qAbs(txtCurrentHit.fieldValue - 12.5) < 1e-6);
    }
};

QTEST_GUILESS_MAIN(Phase3bCoreTest)
#include "tst_phase3b_core.moc"
