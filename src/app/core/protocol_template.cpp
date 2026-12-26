#include "app/core/protocol_template.h"

#include "app/core/app_i18n.h"
#include "app/core/hex_utils.h"

#include <QtCore/QJsonValue>
#include <QtCore/QSet>
#include <QtCore/QStringList>
#include <QtCore/QtGlobal>

#include <cmath>
#include <cstring>

namespace {

constexpr int MaxProtocolFrameBytes = 1024 * 1024;

quint32 readUnsigned(const QByteArray &data, int offset, int size, AppChecksum::ByteOrder byteOrder)
{
    quint32 value = 0;
    if (byteOrder == AppChecksum::ByteOrder::LittleEndian) {
        for (int i = size - 1; i >= 0; --i) {
            value = (value << 8) | static_cast<unsigned char>(data.at(offset + i));
        }
        return value;
    }

    for (int i = 0; i < size; ++i) {
        value = (value << 8) | static_cast<unsigned char>(data.at(offset + i));
    }
    return value;
}

bool validLengthSize(int size) { return size == 0 || size == 1 || size == 2 || size == 4; }

int boundedOffset(int value) { return qBound(0, value, MaxProtocolFrameBytes); }

int boundedSize(int value) { return qBound(0, value, MaxProtocolFrameBytes); }

QString checksumStatusText(const AppProtocol::ParseResult &result)
{
    if (!result.checksumChecked) {
        return AppI18n::text("无校验");
    }
    return result.checksumValid ? AppI18n::text("校验正确") : AppI18n::text("校验错误");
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

bool isAsciiHexDigit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

QString normalizedTextChecksumMode(const QString &mode)
{
    const QString normalized = mode.trimmed().toLower();
    if (normalized.isEmpty()) {
        return AppProtocol::checksumNoneKey();
    }
    return normalized;
}

bool isSupportedTextChecksumMode(const QString &mode)
{
    const QString normalized = normalizedTextChecksumMode(mode);
    return normalized == AppProtocol::checksumNoneKey() || normalized == QStringLiteral("nmea-xor");
}

AppProtocol::ParseResult parseTextFrame(const QByteArray &frame, const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    AppProtocol::ParseResult result;
    if (frame.isEmpty()) {
        result.errorMessage = AppI18n::text("帧为空");
        return result;
    }
    const QString checksumMode = normalizedTextChecksumMode(protocolTemplate.textChecksumMode);
    if (!isSupportedTextChecksumMode(checksumMode)) {
        result.errorMessage = AppI18n::text("不支持的校验算法");
        return result;
    }

    const QString terminator = unescapeControlTokens(protocolTemplate.textTerminator);
    QByteArray body;
    int frameLength = 0;
    if (terminator == QStringLiteral("\n")) {
        const qsizetype nlPos = frame.indexOf('\n');
        if (nlPos < 0) {
            result.errorMessage = AppI18n::text("帧尾不匹配");
            return result;
        }
        frameLength = int(nlPos + 1);
        body = (nlPos > 0 && frame.at(nlPos - 1) == '\r') ? frame.left(nlPos - 1) : frame.left(nlPos);
    } else if (!terminator.isEmpty()) {
        const QByteArray termBytes = terminator.toUtf8();
        const qsizetype termPos = frame.indexOf(termBytes);
        if (termPos < 0) {
            result.errorMessage = AppI18n::text("帧尾不匹配");
            return result;
        }
        frameLength = int(termPos + termBytes.size());
        body = frame.left(termPos);
    } else {
        frameLength = int(frame.size());
        body = frame;
    }

    if (frameLength <= 0 || frameLength > MaxProtocolFrameBytes) {
        result.errorMessage = AppI18n::text("解析出的帧长度无效");
        return result;
    }
    result.frameLength = frameLength;

    const QByteArray prefixBytes = protocolTemplate.textPrefix.toUtf8();
    if (!prefixBytes.isEmpty() && !body.startsWith(prefixBytes)) {
        result.errorMessage = AppI18n::text("帧头不匹配");
        return result;
    }

    if (checksumMode == QStringLiteral("nmea-xor")) {
        const qsizetype starPos = body.lastIndexOf('*');
        if (starPos < prefixBytes.size() || starPos + 3 != body.size()) {
            result.errorMessage = AppI18n::text("校验字段超出帧范围");
            return result;
        }
        const QByteArray hexPart = body.mid(starPos + 1, 2);
        if (!isAsciiHexDigit(hexPart.at(0)) || !isAsciiHexDigit(hexPart.at(1))) {
            result.errorMessage = AppI18n::text("校验字段格式无效");
            return result;
        }
        bool hexOk = false;
        const quint8 expected = static_cast<quint8>(hexPart.toUInt(&hexOk, 16));
        if (!hexOk) {
            result.errorMessage = AppI18n::text("校验字段格式无效");
            return result;
        }
        const qsizetype xorStart = protocolTemplate.textPrefix.startsWith(QLatin1Char('$')) ? 1 : 0;
        quint8 computed = 0;
        for (qsizetype i = xorStart; i < starPos; ++i) {
            computed ^= static_cast<quint8>(body.at(i));
        }
        result.checksum = hexPart;
        result.checksumChecked = true;
        result.checksumValid = (computed == expected);
        result.payload = body.mid(prefixBytes.size(), starPos - prefixBytes.size());
    } else {
        result.payload = body.mid(prefixBytes.size());
    }

    const QString prefixText =
        protocolTemplate.textPrefix.isEmpty() ? QStringLiteral("-") : protocolTemplate.textPrefix;
    result.summary = AppI18n::text("%1 · TEXT %2 · LEN %3 · PAYLOAD %4 B · %5")
                         .arg(protocolTemplate.name, prefixText)
                         .arg(result.frameLength)
                         .arg(result.payload.size())
                         .arg(checksumStatusText(result));
    if (frame.size() > frameLength) {
        result.summary += AppI18n::text(" · 余 %1 B").arg(frame.size() - frameLength);
    }
    result.ok = true;
    return result;
}

} // namespace

namespace AppProtocol {

bool operator==(const TextField &left, const TextField &right)
{
    return left.name == right.name && left.column == right.column && left.scale == right.scale && left.add == right.add;
}

QString frameFormatKey(FrameFormat format)
{
    return format == FrameFormat::Text ? QStringLiteral("text") : QStringLiteral("binary");
}

FrameFormat frameFormatFromKey(const QString &key)
{
    return key.trimmed().toLower() == QStringLiteral("text") ? FrameFormat::Text : FrameFormat::Binary;
}

QString lengthModeKey(LengthMode mode)
{
    return mode == LengthMode::FrameLength ? QStringLiteral("frame") : QStringLiteral("payload");
}

LengthMode lengthModeFromKey(const QString &key)
{
    return key.trimmed().toLower() == QStringLiteral("frame") ? LengthMode::FrameLength : LengthMode::PayloadLength;
}

QString lengthModeLabel(LengthMode mode)
{
    return mode == LengthMode::FrameLength ? AppI18n::text("整帧长度") : AppI18n::text("载荷长度");
}

QString checksumNoneKey() { return QStringLiteral("none"); }

bool hasChecksum(const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format == FrameFormat::Text) {
        return normalizedTextChecksumMode(protocolTemplate.textChecksumMode) == QStringLiteral("nmea-xor");
    }
    return protocolTemplate.checksumAlgorithm.trimmed().toLower() != checksumNoneKey();
}

int checksumSize(const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format == FrameFormat::Text) {
        return hasChecksum(protocolTemplate) ? 2 : 0;
    }
    return hasChecksum(protocolTemplate) ? AppChecksum::widthForAlgorithm(protocolTemplate.checksumAlgorithm) : 0;
}

