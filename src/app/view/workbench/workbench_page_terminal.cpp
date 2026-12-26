#include "app/core/app_i18n.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/workbench/workbench_page_internal.h"

#include <QtGui/QTextBlock>

#include <limits>

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

namespace {

constexpr int TerminalSoftContinuationLimit = 32768;

QVector<AppAnsi::Span> sliceSpans(const QVector<AppAnsi::Span> &spans, int from, int length)
{
    QVector<AppAnsi::Span> sliced;
    if (spans.isEmpty() || length <= 0) {
        return sliced;
    }
    const int to = from + length;
    for (const AppAnsi::Span &span : spans) {
        const int s = qMax(from, span.start);
        const int e = qMin(to, span.start + span.length);
        if (e > s) {
            AppAnsi::Span clipped = span;
            clipped.start = s - from;
            clipped.length = e - s;
            sliced.append(clipped);
        }
    }
    return sliced;
}

QVector<AppAnsi::Span> offsetSpans(QVector<AppAnsi::Span> spans, int delta)
{
    if (delta != 0) {
        for (AppAnsi::Span &span : spans) {
            span.start += delta;
        }
    }
    return spans;
}

AppAnsi::ProcessedChunk normalizeCrLfKeepingSpans(const QString &text, const QVector<AppAnsi::Span> &spans)
{
    AppAnsi::ProcessedChunk result;
    if (!text.contains(QStringLiteral("\r\n"))) {
        result.cleanText = text;
        result.spans = spans;
        return result;
    }

    const int n = static_cast<int>(text.size());
    QVector<int> newIndex(n + 1, 0);
    result.cleanText.reserve(n);
    int outPos = 0;
    for (int i = 0; i < n; ++i) {
        newIndex[i] = outPos;
        if (text.at(i) == QLatin1Char('\r') && i + 1 < n && text.at(i + 1) == QLatin1Char('\n')) {
            continue;
        }
        result.cleanText.append(text.at(i));
        ++outPos;
    }
    newIndex[n] = outPos;

    result.spans.reserve(spans.size());
    for (const AppAnsi::Span &span : spans) {
        const int s = qBound(0, span.start, n);
        const int e = qBound(s, span.start + span.length, n);
        const int ns = newIndex[s];
        const int ne = newIndex[e];
        if (ne > ns) {
            AppAnsi::Span mapped = span;
            mapped.start = ns;
            mapped.length = ne - ns;
            result.spans.append(mapped);
        }
    }
    return result;
}

void sanitizeControlCharsInPlace(QString &text, bool keepNewlines)
{
    for (QChar &ch : text) {
        if (ch == QLatin1Char('\t') || (keepNewlines && ch == QLatin1Char('\n'))) {
            continue;
        }
        if (ch.unicode() < 0x20) {
            ch = QLatin1Char('.');
        }
    }
}

bool containsLineEditControl(const QString &text)
{
    for (const QChar ch : text) {
        if (ch == QLatin1Char('\r') || ch == QLatin1Char('\b') || ch == QChar(u'\uE000') || ch == QChar(u'\uE002')) {
            return true;
        }
    }
    return false;
}

AppAnsi::ProcessedChunk applyOverwriteIfNeeded(const QString &existingText, const QVector<AppAnsi::Span> &existingSpans,
                                               const QString &segment, const QVector<AppAnsi::Span> &segmentSpans)
{
    if (containsLineEditControl(segment)) {
        return AppAnsi::applyLineOverwrite(existingText, existingSpans, segment, segmentSpans);
    }
    AppAnsi::ProcessedChunk merged;
    merged.cleanText = existingText + segment;
    merged.spans = existingSpans;
    if (!segmentSpans.isEmpty()) {
        const int baseOffset = static_cast<int>(existingText.size());
        merged.spans.reserve(existingSpans.size() + segmentSpans.size());
        for (const AppAnsi::Span &span : segmentSpans) {
            AppAnsi::Span shifted = span;
            shifted.start += baseOffset;
            merged.spans.append(shifted);
        }
    }
    return merged;
}

QTextCharFormat applyAnsiStyle(QTextCharFormat base, const AppAnsi::Style &style)
{
    if (style.foreground.isValid()) {
        base.setForeground(style.foreground);
    }
    if (style.background.isValid()) {
        base.setBackground(style.background);
    }
    if (style.bold) {
        base.setFontWeight(QFont::Bold);
    }
    if (style.italic) {
        base.setFontItalic(true);
    }
    if (style.underline) {
        base.setFontUnderline(true);
    }
    if (style.dim) {
        QColor fg = base.foreground().style() != Qt::NoBrush
                        ? base.foreground().color()
                        : (ThemeManager::instance()->effectiveTheme() == Theme::Dark ? QColor(200, 200, 200)
                                                                                     : QColor(80, 80, 80));
        fg.setAlpha(155);
        base.setForeground(fg);
    }
    return base;
}

} // namespace

SerialPortConfig WorkbenchPage::currentSerialConfig() const
{
    bool baudOk = false;
    const qint32 baud = m_baudCombo->currentText().trimmed().toInt(&baudOk);

    SerialPortConfig config;
    config.portName = m_portCombo->currentData().toString();
    config.baudRate = baudOk && baud > 0 ? baud : 115200;
    config.dataBits = dataBitsFromText(m_dataBitsCombo->currentText());
    config.parity = parityFromData(m_parityCombo->currentData());
    config.stopBits = stopBitsFromData(m_stopBitsCombo->currentData());
    config.flowControl = flowControlFromData(m_flowControlCombo->currentData());
    config.requestToSend = m_rtsCheck->isChecked();
    config.dataTerminalReady = m_dtrCheck->isChecked();
    return config;
}

QByteArray WorkbenchPage::currentPayload(bool *ok)
{
    return payloadFromText(m_sendEdit->toPlainText(),
                           m_hexSendCheck->isChecked() ? QStringLiteral("hex") : QStringLiteral("text"),
                           selectedLineEndingKey(), true, ok);
}

QByteArray WorkbenchPage::payloadFromText(const QString &payloadText, const QString &mode, const QString &lineEndingKey,
                                          bool focusEditorOnError, bool *ok)
{
    if (ok) {
        *ok = false;
    }

    QByteArray data;
    if (mode == QStringLiteral("hex")) {
        const HexParseResult result = parseHexPayload(payloadText);
        if (!result.ok) {
            if (focusEditorOnError) {
                m_sendEdit->setFocus();
            }
            showWarning(AppI18n::text("HEX 输入无效"),
                        result.errorOffset >= 0
                            ? AppI18n::text("%1，位置 %2").arg(result.errorMessage).arg(result.errorOffset + 1)
                            : result.errorMessage);
            return data;
        }
        data = result.bytes;
    } else {
        const AppTextEncoding::EncodeResult result = AppTextEncoding::encode(payloadText, sendEncodingKey());
        if (!result.ok) {
            if (focusEditorOnError) {
                m_sendEdit->setFocus();
            }
            showWarning(AppI18n::text("文本编码失败"), result.errorMessage);
            return data;
        }
        data = result.bytes;
    }

    data.append(lineEndingForKey(lineEndingKey));
    if (ok) {
        *ok = true;
    }
    return data;
}

QByteArray WorkbenchPage::selectedLineEnding() const { return lineEndingForKey(selectedLineEndingKey()); }

QByteArray WorkbenchPage::lineEndingForKey(const QString &key) const { return lineEndingBytes(key); }

QString WorkbenchPage::selectedLineEndingKey() const { return m_lineEndingCombo->currentData().toString(); }

QString WorkbenchPage::receiveEncodingKey() const
{
    return AppTextEncoding::normalizedKey(m_receiveEncodingCombo ? m_receiveEncodingCombo->currentData().toString()
                                                                 : AppTextEncoding::defaultKey());
}

QString WorkbenchPage::sendEncodingKey() const
{
    return AppTextEncoding::normalizedKey(m_sendEncodingCombo ? m_sendEncodingCombo->currentData().toString()
                                                              : AppTextEncoding::defaultKey());
}

QString WorkbenchPage::frameBreakModeKey() const
{
    const QString mode = m_frameModeCombo ? m_frameModeCombo->currentData().toString() : QStringLiteral("timeout");
    if (mode == QStringLiteral("header") || mode == QStringLiteral("tail") || mode == QStringLiteral("length")) {
        return mode;
    }
    return QStringLiteral("timeout");
}

