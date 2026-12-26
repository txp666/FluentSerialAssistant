#include "app/view/workbench/workbench_page_internal.h"

#include "app/view/quick_plot_window.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QHash>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTimer>

#include <cmath>
#include <memory>
#include <utility>

using namespace WorkbenchPagePrivate;

namespace {

void selectComboData(FluentQt::ComboBox *combo, int value)
{
    if (!combo) {
        return;
    }
    const int index = combo->findData(value);
    if (index >= 0) {
        combo->setCurrentIndex(index);
    }
}

bool addressMatches(const QString &actual, const QString &expected)
{
    const QString target = expected.trimmed();
    if (target.isEmpty()) {
        return true;
    }
    if (actual.compare(target, Qt::CaseInsensitive) == 0) {
        return true;
    }
    QString compactActual = actual;
    compactActual.remove(QLatin1Char(' '));
    QString compactTarget = target;
    compactTarget.remove(QLatin1Char(' '));
    return compactActual.compare(compactTarget, Qt::CaseInsensitive) == 0;
}

bool extractFrameFields(const AppProtocol::ProtocolTemplate &tpl, const AppProtocol::DecodedFrame &decoded,
                        QString *addressOut, AppPlot::PlotSample *valuesOut)
{
    if (tpl.format == AppProtocol::FrameFormat::Text) {
        const QString address = AppProtocol::extractTextAddress(decoded.bytes, tpl);
        if (tpl.textAddressColumn >= 0 && address.isEmpty()) {
            return false;
        }
        *addressOut = address;
        *valuesOut = AppProtocol::extractTextFieldSamples(tpl, decoded.parsed.payload);
        return true;
    }

    if (tpl.addressSize > 0 && tpl.addressOffset > decoded.bytes.size() - tpl.addressSize) {
        return false;
    }
    *addressOut = tpl.addressSize > 0 ? bytesToHex(decoded.bytes.mid(tpl.addressOffset, tpl.addressSize)) : QString();
    const auto samples =
        AppPlot::extractSamples(AppProtocol::payloadParserConfig(tpl), {}, decoded.bytes, decoded.parsed.payload);
    *valuesOut = samples.isEmpty() ? AppPlot::PlotSample() : samples.first();
    return true;
}

QString unescapeTextToken(const QString &raw)
{
    QString out;
    out.reserve(raw.size());
    for (qsizetype i = 0; i < raw.size(); ++i) {
        if (raw.at(i) == QLatin1Char('\\') && i + 1 < raw.size()) {
            const QChar next = raw.at(i + 1);
            if (next == QLatin1Char('n')) {
                out.append(QLatin1Char('\n'));
                ++i;
                continue;
            }
            if (next == QLatin1Char('r')) {
                out.append(QLatin1Char('\r'));
                ++i;
                continue;
            }
            if (next == QLatin1Char('t')) {
                out.append(QLatin1Char('\t'));
                ++i;
                continue;
            }
        }
        out.append(raw.at(i));
    }
    return out;
}

} // namespace

AppControl::SessionStatus WorkbenchPage::controlStatus() const
{
    AppControl::SessionStatus status;
    status.id = objectName();
    status.connected = m_serial.isOpen();
    status.serialConfig = currentSerialConfig();
    status.receivedBytes = m_rxCount;
    status.transmittedBytes = m_txCount;
    status.recordCount = m_records.size();
    status.firstRecordId = m_firstRecordIndex;
    status.nextRecordId = m_firstRecordIndex + m_records.size();
    status.protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();
    if (m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0) {
        status.protocolName = m_protocolTemplateCombo->currentText();
    }
    return status;
}

bool WorkbenchPage::controlConnect(const SerialPortConfig &config, QString *error)
{
    if (error) {
        error->clear();
    }
    if (config.portName.trimmed().isEmpty()) {
        if (error) {
            *error = QStringLiteral("Port name is required");
        }
        return false;
    }
    if (config.baudRate <= 0) {
        if (error) {
            *error = QStringLiteral("Baud rate must be greater than zero");
        }
        return false;
    }

    if (m_serial.isOpen()) {
        m_manualDisconnect = true;
        m_reconnectTimer.stop();
        m_serial.closePort();
    }

    refreshPorts();
    int portIndex = m_portCombo ? m_portCombo->findData(config.portName) : -1;
    if (m_portCombo && portIndex < 0) {
        m_portCombo->addItem(config.portName, QIcon(), config.portName);
        portIndex = m_portCombo->count() - 1;
    }
    if (m_portCombo && portIndex >= 0) {
        m_portCombo->setCurrentIndex(portIndex);
    }
    if (m_baudCombo) {
        m_baudCombo->setCurrentText(QString::number(config.baudRate));
    }
    if (m_dataBitsCombo) {
        m_dataBitsCombo->setCurrentText(QString::number(static_cast<int>(config.dataBits)));
    }
    selectComboData(m_parityCombo, static_cast<int>(config.parity));
    selectComboData(m_stopBitsCombo, static_cast<int>(config.stopBits));
    selectComboData(m_flowControlCombo, static_cast<int>(config.flowControl));
    if (m_rtsCheck) {
        m_rtsCheck->setChecked(config.requestToSend);
    }
    if (m_dtrCheck) {
        m_dtrCheck->setChecked(config.dataTerminalReady);
    }

    m_manualDisconnect = false;
    m_lastConfig = config;
    if (!m_serial.openPort(config)) {
        if (error) {
            *error = m_serial.errorString();
        }
        return false;
    }
    return true;
}

void WorkbenchPage::controlDisconnect()
{
    m_manualDisconnect = true;
    m_reconnectTimer.stop();
    m_serial.closePort();
}

bool WorkbenchPage::controlSendBytes(const QByteArray &data, const QString &source, QString *error)
{
    if (error) {
        error->clear();
    }
    if (data.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Payload is empty");
        }
        return false;
    }
    if (!m_serial.isOpen()) {
        if (error) {
            *error = QStringLiteral("Serial port is not connected");
        }
        return false;
    }
    if (rejectIfFileSendActive(QString(), error)) {
        return false;
    }
    if (!m_serial.writeData(data, error)) {
        return false;
    }
    appendRecord(RecordDirection::Tx, data, true, source);
    return true;
}

