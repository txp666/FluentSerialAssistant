#include "app/core/frame_inspector.h"

#include "app/core/app_i18n.h"
#include "app/core/checksum_utils.h"
#include "app/core/hex_utils.h"
#include "app/core/plot_value_parser.h"

#include <QtCore/QStringList>
#include <QtCore/QtGlobal>

#include <cmath>

namespace {

struct ClampedSpan
{
    int offset = 0;
    int length = 0;
    bool complete = false;
    QByteArray bytes;
};

ClampedSpan clampSpan(const QByteArray &frame, qint64 offset, qint64 length)
{
    ClampedSpan span;
    const qint64 total = frame.size();
    if (length <= 0) {
        span.offset = static_cast<int>(qBound<qint64>(0, offset, total));
        span.length = 0;
        span.complete = (offset >= 0 && offset <= total);
        return span;
    }

    const qint64 clampedStart = qBound<qint64>(0, offset, total);
    const qint64 clampedEnd = qBound<qint64>(clampedStart, offset + length, total);
    span.offset = static_cast<int>(clampedStart);
    span.length = static_cast<int>(clampedEnd - clampedStart);
    span.complete = (offset >= 0 && offset + length <= total);
    if (span.length > 0) {
        span.bytes = frame.mid(span.offset, span.length);
    }
    return span;
}

QString unescapeControlTokens(const QString &raw)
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

QString escapeControlTokens(const QByteArray &bytes)
{
    QString text = QString::fromUtf8(bytes);
    text.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
    text.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    text.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return text;
}

bool isAsciiHexDigit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

bool decodeSingleBinaryField(const QByteArray &fieldBytes, const AppPlot::BinaryField &field, double *outValue)
{
    if (!outValue) {
        return false;
    }
    AppPlot::BinaryField copy = field;
    copy.byteOffset = 0;
    AppPlot::ParserConfig config;
    config.protocol = AppPlot::Protocol::Binary;
    config.binarySource = AppPlot::BinarySource::Frame;
    config.binaryFields = {copy};
    const QVector<AppPlot::PlotSample> samples = AppPlot::extractSamples(config, {}, fieldBytes, {});
    if (samples.isEmpty() || samples.first().isEmpty()) {
        return false;
    }
    const double value = samples.first().first().value;
    if (!std::isfinite(value)) {
        return false;
    }
    *outValue = value;
    return true;
}

struct ByteSpan
{
    int offset = 0;
    int length = 0;
};

ByteSpan trimmedAsciiSpan(const QByteArray &frame, ByteSpan span)
{
    int start = span.offset;
    int end = span.offset + span.length;
    while (start < end && (frame.at(start) == ' ' || frame.at(start) == '\t')) {
        ++start;
    }
    while (end > start && (frame.at(end - 1) == ' ' || frame.at(end - 1) == '\t')) {
        --end;
    }
    return {start, end - start};
}

AppInspector::FrameInspection inspectBinaryFrame(const QByteArray &frame,
                                                 const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    AppInspector::FrameInspection result;
    result.hasTemplate = true;
    result.templateName = protocolTemplate.name;

    const AppProtocol::FrameLayout layout = AppProtocol::frameLayout(frame, protocolTemplate);
    const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(frame, protocolTemplate);
    result.frameValid = parsed.ok && (!parsed.checksumChecked || parsed.checksumValid);
    result.checksumChecked = parsed.checksumChecked;
    result.checksumValid = parsed.checksumValid;
    result.summary = parsed.ok ? parsed.summary : parsed.errorMessage;

    if (!protocolTemplate.header.isEmpty()) {
        const ClampedSpan span = clampSpan(frame, 0, protocolTemplate.header.size());
        const bool matches = span.complete && (span.bytes == protocolTemplate.header);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("帧头");
        field.name = AppI18n::text("帧头");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = matches;
        if (matches) {
            field.decodedText = bytesToHex(protocolTemplate.header);
        } else if (!span.complete) {
            field.decodedText = AppI18n::text("帧长度不足");
        } else {
            field.decodedText = AppI18n::text("不匹配（预期 %1）").arg(bytesToHex(protocolTemplate.header));
        }
        result.fields.append(field);
    }

    if (protocolTemplate.addressSize > 0) {
        const ClampedSpan span = clampSpan(frame, protocolTemplate.addressOffset, protocolTemplate.addressSize);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("地址");
        field.name = AppI18n::text("设备地址");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = span.complete;
        field.decodedText = span.complete ? bytesToHex(span.bytes) : AppI18n::text("超出帧范围");
        result.fields.append(field);
    }

    if (protocolTemplate.lengthSize > 0) {
        const ClampedSpan span = clampSpan(frame, protocolTemplate.lengthOffset, protocolTemplate.lengthSize);
        const bool frameFits = layout.frameLength > 0 && frame.size() >= layout.frameLength;
        AppInspector::InspectedField field;
        field.section = AppI18n::text("长度");
        field.name = AppI18n::text("长度");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = span.complete && frameFits;
        if (!span.complete) {
            field.decodedText = AppI18n::text("超出帧范围");
        } else {
            field.decodedText = QStringLiteral("%1 (%2)")
                                    .arg(layout.lengthValue)
                                    .arg(AppProtocol::lengthModeLabel(protocolTemplate.lengthMode));
            if (!frameFits) {
                field.decodedText += QStringLiteral(" · ") + AppI18n::text("帧长度不足");
            }
        }
        result.fields.append(field);
    }

    if (protocolTemplate.commandSize > 0) {
        const ClampedSpan span = clampSpan(frame, protocolTemplate.commandOffset, protocolTemplate.commandSize);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("命令");
        field.name = AppI18n::text("命令");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = span.complete;
        field.decodedText = span.complete ? bytesToHex(span.bytes) : AppI18n::text("超出帧范围");
        result.fields.append(field);
    }

    if (layout.payloadLength > 0) {
        const ClampedSpan span = clampSpan(frame, protocolTemplate.payloadOffset, layout.payloadLength);
        const bool withinChecksum = protocolTemplate.payloadOffset >= 0 &&
                                    protocolTemplate.payloadOffset + layout.payloadLength <= layout.checksumOffset;
        AppInspector::InspectedField field;
        field.section = AppI18n::text("载荷");
        field.name = AppI18n::text("载荷");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = span.complete && withinChecksum;
        if (span.complete) {
            field.decodedText = QStringLiteral("%1 B").arg(span.length);
        } else {
            field.decodedText = AppI18n::text("帧长度不足（%1/%2 B）").arg(span.length).arg(layout.payloadLength);
        }
        result.fields.append(field);
    }

    for (const AppPlot::BinaryField &payloadField : protocolTemplate.payloadFields) {
        const int typeSize = AppPlot::binaryTypeSize(payloadField.type);
        const qint64 fieldOffset = static_cast<qint64>(protocolTemplate.payloadOffset) + payloadField.byteOffset;
        const ClampedSpan span = clampSpan(frame, fieldOffset, typeSize);
        const bool withinPayload = layout.payloadLength >= 0 && payloadField.byteOffset >= 0 && typeSize > 0 &&
                                   static_cast<qint64>(payloadField.byteOffset) + typeSize <= layout.payloadLength;

        AppInspector::InspectedField field;
        field.section = AppI18n::text("字段");
        field.name = payloadField.name;
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        if (!span.complete || typeSize <= 0) {
            field.ok = false;
            field.decodedText = AppI18n::text("超出帧范围");
        } else if (!withinPayload) {
            field.ok = false;
            field.decodedText = AppI18n::text("超出载荷范围");
        } else {
            double decoded = 0.0;
            if (decodeSingleBinaryField(span.bytes, payloadField, &decoded)) {
                field.ok = true;
                field.decodedText = QString::number(decoded, 'g', 12);
            } else {
                field.ok = false;
                field.decodedText = AppI18n::text("数值无效");
            }
        }
        result.fields.append(field);
    }

    if (AppProtocol::hasChecksum(protocolTemplate)) {
        const int csSize = AppProtocol::checksumSize(protocolTemplate);
        const ClampedSpan span = clampSpan(frame, layout.checksumOffset, csSize);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("校验");
        field.name = AppChecksum::isSupportedAlgorithm(protocolTemplate.checksumAlgorithm)
                         ? AppChecksum::labelForAlgorithm(protocolTemplate.checksumAlgorithm)
                         : protocolTemplate.checksumAlgorithm;
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);

        if (!span.complete || layout.checksumOffset <= protocolTemplate.checksumStart ||
            protocolTemplate.checksumStart < 0 || layout.checksumOffset > frame.size()) {
            field.ok = false;
            field.decodedText = QStringLiteral("ERR (") + AppI18n::text("超出帧范围") + QLatin1Char(')');
        } else {
            const int csOffset = static_cast<int>(layout.checksumOffset);
            const AppChecksum::ChecksumResult expected = AppChecksum::calculate(
                frame.mid(protocolTemplate.checksumStart, csOffset - protocolTemplate.checksumStart),
                protocolTemplate.checksumAlgorithm, protocolTemplate.checksumByteOrder);
            if (!expected.ok) {
                field.ok = false;
                field.decodedText = QStringLiteral("ERR (%1)").arg(expected.errorMessage);
            } else {
                const bool valid = parsed.checksumChecked ? parsed.checksumValid : (expected.bytes == span.bytes);
                field.ok = valid;
                if (valid) {
                    field.decodedText = QStringLiteral("OK");
                } else {
                    field.decodedText = QStringLiteral("ERR (") +
                                        AppI18n::text("预期 %1").arg(bytesToHex(expected.bytes)) + QLatin1Char(')');
                }
            }
        }
        result.fields.append(field);
    }