QByteArray WorkbenchPage::frameBoundaryPattern(bool *ok) const
{
    if (ok) {
        *ok = false;
    }
    if (!m_framePatternEdit) {
        return {};
    }
    const QString patternText = m_framePatternEdit->text().trimmed();
    if (patternText.isEmpty()) {
        return {};
    }

    const HexParseResult result = parseHexPayload(patternText);
    if (!result.ok || result.bytes.isEmpty()) {
        return {};
    }
    if (ok) {
        *ok = true;
    }
    return result.bytes;
}

QString WorkbenchPage::currentDisplayMode() const
{
    return m_displayModeSegment ? m_displayModeSegment->currentItem() : QStringLiteral("text");
}

AppAnsi::Mode WorkbenchPage::currentAnsiMode() const
{
    return AppAnsi::modeFromKey(m_ansiModeCombo ? m_ansiModeCombo->currentData().toString() : QStringLiteral("color"));
}

qint64 WorkbenchPage::savedMaxRecordBytes()
{
    AppSettings settings;
    constexpr qint64 DefaultMaxBytes = 64LL * 1024 * 1024;
    constexpr qint64 MinBytes = 1024;
    constexpr qint64 MaxBytes = 1024LL * 1024 * 1024;
    if (!settings.contains(QStringLiteral("terminal/maxRecordBytes"))) {
        return DefaultMaxBytes;
    }
    bool ok = false;
    const qint64 value = settings.value(QStringLiteral("terminal/maxRecordBytes")).toLongLong(&ok);
    return ok ? qBound(MinBytes, value, MaxBytes) : DefaultMaxBytes;
}

qint64 WorkbenchPage::recordByteSize(const SessionRecord &record)
{
    return qint64(record.bytes.size()) + qint64(record.rawDecodedText.size() + record.terminalText.size() +
                                                record.displayText.size() + record.sourceLabel.size()) *
                                             qint64(sizeof(QChar));
}

void WorkbenchPage::setTerminalRecordByteLimit(qint64 bytes)
{
    m_maxRecordBytes = qBound<qint64>(1024, bytes, 1024LL * 1024 * 1024);
    trimRecords();
    if (m_terminalView) {
        const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
        trimTerminalDocument();
        updateTerminalFollowButton();
    }
}

QString WorkbenchPage::terminalSearchText() const
{
    return m_terminalSearchEdit ? m_terminalSearchEdit->text().trimmed() : QString();
}

QString WorkbenchPage::terminalDirectionFilter() const
{
    return m_terminalFilterCombo ? m_terminalFilterCombo->currentData().toString() : QStringLiteral("all");
}

bool WorkbenchPage::terminalSearchCaseSensitive() const
{
    return m_terminalSearchCaseCheck && m_terminalSearchCaseCheck->isChecked();
}

bool WorkbenchPage::terminalSearchRegexEnabled() const
{
    return m_terminalSearchRegexCheck && m_terminalSearchRegexCheck->isChecked();
}

WorkbenchPage::TerminalSearchQuery WorkbenchPage::terminalSearchQuery() const
{
    TerminalSearchQuery query;
    query.text = terminalSearchText();
    query.caseSensitivity = terminalSearchCaseSensitive() ? Qt::CaseSensitive : Qt::CaseInsensitive;
    query.regexEnabled = terminalSearchRegexEnabled();
    if (query.text.isEmpty() || !query.regexEnabled) {
        return query;
    }

    QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption;
    if (query.caseSensitivity == Qt::CaseInsensitive) {
        options |= QRegularExpression::CaseInsensitiveOption;
    }
    query.regex = QRegularExpression(query.text, options);
    query.valid = query.regex.isValid();
    if (!query.valid) {
        query.errorMessage = query.regex.errorString();
    }
    return query;
}

QList<WorkbenchPage::SearchMatchRange> WorkbenchPage::terminalSearchRanges(const QString &text,
                                                                           const TerminalSearchQuery &query) const
{
    QList<SearchMatchRange> ranges;
    if (query.text.isEmpty() || !query.valid || text.isEmpty()) {
        return ranges;
    }

    if (query.regexEnabled) {
        QRegularExpressionMatchIterator iterator = query.regex.globalMatch(text);
        while (iterator.hasNext()) {
            const QRegularExpressionMatch match = iterator.next();
            const int start = match.capturedStart();
            const int length = match.capturedLength();
            if (start >= 0 && length > 0) {
                ranges.append({start, length});
            }
        }
        return ranges;
    }

    int index = 0;
    const int queryLength = static_cast<int>(query.text.size());
    while ((index = text.indexOf(query.text, index, query.caseSensitivity)) >= 0) {
        ranges.append({index, queryLength});
        index += qMax(1, queryLength);
    }
    return ranges;
}

QString WorkbenchPage::directionText(RecordDirection direction) const
{
    if (direction == RecordDirection::Rx) {
        return AppI18n::text("收到");
    }
    if (direction == RecordDirection::Tx) {
        return AppI18n::text("发送");
    }
    return {};
}

QString WorkbenchPage::historyLabel(const SendHistoryItem &item) const
{
    QString payload = item.payload.simplified();
    if (payload.size() > 42) {
        payload = payload.left(39) + QStringLiteral("...");
    }
    return QStringLiteral("%1 · %2 · %3").arg(modeLabel(item.mode), lineEndingLabel(item.lineEnding), payload);
}

QString WorkbenchPage::exportSuffix(ExportFormat format) const
{
    switch (format) {
    case ExportFormat::Txt:
        return QStringLiteral("txt");
    case ExportFormat::Csv:
        return QStringLiteral("csv");
    case ExportFormat::Bin:
        return QStringLiteral("bin");
    }
    return QStringLiteral("txt");
}

QString WorkbenchPage::formatRecordLine(const SessionRecord &record, int *contentStart) const
{
    if (contentStart) {
        *contentStart = 0;
    }
    const QString mode = currentDisplayMode();
    QString payload;
    if (mode == QStringLiteral("hex")) {
        payload = bytesToHex(record.bytes);
    } else if (mode == QStringLiteral("mixed")) {
        payload = QStringLiteral("%1    | %2").arg(bytesToHex(record.bytes), record.displayText);
    } else {
        payload = (!m_timestampCheck || !m_timestampCheck->isChecked()) ? record.terminalText : record.displayText;
    }

    QString marker = record.direction == RecordDirection::Tx ? QStringLiteral("»") : QStringLiteral("«");
    if (!record.sourceLabel.trimmed().isEmpty()) {
        marker = QStringLiteral("%1[%2]").arg(marker, record.sourceLabel.trimmed());
    }
    QString prefix = marker;
    if (m_timestampCheck && m_timestampCheck->isChecked()) {
        prefix = QStringLiteral("%1 %2").arg(record.timestamp.toString(QStringLiteral("HH:mm:ss.zzz")), marker);
    }
    if (!payload.isEmpty()) {
        prefix += QLatin1Char(' ');
    }
    if (contentStart) {
        *contentStart = prefix.size();
    }
    return prefix + payload;
}

void WorkbenchPage::applyTerminalColorConfig(const AppTerminal::ColorConfig &config)
{
    m_terminalColorConfig = config;
    m_terminalColorMatcher.setConfig(config);
    renderTerminal();
}

QColor WorkbenchPage::selectedTxColor() const
{
    QColor color = m_txColorButton ? m_txColorButton->color() : defaultTxColor();
    if (!color.isValid()) {
        color = defaultTxColor();
    }
    color.setAlpha(255);
    return color;
}

bool WorkbenchPage::recordMatchesTerminalFilter(const SessionRecord &record) const
{
    const QString directionFilter = terminalDirectionFilter();
    if (directionFilter == QStringLiteral("rx") && record.direction != RecordDirection::Rx) {
        return false;
    }
    if (directionFilter == QStringLiteral("tx") && record.direction != RecordDirection::Tx) {
        return false;
    }

    return true;
}

void WorkbenchPage::handleReceivedData(const QByteArray &data)
{
    if (data.isEmpty()) {
        return;
    }

    // Record the data before reacting to it, so a reply sent by a macro step or
    // an auto-reply rule is logged after the request that triggered it.
    if (!m_autoFrameBreakCheck || !m_autoFrameBreakCheck->isChecked()) {
        appendRecord(RecordDirection::Rx, data, true, QString(), true);
    } else {
        recordReceivedBytes(data);
        processBufferedFrameData(data);
    }

    handleMacroReceivedData(data);
    handleAutoReplyReceivedData(data);
}

