#include "app/core/anomaly_trigger.h"

#include "app/core/app_i18n.h"
#include "app/core/hex_utils.h"
#include "app/core/plot_value_parser.h"

#include <QtCore/QRegularExpression>

#include <cmath>

namespace {

void setError(QString *error, const QString &message)
{
    if (error) {
        *error = message;
    }
}

} // namespace

namespace AppTrigger {

QString modeKey(Mode mode)
{
    switch (mode) {
    case Mode::ProtocolError:
        return QStringLiteral("protocol_error");
    case Mode::TextContains:
        return QStringLiteral("text");
    case Mode::RegexMatch:
        return QStringLiteral("regex");
    case Mode::HexContains:
        return QStringLiteral("hex");
    case Mode::FieldOutOfRange:
        return QStringLiteral("field_range");
    case Mode::IdleTimeout:
        return QStringLiteral("timeout");
    }
    return QStringLiteral("protocol_error");
}

Mode modeFromKey(const QString &key)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized == QStringLiteral("text")) {
        return Mode::TextContains;
    }
    if (normalized == QStringLiteral("regex")) {
        return Mode::RegexMatch;
    }
    if (normalized == QStringLiteral("hex")) {
        return Mode::HexContains;
    }
    if (normalized == QStringLiteral("field_range")) {
        return Mode::FieldOutOfRange;
    }
    if (normalized == QStringLiteral("timeout")) {
        return Mode::IdleTimeout;
    }
    return Mode::ProtocolError;
}

bool validateConfig(const Config &config, bool protocolEnabled, QString *error)
{
    switch (config.mode) {
    case Mode::ProtocolError:
        if (!protocolEnabled) {
            setError(error, AppI18n::text("协议错误触发需要先启用协议模板"));
            return false;
        }
        return true;

    case Mode::TextContains:
        if (config.pattern.isEmpty()) {
            setError(error, AppI18n::text("触发关键词不能为空"));
            return false;
        }
        return true;

    case Mode::RegexMatch: {
        if (config.pattern.isEmpty()) {
            setError(error, AppI18n::text("正则表达式不能为空"));
            return false;
        }
        const QRegularExpression re(config.pattern);
        if (!re.isValid()) {
            setError(error, AppI18n::text("正则表达式无效：%1").arg(re.errorString()));
            return false;
        }
        return true;
    }

    case Mode::HexContains: {
        const HexParseResult parsed = parseHexPayload(config.pattern);
        if (!parsed.ok) {
            setError(error, parsed.errorMessage);
            return false;
        }
        if (parsed.bytes.isEmpty()) {
            setError(error, AppI18n::text("HEX 特征字节不能为空"));
            return false;
        }
        return true;
    }

    case Mode::FieldOutOfRange:
        if (!protocolEnabled) {
            setError(error, AppI18n::text("字段越限触发需要先启用协议模板"));
            return false;
        }
        if (config.fieldName.trimmed().isEmpty()) {
            setError(error, AppI18n::text("请指定要监控的协议字段名"));
            return false;
        }
        if (!config.minValue.has_value() && !config.maxValue.has_value()) {
            setError(error, AppI18n::text("请至少设置下限或上限阈值"));
            return false;
        }
        if ((config.minValue.has_value() && !std::isfinite(*config.minValue)) ||
            (config.maxValue.has_value() && !std::isfinite(*config.maxValue))) {
            setError(error, AppI18n::text("阈值必须为有效数值"));
            return false;
        }
        if (config.minValue.has_value() && config.maxValue.has_value() && *config.minValue > *config.maxValue) {
            setError(error, AppI18n::text("下限阈值不能大于上限阈值"));
            return false;
        }
        return true;

    case Mode::IdleTimeout:
        if (config.idleTimeoutMs < 50) {
            setError(error, AppI18n::text("静默超时时间至少为 50 ms"));
            return false;
        }
        return true;
    }

    return false;
}

