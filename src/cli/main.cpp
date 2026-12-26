#include "app/control/control_protocol.h"
#include "app/control/local_control_client.h"

#include <QtCore/QCommandLineOption>
#include <QtCore/QCommandLineParser>
#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <QtCore/QTextStream>
#include <QtCore/QtGlobal>

namespace {

int printCliError(const QString &code, const QString &message)
{
    QJsonObject error;
    error.insert(QStringLiteral("code"), code);
    error.insert(QStringLiteral("message"), message);
    QJsonObject response;
    response.insert(QStringLiteral("ok"), false);
    response.insert(QStringLiteral("error"), error);
    QTextStream(stderr) << QJsonDocument(response).toJson(QJsonDocument::Compact) << Qt::endl;
    return 2;
}

void insertSession(QJsonObject *params, const QCommandLineParser &parser)
{
    if (parser.isSet(QStringLiteral("session"))) {
        params->insert(QStringLiteral("session"), parser.value(QStringLiteral("session")));
    }
}

bool parseBoolOption(const QString &raw, bool *ok)
{
    const QString value = raw.trimmed().toLower();
    if (value == QStringLiteral("true") || value == QStringLiteral("1") || value == QStringLiteral("yes") ||
        value == QStringLiteral("on")) {
        *ok = true;
        return true;
    }
    if (value == QStringLiteral("false") || value == QStringLiteral("0") || value == QStringLiteral("no") ||
        value == QStringLiteral("off")) {
        *ok = true;
        return false;
    }
    *ok = false;
    return false;
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("fluentserial-cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FLUENT_SERIAL_ASSISTANT_VERSION));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Machine-readable CLI for controlling a running Fluent Serial Assistant instance."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("command"),
        QStringLiteral("ping, ports, sessions, select, status, connect, disconnect, send-text, send-hex, records, "
                       "read-since, wait-for, protocols, protocol-use, protocol-values, plot, plot-stats, set-lines, "
                       "clear-records, macro-run, virtual-faults, trigger-arm, trigger-status, capture-save, "
                       "capture-load, or call"));
    parser.addPositionalArgument(QStringLiteral("action"), QStringLiteral("IPC action name used by the call command"),
                                 QStringLiteral("[action]"));

    parser.addOption(
        {QStringLiteral("session"), QStringLiteral("Target session ID (defaults to current)"), QStringLiteral("id")});
    parser.addOption({QStringLiteral("port"), QStringLiteral("Serial port name"), QStringLiteral("name")});
    parser.addOption(
        {QStringLiteral("baud"), QStringLiteral("Baud rate"), QStringLiteral("rate"), QStringLiteral("115200")});
    parser.addOption({QStringLiteral("data-bits"), QStringLiteral("Data bits: 5, 6, 7, or 8"), QStringLiteral("bits"),
                      QStringLiteral("8")});
    parser.addOption({QStringLiteral("parity"), QStringLiteral("Parity: none, even, odd, space, or mark"),
                      QStringLiteral("mode"), QStringLiteral("none")});
    parser.addOption({QStringLiteral("stop-bits"), QStringLiteral("Stop bits: 1, 1.5, or 2"), QStringLiteral("bits"),
                      QStringLiteral("1")});
    parser.addOption({QStringLiteral("flow-control"), QStringLiteral("Flow control: none, hardware, or software"),
                      QStringLiteral("mode"), QStringLiteral("none")});
    parser.addOption({QStringLiteral("rts"), QStringLiteral("Enable RTS when connecting")});
    parser.addOption({QStringLiteral("dtr"), QStringLiteral("Enable DTR when connecting")});
    parser.addOption({QStringLiteral("text"), QStringLiteral("Text payload"), QStringLiteral("value")});
    parser.addOption({QStringLiteral("hex"), QStringLiteral("HEX payload"), QStringLiteral("value")});
    parser.addOption({QStringLiteral("encoding"), QStringLiteral("Text encoding: utf-8, gbk, ascii, or latin1"),
                      QStringLiteral("name"), QStringLiteral("utf-8")});
    parser.addOption({QStringLiteral("line-ending"), QStringLiteral("Line ending: none, cr, lf, or crlf"),
                      QStringLiteral("mode"), QStringLiteral("none")});
    parser.addOption({QStringLiteral("limit"), QStringLiteral("Maximum records to return (1-1000)"),
                      QStringLiteral("count"), QStringLiteral("100")});
    parser.addOption({QStringLiteral("direction"), QStringLiteral("Record direction: all, rx, or tx"),
                      QStringLiteral("value"), QStringLiteral("all")});
    parser.addOption({QStringLiteral("name"), QStringLiteral("Protocol template name"), QStringLiteral("value")});
    parser.addOption({QStringLiteral("disable"), QStringLiteral("Select the protocol template but disable parsing")});
    parser.addOption({QStringLiteral("plot-protocol"),
                      QStringLiteral("Plot protocol: numbers, delimited, keyValue, json, or binary"),
                      QStringLiteral("name"), QStringLiteral("numbers")});
    parser.addOption({QStringLiteral("plot-field"),
                      QStringLiteral("Only plot a named field; repeat the option for multiple fields"),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("binary-source"), QStringLiteral("Binary data source: frame or payload"),
                      QStringLiteral("source"), QStringLiteral("frame")});
    parser.addOption({QStringLiteral("binary-field"),
                      QStringLiteral("Binary field JSON; repeatable, for example "
                                     "'{\"name\":\"temperature\",\"byteOffset\":0,\"type\":\"i16\","
                                     "\"byteOrder\":\"little\",\"scale\":0.1}'"),
                      QStringLiteral("json")});
    parser.addOption({QStringLiteral("clear"), QStringLiteral("Clear plot data after opening")});
    parser.addOption({QStringLiteral("after"), QStringLiteral("Exclusive lower-bound record ID (-1 for default)"),
                      QStringLiteral("id"), QStringLiteral("-1")});
    parser.addOption({QStringLiteral("max-bytes"), QStringLiteral("Maximum payload bytes for read-since (1024-524288)"),
                      QStringLiteral("bytes"), QStringLiteral("262144")});
    parser.addOption({QStringLiteral("pattern"), QStringLiteral("Pattern for wait-for (text, hex, or regex)"),
                      QStringLiteral("value")});
    parser.addOption({QStringLiteral("mode"),
                      QStringLiteral("Mode for wait-for (text, hex, regex, protocol_field) or trigger-arm "
                                     "(protocol_error, text, regex, hex, field_range, timeout)"),
                      QStringLiteral("mode"), QStringLiteral("text")});
    parser.addOption({QStringLiteral("field"), QStringLiteral("Protocol field name for wait-for protocol_field"),
                      QStringLiteral("name")});
    parser.addOption({QStringLiteral("address"), QStringLiteral("Optional device address for wait-for protocol_field"),
                      QStringLiteral("addr")});
    parser.addOption({QStringLiteral("min"),
                      QStringLiteral("Optional minimum numeric value for wait-for protocol_field"),
                      QStringLiteral("value")});
    parser.addOption({QStringLiteral("max"),
                      QStringLiteral("Optional maximum numeric value for wait-for protocol_field"),
                      QStringLiteral("value")});
    parser.addOption({QStringLiteral("wait-timeout"), QStringLiteral("wait-for timeout in milliseconds (50-60000)"),
                      QStringLiteral("ms"), QStringLiteral("5000")});
    parser.addOption(
        {QStringLiteral("set-dtr"), QStringLiteral("Set DTR line state: true or false"), QStringLiteral("bool")});
    parser.addOption(
        {QStringLiteral("set-rts"), QStringLiteral("Set RTS line state: true or false"), QStringLiteral("bool")});
    parser.addOption({QStringLiteral("pulse-ms"),
                      QStringLiteral("Pulse duration in milliseconds for set-lines (0-2000)"), QStringLiteral("ms"),
                      QStringLiteral("0")});
    parser.addOption({QStringLiteral("loops"), QStringLiteral("Loop count for macro-run (1-100)"),
                      QStringLiteral("count"), QStringLiteral("1")});
    parser.addOption({QStringLiteral("enable-pair"),
                      QStringLiteral("Enable or disable virtual serial pair: true or false"), QStringLiteral("bool")});
    parser.addOption({QStringLiteral("fragment-max-bytes"),
                      QStringLiteral("Split virtual writes into chunks of at most N bytes (0-4096)"),
                      QStringLiteral("bytes")});
    parser.addOption({QStringLiteral("delay-ms"),
                      QStringLiteral("Delay virtual chunk delivery in milliseconds (0-5000)"), QStringLiteral("ms")});
    parser.addOption({QStringLiteral("coalesce-writes"),
                      QStringLiteral("Coalesce queued virtual writes during delay window: true or false"),
                      QStringLiteral("bool")});
    parser.addOption({QStringLiteral("corrupt-every-nth"),
                      QStringLiteral("Flip bit 0 on the last byte of every N-th virtual chunk (0-1000)"),
                      QStringLiteral("n")});
    parser.addOption({QStringLiteral("reset"), QStringLiteral("Reset virtual fault injection settings")});
    parser.addOption({QStringLiteral("disarm"), QStringLiteral("Disarm the anomaly trigger (trigger-arm)")});
    parser.addOption(
        {QStringLiteral("case-sensitive"), QStringLiteral("Case-sensitive match for trigger-arm text/regex mode")});
    parser.addOption({QStringLiteral("idle-timeout-ms"),
                      QStringLiteral("Idle timeout in milliseconds for trigger-arm timeout mode (100-600000)"),
                      QStringLiteral("ms"), QStringLiteral("3000")});
    parser.addOption({QStringLiteral("pre-window-ms"),
                      QStringLiteral("Pre-trigger window in milliseconds for trigger-arm (0-600000)"),
                      QStringLiteral("ms"), QStringLiteral("3000")});
    parser.addOption({QStringLiteral("post-window-ms"),
                      QStringLiteral("Post-trigger window in milliseconds for trigger-arm (0-600000)"),
                      QStringLiteral("ms"), QStringLiteral("2000")});
    parser.addOption({QStringLiteral("continuous"),
                      QStringLiteral("Keep trigger armed after hits instead of single-shot (trigger-arm)")});
    parser.addOption(
        {QStringLiteral("no-freeze"), QStringLiteral("Do not auto-freeze views on trigger hit (trigger-arm)")});
    parser.addOption({QStringLiteral("no-save-snapshot"),
                      QStringLiteral("Do not auto-save .fsacap snapshot on trigger hit (trigger-arm)")});
    parser.addOption({QStringLiteral("snapshot-dir"),
                      QStringLiteral("Directory for auto-saved trigger snapshots (trigger-arm)"),
                      QStringLiteral("dir")});
    parser.addOption({QStringLiteral("path"), QStringLiteral("File path for capture-save or capture-load (.fsacap)"),
                      QStringLiteral("file")});
    parser.addOption(
        {QStringLiteral("paused"),
         QStringLiteral("Load capture paused at timeline start instead of instant replay (capture-load)")});
    parser.addOption({QStringLiteral("params"), QStringLiteral("Raw JSON object for the call command"),
                      QStringLiteral("json"), QStringLiteral("{}")});
    parser.addOption({QStringLiteral("timeout"), QStringLiteral("IPC timeout in milliseconds (100-120000)"),
                      QStringLiteral("ms"), QStringLiteral("5000")});
    parser.process(app);

    const QStringList positional = parser.positionalArguments();
    if (positional.isEmpty()) {
        parser.showHelp(2);
    }

    const QString command = positional.first().trimmed().toLower();
    QString action;
    QJsonObject params;
    insertSession(&params, parser);

    if (command == QStringLiteral("ping")) {
        action = QStringLiteral("app.ping");
    } else if (command == QStringLiteral("ports")) {
        action = QStringLiteral("serial.ports");
    } else if (command == QStringLiteral("sessions")) {
        action = QStringLiteral("session.list");
    } else if (command == QStringLiteral("select")) {
        action = QStringLiteral("session.select");
        if (!parser.isSet(QStringLiteral("session"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--session is required"));
        }
    } else if (command == QStringLiteral("status")) {
        action = QStringLiteral("session.status");
    } else if (command == QStringLiteral("connect")) {
        action = QStringLiteral("serial.connect");
        if (!parser.isSet(QStringLiteral("port"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--port is required"));
        }
        bool baudOk = false;
        bool dataBitsOk = false;
        bool stopBitsOk = false;
        const int baudRate = parser.value(QStringLiteral("baud")).toInt(&baudOk);
        const int dataBits = parser.value(QStringLiteral("data-bits")).toInt(&dataBitsOk);
        const double stopBits = parser.value(QStringLiteral("stop-bits")).toDouble(&stopBitsOk);
        if (!baudOk || !dataBitsOk || !stopBitsOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("Invalid numeric serial connection option"));
        }
        params.insert(QStringLiteral("port"), parser.value(QStringLiteral("port")));
        params.insert(QStringLiteral("baudRate"), baudRate);
        params.insert(QStringLiteral("dataBits"), dataBits);
        params.insert(QStringLiteral("parity"), parser.value(QStringLiteral("parity")));
        params.insert(QStringLiteral("stopBits"), stopBits);
        params.insert(QStringLiteral("flowControl"), parser.value(QStringLiteral("flow-control")));
        params.insert(QStringLiteral("rts"), parser.isSet(QStringLiteral("rts")));
        params.insert(QStringLiteral("dtr"), parser.isSet(QStringLiteral("dtr")));
    } else if (command == QStringLiteral("disconnect")) {
        action = QStringLiteral("serial.disconnect");
    } else if (command == QStringLiteral("send-text")) {
        action = QStringLiteral("serial.send_text");
        if (!parser.isSet(QStringLiteral("text"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--text is required"));
        }
        params.insert(QStringLiteral("text"), parser.value(QStringLiteral("text")));
        params.insert(QStringLiteral("encoding"), parser.value(QStringLiteral("encoding")));
        params.insert(QStringLiteral("lineEnding"), parser.value(QStringLiteral("line-ending")));
    } else if (command == QStringLiteral("send-hex")) {
        action = QStringLiteral("serial.send_hex");
        if (!parser.isSet(QStringLiteral("hex"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--hex is required"));
        }
        params.insert(QStringLiteral("hex"), parser.value(QStringLiteral("hex")));
        params.insert(QStringLiteral("lineEnding"), parser.value(QStringLiteral("line-ending")));
    } else if (command == QStringLiteral("records")) {
        action = QStringLiteral("serial.records");
        bool limitOk = false;
        const int limit = parser.value(QStringLiteral("limit")).toInt(&limitOk);
        if (!limitOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--limit must be an integer"));
        }
        params.insert(QStringLiteral("limit"), limit);
        params.insert(QStringLiteral("direction"), parser.value(QStringLiteral("direction")));
    } else if (command == QStringLiteral("read-since")) {
        action = QStringLiteral("serial.read_since");
        bool afterOk = false;
        bool limitOk = true;
        bool maxBytesOk = false;
        const qint64 afterId = parser.value(QStringLiteral("after")).toLongLong(&afterOk);
        const int limit =
            parser.isSet(QStringLiteral("limit")) ? parser.value(QStringLiteral("limit")).toInt(&limitOk) : 200;
        const qint64 maxBytes = parser.value(QStringLiteral("max-bytes")).toLongLong(&maxBytesOk);
        if (!afterOk || !limitOk || !maxBytesOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("--after, --limit, and --max-bytes must be integers"));
        }
        params.insert(QStringLiteral("afterRecordId"), afterId);
        params.insert(QStringLiteral("limit"), limit);
        params.insert(QStringLiteral("maxBytes"), maxBytes);
        params.insert(QStringLiteral("direction"), parser.value(QStringLiteral("direction")));
    } else if (command == QStringLiteral("wait-for")) {
        action = QStringLiteral("serial.wait_for");
        bool afterOk = false;
        bool waitTimeoutOk = false;
        const qint64 afterId = parser.value(QStringLiteral("after")).toLongLong(&afterOk);
        const int waitTimeoutMs = parser.value(QStringLiteral("wait-timeout")).toInt(&waitTimeoutOk);
        if (!afterOk || !waitTimeoutOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("--after and --wait-timeout must be integers"));
        }
        params.insert(QStringLiteral("mode"), parser.value(QStringLiteral("mode")));
        if (parser.isSet(QStringLiteral("pattern"))) {
            params.insert(QStringLiteral("pattern"), parser.value(QStringLiteral("pattern")));
        }
        params.insert(QStringLiteral("direction"), parser.isSet(QStringLiteral("direction"))
                                                       ? parser.value(QStringLiteral("direction"))
                                                       : QStringLiteral("rx"));
        params.insert(QStringLiteral("afterRecordId"), afterId);
        if (parser.isSet(QStringLiteral("field"))) {
            params.insert(QStringLiteral("field"), parser.value(QStringLiteral("field")));
        }
        if (parser.isSet(QStringLiteral("address"))) {
            params.insert(QStringLiteral("address"), parser.value(QStringLiteral("address")));
        }
        if (parser.isSet(QStringLiteral("min"))) {
            bool minOk = false;
            const double minVal = parser.value(QStringLiteral("min")).toDouble(&minOk);
            if (!minOk) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--min must be a number"));
            }
            params.insert(QStringLiteral("minValue"), minVal);
        }
        if (parser.isSet(QStringLiteral("max"))) {
            bool maxOk = false;
            const double maxVal = parser.value(QStringLiteral("max")).toDouble(&maxOk);
            if (!maxOk) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--max must be a number"));
            }
            params.insert(QStringLiteral("maxValue"), maxVal);
        }
        params.insert(QStringLiteral("timeoutMs"), waitTimeoutMs);
    } else if (command == QStringLiteral("protocols")) {
        action = QStringLiteral("protocol.list");
    } else if (command == QStringLiteral("protocol-use")) {
        action = QStringLiteral("protocol.select");
        if (!parser.isSet(QStringLiteral("name"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--name is required"));
        }
        params.insert(QStringLiteral("name"), parser.value(QStringLiteral("name")));
        params.insert(QStringLiteral("enabled"), !parser.isSet(QStringLiteral("disable")));
    } else if (command == QStringLiteral("protocol-values")) {
        action = QStringLiteral("protocol.values");
        if (parser.isSet(QStringLiteral("name"))) {
            params.insert(QStringLiteral("name"), parser.value(QStringLiteral("name")));
        }
    } else if (command == QStringLiteral("plot")) {
        action = QStringLiteral("plot.open");
        params.insert(QStringLiteral("protocol"), parser.value(QStringLiteral("plot-protocol")));
        params.insert(QStringLiteral("fields"),
                      QJsonArray::fromStringList(parser.values(QStringLiteral("plot-field"))));
        params.insert(QStringLiteral("binarySource"), parser.value(QStringLiteral("binary-source")));
        QJsonArray binaryFields;
        for (const QString &fieldJson : parser.values(QStringLiteral("binary-field"))) {
            QJsonParseError fieldError;
            const QJsonDocument fieldDocument = QJsonDocument::fromJson(fieldJson.toUtf8(), &fieldError);
            if (fieldError.error != QJsonParseError::NoError || !fieldDocument.isObject()) {
                return printCliError(
                    QStringLiteral("INVALID_ARGUMENT"),
                    QStringLiteral("--binary-field must be a JSON object: %1").arg(fieldError.errorString()));
            }
            binaryFields.append(fieldDocument.object());
        }
        params.insert(QStringLiteral("binaryFields"), binaryFields);
        params.insert(QStringLiteral("clear"), parser.isSet(QStringLiteral("clear")));
    } else if (command == QStringLiteral("plot-stats")) {
        action = QStringLiteral("plot.stats");
    } else if (command == QStringLiteral("set-lines")) {
        action = QStringLiteral("serial.set_lines");
        if (parser.isSet(QStringLiteral("set-dtr"))) {
            bool ok = false;
            const bool val = parseBoolOption(parser.value(QStringLiteral("set-dtr")), &ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--set-dtr must be true or false"));
            }
            params.insert(QStringLiteral("dtr"), val);
        } else if (parser.isSet(QStringLiteral("dtr"))) {
            params.insert(QStringLiteral("dtr"), true);
        }
        if (parser.isSet(QStringLiteral("set-rts"))) {
            bool ok = false;
            const bool val = parseBoolOption(parser.value(QStringLiteral("set-rts")), &ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--set-rts must be true or false"));
            }
            params.insert(QStringLiteral("rts"), val);
        } else if (parser.isSet(QStringLiteral("rts"))) {
            params.insert(QStringLiteral("rts"), true);
        }
        if (!params.contains(QStringLiteral("dtr")) && !params.contains(QStringLiteral("rts"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("At least one of --set-dtr/--dtr or --set-rts/--rts is required"));
        }
        bool pulseOk = false;
        const int pulseMs = parser.value(QStringLiteral("pulse-ms")).toInt(&pulseOk);
        if (!pulseOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--pulse-ms must be an integer"));
        }
        params.insert(QStringLiteral("pulseMs"), pulseMs);
    } else if (command == QStringLiteral("clear-records")) {
        action = QStringLiteral("serial.clear");
    } else if (command == QStringLiteral("macro-run")) {
        action = QStringLiteral("macro.run");
        bool loopsOk = false;
        const int loops = parser.value(QStringLiteral("loops")).toInt(&loopsOk);
        if (!loopsOk) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--loops must be an integer"));
        }
        params.insert(QStringLiteral("loops"), loops);
    } else if (command == QStringLiteral("virtual-faults")) {
        action = QStringLiteral("virtual.faults");
        params.remove(QStringLiteral("session"));
        if (parser.isSet(QStringLiteral("enable-pair"))) {
            bool ok = false;
            const bool val = parseBoolOption(parser.value(QStringLiteral("enable-pair")), &ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--enable-pair must be true or false"));
            }
            params.insert(QStringLiteral("enablePair"), val);
        }
        if (parser.isSet(QStringLiteral("fragment-max-bytes"))) {
            bool ok = false;
            const int val = parser.value(QStringLiteral("fragment-max-bytes")).toInt(&ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--fragment-max-bytes must be an integer"));
            }
            params.insert(QStringLiteral("fragmentMaxBytes"), val);
        }
        if (parser.isSet(QStringLiteral("delay-ms"))) {
            bool ok = false;
            const int val = parser.value(QStringLiteral("delay-ms")).toInt(&ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--delay-ms must be an integer"));
            }
            params.insert(QStringLiteral("delayMs"), val);
        }
        if (parser.isSet(QStringLiteral("coalesce-writes"))) {
            bool ok = false;
            const bool val = parseBoolOption(parser.value(QStringLiteral("coalesce-writes")), &ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--coalesce-writes must be true or false"));
            }
            params.insert(QStringLiteral("coalesceWrites"), val);
        }
        if (parser.isSet(QStringLiteral("corrupt-every-nth"))) {
            bool ok = false;
            const int val = parser.value(QStringLiteral("corrupt-every-nth")).toInt(&ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("--corrupt-every-nth must be an integer"));
            }
            params.insert(QStringLiteral("corruptEveryNthChunk"), val);
        }
        if (parser.isSet(QStringLiteral("reset"))) {
            params.insert(QStringLiteral("reset"), true);
        }
    } else if (command == QStringLiteral("trigger-arm")) {
        action = QStringLiteral("trigger.configure");
        params.insert(QStringLiteral("armed"), !parser.isSet(QStringLiteral("disarm")));
        params.insert(QStringLiteral("mode"), parser.isSet(QStringLiteral("mode"))
                                                  ? parser.value(QStringLiteral("mode"))
                                                  : QStringLiteral("protocol_error"));
        if (parser.isSet(QStringLiteral("pattern"))) {
            params.insert(QStringLiteral("pattern"), parser.value(QStringLiteral("pattern")));
        }
        if (parser.isSet(QStringLiteral("case-sensitive"))) {
            params.insert(QStringLiteral("caseSensitive"), true);
        }
        if (parser.isSet(QStringLiteral("field"))) {
            params.insert(QStringLiteral("field"), parser.value(QStringLiteral("field")));
        }
        if (parser.isSet(QStringLiteral("min"))) {
            bool ok = false;
            const double val = parser.value(QStringLiteral("min")).toDouble(&ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--min must be a number"));
            }
            params.insert(QStringLiteral("minValue"), val);
        }
        if (parser.isSet(QStringLiteral("max"))) {
            bool ok = false;
            const double val = parser.value(QStringLiteral("max")).toDouble(&ok);
            if (!ok) {
                return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--max must be a number"));
            }
            params.insert(QStringLiteral("maxValue"), val);
        }
        bool idleOk = false;
        bool preOk = false;
        bool postOk = false;
        const int idleMs = parser.value(QStringLiteral("idle-timeout-ms")).toInt(&idleOk);
        const int preMs = parser.value(QStringLiteral("pre-window-ms")).toInt(&preOk);
        const int postMs = parser.value(QStringLiteral("post-window-ms")).toInt(&postOk);
        if (!idleOk || !preOk || !postOk) {
            return printCliError(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("--idle-timeout-ms, --pre-window-ms, and --post-window-ms must be integers"));
        }
        params.insert(QStringLiteral("idleTimeoutMs"), idleMs);
        params.insert(QStringLiteral("preWindowMs"), preMs);
        params.insert(QStringLiteral("postWindowMs"), postMs);
        params.insert(QStringLiteral("singleShot"), !parser.isSet(QStringLiteral("continuous")));
        params.insert(QStringLiteral("autoFreeze"), !parser.isSet(QStringLiteral("no-freeze")));
        params.insert(QStringLiteral("autoSaveSnapshot"), !parser.isSet(QStringLiteral("no-save-snapshot")));
        if (parser.isSet(QStringLiteral("snapshot-dir"))) {
            params.insert(QStringLiteral("snapshotDir"), parser.value(QStringLiteral("snapshot-dir")));
        }
    } else if (command == QStringLiteral("trigger-status")) {
        action = QStringLiteral("trigger.status");
    } else if (command == QStringLiteral("capture-save")) {
        action = QStringLiteral("capture.save");
        if (!parser.isSet(QStringLiteral("path"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--path is required"));
        }
        params.insert(QStringLiteral("path"), parser.value(QStringLiteral("path")));
    } else if (command == QStringLiteral("capture-load")) {
        action = QStringLiteral("capture.load");
        if (!parser.isSet(QStringLiteral("path"))) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--path is required"));
        }
        params.insert(QStringLiteral("path"), parser.value(QStringLiteral("path")));
        params.insert(QStringLiteral("instantReplay"), !parser.isSet(QStringLiteral("paused")));
    } else if (command == QStringLiteral("call")) {
        if (positional.size() < 2) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("The call action is required"));
        }
        action = positional.at(1);
        QJsonParseError parseError;
        const QJsonDocument document =
            QJsonDocument::fromJson(parser.value(QStringLiteral("params")).toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            return printCliError(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("--params must be a JSON object: %1").arg(parseError.errorString()));
        }
        params = document.object();
        insertSession(&params, parser);
    } else {
        return printCliError(QStringLiteral("UNKNOWN_COMMAND"), QStringLiteral("Unknown command: %1").arg(command));
    }

    bool timeoutOk = false;
    int timeoutMs = parser.value(QStringLiteral("timeout")).toInt(&timeoutOk);
    if (!timeoutOk) {
        return printCliError(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("--timeout must be an integer"));
    }
    if (command == QStringLiteral("wait-for")) {
        const int waitFloor = qBound(5000, params.value(QStringLiteral("timeoutMs")).toInt(5000) + 3000, 65000);
        timeoutMs = qMax(timeoutMs, waitFloor);
    } else if (command == QStringLiteral("set-lines")) {
        const int pulseFloor = qBound(5000, params.value(QStringLiteral("pulseMs")).toInt(0) + 3000, 10000);
        timeoutMs = qMax(timeoutMs, pulseFloor);
    } else if (command == QStringLiteral("macro-run") && !parser.isSet(QStringLiteral("timeout"))) {
        timeoutMs = 120000;
    }

    const AppControl::ClientReply reply = AppControl::LocalControlClient::call(action, params, timeoutMs);
    if (!reply.transportOk) {
        return printCliError(QStringLiteral("APP_UNAVAILABLE"), reply.errorMessage);
    }
    QTextStream(stdout) << QJsonDocument(reply.response).toJson(QJsonDocument::Compact) << Qt::endl;
    return reply.response.value(QStringLiteral("ok")).toBool(false) ? 0 : 4;
}