void WorkbenchPage::recordReceivedBytes(const QByteArray &data)
{
    if (data.isEmpty()) {
        return;
    }

    m_rxCount += data.size();
    writeReceiveCaptureData(data);
    m_countersDirty = true;
}

void WorkbenchPage::processBufferedFrameData(const QByteArray &data)
{
    const QString mode = frameBreakModeKey();
    if (mode == QStringLiteral("timeout")) {
        // A read is only a slice of the stream, often a single byte at low baud
        // rates. The frame ends once the line stays quiet for the timeout.
        m_rxFrameBuffer.append(data);
        if (m_rxFrameBuffer.size() > MaxFrameBufferBytes) {
            flushRxFrameBuffer();
        } else {
            m_rxFrameIdleTimer.start(numberEditValue(m_frameBreakIntervalEdit, 20, 1, 60000));
        }
        return;
    }
    if (mode == QStringLiteral("length")) {
        const int frameLength = numberEditValue(m_frameFixedLengthEdit, 1, 1, 65536);
        m_rxFrameBuffer.append(data);
        while (m_rxFrameBuffer.size() >= frameLength) {
            appendRecord(RecordDirection::Rx, m_rxFrameBuffer.left(frameLength), false);
            m_rxFrameBuffer.remove(0, frameLength);
        }
        return;
    }

    bool patternOk = false;
    const QByteArray pattern = frameBoundaryPattern(&patternOk);
    if (!patternOk || pattern.isEmpty()) {
        appendRecord(RecordDirection::Rx, data, false);
        return;
    }

    m_rxFrameBuffer.append(data);
    if (mode == QStringLiteral("tail")) {
        while (true) {
            const int index = m_rxFrameBuffer.indexOf(pattern);
            if (index < 0) {
                break;
            }
            const int frameEnd = index + pattern.size();
            appendRecord(RecordDirection::Rx, m_rxFrameBuffer.left(frameEnd), false);
            m_rxFrameBuffer.remove(0, frameEnd);
        }
    } else if (mode == QStringLiteral("header")) {
        while (true) {
            const int firstHeader = m_rxFrameBuffer.indexOf(pattern);
            if (firstHeader < 0) {
                const int keepBytes = qMin(pattern.size() - 1, m_rxFrameBuffer.size());
                const int emitBytes = m_rxFrameBuffer.size() - keepBytes;
                if (emitBytes > 0) {
                    appendRecord(RecordDirection::Rx, m_rxFrameBuffer.left(emitBytes), false);
                    m_rxFrameBuffer.remove(0, emitBytes);
                }
                break;
            }
            if (firstHeader > 0) {
                appendRecord(RecordDirection::Rx, m_rxFrameBuffer.left(firstHeader), false);
                m_rxFrameBuffer.remove(0, firstHeader);
            }

            const int nextHeader = m_rxFrameBuffer.indexOf(pattern, pattern.size());
            if (nextHeader < 0) {
                break;
            }
            appendRecord(RecordDirection::Rx, m_rxFrameBuffer.left(nextHeader), false);
            m_rxFrameBuffer.remove(0, nextHeader);
        }
        // Only the next header ends the last frame. A quiet line ends it after
        // the timeout instead, so a single reply is not held back.
        if (!m_rxFrameBuffer.isEmpty()) {
            m_rxFrameIdleTimer.start(numberEditValue(m_frameBreakIntervalEdit, 20, 1, 60000));
        }
    }

    if (m_rxFrameBuffer.size() > MaxFrameBufferBytes) {
        flushRxFrameBuffer();
    }
}

void WorkbenchPage::flushRxFrameBuffer()
{
    m_rxFrameIdleTimer.stop();
    if (m_rxFrameBuffer.isEmpty()) {
        return;
    }
    const QByteArray data = m_rxFrameBuffer;
    m_rxFrameBuffer.clear();
    appendRecord(RecordDirection::Rx, data, false);
}

void WorkbenchPage::updateFrameControlState()
{
    const bool enabled = m_autoFrameBreakCheck && m_autoFrameBreakCheck->isChecked();
    const QString mode = frameBreakModeKey();
    if (m_frameModeCombo) {
        m_frameModeCombo->setEnabled(true);
    }
    if (m_framePatternEdit) {
        m_framePatternEdit->setEnabled(enabled && (mode == QStringLiteral("header") || mode == QStringLiteral("tail")));
    }
    if (m_frameFixedLengthEdit) {
        m_frameFixedLengthEdit->setEnabled(enabled && mode == QStringLiteral("length"));
    }
    if (m_frameBreakIntervalEdit) {
        m_frameBreakIntervalEdit->setEnabled(enabled &&
                                             (mode == QStringLiteral("timeout") || mode == QStringLiteral("header")));
    }
}

void WorkbenchPage::appendRecord(RecordDirection direction, const QByteArray &data, bool updateStats,
                                 const QString &sourceLabel, bool receivedAsStream, const QDateTime &overrideTimestamp)
{
    if (data.isEmpty()) {
        return;
    }
    // Sending ends the frame being received by timeout, so an auto-reply or a
    // macro step is logged after the request it answers.
    if (direction == RecordDirection::Tx && !m_rxFrameBuffer.isEmpty() && m_autoFrameBreakCheck &&
        m_autoFrameBreakCheck->isChecked() && frameBreakModeKey() == QStringLiteral("timeout")) {
        flushRxFrameBuffer();
    }

    const QDateTime now = overrideTimestamp.isValid() ? overrideTimestamp : QDateTime::currentDateTime();
    SessionRecord record;
    record.timestamp = now;
    record.direction = direction;
    record.bytes = data;
    // Received data that updates the counters here comes straight from a read.
    // Reads are slices of one byte stream, so decode them as a stream; framed
    // records and sent data decode on their own.
    const QString decoded = direction == RecordDirection::Rx && updateStats
                                ? m_rxStreamDecoder.decode(data, receiveEncodingKey())
                                : AppTextEncoding::decode(data, direction == RecordDirection::Rx ? receiveEncodingKey()
                                                                                                 : sendEncodingKey());
    record.rawDecodedText = decoded;
    const QString cleanDecoded = AppAnsi::stripAnsi(decoded);
    record.terminalText = AppTextEncoding::toTerminalText(cleanDecoded);
    record.displayText = AppTextEncoding::toSingleLineText(cleanDecoded);
    record.sourceLabel = sourceLabel;
    record.receivedAsStream = receivedAsStream;
    if (direction == RecordDirection::Rx) {
        const QString protocolLabel = protocolParseSourceLabel(data, record.receivedAsStream);
        if (!protocolLabel.isEmpty()) {
            record.sourceLabel = record.sourceLabel.trimmed().isEmpty()
                                     ? protocolLabel
                                     : QStringLiteral("%1 · %2").arg(record.sourceLabel, protocolLabel);
        }
    }
    m_records.append(record);
    const qint64 recordId = m_firstRecordIndex + m_records.size() - 1;
    m_retainedRecordBytes += recordByteSize(record);
    m_pendingRecordIndexes.append(recordId);
    if (!m_replayingCapture) {
        writeAutoLogRecord(record);
    }
    appendQuickPlotRecord(record, recordId);
    if (direction == RecordDirection::Rx) {
        if (m_protocolAnalysisWindow) {
            m_protocolAnalysisWindow->appendRecord(record.timestamp, record.bytes, record.receivedAsStream, recordId);
        }
        updateModbusResponseStatus(data);
    }

    if (direction == RecordDirection::Rx && updateStats) {
        m_rxCount += data.size();
        if (!m_replayingCapture) {
            writeReceiveCaptureData(data);
        }
    } else if (direction == RecordDirection::Tx && updateStats) {
        m_txCount += data.size();
    }

    if (!m_replayingCapture) {
        if (m_sessionCaptureWriter.isOpen()) {
            m_sessionCaptureWriter.append(
                AppCapture::serializeEntryLine(recordToCaptureEntry(record, m_sessionCaptureStartTime)));
            ++m_sessionCaptureRecordCount;
            updateSessionCaptureUi();
        }
        if (direction == RecordDirection::Rx) {
            evaluateTriggerOnRecord(recordId, record);
        }
    }

    trimRecords();
    m_countersDirty = true;
}