MatchResult evaluateRecord(const Config &config, const QByteArray &rxBytes, const QString &displayText,
                           const AppProtocol::ProtocolTemplate *activeTemplate)
{
    MatchResult result;

    switch (config.mode) {
    case Mode::ProtocolError: {
        if (!activeTemplate || rxBytes.isEmpty()) {
            return result;
        }
        const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(rxBytes, *activeTemplate);
        if (!parsed.ok) {
            result.matched = true;
            result.reason = parsed.errorMessage.isEmpty() ? AppI18n::text("协议帧解析错误") : parsed.errorMessage;
            return result;
        }
        if (parsed.checksumChecked && !parsed.checksumValid) {
            result.matched = true;
            result.reason = AppI18n::text("协议校验错误");
            return result;
        }
        return result;
    }

    case Mode::TextContains: {
        if (config.pattern.isEmpty()) {
            return result;
        }
        const Qt::CaseSensitivity sensitivity = config.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
        if (displayText.contains(config.pattern, sensitivity)) {
            result.matched = true;
            result.reason = AppI18n::text("命中文本：%1").arg(config.pattern);
        }
        return result;
    }

    case Mode::RegexMatch: {
        if (config.pattern.isEmpty()) {
            return result;
        }
        const QRegularExpression::PatternOptions options =
            config.caseSensitive ? QRegularExpression::NoPatternOption : QRegularExpression::CaseInsensitiveOption;
        const QRegularExpression re(config.pattern, options);
        if (!re.isValid()) {
            return result;
        }
        const QRegularExpressionMatch match = re.match(displayText);
        if (match.hasMatch()) {
            result.matched = true;
            result.reason = AppI18n::text("命中正则：%1").arg(match.captured(0));
        }
        return result;
    }

    case Mode::HexContains: {
        const HexParseResult parsedHex = parseHexPayload(config.pattern);
        if (!parsedHex.ok || parsedHex.bytes.isEmpty()) {
            return result;
        }
        if (rxBytes.contains(parsedHex.bytes)) {
            result.matched = true;
            result.reason = AppI18n::text("命中 HEX：%1").arg(bytesToHex(parsedHex.bytes));
        }
        return result;
    }

    case Mode::FieldOutOfRange: {
        if (!activeTemplate || rxBytes.isEmpty()) {
            return result;
        }
        const QString targetField = config.fieldName.trimmed();
        if (targetField.isEmpty() || (!config.minValue.has_value() && !config.maxValue.has_value())) {
            return result;
        }
        const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(rxBytes, *activeTemplate);
        if (!parsed.ok || (parsed.checksumChecked && !parsed.checksumValid)) {
            return result;
        }

        AppPlot::PlotSample sample;
        if (activeTemplate->format == AppProtocol::FrameFormat::Text) {
            sample = AppProtocol::extractTextFieldSamples(*activeTemplate, parsed.payload);
        } else {
            const QVector<AppPlot::PlotSample> samples = AppPlot::extractSamples(
                AppProtocol::payloadParserConfig(*activeTemplate), QString(), rxBytes, parsed.payload);
            if (!samples.isEmpty()) {
                sample = samples.first();
            }
        }

        for (const AppPlot::PlotValue &item : sample) {
            if (item.name.trimmed().compare(targetField, Qt::CaseInsensitive) != 0) {
                continue;
            }
            if (!std::isfinite(item.value)) {
                return result;
            }
            const bool belowMin = config.minValue.has_value() && item.value < *config.minValue;
            const bool aboveMax = config.maxValue.has_value() && item.value > *config.maxValue;
            if (belowMin || aboveMax) {
                result.matched = true;
                result.fieldValue = item.value;
                result.reason = AppI18n::text("%1 = %2 越限").arg(item.name, QString::number(item.value, 'g', 8));
            }
            return result;
        }
        return result;
    }

    case Mode::IdleTimeout:
        return result;
    }

    return result;
}

} // namespace AppTrigger