QList<AppControl::RecordSnapshot> WorkbenchPage::controlRecords(int limit, const QString &direction) const
{
    QList<AppControl::RecordSnapshot> snapshots;
    const int boundedLimit = qBound(1, limit, 1000);
    const bool protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked() &&
                                 m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0;
    const AppProtocol::ProtocolTemplate protocol =
        protocolEnabled ? selectedProtocolTemplate() : AppProtocol::ProtocolTemplate();

    for (int index = m_records.size() - 1; index >= 0 && snapshots.size() < boundedLimit; --index) {
        const SessionRecord &record = m_records.at(index);
        const QString recordDirection =
            record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx");
        if (direction != QStringLiteral("all") && direction != recordDirection) {
            continue;
        }

        AppControl::RecordSnapshot snapshot;
        snapshot.id = m_firstRecordIndex + index;
        snapshot.timestamp = record.timestamp;
        snapshot.direction = recordDirection;
        snapshot.source = record.sourceLabel;
        snapshot.bytes = record.bytes;
        snapshot.text = record.displayText;
        if (protocolEnabled && record.direction == RecordDirection::Rx) {
            snapshot.hasProtocolResult = true;
            snapshot.protocolResult = AppProtocol::parseFrame(record.bytes, protocol);
        }
        snapshots.prepend(snapshot);
    }
    return snapshots;
}

AppControl::ReadSinceResult WorkbenchPage::controlReadSince(qint64 afterRecordId, int limit, qint64 maxBytes,
                                                            const QString &direction) const
{
    AppControl::ReadSinceResult result;
    const int boundedLimit = qBound(1, limit, 1000);
    const qint64 boundedMaxBytes = qBound(qint64(1024), maxBytes, qint64(524288));
    result.firstRecordId = m_firstRecordIndex;
    result.nextRecordId = m_firstRecordIndex + m_records.size();
    result.droppedBeforeCursor = (afterRecordId >= 0 && afterRecordId + 1 < m_firstRecordIndex);

    const bool protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked() &&
                                 m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0;
    const AppProtocol::ProtocolTemplate protocol =
        protocolEnabled ? selectedProtocolTemplate() : AppProtocol::ProtocolTemplate();

    const qint64 startRecordId = afterRecordId < 0 ? m_firstRecordIndex : qMax(m_firstRecordIndex, afterRecordId + 1);
    const int startIndex = static_cast<int>(startRecordId - m_firstRecordIndex);

    qint64 accumulatedBytes = 0;
    for (int index = startIndex; index < m_records.size(); ++index) {
        const SessionRecord &record = m_records.at(index);
        const QString recordDirection =
            record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx");
        if (direction != QStringLiteral("all") && direction != recordDirection) {
            continue;
        }

        const qint64 byteCost = record.bytes.size();
        if (result.records.size() >= boundedLimit ||
            (!result.records.isEmpty() && accumulatedBytes + byteCost > boundedMaxBytes)) {
            result.hasMore = true;
            break;
        }
        accumulatedBytes += byteCost;

        AppControl::RecordSnapshot snapshot;
        snapshot.id = m_firstRecordIndex + index;
        snapshot.timestamp = record.timestamp;
        snapshot.direction = recordDirection;
        snapshot.source = record.sourceLabel;
        snapshot.bytes = record.bytes;
        snapshot.text = record.displayText;
        if (protocolEnabled && record.direction == RecordDirection::Rx) {
            snapshot.hasProtocolResult = true;
            snapshot.protocolResult = AppProtocol::parseFrame(record.bytes, protocol);
        }
        result.records.append(snapshot);
    }
    return result;
}