void WorkbenchPage::trimRecords()
{
    const int maxRecords = maxRecordCount();
    while (m_records.size() > maxRecords || (m_records.size() > 1 && m_retainedRecordBytes > m_maxRecordBytes)) {
        m_retainedRecordBytes = qMax<qint64>(0, m_retainedRecordBytes - recordByteSize(m_records.first()));
        m_records.removeFirst();
        ++m_firstRecordIndex;
        m_terminalStartRecord = qMax(0, m_terminalStartRecord - 1);
    }
    if (m_records.isEmpty()) {
        m_retainedRecordBytes = 0;
    }
    while (!m_pendingRecordIndexes.isEmpty() && m_pendingRecordIndexes.first() < m_firstRecordIndex) {
        m_pendingRecordIndexes.removeFirst();
    }
}

void WorkbenchPage::clearTerminal()
{
    const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
    m_rxFrameBuffer.clear();
    m_rxProtocolLabelBuffer.clear();
    m_protocolParsedFrameCount = 0;
    m_protocolErrorFrameCount = 0;
    m_terminalStartRecord = m_records.size();
    m_terminalPausedEndRecordId =
        (m_pauseCheck && m_pauseCheck->isChecked()) ? (m_firstRecordIndex + m_records.size()) : -1;
    m_terminalDirtyWhilePaused = false;
    m_pendingRecordIndexes.clear();
    m_terminalSearchMatches.clear();
    m_terminalRecordRanges.clear();
    m_terminalReviewingHistory = false;
    m_terminalMissedNewData = false;
    resetTerminalStream();
    resetTerminalSearchNavigation();
    m_terminalView->clear();
    updateProtocolTemplateActionState();
    updateTerminalFollowButton();
    updateCounters();
}

void WorkbenchPage::renderTerminal(bool navigateToMatch)
{
    if (!m_terminalView) {
        return;
    }

    const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
    const bool followTail = shouldAutoScrollTerminal();
    const TerminalSearchQuery query = terminalSearchQuery();
    const int previousSearchMatch = m_terminalCurrentSearchMatch;
    const int previousScroll = m_terminalView->verticalScrollBar()->value();
    const int previousHorizontalScroll = m_terminalView->horizontalScrollBar()->value();

    qint64 anchorRecordId = -1;
    double anchorFraction = 0.0;
    int savedTopY = 0;
    if (!followTail && !m_terminalRecordRanges.isEmpty()) {
        const QTextCursor topCursor = m_terminalView->cursorForPosition(QPoint(8, 8));
        const int anchorPos = topCursor.position();
        savedTopY = m_terminalView->cursorRect(topCursor).top();
        int bestDistance = std::numeric_limits<int>::max();
        for (auto it = m_terminalRecordRanges.cbegin(); it != m_terminalRecordRanges.cend(); ++it) {
            const TerminalRecordRange &range = it.value();
            int distance = 0;
            if (anchorPos < range.position) {
                distance = range.position - anchorPos;
            } else if (range.length > 0 && anchorPos >= range.position + range.length) {
                distance = anchorPos - (range.position + range.length) + 1;
            } else if (range.length == 0 && anchorPos > range.position) {
                distance = anchorPos - range.position;
            }
            if (distance < bestDistance || (distance == bestDistance && it.key() < anchorRecordId)) {
                bestDistance = distance;
                anchorRecordId = it.key();
                anchorFraction = range.length > 0
                                     ? qBound(0.0, double(anchorPos - range.position) / double(range.length), 1.0)
                                     : 0.0;
                if (distance == 0) {
                    break;
                }
            }
        }
    }

    const bool pausedSnapshot = m_pauseCheck && m_pauseCheck->isChecked() && m_terminalPausedEndRecordId >= 0;
    if (pausedSnapshot) {
        m_terminalDirtyWhilePaused = true;
    }

    m_terminalSearchMatches.clear();
    m_terminalRecordRanges.clear();
    resetTerminalStream();
    // Keep match positions stable until the entire batch has been inserted.
    m_terminalView->document()->setMaximumBlockCount(0);
    m_terminalView->clear();

    QTextCursor cursor = m_terminalView->textCursor();
    cursor.beginEditBlock();
    bool hasOutput = false;
    for (int i = m_terminalStartRecord; i < m_records.size(); ++i) {
        if (pausedSnapshot && m_firstRecordIndex + i >= m_terminalPausedEndRecordId) {
            break;
        }
        if (!recordMatchesTerminalFilter(m_records.at(i))) {
            continue;
        }
        if (m_records.at(i).direction == RecordDirection::Tx && m_showTxCheck && !m_showTxCheck->isChecked()) {
            continue;
        }
        if (appendRecordToTerminal(cursor, m_records.at(i), m_firstRecordIndex + i, hasOutput, query)) {
            hasOutput = true;
        }
    }
    cursor.endEditBlock();
    m_terminalCurrentSearchMatch = -1;
    trimTerminalDocument();

    if (pausedSnapshot) {
        while (!m_pendingRecordIndexes.isEmpty() && m_pendingRecordIndexes.first() < m_terminalPausedEndRecordId) {
            m_pendingRecordIndexes.removeFirst();
        }
    } else {
        m_pendingRecordIndexes.clear();
    }
    if (m_terminalSearchMatches.isEmpty()) {
        m_terminalCurrentSearchMatch = -1;
    } else if (previousSearchMatch >= 0) {
        m_terminalCurrentSearchMatch = qMin(previousSearchMatch, m_terminalSearchMatches.size() - 1);
    }
    if (navigateToMatch && !m_terminalSearchMatches.isEmpty()) {
        selectTerminalSearchMatch();
        return;
    }

    if (followTail) {
        cursor.movePosition(QTextCursor::End);
        m_terminalView->setTextCursor(cursor);
        m_terminalView->ensureCursorVisible();
        m_terminalView->verticalScrollBar()->setValue(m_terminalView->verticalScrollBar()->maximum());
    } else if (anchorRecordId >= 0 && !m_terminalRecordRanges.isEmpty()) {
        auto it = m_terminalRecordRanges.constFind(anchorRecordId);
        if (it == m_terminalRecordRanges.cend()) {
            qint64 bestGeKey = std::numeric_limits<qint64>::max();
            qint64 maxKey = std::numeric_limits<qint64>::min();
            auto bestGeIt = m_terminalRecordRanges.cend();
            auto maxIt = m_terminalRecordRanges.cend();
            for (auto scan = m_terminalRecordRanges.cbegin(); scan != m_terminalRecordRanges.cend(); ++scan) {
                if (scan.key() >= anchorRecordId && scan.key() < bestGeKey) {
                    bestGeKey = scan.key();
                    bestGeIt = scan;
                }
                if (scan.key() > maxKey) {
                    maxKey = scan.key();
                    maxIt = scan;
                }
            }
            it = bestGeIt != m_terminalRecordRanges.cend() ? bestGeIt : maxIt;
        }
        if (it != m_terminalRecordRanges.cend()) {
            const TerminalRecordRange &range = it.value();
            const int maxDocPos = qMax(0, m_terminalView->document()->characterCount() - 1);
            const int targetPos = qBound(0, range.position + qRound(anchorFraction * range.length), maxDocPos);
            QTextCursor tc(m_terminalView->document());
            tc.setPosition(targetPos);
            auto *scrollBar = m_terminalView->verticalScrollBar();
            const int currentTopY = m_terminalView->cursorRect(tc).top();
            scrollBar->setValue(scrollBar->value() + currentTopY - savedTopY);
            m_terminalView->horizontalScrollBar()->setValue(previousHorizontalScroll);
        } else {
            m_terminalView->verticalScrollBar()->setValue(previousScroll);
            m_terminalView->horizontalScrollBar()->setValue(previousHorizontalScroll);
        }
    } else {
        m_terminalView->verticalScrollBar()->setValue(previousScroll);
        m_terminalView->horizontalScrollBar()->setValue(previousHorizontalScroll);
    }
    updateTerminalFollowButton();
    updateCounters();
}