ProtocolTemplate defaultTemplate()
{
    ProtocolTemplate item;
    item.name = AppI18n::text("示例模板");
    item.header = QByteArray::fromHex("AA55");
    item.lengthOffset = 2;
    item.lengthSize = 1;
    item.lengthMode = LengthMode::PayloadLength;
    item.lengthByteOrder = AppChecksum::ByteOrder::BigEndian;
    item.commandOffset = 3;
    item.commandSize = 1;
    item.payloadOffset = 4;
    item.payloadLength = 0;
    item.checksumAlgorithm = QStringLiteral("crc16-modbus");
    item.checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
    return item;
}

ProtocolTemplate defaultTextTemplate()
{
    ProtocolTemplate item;
    item.name = AppI18n::text("文本帧模板");
    item.format = FrameFormat::Text;
    item.textPrefix = QStringLiteral("$MOTOR,");
    item.textDelimiter = QStringLiteral(",");
    item.textTerminator = QStringLiteral("\n");
    item.textAddressColumn = 0;
    item.textChecksumMode = QStringLiteral("nmea-xor");
    item.textFields = {
        {QStringLiteral("Speed"), 1, 1.0, 0.0},
        {QStringLiteral("Current"), 2, 1.0, 0.0},
        {QStringLiteral("Temp"), 3, 1.0, 0.0},
    };
    return item;
}

QList<ProtocolTemplate> defaultTemplates() { return {defaultTemplate()}; }

bool operator==(const ProtocolTemplate &left, const ProtocolTemplate &right)
{
    return left.name == right.name && left.format == right.format && left.header == right.header &&
           left.lengthOffset == right.lengthOffset && left.lengthSize == right.lengthSize &&
           left.lengthMode == right.lengthMode && left.lengthByteOrder == right.lengthByteOrder &&
           left.commandOffset == right.commandOffset && left.commandSize == right.commandSize &&
           left.payloadOffset == right.payloadOffset && left.payloadLength == right.payloadLength &&
           left.checksumAlgorithm == right.checksumAlgorithm && left.checksumByteOrder == right.checksumByteOrder &&
           left.checksumStart == right.checksumStart && left.trailer == right.trailer &&
           left.payloadFields == right.payloadFields && left.addressOffset == right.addressOffset &&
           left.addressSize == right.addressSize && left.textPrefix == right.textPrefix &&
           left.textDelimiter == right.textDelimiter && left.textTerminator == right.textTerminator &&
           left.textAddressColumn == right.textAddressColumn && left.textChecksumMode == right.textChecksumMode &&
           left.textFields == right.textFields && left.timestampField == right.timestampField &&
           (left.timestampUnitSeconds == right.timestampUnitSeconds ||
            qFuzzyCompare(left.timestampUnitSeconds, right.timestampUnitSeconds));
}