void WorkbenchPage::controlWaitFor(const AppControl::WaitForRequest &request,
                                   std::function<void(const AppControl::WaitForResult &)> callback)
{
    const auto failImmediately = [&callback](const QString &code, const QString &message) {
        AppControl::WaitForResult result;
        result.ok = false;
        result.errorCode = code;
        result.errorMessage = message;
        if (callback) {
            callback(result);
        }
    };

    const QString mode = request.mode.trimmed().toLower();
    if (mode != QStringLiteral("text") && mode != QStringLiteral("hex") && mode != QStringLiteral("regex") &&
        mode != QStringLiteral("protocol_field")) {
        failImmediately(QStringLiteral("INVALID_PARAMS"),
                        QStringLiteral("mode must be text, hex, regex, or protocol_field"));
        return;
    }

    const QString direction = request.direction.trimmed().toLower();
    if (direction != QStringLiteral("all") && direction != QStringLiteral("rx") && direction != QStringLiteral("tx")) {
        failImmediately(QStringLiteral("INVALID_PARAMS"), QStringLiteral("direction must be all, rx, or tx"));
        return;
    }

    QByteArray hexNeedle;
    QRegularExpression regex;
    AppProtocol::ProtocolTemplate protocolTemplate;
    if (mode == QStringLiteral("text")) {
        if (request.pattern.isEmpty()) {
            failImmediately(QStringLiteral("INVALID_PARAMS"), QStringLiteral("pattern is required for text mode"));
            return;
        }
    } else if (mode == QStringLiteral("hex")) {
        const HexParseResult parsed = parseHexPayload(request.pattern);
        if (!parsed.ok || parsed.bytes.isEmpty()) {
            failImmediately(QStringLiteral("INVALID_PARAMS"), parsed.errorMessage.isEmpty()
                                                                  ? QStringLiteral("Invalid HEX pattern")
                                                                  : parsed.errorMessage);
            return;
        }
        hexNeedle = parsed.bytes;
    } else if (mode == QStringLiteral("regex")) {
        if (request.pattern.isEmpty()) {
            failImmediately(QStringLiteral("INVALID_PARAMS"), QStringLiteral("pattern is required for regex mode"));
            return;
        }
        regex = QRegularExpression(request.pattern);
        if (!regex.isValid()) {
            failImmediately(QStringLiteral("INVALID_PARAMS"),
                            QStringLiteral("Invalid regex pattern: %1").arg(regex.errorString()));
            return;
        }
    } else if (mode == QStringLiteral("protocol_field")) {
        if (request.field.trimmed().isEmpty()) {
            failImmediately(QStringLiteral("INVALID_PARAMS"),
                            QStringLiteral("field is required for protocol_field mode"));
            return;
        }
        if (request.minValue.has_value() && request.maxValue.has_value() && *request.minValue > *request.maxValue) {
            failImmediately(QStringLiteral("INVALID_PARAMS"), QStringLiteral("minValue cannot exceed maxValue"));
            return;
        }
        if (!m_protocolEnabledCheck || !m_protocolEnabledCheck->isChecked() || !m_protocolTemplateCombo ||
            m_protocolTemplateCombo->currentIndex() < 0) {
            failImmediately(QStringLiteral("PROTOCOL_NOT_ENABLED"),
                            QStringLiteral("protocol_field wait requires an enabled protocol template"));
            return;
        }
        protocolTemplate = selectedProtocolTemplate();
    }

    struct WaitState
    {
        AppControl::WaitForRequest request;
        QString mode;
        QString direction;
        QByteArray hexNeedle;
        QRegularExpression regex;
        AppProtocol::ProtocolTemplate protocolTemplate;
        QByteArray protocolStreamBuffer;
        qint64 lastScannedId = -1;
        int timeoutMs = 5000;
        QElapsedTimer clock;
        std::function<void(const AppControl::WaitForResult &)> callback;
        bool completed = false;
    };

    auto state = std::make_shared<WaitState>();
    state->request = request;
    state->mode = mode;
    state->direction = direction;
    state->hexNeedle = hexNeedle;
    state->regex = regex;
    state->protocolTemplate = protocolTemplate;
    state->lastScannedId =
        request.afterRecordId >= 0 ? request.afterRecordId : (m_firstRecordIndex + m_records.size() - 1);
    state->timeoutMs = qBound(50, request.timeoutMs, 60000);
    state->callback = std::move(callback);
    state->clock.start();

    QPointer<WorkbenchPage> safePage(this);
    auto *timer = new QTimer(this);
    timer->setInterval(10);

    const auto finish = [state, timer](const AppControl::WaitForResult &result) {
        if (state->completed) {
            return;
        }
        state->completed = true;
        if (timer) {
            timer->stop();
            timer->deleteLater();
        }
        auto cb = std::exchange(state->callback, nullptr);
        if (cb) {
            cb(result);
        }
    };

    const auto scan = [safePage, state, finish]() -> bool {
        if (!safePage || state->completed) {
            return true;
        }
        const qint64 nextId = safePage->m_firstRecordIndex + safePage->m_records.size();
        const qint64 startId = qMax(safePage->m_firstRecordIndex, state->lastScannedId + 1);
        const int startIndex = static_cast<int>(startId - safePage->m_firstRecordIndex);
        const bool protocolEnabled =
            safePage->m_protocolEnabledCheck && safePage->m_protocolEnabledCheck->isChecked() &&
            safePage->m_protocolTemplateCombo && safePage->m_protocolTemplateCombo->currentIndex() >= 0;
        const AppProtocol::ProtocolTemplate activeProtocol =
            protocolEnabled ? safePage->selectedProtocolTemplate() : AppProtocol::ProtocolTemplate();

        for (int index = startIndex; index < safePage->m_records.size(); ++index) {
            const qint64 recordId = safePage->m_firstRecordIndex + index;
            state->lastScannedId = recordId;
            const SessionRecord &record = safePage->m_records.at(index);
            const QString recordDirection =
                record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx");
            if (state->direction != QStringLiteral("all") && state->direction != recordDirection) {
                continue;
            }

            bool matched = false;
            std::optional<double> matchedFieldValue;
            AppProtocol::ParseResult matchedProtocolResult;
            bool hasMatchedProtocolResult = false;

            if (state->mode == QStringLiteral("text")) {
                matched = record.displayText.contains(state->request.pattern);
            } else if (state->mode == QStringLiteral("hex")) {
                matched = record.bytes.contains(state->hexNeedle);
            } else if (state->mode == QStringLiteral("regex")) {
                matched = state->regex.match(record.displayText).hasMatch();
            } else if (state->mode == QStringLiteral("protocol_field")) {
                if (record.direction != RecordDirection::Rx) {
                    continue;
                }
                const QList<AppProtocol::DecodedFrame> frames = AppProtocol::takeFrames(
                    state->protocolStreamBuffer, record.bytes, state->protocolTemplate, record.receivedAsStream);
                for (const AppProtocol::DecodedFrame &frame : frames) {
                    QString address;
                    AppPlot::PlotSample values;
                    if (!extractFrameFields(state->protocolTemplate, frame, &address, &values)) {
                        continue;
                    }
                    if (!addressMatches(address, state->request.address)) {
                        continue;
                    }
                    for (const AppPlot::PlotValue &value : values) {
                        if (value.name.compare(state->request.field.trimmed(), Qt::CaseInsensitive) != 0) {
                            continue;
                        }
                        if (state->request.minValue.has_value() && value.value < *state->request.minValue) {
                            continue;
                        }
                        if (state->request.maxValue.has_value() && value.value > *state->request.maxValue) {
                            continue;
                        }
                        matched = true;
                        matchedFieldValue = value.value;
                        matchedProtocolResult = frame.parsed;
                        hasMatchedProtocolResult = true;
                        break;
                    }
                    if (matched) {
                        break;
                    }
                }
            }

            if (matched) {
                AppControl::WaitForResult result;
                result.ok = true;
                result.matched = true;
                result.timedOut = false;
                result.elapsedMs = static_cast<int>(state->clock.elapsed());
                result.nextRecordId = safePage->m_firstRecordIndex + safePage->m_records.size();
                result.hasRecord = true;
                result.record.id = recordId;
                result.record.timestamp = record.timestamp;
                result.record.direction = recordDirection;
                result.record.source = record.sourceLabel;
                result.record.bytes = record.bytes;
                result.record.text = record.displayText;
                if (hasMatchedProtocolResult) {
                    result.record.hasProtocolResult = true;
                    result.record.protocolResult = matchedProtocolResult;
                } else if (protocolEnabled && record.direction == RecordDirection::Rx) {
                    result.record.hasProtocolResult = true;
                    result.record.protocolResult = AppProtocol::parseFrame(record.bytes, activeProtocol);
                }
                result.fieldValue = matchedFieldValue;
                finish(result);
                return true;
            }
        }

        if (state->clock.elapsed() >= state->timeoutMs) {
            AppControl::WaitForResult result;
            result.ok = true;
            result.matched = false;
            result.timedOut = true;
            result.elapsedMs = static_cast<int>(state->clock.elapsed());
            result.nextRecordId = nextId;
            finish(result);
            return true;
        }
        return false;
    };

    connect(timer, &QObject::destroyed, [state]() {
        if (state->completed) {
            return;
        }
        state->completed = true;
        AppControl::WaitForResult cancelled;
        cancelled.ok = false;
        cancelled.errorCode = QStringLiteral("SESSION_CLOSED");
        cancelled.errorMessage = QStringLiteral("Session was closed while waiting");
        auto cb = std::exchange(state->callback, nullptr);
        if (cb) {
            cb(cancelled);
        }
    });

    if (scan()) {
        return;
    }

    connect(timer, &QTimer::timeout, timer, [scan]() { scan(); });
    timer->start();
}