void WorkbenchPage::trimTerminalDocument()
{
    auto *document = m_terminalView->document();
    const int previousLength = document->characterCount();
    int firstRetainedPosition = previousLength - 1;
    bool hasExpiredRecords = false;
    for (auto it = m_terminalRecordRanges.cbegin(); it != m_terminalRecordRanges.cend(); ++it) {
        if (it.key() < m_firstRecordIndex) {
            hasExpiredRecords = true;
        } else {
            firstRetainedPosition = qMin(firstRetainedPosition, it.value().position);
        }
    }
    if (hasExpiredRecords && firstRetainedPosition > 0) {
        // A partial stream line can span many receive records. Bound it by the
        // same retained-record limit instead of letting one block grow forever.
        const int lastBlockStart = document->lastBlock().position();
        if (firstRetainedPosition > lastBlockStart) {
            const int removedInBlock = firstRetainedPosition - lastBlockStart;
            const int removedFromPrefix = qMin(m_terminalStreamContentStart, removedInBlock);
            const int removedFromContent = qMax(0, removedInBlock - m_terminalStreamContentStart);
            m_terminalStreamContentStart -= removedFromPrefix;
            if (removedFromContent > 0 && m_terminalStreamOpen) {
                if (removedFromContent >= m_terminalStreamContentText.size()) {
                    m_terminalStreamContentText.clear();
                    m_terminalStreamContentSpans.clear();
                } else {
                    m_terminalStreamContentText.remove(0, removedFromContent);
                    m_terminalStreamContentSpans = sliceSpans(m_terminalStreamContentSpans, removedFromContent,
                                                              m_terminalStreamContentText.size());
                }
            }
        }
        QTextCursor expired(document);
        expired.setPosition(firstRetainedPosition, QTextCursor::KeepAnchor);
        expired.removeSelectedText();
    }
    document->setMaximumBlockCount(maxRecordCount());
    const int removedCharacters = previousLength - document->characterCount();
    for (auto it = m_terminalRecordRanges.begin(); it != m_terminalRecordRanges.end();) {
        auto &range = it.value();
        if (it.key() < m_firstRecordIndex ||
            (removedCharacters > 0 && range.position + range.length <= removedCharacters)) {
            it = m_terminalRecordRanges.erase(it);
        } else {
            range.length -= qMax(0, removedCharacters - range.position);
            range.position = qMax(0, range.position - removedCharacters);
            ++it;
        }
    }
    if (removedCharacters <= 0) {
        return;
    }

    // QTextDocument prunes whole blocks from the beginning. Drop any match
    // whose start was removed, including matches spanning the trim boundary.
    int removedMatches = 0;
    while (removedMatches < m_terminalSearchMatches.size() &&
           m_terminalSearchMatches.at(removedMatches).position < removedCharacters) {
        ++removedMatches;
    }
    m_terminalSearchMatches.remove(0, removedMatches);
    for (TerminalSearchMatch &match : m_terminalSearchMatches) {
        match.position -= removedCharacters;
    }
    m_terminalCurrentSearchMatch =
        m_terminalCurrentSearchMatch >= removedMatches ? m_terminalCurrentSearchMatch - removedMatches : -1;
}

void WorkbenchPage::insertTextWithSearchHighlights(QTextCursor &cursor, const QString &line, int start, int length,
                                                   const QTextCharFormat &format, const QList<SearchMatchRange> &ranges)
{
    if (length <= 0) {
        return;
    }

    const int end = start + length;
    int position = start;
    const auto first =
        std::lower_bound(ranges.cbegin(), ranges.cend(), start, [](const SearchMatchRange &range, int offset) {
            return range.start + range.length <= offset;
        });
    for (auto iterator = first; iterator != ranges.cend() && iterator->start < end; ++iterator) {
        const SearchMatchRange &range = *iterator;
        const int rangeStart = qMax(start, range.start);
        const int rangeEnd = qMin(end, range.start + range.length);
        if (rangeEnd <= position || rangeEnd <= rangeStart) {
            continue;
        }
        if (position < rangeStart) {
            cursor.insertText(line.mid(position, rangeStart - position), format);
        }

        QTextCharFormat highlightFormat = format;
        highlightFormat.setBackground(QColor(255, 214, 10, 96));
        cursor.insertText(line.mid(rangeStart, rangeEnd - rangeStart), highlightFormat);
        position = rangeEnd;
    }

    if (position < end) {
        cursor.insertText(line.mid(position, end - position), format);
    }
}

bool WorkbenchPage::appendRecordToTerminal(QTextCursor &cursor, const SessionRecord &record, qint64 recordId,
                                           bool hasPrevious, const TerminalSearchQuery &query)
{
    if (record.receivedAsStream && record.direction == RecordDirection::Rx &&
        currentDisplayMode() == QStringLiteral("text") && (!m_timestampCheck || !m_timestampCheck->isChecked())) {
        return appendStreamRecordToTerminal(cursor, record, recordId, hasPrevious, query);
    }
    resetTerminalStream();
    if (hasPrevious) {
        cursor.insertBlock();
    }

    int contentStart = 0;
    QString line;
    QVector<AppAnsi::Span> ansiSpans;
    if (currentDisplayMode() == QStringLiteral("text")) {
        const AppAnsi::Mode ansiMode = currentAnsiMode();
        const bool darkTheme = ThemeManager::instance()->effectiveTheme() == Theme::Dark;
        const QString sourceText = !record.rawDecodedText.isEmpty() ? record.rawDecodedText : record.terminalText;
        AppAnsi::ProcessedChunk processed =
            AppAnsi::processChunk(sourceText, ansiMode, darkTheme, &m_terminalAnsiState);
        const bool singleLine = m_timestampCheck && m_timestampCheck->isChecked();

        if (ansiMode == AppAnsi::Mode::RawSymbols) {
            if (singleLine) {
                processed.cleanText.replace(QLatin1Char('\n'), QLatin1Char(' '));
            } else {
                while (processed.cleanText.endsWith(QLatin1Char('\n'))) {
                    processed.cleanText.chop(1);
                }
            }
        } else {
            processed = normalizeCrLfKeepingSpans(processed.cleanText, processed.spans);
            if (containsLineEditControl(processed.cleanText)) {
                QString rebuilt;
                QVector<AppAnsi::Span> rebuiltSpans;
                int segStart = 0;
                while (segStart <= processed.cleanText.size()) {
                    const int nlPos = static_cast<int>(processed.cleanText.indexOf(QLatin1Char('\n'), segStart));
                    const int segEnd = nlPos >= 0 ? nlPos : static_cast<int>(processed.cleanText.size());
                    const QString seg = processed.cleanText.mid(segStart, segEnd - segStart);
                    const QVector<AppAnsi::Span> segSpans = sliceSpans(processed.spans, segStart, segEnd - segStart);
                    AppAnsi::ProcessedChunk lineChunk = applyOverwriteIfNeeded(QString(), {}, seg, segSpans);
                    const int base = static_cast<int>(rebuilt.size());
                    rebuilt.append(lineChunk.cleanText);
                    for (AppAnsi::Span span : lineChunk.spans) {
                        span.start += base;
                        rebuiltSpans.append(span);
                    }
                    if (nlPos < 0) {
                        break;
                    }
                    rebuilt.append(QLatin1Char('\n'));
                    segStart = nlPos + 1;
                }
                processed.cleanText = std::move(rebuilt);
                processed.spans = std::move(rebuiltSpans);
            }
            if (singleLine) {
                processed.cleanText.replace(QLatin1Char('\n'), QLatin1Char(' '));
                sanitizeControlCharsInPlace(processed.cleanText, false);
            } else {
                while (processed.cleanText.endsWith(QLatin1Char('\n'))) {
                    processed.cleanText.chop(1);
                }
                processed.spans = sliceSpans(processed.spans, 0, processed.cleanText.size());
                sanitizeControlCharsInPlace(processed.cleanText, true);
            }
        }

        SessionRecord displayRecord = record;
        displayRecord.terminalText = processed.cleanText;
        displayRecord.displayText = processed.cleanText;
        line = formatRecordLine(displayRecord, &contentStart);
        if (ansiMode == AppAnsi::Mode::Color) {
            ansiSpans = std::move(processed.spans);
        }
    } else {
        line = formatRecordLine(record, &contentStart);
    }

    const int recordStart = cursor.position();
    appendStyledTerminalText(cursor, record, line, contentStart, query, ansiSpans);
    m_terminalRecordRanges.insert(recordId, {recordStart, cursor.position() - recordStart});
    return true;
}

void WorkbenchPage::resetTerminalStream()
{
    m_terminalStreamSource.clear();
    m_terminalStreamContentStart = 0;
    m_terminalStreamBreaks = 0;
    m_terminalStreamOpen = false;
    m_terminalStreamLastCR = false;
    m_terminalAnsiState.reset();
    m_terminalStreamContentText.clear();
    m_terminalStreamContentSpans.clear();
}