ProtocolTemplate fromJson(const QJsonObject &object)
{
    ProtocolTemplate item = defaultTemplate();
    item.format = frameFormatFromKey(object.value(QStringLiteral("format")).toString(QStringLiteral("binary")));
    item.name = object.value(QStringLiteral("name")).toString(item.name).trimmed();
    item.header =
        QByteArray::fromHex(object.value(QStringLiteral("header")).toString(bytesToHex(item.header)).toLatin1());
    item.lengthOffset = boundedOffset(object.value(QStringLiteral("lengthOffset")).toInt(item.lengthOffset));
    item.lengthSize = object.value(QStringLiteral("lengthSize")).toInt(item.lengthSize);
    if (!validLengthSize(item.lengthSize)) {
        item.lengthSize = defaultTemplate().lengthSize;
    }
    item.lengthMode =
        lengthModeFromKey(object.value(QStringLiteral("lengthMode")).toString(lengthModeKey(item.lengthMode)));
    item.lengthByteOrder = AppChecksum::byteOrderFromKey(
        object.value(QStringLiteral("lengthByteOrder")).toString(AppChecksum::byteOrderKey(item.lengthByteOrder)));
    item.commandOffset = boundedOffset(object.value(QStringLiteral("commandOffset")).toInt(item.commandOffset));
    item.commandSize = boundedSize(object.value(QStringLiteral("commandSize")).toInt(item.commandSize));
    item.payloadOffset = boundedOffset(object.value(QStringLiteral("payloadOffset")).toInt(item.payloadOffset));
    item.payloadLength = boundedSize(object.value(QStringLiteral("payloadLength")).toInt(item.payloadLength));
    item.checksumAlgorithm = object.value(QStringLiteral("checksumAlgorithm")).toString(item.checksumAlgorithm);
    item.checksumByteOrder = AppChecksum::byteOrderFromKey(
        object.value(QStringLiteral("checksumByteOrder")).toString(AppChecksum::byteOrderKey(item.checksumByteOrder)));
    item.checksumStart = boundedOffset(object.value(QStringLiteral("checksumStart")).toInt(item.checksumStart));
    item.trailer =
        QByteArray::fromHex(object.value(QStringLiteral("trailer")).toString(bytesToHex(item.trailer)).toLatin1());
    item.addressOffset = boundedOffset(object.value(QStringLiteral("addressOffset")).toInt());
    item.addressSize = object.value(QStringLiteral("addressSize")).toInt();
    if (!validLengthSize(item.addressSize)) {
        item.addressSize = 0;
    }
    AppPlot::ParserConfig fields;
    QString fieldsError;
    if (AppPlot::parserConfigFromJson({{QStringLiteral("protocol"), QStringLiteral("binary")},
                                       {QStringLiteral("binaryFields"), object.value(QStringLiteral("payloadFields"))}},
                                      &fields, &fieldsError)) {
        item.payloadFields = fields.binaryFields.mid(0, AppPlot::MaximumChannels);
    }
    if (item.format == FrameFormat::Text) {
        item.textPrefix = object.value(QStringLiteral("textPrefix")).toString();
        item.textDelimiter = object.value(QStringLiteral("textDelimiter")).toString(QStringLiteral(","));
        item.textTerminator = object.value(QStringLiteral("textTerminator")).toString(QStringLiteral("\n"));
        item.textAddressColumn = qBound(-1, object.value(QStringLiteral("textAddressColumn")).toInt(-1), 1024);
        const QString mode =
            normalizedTextChecksumMode(object.value(QStringLiteral("textChecksumMode")).toString(checksumNoneKey()));
        item.textChecksumMode = isSupportedTextChecksumMode(mode) ? mode : checksumNoneKey();
        const QJsonArray textFieldsArray = object.value(QStringLiteral("textFields")).toArray();
        item.textFields.clear();
        for (const QJsonValue &entry : textFieldsArray) {
            if (!entry.isObject() || item.textFields.size() >= AppPlot::MaximumChannels) {
                continue;
            }
            const QJsonObject fieldObj = entry.toObject();
            TextField field;
            field.name = fieldObj.value(QStringLiteral("name")).toString().simplified();
            if (field.name.isEmpty()) {
                continue;
            }
            field.column = qBound(0, fieldObj.value(QStringLiteral("column")).toInt(0), 1024);
            const double scale = fieldObj.value(QStringLiteral("scale")).toDouble(1.0);
            const double add = fieldObj.value(QStringLiteral("add")).toDouble(0.0);
            field.scale = std::isfinite(scale) ? scale : 1.0;
            field.add = std::isfinite(add) ? add : 0.0;
            item.textFields.append(field);
        }
    }
    item.timestampField = object.value(QStringLiteral("timestampField")).toString().trimmed();
    const double tsUnit = object.value(QStringLiteral("timestampUnitSeconds")).toDouble(0.001);
    item.timestampUnitSeconds = (std::isfinite(tsUnit) && tsUnit > 0.0) ? tsUnit : 0.001;
    if (item.name.isEmpty()) {
        item.name = item.format == FrameFormat::Text ? defaultTextTemplate().name : defaultTemplate().name;
    }
    return item;
}