QList<AppControl::ProtocolSnapshot> WorkbenchPage::controlProtocols() const
{
    QList<AppControl::ProtocolSnapshot> snapshots;
    snapshots.reserve(m_protocolTemplates.size());
    const int selectedIndex = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
    const bool enabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();
    for (int index = 0; index < m_protocolTemplates.size(); ++index) {
        AppControl::ProtocolSnapshot snapshot;
        snapshot.definition = m_protocolTemplates.at(index);
        snapshot.selected = index == selectedIndex;
        snapshot.enabled = snapshot.selected && enabled;
        snapshots.append(snapshot);
    }
    return snapshots;
}

bool WorkbenchPage::controlSelectProtocol(const QString &name, bool enabled, QString *error)
{
    if (error) {
        error->clear();
    }
    int selectedIndex = -1;
    for (int index = 0; index < m_protocolTemplates.size(); ++index) {
        if (m_protocolTemplates.at(index).name.compare(name.trimmed(), Qt::CaseInsensitive) == 0) {
            selectedIndex = index;
            break;
        }
    }
    if (selectedIndex < 0) {
        if (error) {
            *error = QStringLiteral("Protocol template was not found: %1").arg(name);
        }
        return false;
    }

    if (m_protocolTemplateCombo) {
        m_protocolTemplateCombo->setCurrentIndex(selectedIndex);
    }
    applyProtocolTemplate(selectedIndex);
    if (m_protocolEnabledCheck) {
        m_protocolEnabledCheck->setChecked(enabled);
    }
    saveProtocolTemplates();
    return true;
}