bool WorkbenchPage::appendStreamRecordToTerminal(QTextCursor &cursor, const SessionRecord &record, qint64 recordId,
                                                 bool hasPrevious, const TerminalSearchQuery &query)
{
    if (m_terminalStreamSource != record.sourceLabel) {
        resetTerminalStream();
    }
    m_terminalStreamSource = record.sourceLabel;

    QString sourceText;
    if (!record.rawDecodedText.isEmpty()) {
        sourceText = record.rawDecodedText;
    } else {
        // Fallback for manually constructed records without rawDecodedText.
        sourceText = record.terminalText;
        int lineEndings = 0;
        for (int index = record.bytes.size() - 1; index >= 0;) {
            if (record.bytes.at(index) == '\n') {
                --index;
                if (index >= 0 && record.bytes.at(index) == '\r') {
                    --index;
                }
            } else if (record.bytes.at(index) == '\r') {
                --index;
            } else {
                break;
            }
            ++lineEndings;
        }
        sourceText.append(QString(lineEndings, QLatin1Char('\n')));
    }

    const AppAnsi::Mode ansiMode = currentAnsiMode();
    const bool darkTheme = ThemeManager::instance()->effectiveTheme() == Theme::Dark;
    AppAnsi::ProcessedChunk processed = AppAnsi::processChunk(sourceText, ansiMode, darkTheme, &m_terminalAnsiState);

    if (ansiMode != AppAnsi::Mode::RawSymbols && !processed.cleanText.isEmpty()) {
        if (m_terminalStreamLastCR) {
            m_terminalStreamLastCR = false;
            if (!processed.cleanText.startsWith(QLatin1Char('\n'))) {
                processed.cleanText.prepend(QLatin1Char('\r'));
                processed.spans = offsetSpans(std::move(processed.spans), 1);
            }
        }
        processed = normalizeCrLfKeepingSpans(processed.cleanText, processed.spans);
        if (processed.cleanText.endsWith(QLatin1Char('\r'))) {
            processed.cleanText.chop(1);
            processed.spans = sliceSpans(processed.spans, 0, processed.cleanText.size());
            m_terminalStreamLastCR = true;
        }
    }

    int recordStart = cursor.position();
    bool started = false;
    const QString &payload = processed.cleanText;
    const QVector<AppAnsi::Span> &payloadSpans =
        ansiMode == AppAnsi::Mode::Color ? processed.spans : QVector<AppAnsi::Span>{};

    int segStart = 0;
    while (segStart <= payload.size()) {
        const int nlPos = static_cast<int>(payload.indexOf(QLatin1Char('\n'), segStart));
        const int segEnd = nlPos >= 0 ? nlPos : static_cast<int>(payload.size());
        const int segLen = segEnd - segStart;

        if (segLen > 0) {
            if (m_terminalStreamOpen && m_terminalStreamContentText.size() >= TerminalSoftContinuationLimit) {
                m_terminalStreamOpen = false;
                m_terminalStreamBreaks = 1;
                m_terminalStreamContentText.clear();
                m_terminalStreamContentSpans.clear();
            }

            const QString segText = payload.mid(segStart, segLen);
            const QVector<AppAnsi::Span> segSpans = sliceSpans(payloadSpans, segStart, segLen);
            const bool isOverwrite = ansiMode != AppAnsi::Mode::RawSymbols && containsLineEditControl(segText);

            QString line;
            if (!m_terminalStreamOpen) {
                if (hasPrevious) {
                    for (int count = qMax(1, m_terminalStreamBreaks); count > 0; --count) {
                        cursor.insertBlock();
                    }
                }
                m_terminalStreamBreaks = 0;
                AppAnsi::ProcessedChunk merged = ansiMode == AppAnsi::Mode::RawSymbols
                                                     ? AppAnsi::ProcessedChunk{segText, {}}
                                                     : applyOverwriteIfNeeded(QString(), {}, segText, segSpans);
                if (ansiMode != AppAnsi::Mode::RawSymbols) {
                    sanitizeControlCharsInPlace(merged.cleanText, false);
                }
                m_terminalStreamContentText = merged.cleanText;
                m_terminalStreamContentSpans = merged.spans;
                SessionRecord displayRecord = record;
                displayRecord.terminalText = m_terminalStreamContentText;
                line = formatRecordLine(displayRecord, &m_terminalStreamContentStart);
                if (!started) {
                    recordStart = cursor.position();
                }
            } else {
                if (!started) {
                    recordStart = cursor.position();
                }
                // Only restyle the unfinished logical line. This lets searches
                // and color rules match across USB/serial read boundaries.
                const int blockStart = cursor.block().position();
                while (!m_terminalSearchMatches.isEmpty() && m_terminalSearchMatches.last().position >= blockStart) {
                    m_terminalSearchMatches.removeLast();
                }
                const QString prefix = cursor.block().text().left(m_terminalStreamContentStart);
                AppAnsi::ProcessedChunk merged =
                    ansiMode == AppAnsi::Mode::RawSymbols
                        ? AppAnsi::ProcessedChunk{m_terminalStreamContentText + segText, {}}
                        : applyOverwriteIfNeeded(m_terminalStreamContentText, m_terminalStreamContentSpans, segText,
                                                 segSpans);
                if (ansiMode != AppAnsi::Mode::RawSymbols) {
                    sanitizeControlCharsInPlace(merged.cleanText, false);
                }
                m_terminalStreamContentText = merged.cleanText;
                m_terminalStreamContentSpans = merged.spans;
                line = prefix + m_terminalStreamContentText;
                if (isOverwrite) {
                    recordStart = blockStart + m_terminalStreamContentStart;
                }
                cursor.movePosition(QTextCursor::StartOfBlock);
                cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
            }

            appendStyledTerminalText(cursor, record, line, m_terminalStreamContentStart, query,
                                     ansiMode == AppAnsi::Mode::Color ? m_terminalStreamContentSpans
                                                                      : QVector<AppAnsi::Span>{});
            m_terminalStreamOpen = true;
            hasPrevious = true;
            started = true;

            if (m_terminalStreamContentText.size() >= TerminalSoftContinuationLimit) {
                m_terminalStreamOpen = false;
                m_terminalStreamBreaks = 1;
                m_terminalStreamContentText.clear();
                m_terminalStreamContentSpans.clear();
            }
        }

        if (nlPos < 0) {
            break;
        }
        m_terminalStreamOpen = false;
        m_terminalStreamContentText.clear();
        m_terminalStreamContentSpans.clear();
        ++m_terminalStreamBreaks;
        segStart = nlPos + 1;
    }

    const int actualStart = qMin(recordStart, cursor.position());
    m_terminalRecordRanges.insert(recordId, {actualStart, qMax(0, cursor.position() - actualStart)});
    return started;
}