QJsonObject toJson(const ProtocolTemplate &protocolTemplate)
{
    QJsonObject object;
    object.insert(QStringLiteral("name"), protocolTemplate.name);
    object.insert(QStringLiteral("header"), bytesToHex(protocolTemplate.header));
    object.insert(QStringLiteral("lengthOffset"), protocolTemplate.lengthOffset);
    object.insert(QStringLiteral("lengthSize"), protocolTemplate.lengthSize);
    object.insert(QStringLiteral("lengthMode"), lengthModeKey(protocolTemplate.lengthMode));
    object.insert(QStringLiteral("lengthByteOrder"), AppChecksum::byteOrderKey(protocolTemplate.lengthByteOrder));
    object.insert(QStringLiteral("commandOffset"), protocolTemplate.commandOffset);
    object.insert(QStringLiteral("commandSize"), protocolTemplate.commandSize);
    object.insert(QStringLiteral("payloadOffset"), protocolTemplate.payloadOffset);
    object.insert(QStringLiteral("payloadLength"), protocolTemplate.payloadLength);
    object.insert(QStringLiteral("checksumAlgorithm"), protocolTemplate.checksumAlgorithm);
    object.insert(QStringLiteral("checksumByteOrder"), AppChecksum::byteOrderKey(protocolTemplate.checksumByteOrder));
    object.insert(QStringLiteral("checksumStart"), protocolTemplate.checksumStart);
    object.insert(QStringLiteral("trailer"), bytesToHex(protocolTemplate.trailer));
    object.insert(
        QStringLiteral("payloadFields"),
        AppPlot::parserConfigToJson(payloadParserConfig(protocolTemplate)).value(QStringLiteral("binaryFields")));
    object.insert(QStringLiteral("addressOffset"), protocolTemplate.addressOffset);
    object.insert(QStringLiteral("addressSize"), protocolTemplate.addressSize);
    if (protocolTemplate.format == FrameFormat::Text) {
        object.insert(QStringLiteral("format"), frameFormatKey(protocolTemplate.format));
        object.insert(QStringLiteral("textPrefix"), protocolTemplate.textPrefix);
        object.insert(QStringLiteral("textDelimiter"), protocolTemplate.textDelimiter);
        object.insert(QStringLiteral("textTerminator"), protocolTemplate.textTerminator);
        object.insert(QStringLiteral("textAddressColumn"), protocolTemplate.textAddressColumn);
        object.insert(QStringLiteral("textChecksumMode"), protocolTemplate.textChecksumMode);
        QJsonArray textFieldsArray;
        for (const TextField &field : protocolTemplate.textFields) {
            QJsonObject fieldObj;
            fieldObj.insert(QStringLiteral("name"), field.name);
            fieldObj.insert(QStringLiteral("column"), field.column);
            fieldObj.insert(QStringLiteral("scale"), field.scale);
            fieldObj.insert(QStringLiteral("add"), field.add);
            textFieldsArray.append(fieldObj);
        }
        object.insert(QStringLiteral("textFields"), textFieldsArray);
    }
    const QString trimmedTimestampField = protocolTemplate.timestampField.trimmed();
    if (!trimmedTimestampField.isEmpty()) {
        object.insert(QStringLiteral("timestampField"), trimmedTimestampField);
    }
    const double tsUnit =
        (std::isfinite(protocolTemplate.timestampUnitSeconds) && protocolTemplate.timestampUnitSeconds > 0.0)
            ? protocolTemplate.timestampUnitSeconds
            : 0.001;
    object.insert(QStringLiteral("timestampUnitSeconds"), tsUnit);
    return object;
}

AppPlot::ParserConfig payloadParserConfig(const ProtocolTemplate &protocolTemplate)
{
    AppPlot::ParserConfig config;
    config.protocol = AppPlot::Protocol::Binary;
    config.binarySource = AppPlot::BinarySource::Payload;
    config.binaryFields = protocolTemplate.payloadFields;
    return config;
}

qint64 requiredPayloadBytes(const ProtocolTemplate &protocolTemplate)
{
    qint64 required = 0;
    for (const auto &field : protocolTemplate.payloadFields) {
        required = qMax(required, qint64(field.byteOffset) + AppPlot::binaryTypeSize(field.type));
    }
    return required;
}