AppControl::ProtocolValuesSnapshot WorkbenchPage::controlProtocolValues(const QString &templateName,
                                                                        QString *error) const
{
    if (error) {
        error->clear();
    }
    AppControl::ProtocolValuesSnapshot snapshot;

    int targetIndex = -1;
    const QString trimmedName = templateName.trimmed();
    if (trimmedName.isEmpty()) {
        targetIndex = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
        if (targetIndex < 0 || targetIndex >= m_protocolTemplates.size()) {
            if (error) {
                *error = QStringLiteral("No protocol template is selected");
            }
            return snapshot;
        }
    } else {
        for (int index = 0; index < m_protocolTemplates.size(); ++index) {
            if (m_protocolTemplates.at(index).name.compare(trimmedName, Qt::CaseInsensitive) == 0) {
                targetIndex = index;
                break;
            }
        }
        if (targetIndex < 0) {
            if (error) {
                *error = QStringLiteral("Protocol template was not found: %1").arg(trimmedName);
            }
            return snapshot;
        }
    }

    const AppProtocol::ProtocolTemplate &tpl = m_protocolTemplates.at(targetIndex);
    const int selectedIndex = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
    const bool isActiveSelected = (targetIndex == selectedIndex);
    snapshot.ok = true;
    snapshot.templateName = tpl.name;
    snapshot.format = AppProtocol::frameFormatKey(tpl.format);
    snapshot.enabled = isActiveSelected && m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();

    QHash<QString, int> deviceIndexByAddress;
    const auto recordDecodedFrame = [&](const QDateTime &timestamp, const AppProtocol::DecodedFrame &decoded) {
        QString address;
        AppPlot::PlotSample values;
        if (!extractFrameFields(tpl, decoded, &address, &values)) {
            return;
        }
        auto it = deviceIndexByAddress.constFind(address);
        int devIdx = -1;
        if (it == deviceIndexByAddress.cend()) {
            devIdx = snapshot.devices.size();
            AppControl::ProtocolDeviceValues dev;
            dev.address = address;
            snapshot.devices.append(dev);
            deviceIndexByAddress.insert(address, devIdx);
        } else {
            devIdx = it.value();
        }
        AppControl::ProtocolDeviceValues &dev = snapshot.devices[devIdx];
        dev.updatedAt = timestamp;
        for (const AppPlot::PlotValue &value : values) {
            if (std::isfinite(value.value)) {
                dev.fields.insert(value.name, value.value);
            }
        }
    };

    qint64 scannedValid = 0;
    qint64 scannedError = 0;
    QByteArray streamBuffer;
    const bool binaryDelimited =
        tpl.format == AppProtocol::FrameFormat::Binary && (tpl.lengthSize > 0 || tpl.payloadLength > 0);
    const QString textTerminator =
        tpl.format == AppProtocol::FrameFormat::Text ? unescapeTextToken(tpl.textTerminator) : QString();
    const QByteArray textPrefixBytes =
        tpl.format == AppProtocol::FrameFormat::Text ? tpl.textPrefix.toUtf8() : QByteArray();
    const QByteArray textTermBytes = textTerminator.toUtf8();

    for (const SessionRecord &record : m_records) {
        if (record.direction != RecordDirection::Rx || record.bytes.isEmpty()) {
            continue;
        }

        if (tpl.format == AppProtocol::FrameFormat::Binary) {
            if (record.receivedAsStream && binaryDelimited) {
                streamBuffer.append(record.bytes);
                if (streamBuffer.size() > 65536 * 2) {
                    streamBuffer = streamBuffer.right(65536);
                }
                while (!streamBuffer.isEmpty()) {
                    if (!tpl.header.isEmpty()) {
                        const qsizetype headerPos = streamBuffer.indexOf(tpl.header);
                        if (headerPos < 0) {
                            const int keep = qMax(0, static_cast<int>(tpl.header.size()) - 1);
                            streamBuffer = keep > 0 ? streamBuffer.right(keep) : QByteArray();
                            break;
                        }
                        if (headerPos > 0) {
                            streamBuffer.remove(0, headerPos);
                        }
                    }
                    const qint64 prefix = qMax<qint64>(tpl.header.size(), qint64(tpl.lengthOffset) + tpl.lengthSize);
                    if (tpl.lengthSize > 0 && streamBuffer.size() < prefix) {
                        break;
                    }
                    const AppProtocol::FrameLayout layout = AppProtocol::frameLayout(streamBuffer, tpl);
                    if (layout.frameLength <= 0 || layout.frameLength > 65536) {
                        ++scannedError;
                        streamBuffer.remove(0, 1);
                        continue;
                    }
                    if (streamBuffer.size() < layout.frameLength) {
                        break;
                    }
                    const QByteArray candidate = streamBuffer.left(static_cast<int>(layout.frameLength));
                    const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(candidate, tpl);
                    if (parsed.ok && (!parsed.checksumChecked || parsed.checksumValid)) {
                        ++scannedValid;
                        recordDecodedFrame(record.timestamp, {candidate, parsed});
                        streamBuffer.remove(0, parsed.frameLength);
                    } else {
                        ++scannedError;
                        streamBuffer.remove(0, 1);
                    }
                }
            } else {
                const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(record.bytes, tpl);
                if (parsed.ok && (!parsed.checksumChecked || parsed.checksumValid)) {
                    ++scannedValid;
                    recordDecodedFrame(record.timestamp, {record.bytes.left(parsed.frameLength), parsed});
                } else {
                    ++scannedError;
                }
            }
        } else {
            if (record.receivedAsStream && !textTerminator.isEmpty()) {
                streamBuffer.append(record.bytes);
                if (streamBuffer.size() > 65536 * 2) {
                    streamBuffer = streamBuffer.right(65536);
                }
                while (!streamBuffer.isEmpty()) {
                    if (!textPrefixBytes.isEmpty()) {
                        const qsizetype prefixPos = streamBuffer.indexOf(textPrefixBytes);
                        if (prefixPos < 0) {
                            const int keep = qMax(0, static_cast<int>(textPrefixBytes.size()) - 1);
                            streamBuffer = keep > 0 ? streamBuffer.right(keep) : QByteArray();
                            break;
                        }
                        if (prefixPos > 0) {
                            streamBuffer.remove(0, prefixPos);
                        }
                    }
                    qsizetype termEnd = -1;
                    if (textTerminator == QStringLiteral("\n")) {
                        const qsizetype nlPos = streamBuffer.indexOf('\n');
                        if (nlPos >= 0) {
                            termEnd = nlPos + 1;
                        }
                    } else {
                        const qsizetype termPos = streamBuffer.indexOf(textTermBytes);
                        if (termPos >= 0) {
                            termEnd = termPos + textTermBytes.size();
                        }
                    }
                    if (termEnd < 0) {
                        break;
                    }
                    const QByteArray candidate = streamBuffer.left(termEnd);
                    const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(candidate, tpl);
                    if (parsed.ok && (!parsed.checksumChecked || parsed.checksumValid)) {
                        ++scannedValid;
                        recordDecodedFrame(record.timestamp, {candidate.left(parsed.frameLength), parsed});
                        streamBuffer.remove(0, parsed.frameLength);
                    } else {
                        ++scannedError;
                        streamBuffer.remove(0, termEnd);
                    }
                }
            } else {
                const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(record.bytes, tpl);
                if (parsed.ok && (!parsed.checksumChecked || parsed.checksumValid)) {
                    ++scannedValid;
                    recordDecodedFrame(record.timestamp, {record.bytes.left(parsed.frameLength), parsed});
                } else {
                    ++scannedError;
                }
            }
        }
    }

    if (snapshot.enabled) {
        snapshot.validFrames = qMax(scannedValid, m_protocolParsedFrameCount);
        snapshot.errorFrames = qMax(scannedError, m_protocolErrorFrameCount);
    } else {
        snapshot.validFrames = scannedValid;
        snapshot.errorFrames = scannedError;
    }
    return snapshot;
}

bool WorkbenchPage::controlShowPlot(const AppPlot::ParserConfig &config, bool clear, QString *error)
{
    if (error) {
        error->clear();
    }
    if (config.protocol == AppPlot::Protocol::Binary && config.binarySource == AppPlot::BinarySource::Payload &&
        (!m_protocolEnabledCheck || !m_protocolEnabledCheck->isChecked() || !m_protocolTemplateCombo ||
         m_protocolTemplateCombo->currentIndex() < 0)) {
        if (error) {
            *error = QStringLiteral("Binary payload plotting requires an enabled protocol template");
        }
        return false;
    }

    const auto protocolTemplate = selectedProtocolTemplate();
    const bool usesPayload =
        config.protocol == AppPlot::Protocol::Binary && config.binarySource == AppPlot::BinarySource::Payload;
    QuickPlotWindow *plotWindow = m_controlPlotWindow;
    if (!plotWindow || !plotWindow->isVisible()) {
        plotWindow = createQuickPlotWindow(config, usesPayload ? &protocolTemplate : nullptr);
        m_controlPlotWindow = plotWindow;
    } else {
        plotWindow->setProtocolTemplates(m_protocolTemplates);
        if (usesPayload) {
            plotWindow->setProtocolTemplate(protocolTemplate);
        }
    }
    if (!plotWindow || !plotWindow->configureParser(config)) {
        if (error) {
            *error = QStringLiteral("Failed to configure the plot window");
        }
        return false;
    }
    if (clear) {
        plotWindow->clearData();
    }
    if (plotWindow->isMinimized()) {
        plotWindow->showNormal();
    }
    plotWindow->raise();
    plotWindow->activateWindow();
    return true;
}