void WorkbenchPage::appendStyledTerminalText(QTextCursor &cursor, const SessionRecord &record, const QString &line,
                                             int contentStart, const TerminalSearchQuery &query,
                                             const QVector<AppAnsi::Span> &ansiSpans)
{
    QTextCharFormat format;
    if (record.direction == RecordDirection::Tx) {
        format.setForeground(selectedTxColor());
    }
    const int lineDocumentStart = cursor.position();
    const QList<SearchMatchRange> searchRanges = terminalSearchRanges(line, query);
    for (const SearchMatchRange &range : searchRanges) {
        m_terminalSearchMatches.append({lineDocumentStart + range.start, range.length});
    }

    const bool showTimestamp = m_timestampCheck && m_timestampCheck->isChecked();
    const QString timestamp = record.timestamp.toString(QStringLiteral("HH:mm:ss.zzz"));
    const QString marker = record.direction == RecordDirection::Tx ? QStringLiteral("»") : QStringLiteral("«");
    int position = 0;
    if (showTimestamp && line.startsWith(timestamp)) {
        QTextCharFormat timestampFormat = format;
        timestampFormat.setForeground(terminalTimestampColor());
        insertTextWithSearchHighlights(cursor, line, 0, timestamp.size(), timestampFormat, searchRanges);
        position = timestamp.size();
    }

    const int markerIndex = line.indexOf(marker, position);
    if (markerIndex >= position && markerIndex < contentStart) {
        QTextCharFormat markerFormat = format;
        markerFormat.setForeground(terminalDirectionMarkerColor(record.direction == RecordDirection::Tx));
        insertTextWithSearchHighlights(cursor, line, position, markerIndex - position, format, searchRanges);
        insertTextWithSearchHighlights(cursor, line, markerIndex, marker.size(), markerFormat, searchRanges);

        position = markerIndex + marker.size();
    }

    insertTextWithSearchHighlights(cursor, line, position, contentStart - position, format, searchRanges);
    int prefixStart = contentStart;
    while (prefixStart < line.size() && line.at(prefixStart).isSpace()) {
        ++prefixStart;
    }
    const int prefixEnd = m_terminalColorConfig.espIdfEnabled ? espIdfLogPrefixEnd(line, prefixStart) : -1;

    const auto insertWithEspIdf = [&](int start, int end, const QTextCharFormat &baseFmt, bool allowEspIdf) {
        if (end <= start) {
            return;
        }
        if (allowEspIdf && prefixEnd > prefixStart) {
            const int levelStart = qMax(start, prefixStart);
            const int levelEnd = qMin(end, prefixEnd);
            if (levelEnd > levelStart) {
                insertTextWithSearchHighlights(cursor, line, start, levelStart - start, baseFmt, searchRanges);
                QTextCharFormat levelFormat = baseFmt;
                levelFormat.setForeground(terminalEspIdfLogLevelColor(line.at(prefixStart)));
                insertTextWithSearchHighlights(cursor, line, levelStart, levelEnd - levelStart, levelFormat,
                                               searchRanges);
                insertTextWithSearchHighlights(cursor, line, levelEnd, end - levelEnd, baseFmt, searchRanges);
                return;
            }
        }
        insertTextWithSearchHighlights(cursor, line, start, end - start, baseFmt, searchRanges);
    };

    const bool useAnsi = currentAnsiMode() == AppAnsi::Mode::Color && !ansiSpans.isEmpty();
    const auto insertContentRange = [&](int start, int end, const QColor &overrideForeground) {
        if (end <= start) {
            return;
        }
        if (!useAnsi) {
            if (overrideForeground.isValid()) {
                QTextCharFormat customFormat = format;
                customFormat.setForeground(overrideForeground);
                insertTextWithSearchHighlights(cursor, line, start, end - start, customFormat, searchRanges);
            } else {
                insertWithEspIdf(start, end, format, true);
            }
            return;
        }

        int pos = start;
        for (const AppAnsi::Span &span : ansiSpans) {
            const int spanStart = contentStart + span.start;
            const int spanEnd = spanStart + span.length;
            if (spanEnd <= pos) {
                continue;
            }
            if (spanStart >= end) {
                break;
            }
            const int s = qMax(pos, spanStart);
            const int e = qMin(end, spanEnd);
            if (s > pos) {
                if (overrideForeground.isValid()) {
                    QTextCharFormat customFormat = format;
                    customFormat.setForeground(overrideForeground);
                    insertTextWithSearchHighlights(cursor, line, pos, s - pos, customFormat, searchRanges);
                } else {
                    insertWithEspIdf(pos, s, format, true);
                }
            }
            QTextCharFormat spanFormat = applyAnsiStyle(format, span.style);
            if (overrideForeground.isValid()) {
                spanFormat.setForeground(overrideForeground);
                insertTextWithSearchHighlights(cursor, line, s, e - s, spanFormat, searchRanges);
            } else {
                insertWithEspIdf(s, e, spanFormat, !span.style.foreground.isValid());
            }
            pos = e;
        }
        if (pos < end) {
            if (overrideForeground.isValid()) {
                QTextCharFormat customFormat = format;
                customFormat.setForeground(overrideForeground);
                insertTextWithSearchHighlights(cursor, line, pos, end - pos, customFormat, searchRanges);
            } else {
                insertWithEspIdf(pos, end, format, true);
            }
        }
    };

    position = contentStart;
    const auto colorRanges = m_terminalColorMatcher.hasRules() ? m_terminalColorMatcher.ranges(line.mid(contentStart))
                                                               : QVector<AppTerminal::ColorSpan>{};
    for (const auto &range : colorRanges) {
        const int start = contentStart + range.start;
        insertContentRange(position, start, QColor());
        insertContentRange(start, start + range.length, range.color);
        position = start + range.length;
    }
    insertContentRange(position, line.size(), QColor());
}

void WorkbenchPage::resetTerminalSearchNavigation() { m_terminalCurrentSearchMatch = -1; }

void WorkbenchPage::moveTerminalSearchMatch(int direction)
{
    if (terminalSearchText().isEmpty()) {
        return;
    }
    if (m_terminalSearchMatches.isEmpty()) {
        renderTerminal();
    }
    if (m_terminalSearchMatches.isEmpty()) {
        return;
    }

    if (m_terminalCurrentSearchMatch < 0) {
        m_terminalCurrentSearchMatch = direction < 0 ? m_terminalSearchMatches.size() - 1 : 0;
    } else {
        m_terminalCurrentSearchMatch = (m_terminalCurrentSearchMatch + direction + m_terminalSearchMatches.size()) %
                                       m_terminalSearchMatches.size();
    }
    selectTerminalSearchMatch();
}

void WorkbenchPage::selectTerminalSearchMatch()
{
    if (!m_terminalView || m_terminalSearchMatches.isEmpty()) {
        m_terminalCurrentSearchMatch = -1;
        updateCounters();
        return;
    }

    {
        const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
        m_terminalCurrentSearchMatch = qBound(0, m_terminalCurrentSearchMatch, m_terminalSearchMatches.size() - 1);
        const TerminalSearchMatch match = m_terminalSearchMatches.at(m_terminalCurrentSearchMatch);
        QTextCursor cursor(m_terminalView->document());
        cursor.setPosition(match.position);
        cursor.setPosition(match.position + match.length, QTextCursor::KeepAnchor);
        m_terminalView->setTextCursor(cursor);
        m_terminalView->ensureCursorVisible();
    }
    if (auto *scrollBar = m_terminalView->verticalScrollBar(); scrollBar && scrollBar->value() < scrollBar->maximum()) {
        beginTerminalReview();
    } else {
        updateTerminalFollowButton();
    }
    updateCounters();
}

bool WorkbenchPage::shouldAutoScrollTerminal() const
{
    return (!m_autoScrollCheck || m_autoScrollCheck->isChecked()) && !m_terminalReviewingHistory;
}

void WorkbenchPage::scrollTerminalToEnd()
{
    if (!m_terminalView) {
        return;
    }
    const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
    QTextCursor cursor(m_terminalView->document());
    cursor.movePosition(QTextCursor::End);
    m_terminalView->setTextCursor(cursor);
    m_terminalView->ensureCursorVisible();
    auto *scrollBar = m_terminalView->verticalScrollBar();
    scrollBar->setValue(scrollBar->maximum());
}

void WorkbenchPage::beginTerminalReview()
{
    if (m_autoScrollCheck && !m_autoScrollCheck->isChecked()) {
        return;
    }
    m_terminalReviewingHistory = true;
    updateTerminalFollowButton();
}

void WorkbenchPage::resumeTerminalFollow(bool scrollToBottom)
{
    m_terminalReviewingHistory = false;
    m_terminalMissedNewData = false;
    if (scrollToBottom && (!m_autoScrollCheck || m_autoScrollCheck->isChecked())) {
        scrollTerminalToEnd();
    }
    updateTerminalFollowButton();
}

void WorkbenchPage::handleTerminalScrollValueChanged()
{
    if (m_updatingTerminalScroll || !m_terminalView) {
        return;
    }
    if (m_terminalView->property("terminalResizeScrollQueued").toBool()) {
        return;
    }
    if (m_autoScrollCheck && !m_autoScrollCheck->isChecked()) {
        m_terminalReviewingHistory = false;
        m_terminalMissedNewData = false;
        updateTerminalFollowButton();
        return;
    }

    const auto *scrollBar = m_terminalView->verticalScrollBar();
    if (!scrollBar) {
        return;
    }
    const int range = scrollBar->maximum() - scrollBar->minimum();
    if (range <= 0) {
        return;
    }
    const int distanceFromBottom = scrollBar->maximum() - scrollBar->value();
    const int detachThreshold = qMin(12, qMax(1, (range + 1) / 2));
    const int attachThreshold = qMin(4, detachThreshold - 1);
    if (!m_terminalReviewingHistory) {
        if (distanceFromBottom >= detachThreshold) {
            beginTerminalReview();
        }
    } else if (distanceFromBottom <= attachThreshold) {
        resumeTerminalFollow(distanceFromBottom > 0);
    }
}

void WorkbenchPage::positionTerminalFollowButton()
{
    if (!m_terminalFollowButton || !m_terminalView || !m_terminalView->viewport()) {
        return;
    }
    const QRect viewportBounds = m_terminalView->viewport()->geometry();
    if (viewportBounds.isEmpty()) {
        return;
    }
    constexpr int rightMargin = 18;
    constexpr int bottomMargin = 12;
    constexpr int minSideMargin = 8;
    m_terminalFollowButton->adjustSize();
    const int maxWidth = qMax(48, viewportBounds.width() - rightMargin - minSideMargin);
    const int desiredWidth = qMax(m_terminalFollowButton->minimumWidth(), m_terminalFollowButton->sizeHint().width());
    const int width = qMin(desiredWidth, maxWidth);
    m_terminalFollowButton->resize(width, m_terminalFollowButton->height());
    const int x = qMax(viewportBounds.left() + minSideMargin, viewportBounds.right() - width - rightMargin + 1);
    const int y = qMax(viewportBounds.top() + minSideMargin,
                       viewportBounds.bottom() - m_terminalFollowButton->height() - bottomMargin + 1);
    m_terminalFollowButton->move(x, y);
    m_terminalFollowButton->raise();
}