QString payloadConfigurationError(const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format == FrameFormat::Text) {
        if (protocolTemplate.textFields.size() > AppPlot::MaximumChannels) {
            return AppI18n::text("最多定义 %1 个载荷字段").arg(AppPlot::MaximumChannels);
        }
        if (unescapeControlTokens(protocolTemplate.textDelimiter).isEmpty()) {
            return AppI18n::text("文本帧分隔符不能为空");
        }
        if (protocolTemplate.textAddressColumn < -1 || protocolTemplate.textAddressColumn > 1024) {
            return AppI18n::text("设备地址列索引无效");
        }
        if (!isSupportedTextChecksumMode(protocolTemplate.textChecksumMode)) {
            return AppI18n::text("不支持的校验算法");
        }
        QSet<QString> names;
        for (const auto &field : protocolTemplate.textFields) {
            const QString name = field.name.simplified();
            if (name.isEmpty() || names.contains(name)) {
                return AppI18n::text("载荷字段名称不能为空或重复");
            }
            names.insert(name);
            if (field.column < 0 || field.column > 1024 || !std::isfinite(field.scale) || !std::isfinite(field.add)) {
                return AppI18n::text("载荷字段 %1 的范围或换算参数无效").arg(name);
            }
        }
        return {};
    }

    if (protocolTemplate.payloadFields.size() > AppPlot::MaximumChannels) {
        return AppI18n::text("最多定义 %1 个载荷字段").arg(AppPlot::MaximumChannels);
    }
    if (!validLengthSize(protocolTemplate.addressSize) || protocolTemplate.addressOffset < 0 ||
        protocolTemplate.addressOffset > MaxProtocolFrameBytes - protocolTemplate.addressSize) {
        return AppI18n::text("设备地址字段范围无效");
    }
    QSet<QString> names;
    for (const auto &field : protocolTemplate.payloadFields) {
        const QString name = field.name.simplified();
        if (name.isEmpty() || names.contains(name)) {
            return AppI18n::text("载荷字段名称不能为空或重复");
        }
        names.insert(name);
        const int size = AppPlot::binaryTypeSize(field.type);
        const int limit = protocolTemplate.payloadLength > 0 ? protocolTemplate.payloadLength : MaxProtocolFrameBytes;
        if (size <= 0 || field.byteOffset < 0 || field.byteOffset > limit - size || !std::isfinite(field.scale) ||
            !std::isfinite(field.add)) {
            return AppI18n::text("载荷字段 %1 的范围或换算参数无效").arg(name);
        }
    }
    return {};
}

QList<ProtocolTemplate> listFromJson(const QJsonArray &array)
{
    QList<ProtocolTemplate> items;
    items.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (value.isObject()) {
            items.append(fromJson(value.toObject()));
        }
    }
    return items.isEmpty() ? defaultTemplates() : items;
}

QJsonArray listToJson(const QList<ProtocolTemplate> &protocolTemplates)
{
    QJsonArray array;
    for (const ProtocolTemplate &item : protocolTemplates) {
        array.append(toJson(item));
    }
    return array;
}

FrameLayout frameLayout(const QByteArray &frame, const ProtocolTemplate &protocolTemplate)
{
    FrameLayout layout;
    const int checksumBytes = checksumSize(protocolTemplate);
    const int trailerBytes = int(protocolTemplate.trailer.size());
    if (protocolTemplate.lengthSize > 0 && protocolTemplate.lengthOffset >= 0 &&
        protocolTemplate.lengthOffset + protocolTemplate.lengthSize <= frame.size()) {
        layout.lengthValue = readUnsigned(frame, protocolTemplate.lengthOffset, protocolTemplate.lengthSize,
                                          protocolTemplate.lengthByteOrder);
    }

    layout.frameLength = frame.size();
    if (protocolTemplate.lengthSize > 0 && protocolTemplate.lengthMode == LengthMode::FrameLength) {
        layout.frameLength = layout.lengthValue;
    } else if (protocolTemplate.payloadLength > 0) {
        layout.frameLength =
            qint64(protocolTemplate.payloadOffset) + protocolTemplate.payloadLength + checksumBytes + trailerBytes;
    } else if (protocolTemplate.lengthSize > 0) {
        layout.frameLength = qint64(protocolTemplate.payloadOffset) + layout.lengthValue + checksumBytes + trailerBytes;
    }
    layout.trailerOffset = layout.frameLength - trailerBytes;
    layout.checksumOffset = layout.trailerOffset - checksumBytes;
    layout.payloadLength = protocolTemplate.payloadLength > 0 ? protocolTemplate.payloadLength
                                                              : layout.checksumOffset - protocolTemplate.payloadOffset;
    return layout;
}