QVector<AppControl::PlotChannelStats> WorkbenchPage::controlPlotStats() const
{
    QuickPlotWindow *activePlot = m_controlPlotWindow;
    if (!activePlot) {
        activePlot = m_quickPlotWindow;
    }
    if (!activePlot) {
        for (int index = m_quickPlotWindows.size() - 1; index >= 0; --index) {
            if (m_quickPlotWindows.at(index)) {
                activePlot = m_quickPlotWindows.at(index);
                break;
            }
        }
    }
    if (activePlot) {
        const QVector<QuickPlotWindow::ChannelStatsSnapshot> liveStats = activePlot->channelStats();
        if (!liveStats.isEmpty()) {
            QVector<AppControl::PlotChannelStats> stats;
            stats.reserve(liveStats.size());
            for (const QuickPlotWindow::ChannelStatsSnapshot &snapshot : liveStats) {
                AppControl::PlotChannelStats item;
                item.name = snapshot.name;
                item.count = snapshot.count;
                item.latest = snapshot.latest;
                item.min = snapshot.min;
                item.max = snapshot.max;
                item.avg = snapshot.avg;
                item.peakToPeak = snapshot.peakToPeak;
                stats.append(item);
            }
            return stats;
        }
    }

    AppPlot::ParserConfig config = QuickPlotWindow::savedParserConfig();
    const bool hasSelectedProtocol = m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0;
    const bool protocolEnabled = hasSelectedProtocol && m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();
    const AppProtocol::ProtocolTemplate tpl =
        hasSelectedProtocol ? selectedProtocolTemplate() : AppProtocol::ProtocolTemplate();
    const bool usesPayload =
        config.protocol == AppPlot::Protocol::Binary && config.binarySource == AppPlot::BinarySource::Payload;
    if (usesPayload && hasSelectedProtocol && tpl.format == AppProtocol::FrameFormat::Binary &&
        !tpl.payloadFields.isEmpty()) {
        config.binaryFields = tpl.payloadFields;
    }

    struct ChannelAccumulator
    {
        QString name;
        qint64 count = 0;
        double latest = 0.0;
        double min = 0.0;
        double max = 0.0;
        double sum = 0.0;
    };

    QVector<ChannelAccumulator> accumulators;
    QHash<QString, int> indexByName;

    const auto ingestSample = [&](const AppPlot::PlotSample &sample) {
        for (int pos = 0; pos < sample.size(); ++pos) {
            const AppPlot::PlotValue &val = sample.at(pos);
            if (!std::isfinite(val.value)) {
                continue;
            }
            const QString chName = val.name.trimmed().isEmpty() ? QStringLiteral("CH%1").arg(pos + 1) : val.name;
            auto it = indexByName.constFind(chName);
            if (it == indexByName.cend()) {
                if (accumulators.size() >= AppPlot::MaximumChannels) {
                    continue;
                }
                ChannelAccumulator acc;
                acc.name = chName;
                acc.count = 1;
                acc.latest = val.value;
                acc.min = val.value;
                acc.max = val.value;
                acc.sum = val.value;
                indexByName.insert(chName, accumulators.size());
                accumulators.append(acc);
            } else {
                ChannelAccumulator &acc = accumulators[it.value()];
                ++acc.count;
                acc.latest = val.value;
                acc.min = qMin(acc.min, val.value);
                acc.max = qMax(acc.max, val.value);
                acc.sum += val.value;
            }
        }
    };

    QByteArray frameBuffer;
    QString textLineBuffer;

    for (const SessionRecord &record : m_records) {
        if (record.direction != RecordDirection::Rx || record.bytes.isEmpty()) {
            continue;
        }

        if (config.protocol == AppPlot::Protocol::JustFloat) {
            for (const QByteArray &rawFrame :
                 AppPlot::takeJustFloatFrames(frameBuffer, record.bytes, record.receivedAsStream)) {
                for (const AppPlot::PlotSample &sample : AppPlot::extractSamples(config, {}, rawFrame)) {
                    ingestSample(sample);
                }
            }
            continue;
        }

        if (usesPayload) {
            if (!protocolEnabled) {
                continue;
            }
            for (const AppProtocol::DecodedFrame &decoded :
                 AppProtocol::takeFrames(frameBuffer, record.bytes, tpl, record.receivedAsStream)) {
                if (tpl.format == AppProtocol::FrameFormat::Text) {
                    const QString address = AppProtocol::extractTextAddress(decoded.bytes, tpl);
                    AppPlot::PlotSample values = AppProtocol::extractTextFieldSamples(tpl, decoded.parsed.payload);
                    if (!config.fields.isEmpty()) {
                        AppPlot::PlotSample filtered;
                        for (const AppPlot::PlotValue &value : values) {
                            if (config.fields.contains(value.name, Qt::CaseInsensitive)) {
                                filtered.append(value);
                            }
                        }
                        values = filtered;
                    }
                    if (!address.isEmpty()) {
                        for (AppPlot::PlotValue &value : values) {
                            value.name = address + QStringLiteral(" / ") + value.name;
                        }
                    }
                    ingestSample(values);
                } else {
                    QString address;
                    if (tpl.addressSize > 0) {
                        if (tpl.addressOffset > decoded.bytes.size() - tpl.addressSize) {
                            continue;
                        }
                        address = bytesToHex(decoded.bytes.mid(tpl.addressOffset, tpl.addressSize));
                    }
                    auto samples = AppPlot::extractSamples(config, {}, decoded.bytes, decoded.parsed.payload);
                    for (AppPlot::PlotSample &values : samples) {
                        if (!address.isEmpty()) {
                            for (AppPlot::PlotValue &value : values) {
                                value.name = address + QStringLiteral(" / ") + value.name;
                            }
                        }
                        ingestSample(values);
                    }
                }
            }
            continue;
        }

        if (config.protocol != AppPlot::Protocol::Binary && record.receivedAsStream && config.lineBuffered) {
            constexpr qsizetype MaximumLineBufferChars = 64 * 1024;
            const QString chunk = record.bytes.isEmpty() ? record.terminalText : QString::fromUtf8(record.bytes);
            textLineBuffer.append(chunk);
            if (textLineBuffer.size() > MaximumLineBufferChars) {
                textLineBuffer = textLineBuffer.right(MaximumLineBufferChars);
            }
            qsizetype newlineIndex = textLineBuffer.indexOf(QLatin1Char('\n'));
            while (newlineIndex >= 0) {
                QString line = textLineBuffer.left(newlineIndex);
                textLineBuffer.remove(0, newlineIndex + 1);
                if (line.endsWith(QLatin1Char('\r'))) {
                    line.chop(1);
                }
                if (!line.isEmpty()) {
                    for (const AppPlot::PlotSample &sample : AppPlot::extractSamples(config, line, {})) {
                        ingestSample(sample);
                    }
                }
                newlineIndex = textLineBuffer.indexOf(QLatin1Char('\n'));
            }
            continue;
        }

        for (const AppPlot::PlotSample &sample : AppPlot::extractSamples(config, record.terminalText, record.bytes)) {
            ingestSample(sample);
        }
    }

    QVector<AppControl::PlotChannelStats> stats;
    stats.reserve(accumulators.size());
    for (const ChannelAccumulator &acc : accumulators) {
        AppControl::PlotChannelStats item;
        item.name = acc.name;
        item.count = acc.count;
        item.latest = acc.latest;
        item.min = acc.min;
        item.max = acc.max;
        item.avg = acc.count > 0 ? (acc.sum / static_cast<double>(acc.count)) : 0.0;
        item.peakToPeak = acc.max - acc.min;
        stats.append(item);
    }
    return stats;
}