    if (!protocolTemplate.trailer.isEmpty()) {
        const ClampedSpan span = clampSpan(frame, layout.trailerOffset, protocolTemplate.trailer.size());
        const bool matches = span.complete && (span.bytes == protocolTemplate.trailer);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("帧尾");
        field.name = AppI18n::text("帧尾");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = bytesToHex(span.bytes);
        field.ok = matches;
        if (matches) {
            field.decodedText = bytesToHex(protocolTemplate.trailer);
        } else if (!span.complete) {
            field.decodedText = AppI18n::text("超出帧范围");
        } else {
            field.decodedText = AppI18n::text("不匹配（预期 %1）").arg(bytesToHex(protocolTemplate.trailer));
        }
        result.fields.append(field);
    }

    return result;
}

AppInspector::FrameInspection inspectTextFrame(const QByteArray &frame,
                                               const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    AppInspector::FrameInspection result;
    result.hasTemplate = true;
    result.templateName = protocolTemplate.name;

    const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(frame, protocolTemplate);
    result.frameValid = parsed.ok && (!parsed.checksumChecked || parsed.checksumValid);
    result.checksumChecked = parsed.checksumChecked;
    result.checksumValid = parsed.checksumValid;
    result.summary = parsed.ok ? parsed.summary : parsed.errorMessage;

    const QString terminator = unescapeControlTokens(protocolTemplate.textTerminator);
    int bodyEnd = static_cast<int>(frame.size());
    int termOffset = static_cast<int>(frame.size());
    int termLength = 0;
    bool hasTerminator = terminator.isEmpty();
    if (terminator == QStringLiteral("\n")) {
        const qsizetype nlPos = frame.indexOf('\n');
        if (nlPos >= 0) {
            bodyEnd =
                (nlPos > 0 && frame.at(nlPos - 1) == '\r') ? static_cast<int>(nlPos - 1) : static_cast<int>(nlPos);
            termOffset = bodyEnd;
            termLength = static_cast<int>(nlPos + 1) - bodyEnd;
            hasTerminator = true;
        }
    } else if (!terminator.isEmpty()) {
        const QByteArray termBytes = terminator.toUtf8();
        const qsizetype termPos = frame.indexOf(termBytes);
        if (termPos >= 0) {
            bodyEnd = static_cast<int>(termPos);
            termOffset = bodyEnd;
            termLength = static_cast<int>(termBytes.size());
            hasTerminator = true;
        }
    }

    const QByteArray prefixBytes = protocolTemplate.textPrefix.toUtf8();
    int payloadStart = 0;
    if (!prefixBytes.isEmpty()) {
        const ClampedSpan span = clampSpan(frame, 0, prefixBytes.size());
        const bool matches = span.complete && span.length <= bodyEnd && (span.bytes == prefixBytes);
        AppInspector::InspectedField field;
        field.section = AppI18n::text("帧头");
        field.name = AppI18n::text("前缀");
        field.byteOffset = span.offset;
        field.byteLength = span.length;
        field.rawText = QString::fromUtf8(span.bytes);
        field.ok = matches;
        field.decodedText =
            matches ? protocolTemplate.textPrefix : AppI18n::text("不匹配（预期 %1）").arg(protocolTemplate.textPrefix);
        result.fields.append(field);
        if (matches) {
            payloadStart = static_cast<int>(prefixBytes.size());
        }
    }

    const bool hasNmeaChecksum = AppProtocol::hasChecksum(protocolTemplate);
    int payloadEnd = bodyEnd;
    int starPos = -1;
    if (hasNmeaChecksum && bodyEnd > 0) {
        const qsizetype candidate = frame.left(bodyEnd).lastIndexOf('*');
        if (candidate >= payloadStart && candidate + 3 == bodyEnd) {
            starPos = static_cast<int>(candidate);
            payloadEnd = starPos;
        }
    }

    QByteArray delimBytes = unescapeControlTokens(protocolTemplate.textDelimiter).toUtf8();
    if (delimBytes.isEmpty()) {
        delimBytes = QByteArrayLiteral(",");
    }

    QVector<ByteSpan> tokenSpans;
    if (payloadEnd >= payloadStart) {
        int cursor = payloadStart;
        while (cursor <= payloadEnd) {
            const qsizetype sep = frame.indexOf(delimBytes, cursor);
            if (sep < 0 || sep >= payloadEnd) {
                tokenSpans.append(trimmedAsciiSpan(frame, {cursor, payloadEnd - cursor}));
                break;
            }
            tokenSpans.append(trimmedAsciiSpan(frame, {cursor, static_cast<int>(sep) - cursor}));
            cursor = static_cast<int>(sep + delimBytes.size());
        }
    }

    if (protocolTemplate.textAddressColumn >= 0) {
        AppInspector::InspectedField field;
        field.section = AppI18n::text("地址");
        field.name = AppI18n::text("设备地址");
        if (protocolTemplate.textAddressColumn < tokenSpans.size()) {
            const ByteSpan span = tokenSpans.at(protocolTemplate.textAddressColumn);
            field.byteOffset = span.offset;
            field.byteLength = span.length;
            field.rawText = QString::fromUtf8(frame.mid(span.offset, span.length));
            field.decodedText = field.rawText.trimmed();
            field.ok = !field.decodedText.isEmpty();
        } else {
            field.byteOffset = qBound(0, payloadEnd, static_cast<int>(frame.size()));
            field.byteLength = 0;
            field.decodedText = AppI18n::text("列不足");
            field.ok = false;
        }
        result.fields.append(field);
    }

    for (const AppProtocol::TextField &textField : protocolTemplate.textFields) {
        AppInspector::InspectedField field;
        field.section = AppI18n::text("字段");
        field.name = textField.name;
        if (textField.column >= 0 && textField.column < tokenSpans.size()) {
            const ByteSpan span = tokenSpans.at(textField.column);
            field.byteOffset = span.offset;
            field.byteLength = span.length;
            field.rawText = QString::fromUtf8(frame.mid(span.offset, span.length));
            bool numOk = false;
            const double rawValue = field.rawText.trimmed().toDouble(&numOk);
            if (numOk && std::isfinite(rawValue)) {
                const double scaled = rawValue * textField.scale + textField.add;
                if (std::isfinite(scaled)) {
                    field.decodedText = QString::number(scaled, 'g', 12);
                    field.ok = true;
                } else {
                    field.decodedText = AppI18n::text("数值无效");
                    field.ok = false;
                }
            } else {
                field.decodedText = AppI18n::text("数值无效");
                field.ok = false;
            }
        } else {
            field.byteOffset = qBound(0, payloadEnd, static_cast<int>(frame.size()));
            field.byteLength = 0;
            field.decodedText = AppI18n::text("列不足");
            field.ok = false;
        }
        result.fields.append(field);
    }

    if (hasNmeaChecksum) {
        AppInspector::InspectedField field;
        field.section = AppI18n::text("校验");
        field.name = QStringLiteral("NMEA XOR");
        if (starPos >= 0 && starPos + 3 <= bodyEnd) {
            field.byteOffset = starPos;
            field.byteLength = 3;
            field.rawText = QString::fromUtf8(frame.mid(starPos, 3));
            const QByteArray hexPart = frame.mid(starPos + 1, 2);
            if (!isAsciiHexDigit(hexPart.at(0)) || !isAsciiHexDigit(hexPart.at(1))) {
                field.ok = false;
                field.decodedText = QStringLiteral("ERR (") + AppI18n::text("校验字段格式无效") + QLatin1Char(')');
            } else {
                const int xorStart = protocolTemplate.textPrefix.startsWith(QLatin1Char('$')) ? 1 : 0;
                quint8 computed = 0;
                for (int i = xorStart; i < starPos; ++i) {
                    computed ^= static_cast<quint8>(frame.at(i));
                }
                const QString expectedHex = QStringLiteral("%1").arg(computed, 2, 16, QLatin1Char('0')).toUpper();
                bool hexOk = false;
                const quint8 actual = static_cast<quint8>(hexPart.toUInt(&hexOk, 16));
                const bool valid = parsed.checksumChecked ? parsed.checksumValid : (hexOk && actual == computed);
                field.ok = valid;
                if (valid) {
                    field.decodedText = QStringLiteral("OK");
                } else {
                    field.decodedText =
                        QStringLiteral("ERR (") + AppI18n::text("预期 %1").arg(expectedHex) + QLatin1Char(')');
                }
            }
        } else {
            field.byteOffset = qBound(0, bodyEnd, static_cast<int>(frame.size()));
            field.byteLength = 0;
            field.ok = false;
            field.decodedText = QStringLiteral("ERR (") + AppI18n::text("校验字段超出帧范围") + QLatin1Char(')');
        }
        result.fields.append(field);
    }

    if (!terminator.isEmpty()) {
        AppInspector::InspectedField field;
        field.section = AppI18n::text("帧尾");
        field.name = AppI18n::text("结束符");
        if (hasTerminator) {
            field.byteOffset = termOffset;
            field.byteLength = termLength;
            field.rawText = escapeControlTokens(frame.mid(termOffset, termLength));
            field.decodedText = field.rawText;
            field.ok = true;
        } else {
            field.byteOffset = static_cast<int>(frame.size());
            field.byteLength = 0;
            field.decodedText = AppI18n::text("帧尾不匹配");
            field.ok = false;
        }
        result.fields.append(field);
    }

    return result;
}

} // namespace