ParseResult parseFrame(const QByteArray &frame, const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format == FrameFormat::Text) {
        return parseTextFrame(frame, protocolTemplate);
    }

    ParseResult result;
    if (frame.isEmpty()) {
        result.errorMessage = AppI18n::text("帧为空");
        return result;
    }
    if (!protocolTemplate.header.isEmpty() && !frame.startsWith(protocolTemplate.header)) {
        result.errorMessage = AppI18n::text("帧头不匹配");
        return result;
    }
    if (!validLengthSize(protocolTemplate.lengthSize)) {
        result.errorMessage = AppI18n::text("长度字段字节数应为 0、1、2 或 4");
        return result;
    }
    if (hasChecksum(protocolTemplate) && !AppChecksum::isSupportedAlgorithm(protocolTemplate.checksumAlgorithm)) {
        result.errorMessage = AppI18n::text("不支持的校验算法");
        return result;
    }

    const int checksumBytes = checksumSize(protocolTemplate);
    if (protocolTemplate.lengthSize > 0 &&
        (protocolTemplate.lengthOffset < 0 ||
         protocolTemplate.lengthOffset + protocolTemplate.lengthSize > frame.size())) {
        result.errorMessage = AppI18n::text("长度字段超出帧范围");
        return result;
    }
    const FrameLayout layout = frameLayout(frame, protocolTemplate);
    result.lengthValue = layout.lengthValue;

    if (layout.frameLength <= 0 || layout.frameLength > MaxProtocolFrameBytes) {
        result.errorMessage = AppI18n::text("解析出的帧长度无效");
        return result;
    }
    const int frameLength = int(layout.frameLength);
    if (frame.size() < frameLength) {
        result.errorMessage = AppI18n::text("帧长度不足：需要 %1 B，当前 %2 B").arg(frameLength).arg(frame.size());
        return result;
    }

    const QByteArray currentFrame = frame.left(frameLength);
    result.frameLength = frameLength;
    if (!protocolTemplate.trailer.isEmpty() && !currentFrame.endsWith(protocolTemplate.trailer)) {
        result.errorMessage = AppI18n::text("帧尾不匹配");
        return result;
    }

    if (protocolTemplate.commandSize > 0) {
        if (protocolTemplate.commandOffset < 0 ||
            protocolTemplate.commandOffset + protocolTemplate.commandSize > currentFrame.size()) {
            result.errorMessage = AppI18n::text("命令字字段超出帧范围");
            return result;
        }
        result.command = currentFrame.mid(protocolTemplate.commandOffset, protocolTemplate.commandSize);
    }

    if (layout.payloadLength < 0 || protocolTemplate.payloadOffset < 0 ||
        protocolTemplate.payloadOffset + layout.payloadLength > layout.checksumOffset) {
        result.errorMessage = AppI18n::text("载荷字段超出帧范围");
        return result;
    }
    result.payload = currentFrame.mid(protocolTemplate.payloadOffset, int(layout.payloadLength));

    if (checksumBytes > 0) {
        if (layout.checksumOffset <= 0) {
            result.errorMessage = AppI18n::text("校验字段超出帧范围");
            return result;
        }
        const int checksumOffset = int(layout.checksumOffset);
        if (protocolTemplate.checksumStart >= checksumOffset) {
            result.errorMessage = AppI18n::text("校验起始偏移应小于校验位置 %1").arg(checksumOffset);
            return result;
        }
        result.checksum = currentFrame.mid(checksumOffset, checksumBytes);
        const AppChecksum::ChecksumResult checksum = AppChecksum::calculate(
            currentFrame.mid(protocolTemplate.checksumStart, checksumOffset - protocolTemplate.checksumStart),
            protocolTemplate.checksumAlgorithm, protocolTemplate.checksumByteOrder);
        if (!checksum.ok) {
            result.errorMessage = checksum.errorMessage;
            return result;
        }
        result.checksumChecked = true;
        result.checksumValid = checksum.bytes == result.checksum;
    }

    const QString commandText = result.command.isEmpty() ? QStringLiteral("-") : bytesToHex(result.command);
    result.summary = AppI18n::text("%1 · CMD %2 · LEN %3 · PAYLOAD %4 B · %5")
                         .arg(protocolTemplate.name, commandText)
                         .arg(result.frameLength)
                         .arg(result.payload.size())
                         .arg(checksumStatusText(result));
    if (frame.size() > frameLength) {
        result.summary += AppI18n::text(" · 余 %1 B").arg(frame.size() - frameLength);
    }
    result.ok = true;
    return result;
}

QString extractTextAddress(const QByteArray &frame, const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format != FrameFormat::Text || protocolTemplate.textAddressColumn < 0) {
        return {};
    }
    const ParseResult parsed = parseFrame(frame, protocolTemplate);
    if (!parsed.ok) {
        return {};
    }
    QString delimiter = unescapeControlTokens(protocolTemplate.textDelimiter);
    if (delimiter.isEmpty()) {
        delimiter = QStringLiteral(",");
    }
    const QStringList columns = QString::fromUtf8(parsed.payload).split(delimiter, Qt::KeepEmptyParts);
    if (protocolTemplate.textAddressColumn >= columns.size()) {
        return {};
    }
    return columns.at(protocolTemplate.textAddressColumn).trimmed();
}

AppPlot::PlotSample extractTextFieldSamples(const ProtocolTemplate &protocolTemplate, const QByteArray &payload)
{
    AppPlot::PlotSample samples;
    if (protocolTemplate.format != FrameFormat::Text || protocolTemplate.textFields.isEmpty()) {
        return samples;
    }
    QString delimiter = unescapeControlTokens(protocolTemplate.textDelimiter);
    if (delimiter.isEmpty()) {
        delimiter = QStringLiteral(",");
    }
    const QStringList columns = QString::fromUtf8(payload).split(delimiter, Qt::KeepEmptyParts);
    samples.reserve(protocolTemplate.textFields.size());
    for (const TextField &field : protocolTemplate.textFields) {
        if (field.column < 0 || field.column >= columns.size()) {
            continue;
        }
        bool ok = false;
        const double raw = columns.at(field.column).trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(raw)) {
            continue;
        }
        const double scaled = raw * field.scale + field.add;
        if (!std::isfinite(scaled)) {
            continue;
        }
        samples.append({field.name.simplified(), scaled});
    }
    return samples;
}