void WorkbenchPage::controlSetLines(std::optional<bool> dtr, std::optional<bool> rts, int pulseMs,
                                    std::function<void(bool ok, const QString &error)> callback)
{
    if (!dtr.has_value() && !rts.has_value()) {
        if (callback) {
            callback(false, QStringLiteral("At least one of dtr or rts must be specified"));
        }
        return;
    }
    if (!m_serial.isOpen()) {
        if (callback) {
            callback(false, QStringLiteral("Serial port is not connected"));
        }
        return;
    }
    if (rts.has_value() && currentSerialConfig().flowControl == QSerialPort::HardwareControl) {
        if (callback) {
            callback(false, QStringLiteral("RTS cannot be changed when hardware flow control is active"));
        }
        return;
    }

    const auto applyLine = [this](std::optional<bool> targetDtr, std::optional<bool> targetRts, QString *error) {
        if (targetDtr.has_value()) {
            if (!m_serial.setDataTerminalReady(*targetDtr)) {
                if (error) {
                    *error = m_serial.errorString().isEmpty() ? QStringLiteral("Failed to set DTR line")
                                                              : m_serial.errorString();
                }
                return false;
            }
            m_lastConfig.dataTerminalReady = *targetDtr;
            if (m_dtrCheck) {
                const QSignalBlocker blocker(m_dtrCheck);
                m_dtrCheck->setChecked(*targetDtr);
            }
            AppSettings().setValue(QStringLiteral("serial/dtr"), *targetDtr);
        }
        if (targetRts.has_value()) {
            if (!m_serial.setRequestToSend(*targetRts)) {
                if (error) {
                    *error = m_serial.errorString().isEmpty() ? QStringLiteral("Failed to set RTS line")
                                                              : m_serial.errorString();
                }
                return false;
            }
            m_lastConfig.requestToSend = *targetRts;
            if (m_rtsCheck) {
                const QSignalBlocker blocker(m_rtsCheck);
                m_rtsCheck->setChecked(*targetRts);
            }
            AppSettings().setValue(QStringLiteral("serial/rts"), *targetRts);
        }
        return true;
    };

    const bool priorDtr = m_dtrCheck ? m_dtrCheck->isChecked() : m_lastConfig.dataTerminalReady;
    const bool priorRts = m_rtsCheck ? m_rtsCheck->isChecked() : m_lastConfig.requestToSend;

    QString applyError;
    if (!applyLine(dtr, rts, &applyError)) {
        if (dtr.has_value()) {
            QString ignored;
            applyLine(priorDtr, std::nullopt, &ignored);
        }
        if (callback) {
            callback(false, applyError);
        }
        return;
    }

    const int boundedPulse = qBound(0, pulseMs, 2000);
    if (boundedPulse <= 0) {
        if (callback) {
            callback(true, {});
        }
        return;
    }

    struct PulseState
    {
        std::function<void(bool ok, const QString &error)> callback;
        bool completed = false;
    };
    auto state = std::make_shared<PulseState>();
    state->callback = std::move(callback);

    QPointer<WorkbenchPage> safePage(this);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);

    connect(timer, &QObject::destroyed, [state]() {
        if (state->completed) {
            return;
        }
        state->completed = true;
        auto cb = std::exchange(state->callback, nullptr);
        if (cb) {
            cb(false, QStringLiteral("Session was closed during line pulse"));
        }
    });

    connect(timer, &QTimer::timeout, timer, [safePage, state, timer, dtr, rts, priorDtr, priorRts]() {
        if (state->completed) {
            return;
        }
        state->completed = true;
        timer->deleteLater();
        auto cb = std::exchange(state->callback, nullptr);
        if (!safePage || !safePage->m_serial.isOpen()) {
            if (cb) {
                cb(false, QStringLiteral("Serial port closed before pulse completed"));
            }
            return;
        }

        QString restoreError;
        bool restored = true;
        if (dtr.has_value()) {
            if (!safePage->m_serial.setDataTerminalReady(priorDtr)) {
                restored = false;
                restoreError = safePage->m_serial.errorString().isEmpty() ? QStringLiteral("Failed to restore DTR line")
                                                                          : safePage->m_serial.errorString();
            } else {
                safePage->m_lastConfig.dataTerminalReady = priorDtr;
                if (safePage->m_dtrCheck) {
                    const QSignalBlocker blocker(safePage->m_dtrCheck);
                    safePage->m_dtrCheck->setChecked(priorDtr);
                }
                AppSettings().setValue(QStringLiteral("serial/dtr"), priorDtr);
            }
        }
        if (rts.has_value()) {
            if (!safePage->m_serial.setRequestToSend(priorRts)) {
                restored = false;
                if (restoreError.isEmpty()) {
                    restoreError = safePage->m_serial.errorString().isEmpty()
                                       ? QStringLiteral("Failed to restore RTS line")
                                       : safePage->m_serial.errorString();
                }
            } else {
                safePage->m_lastConfig.requestToSend = priorRts;
                if (safePage->m_rtsCheck) {
                    const QSignalBlocker blocker(safePage->m_rtsCheck);
                    safePage->m_rtsCheck->setChecked(priorRts);
                }
                AppSettings().setValue(QStringLiteral("serial/rts"), priorRts);
            }
        }
        if (cb) {
            cb(restored, restoreError);
        }
    });

    timer->start(boundedPulse);
}