void WorkbenchPage::updateTerminalFollowButton()
{
    if (!m_terminalFollowButton) {
        return;
    }
    const bool paused = m_pauseCheck && m_pauseCheck->isChecked();
    if (paused) {
        const qint64 pausedNewCount =
            m_terminalPausedEndRecordId >= 0
                ? qMax<qint64>(0, (m_firstRecordIndex + m_records.size()) -
                                      qMax(m_firstRecordIndex + m_terminalStartRecord, m_terminalPausedEndRecordId))
                : 0;
        const QString label = pausedNewCount > 0 ? AppI18n::text("⏸ 已暂停（+%1）· 继续显示").arg(pausedNewCount)
                                                 : AppI18n::text("⏸ 已暂停 · 继续显示");
        const bool hasNew = pausedNewCount > 0;
        const bool textChanged = m_terminalFollowButton->text() != label;
        const bool stateChanged = m_terminalFollowButton->property("hasNewData").toBool() != hasNew;
        if (textChanged) {
            m_terminalFollowButton->setText(label);
            m_terminalFollowButton->setAccessibleName(label);
        }
        if (stateChanged) {
            m_terminalFollowButton->setProperty("hasNewData", hasNew);
            FluentStyleSheet::polish(m_terminalFollowButton);
        }
        m_terminalFollowButton->setMinimumWidth(0);
        if (pausedNewCount > 0) {
            const QString templateDigits(QString::number(pausedNewCount).size(), QLatin1Char('8'));
            const QString templateLabel = AppI18n::text("⏸ 已暂停（+%1）· 继续显示").arg(templateDigits);
            const QFontMetrics fm = m_terminalFollowButton->fontMetrics();
            const int padding = qMax(0, m_terminalFollowButton->sizeHint().width() - fm.horizontalAdvance(label));
            const int stableWidth = fm.horizontalAdvance(templateLabel) + padding;
            m_terminalFollowButton->setMinimumWidth(stableWidth);
        }
        positionTerminalFollowButton();
        if (!m_terminalFollowButton->isVisible()) {
            m_terminalFollowButton->show();
            m_terminalFollowButton->raise();
        }
        return;
    }

    m_terminalFollowButton->setMinimumWidth(0);

    const auto *scrollBar = m_terminalView ? m_terminalView->verticalScrollBar() : nullptr;
    const bool hasScrollableHistory = scrollBar && scrollBar->maximum() > scrollBar->minimum();
    const bool autoScrollEnabled = !m_autoScrollCheck || m_autoScrollCheck->isChecked();
    const bool shouldShow = autoScrollEnabled && m_terminalReviewingHistory && hasScrollableHistory;
    if (!shouldShow) {
        m_terminalFollowButton->hide();
        return;
    }

    const QString label = m_terminalMissedNewData ? AppI18n::text("有新数据，回到最新") : AppI18n::text("回到最新");
    const bool textChanged = m_terminalFollowButton->text() != label;
    const bool stateChanged = m_terminalFollowButton->property("hasNewData").toBool() != m_terminalMissedNewData;
    if (textChanged) {
        m_terminalFollowButton->setText(label);
        m_terminalFollowButton->setAccessibleName(label);
    }
    if (stateChanged) {
        m_terminalFollowButton->setProperty("hasNewData", m_terminalMissedNewData);
        FluentStyleSheet::polish(m_terminalFollowButton);
    }
    positionTerminalFollowButton();
    if (!m_terminalFollowButton->isVisible()) {
        m_terminalFollowButton->show();
        m_terminalFollowButton->raise();
    }
}

void WorkbenchPage::scheduleTerminalTailScroll()
{
    if (!m_terminalView || !shouldAutoScrollTerminal() ||
        m_terminalView->property("terminalResizeScrollQueued").toBool()) {
        return;
    }
    m_terminalView->setProperty("terminalResizeScrollQueued", true);
    const QPointer<TextBrowser> terminalView(m_terminalView);
    QTimer::singleShot(0, this, [this, terminalView]() {
        if (!terminalView) {
            return;
        }
        terminalView->setProperty("terminalResizeScrollQueued", false);
        if (shouldAutoScrollTerminal()) {
            const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
            // Let the editor reflow first, then keep the latest text visible.
            auto *scrollBar = terminalView->verticalScrollBar();
            scrollBar->setValue(scrollBar->maximum());
        }
        updateTerminalFollowButton();
    });
}

void WorkbenchPage::flushPendingLines()
{
    if (m_pauseCheck->isChecked()) {
        updateTerminalFollowButton();
        return;
    }
    if (m_pendingRecordIndexes.isEmpty()) {
        return;
    }
    const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
    const TerminalSearchQuery query = terminalSearchQuery();
    const bool autoScroll = shouldAutoScrollTerminal();
    QTextCursor readingAnchor = m_terminalView->cursorForPosition(QPoint(0, 0));
    readingAnchor.setKeepPositionOnInsert(true);
    const int readingAnchorPosition = readingAnchor.position();
    const QTextCursor previousCursor = m_terminalView->textCursor();
    const int previousPosition = previousCursor.position();
    const int previousAnchor = previousCursor.anchor();
    const int anchorY = m_terminalView->cursorRect(readingAnchor).top();
    const int horizontalScroll = m_terminalView->horizontalScrollBar()->value();
    m_terminalView->document()->setMaximumBlockCount(0);
    QTextCursor cursor = m_terminalView->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    bool hasOutput = !m_terminalView->document()->isEmpty();
    bool wrote = false;
    for (qint64 recordId : m_pendingRecordIndexes) {
        const qint64 index = recordId - m_firstRecordIndex;
        if (index >= m_terminalStartRecord && index >= 0 && index < m_records.size()) {
            if (!recordMatchesTerminalFilter(m_records.at(index))) {
                continue;
            }
            if (m_records.at(index).direction == RecordDirection::Tx && m_showTxCheck && !m_showTxCheck->isChecked()) {
                continue;
            }
            if (appendRecordToTerminal(cursor, m_records.at(index), recordId, hasOutput, query)) {
                hasOutput = true;
                wrote = true;
            }
        }
    }
    cursor.endEditBlock();
    const int lengthBeforeTrim = m_terminalView->document()->characterCount();
    trimTerminalDocument();
    const int removedCharacters = lengthBeforeTrim - m_terminalView->document()->characterCount();
    m_pendingRecordIndexes.clear();
    if (!wrote && removedCharacters <= 0) {
        return;
    }

    if (autoScroll) {
        cursor.movePosition(QTextCursor::End);
        m_terminalView->setTextCursor(cursor);
        m_terminalView->ensureCursorVisible();
        m_terminalView->verticalScrollBar()->setValue(m_terminalView->verticalScrollBar()->maximum());
    } else {
        // Restyling a partial line must not collapse a user's selection or the
        // reading anchor inside that line.
        if (previousPosition >= removedCharacters && previousAnchor >= removedCharacters) {
            QTextCursor restored(m_terminalView->document());
            restored.setPosition(previousAnchor - removedCharacters);
            restored.setPosition(previousPosition - removedCharacters, QTextCursor::KeepAnchor);
            m_terminalView->setTextCursor(restored);
        }
        readingAnchor = QTextCursor(m_terminalView->document());
        readingAnchor.setPosition(qMax(0, readingAnchorPosition - removedCharacters));
        // The cursor follows retained text through head pruning, so a reader
        // stays on the same line even when the oldest log blocks are removed.
        auto *scrollBar = m_terminalView->verticalScrollBar();
        const int currentAnchorY = m_terminalView->cursorRect(readingAnchor).top();
        scrollBar->setValue(scrollBar->value() + currentAnchorY - anchorY);
        m_terminalView->horizontalScrollBar()->setValue(horizontalScroll);
        if (wrote && m_terminalReviewingHistory) {
            m_terminalMissedNewData = true;
        }
    }
    updateTerminalFollowButton();
    updateCounters();
}