QList<DecodedFrame> takeFrames(QByteArray &buffer, const QByteArray &bytes, const ProtocolTemplate &item, bool stream)
{
    if (item.format == FrameFormat::Text) {
        QList<DecodedFrame> frames;
        const QString terminator = unescapeControlTokens(item.textTerminator);
        const bool delimited = !terminator.isEmpty();
        if (!stream || !delimited) {
            buffer.clear();
        }
        buffer.append(bytes);
        if (buffer.size() > MaxProtocolFrameBytes * 2) {
            buffer = buffer.right(MaxProtocolFrameBytes);
        }
        const QByteArray prefixBytes = item.textPrefix.toUtf8();
        const QByteArray termBytes = terminator.toUtf8();
        while (!buffer.isEmpty()) {
            if (!prefixBytes.isEmpty()) {
                const qsizetype prefixPos = buffer.indexOf(prefixBytes);
                if (prefixPos < 0) {
                    buffer = buffer.right(qMax(0, int(prefixBytes.size()) - 1));
                    break;
                }
                if (prefixPos > 0) {
                    buffer.remove(0, prefixPos);
                }
            }
            qsizetype termEnd = -1;
            if (terminator == QStringLiteral("\n")) {
                const qsizetype nlPos = buffer.indexOf('\n');
                if (nlPos >= 0) {
                    termEnd = nlPos + 1;
                }
            } else if (!termBytes.isEmpty()) {
                const qsizetype termPos = buffer.indexOf(termBytes);
                if (termPos >= 0) {
                    termEnd = termPos + termBytes.size();
                }
            } else {
                termEnd = buffer.size();
            }
            if (termEnd < 0) {
                if (stream) {
                    break;
                }
                buffer.clear();
                break;
            }
            const ParseResult parsed = parseTextFrame(buffer.left(termEnd), item);
            if (!parsed.ok || (parsed.checksumChecked && !parsed.checksumValid)) {
                buffer.remove(0, 1);
                continue;
            }
            frames.append({buffer.left(parsed.frameLength), parsed});
            buffer.remove(0, parsed.frameLength);
        }
        if (!stream || !delimited) {
            buffer.clear();
        }
        return frames;
    }

    QList<DecodedFrame> frames;
    const bool delimited = item.lengthSize > 0 || item.payloadLength > 0;
    if (!stream || !delimited)
        buffer.clear();
    buffer.append(bytes);
    if (buffer.size() > MaxProtocolFrameBytes * 2)
        buffer = buffer.right(MaxProtocolFrameBytes);
    while (!buffer.isEmpty()) {
        if (!item.header.isEmpty()) {
            const auto header = buffer.indexOf(item.header);
            if (header < 0) {
                buffer = buffer.right(qMax(0, int(item.header.size()) - 1));
                break;
            }
            buffer.remove(0, header);
        }
        const qint64 prefix = qMax<qint64>(item.header.size(), qint64(item.lengthOffset) + item.lengthSize);
        if (item.lengthSize > 0 && buffer.size() < prefix)
            break;
        const auto layout = frameLayout(buffer, item);
        if (layout.frameLength <= 0 || layout.frameLength > MaxProtocolFrameBytes) {
            buffer.remove(0, 1);
            continue;
        }
        if (buffer.size() < layout.frameLength) {
            if (stream)
                break;
            // This record has ended, so this candidate cannot finish within it.
            // A raw stream has no such boundary: keep waiting for its payload.
            buffer.remove(0, 1);
            continue;
        }
        const auto parsed = parseFrame(buffer, item);
        if (!parsed.ok || (parsed.checksumChecked && !parsed.checksumValid)) {
            buffer.remove(0, 1);
            continue;
        }
        frames.append({buffer.left(parsed.frameLength), parsed});
        buffer.remove(0, parsed.frameLength);
    }
    if (!stream || !delimited)
        buffer.clear();
    return frames;
}