namespace AppInspector {

FrameInspection inspectFrame(const QByteArray &frame, const AppProtocol::ProtocolTemplate *protocolTemplate)
{
    if (!protocolTemplate) {
        return {};
    }
    if (protocolTemplate->format == AppProtocol::FrameFormat::Text) {
        return inspectTextFrame(frame, *protocolTemplate);
    }
    return inspectBinaryFrame(frame, *protocolTemplate);
}

FrameDiff diffFrames(const QByteArray &current, const QByteArray &baseline)
{
    FrameDiff diff;
    const int curSize = static_cast<int>(current.size());
    const int baseSize = static_cast<int>(baseline.size());
    const int commonSize = qMin(curSize, baseSize);
    const int maxSize = qMax(curSize, baseSize);

    diff.lengthDelta = curSize - baseSize;
    diff.currentByteKinds.fill(ByteDiffKind::Unchanged, curSize);

    for (int i = 0; i < maxSize; ++i) {
        if (i < commonSize) {
            const quint8 baseByte = static_cast<quint8>(baseline.at(i));
            const quint8 curByte = static_cast<quint8>(current.at(i));
            const quint8 mask = static_cast<quint8>(baseByte ^ curByte);
            if (mask == 0) {
                continue;
            }
            diff.currentByteKinds[i] = ByteDiffKind::Modified;
            ChangedByteDetail detail;
            detail.offset = i;
            detail.kind = ByteDiffKind::Modified;
            detail.baselineByte = baseByte;
            detail.currentByte = curByte;
            detail.xorMask = mask;
            QStringList transitions;
            for (int bit = 7; bit >= 0; --bit) {
                if ((mask & (1U << bit)) != 0) {
                    const int fromBit = (baseByte >> bit) & 1U;
                    const int toBit = (curByte >> bit) & 1U;
                    transitions.append(QStringLiteral("b%1:%2→%3").arg(bit).arg(fromBit).arg(toBit));
                    ++detail.changedBitCount;
                }
            }
            detail.bitTransitions = transitions.join(QStringLiteral(", "));
            ++diff.changedBytes;
            diff.changedBits += detail.changedBitCount;
            diff.changes.append(detail);
        } else if (i < curSize) {
            const quint8 curByte = static_cast<quint8>(current.at(i));
            diff.currentByteKinds[i] = ByteDiffKind::Added;
            ChangedByteDetail detail;
            detail.offset = i;
            detail.kind = ByteDiffKind::Added;
            detail.baselineByte = -1;
            detail.currentByte = curByte;
            detail.bitTransitions = AppI18n::text("新增字节");
            ++diff.changedBytes;
            diff.changes.append(detail);
        } else {
            const quint8 baseByte = static_cast<quint8>(baseline.at(i));
            ChangedByteDetail detail;
            detail.offset = i;
            detail.kind = ByteDiffKind::Removed;
            detail.baselineByte = baseByte;
            detail.currentByte = -1;
            detail.bitTransitions = AppI18n::text("删除字节");
            ++diff.changedBytes;
            diff.changes.append(detail);
        }
    }

    return diff;
}

} // namespace AppInspector