AppControl::ClearResult WorkbenchPage::controlClearRecords()
{
    AppControl::ClearResult result;
    result.clearedRecords = m_records.size();
    const qint64 nextId = m_firstRecordIndex + m_records.size();
    m_records.clear();
    m_retainedRecordBytes = 0;
    m_firstRecordIndex = nextId;
    m_terminalStartRecord = 0;
    m_dataTableNextRecordIndex = nextId;
    clearTerminal();
    resetCounters();
    if (m_dataTableWindow) {
        refreshDataTableWindow();
    }
    result.firstRecordId = m_firstRecordIndex;
    result.nextRecordId = m_firstRecordIndex + m_records.size();
    return result;
}

void WorkbenchPage::controlRunMacro(int loops, std::function<void(const AppControl::MacroRunReport &)> callback)
{
    const auto failImmediately = [&callback](const QString &code, const QString &message) {
        AppControl::MacroRunReport report;
        report.ok = false;
        report.errorCode = code;
        report.errorMessage = message;
        if (callback) {
            callback(report);
        }
    };

    if (!m_serial.isOpen()) {
        failImmediately(QStringLiteral("NOT_CONNECTED"), QStringLiteral("Serial port is not connected"));
        return;
    }
    if (m_macroRunning) {
        failImmediately(QStringLiteral("MACRO_BUSY"), QStringLiteral("A macro sequence is already running"));
        return;
    }
    if (isFileSendActive()) {
        failImmediately(QStringLiteral("FILE_SEND_ACTIVE"),
                        QStringLiteral("Cannot run macro while file send is active"));
        return;
    }
    if (m_macroSteps.isEmpty()) {
        failImmediately(QStringLiteral("MACRO_EMPTY"), QStringLiteral("No macro steps are configured"));
        return;
    }

    struct MacroWaitState
    {
        std::function<void(const AppControl::MacroRunReport &)> callback;
        QPointer<QObject> guard;
        bool completed = false;
    };
    auto state = std::make_shared<MacroWaitState>();
    state->callback = std::move(callback);
    auto *guard = new QObject(this);
    state->guard = guard;

    connect(guard, &QObject::destroyed, [state]() {
        if (state->completed) {
            return;
        }
        state->completed = true;
        AppControl::MacroRunReport cancelled;
        cancelled.ok = false;
        cancelled.errorCode = QStringLiteral("SESSION_CLOSED");
        cancelled.errorMessage = QStringLiteral("Session was closed while macro was running");
        auto cb = std::exchange(state->callback, nullptr);
        if (cb) {
            cb(cancelled);
        }
    });

    m_macroCompletionCallbacks.append([state](const AppControl::MacroRunReport &report) {
        if (state->completed) {
            return;
        }
        state->completed = true;
        if (state->guard) {
            state->guard->deleteLater();
        }
        auto cb = std::exchange(state->callback, nullptr);
        if (cb) {
            cb(report);
        }
    });

    const int boundedLoops = qBound(1, loops, 100);
    setNumberEditValue(m_macroLoopCountEdit, boundedLoops, 1, 100000);
    startMacroSequence();
}

bool WorkbenchPage::controlConfigureTrigger(bool armed, const AppTrigger::Config &config, const QString &snapshotDir,
                                            QString *error)
{
    if (error) {
        error->clear();
    }
    m_triggerSnapshotDir = snapshotDir.trimmed();
    if (!armed) {
        m_triggerConfig = config;
        applyTriggerConfigToUi(config);
        disarmAnomalyTrigger();
        return true;
    }
    return armAnomalyTrigger(config, error);
}

AppControl::TriggerStatusSnapshot WorkbenchPage::controlTriggerStatus() const
{
    AppControl::TriggerStatusSnapshot status;
    status.armed = m_triggerArmed;
    status.capturingPostWindow = m_triggerPostPending;
    status.config = (m_triggerArmed || m_triggerPostPending) ? m_triggerConfig : currentTriggerConfigFromUi();
    status.hitCount = m_triggerEvents.size();
    status.events = m_triggerEvents;
    for (int i = m_triggerEvents.size() - 1; i >= 0; --i) {
        if (!m_triggerEvents.at(i).snapshotPath.isEmpty()) {
            status.lastSnapshotPath = m_triggerEvents.at(i).snapshotPath;
            break;
        }
    }
    return status;
}

AppControl::CaptureSaveResult WorkbenchPage::controlSaveCapture(const QString &path) const
{
    AppControl::CaptureSaveResult result;
    result.path = path.trimmed();
    QString error;
    if (!saveCurrentSessionCaptureToPath(result.path, &result.recordCount, &result.bytesWritten, &error)) {
        result.ok = false;
        result.errorMessage = error;
        return result;
    }
    result.ok = true;
    return result;
}

AppControl::CaptureLoadResult WorkbenchPage::controlLoadCapture(const QString &path, bool instantReplay)
{
    AppControl::CaptureLoadResult result;
    result.path = path.trimmed();
    QString error;
    if (!loadCaptureFile(result.path, &error, instantReplay)) {
        result.ok = false;
        result.errorMessage = error;
        return result;
    }
    result.ok = true;
    result.recordCount = m_replayRecordEntryIndices.size();
    result.eventCount = qMax(0, m_replayDoc.entries.size() - m_replayRecordEntryIndices.size());
    result.replayedRecords = m_replayRecordCursor;
    result.protocolTemplateName = m_replayDoc.header.protocolTemplateName;
    result.protocolEnabled = m_replayDoc.header.protocolEnabled;
    return result;
}