QByteArray exampleFrame(const ProtocolTemplate &protocolTemplate)
{
    if (protocolTemplate.format == FrameFormat::Text) {
        if (!payloadConfigurationError(protocolTemplate).isEmpty()) {
            return {};
        }
        int maxColumn = protocolTemplate.textAddressColumn;
        for (const TextField &field : protocolTemplate.textFields) {
            maxColumn = qMax(maxColumn, field.column);
        }
        if (maxColumn < 0) {
            maxColumn = 2;
        }
        QStringList columns(maxColumn + 1, QStringLiteral("0"));
        if (protocolTemplate.textAddressColumn >= 0) {
            columns[protocolTemplate.textAddressColumn] = QStringLiteral("01");
        }
        for (int index = 0; index < protocolTemplate.textFields.size(); ++index) {
            const TextField &field = protocolTemplate.textFields.at(index);
            columns[field.column] = QString::number(10.0 * (index + 1) + 0.5 * index, 'f', 1);
        }
        const QString delimiter = unescapeControlTokens(protocolTemplate.textDelimiter);
        QByteArray frame = protocolTemplate.textPrefix.toUtf8() + columns.join(delimiter).toUtf8();
        if (normalizedTextChecksumMode(protocolTemplate.textChecksumMode) == QStringLiteral("nmea-xor")) {
            const qsizetype xorStart = protocolTemplate.textPrefix.startsWith(QLatin1Char('$')) ? 1 : 0;
            quint8 computed = 0;
            for (qsizetype i = xorStart; i < frame.size(); ++i) {
                computed ^= static_cast<quint8>(frame.at(i));
            }
            frame.append('*');
            frame.append(QStringLiteral("%1").arg(computed, 2, 16, QLatin1Char('0')).toUpper().toLatin1());
        }
        frame.append(unescapeControlTokens(protocolTemplate.textTerminator).toUtf8());
        return frame;
    }

    const qint64 requestedPayloadSize = protocolTemplate.payloadLength > 0
                                            ? protocolTemplate.payloadLength
                                            : qMax<qint64>(4, requiredPayloadBytes(protocolTemplate));
    if (requestedPayloadSize > 4096 || !payloadConfigurationError(protocolTemplate).isEmpty()) {
        return {};
    }
    const int payloadSize = int(requestedPayloadSize);
    const qint64 checksumOffset = static_cast<qint64>(protocolTemplate.payloadOffset) + payloadSize;
    const int checksumBytes = checksumSize(protocolTemplate);
    if (protocolTemplate.payloadOffset < 0 || checksumOffset > 4096 || checksumOffset <= 0 ||
        protocolTemplate.header.size() > checksumOffset || protocolTemplate.lengthOffset < 0 ||
        protocolTemplate.lengthOffset + protocolTemplate.lengthSize > checksumOffset ||
        protocolTemplate.commandOffset < 0 ||
        protocolTemplate.commandOffset + protocolTemplate.commandSize > checksumOffset ||
        (checksumBytes > 0 && protocolTemplate.checksumStart >= checksumOffset)) {
        return {};
    }
    QByteArray frame(static_cast<int>(checksumOffset), '\0');
    if (protocolTemplate.addressSize > 0 && protocolTemplate.addressOffset >= 0 &&
        protocolTemplate.addressOffset + protocolTemplate.addressSize <= checksumOffset) {
        frame[protocolTemplate.addressOffset] = '\x01';
    }
    frame.replace(0, protocolTemplate.header.size(), protocolTemplate.header);
    if (protocolTemplate.commandSize > 0) {
        frame[protocolTemplate.commandOffset] = '\x01';
    }
    const QByteArray payload = QByteArray::fromHex("6400C800");
    for (int index = 0; index < payloadSize; ++index) {
        frame[protocolTemplate.payloadOffset + index] = payload.at(index % payload.size());
    }
    for (int index = 0; index < protocolTemplate.payloadFields.size(); ++index) {
        const auto &field = protocolTemplate.payloadFields.at(index);
        const int size = AppPlot::binaryTypeSize(field.type);
        quint64 raw = field.type == AppPlot::BinaryType::UInt8 ? 1 : 100 + 100 * index;
        if (field.type == AppPlot::BinaryType::Int16) {
            raw = quint16(1234 + 100 * index);
        } else if (field.type == AppPlot::BinaryType::Int8 || field.type == AppPlot::BinaryType::Int32 ||
                   field.type == AppPlot::BinaryType::Int64) {
            raw = quint64(qint64(-100));
        } else if (field.type == AppPlot::BinaryType::Float32) {
            const float value = 12.5f + index;
            quint32 bits = 0;
            std::memcpy(&bits, &value, sizeof(value));
            raw = bits;
        } else if (field.type == AppPlot::BinaryType::Float64) {
            const double value = 12.5 + index;
            std::memcpy(&raw, &value, sizeof(value));
        }
        for (int byte = 0; byte < size; ++byte) {
            const int target = field.byteOrder == AppPlot::ByteOrder::LittleEndian ? byte : size - byte - 1;
            frame[protocolTemplate.payloadOffset + field.byteOffset + target] = char((raw >> (byte * 8)) & 0xff);
        }
    }
    quint32 length = protocolTemplate.lengthMode == LengthMode::FrameLength
                         ? frame.size() + checksumBytes + protocolTemplate.trailer.size()
                         : payloadSize;
    if (protocolTemplate.lengthSize > 0 && protocolTemplate.lengthSize < 4 &&
        length >= (quint32(1) << (protocolTemplate.lengthSize * 8)))
        return {};
    for (int index = 0; index < protocolTemplate.lengthSize; ++index) {
        const int byteIndex = protocolTemplate.lengthByteOrder == AppChecksum::ByteOrder::LittleEndian
                                  ? index
                                  : protocolTemplate.lengthSize - index - 1;
        frame[protocolTemplate.lengthOffset + byteIndex] = static_cast<char>(length & 0xff);
        length >>= 8;
    }
    if (checksumBytes > 0) {
        const AppChecksum::ChecksumResult checksum =
            AppChecksum::calculate(frame.mid(protocolTemplate.checksumStart), protocolTemplate.checksumAlgorithm,
                                   protocolTemplate.checksumByteOrder);
        if (!checksum.ok) {
            return {};
        }
        frame.append(checksum.bytes);
    }
    frame.append(protocolTemplate.trailer);
    return frame;
}

} // namespace AppProtocol
