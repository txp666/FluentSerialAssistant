#include "app/core/script_runner.h"

#include "app/core/app_i18n.h"
#include "app/core/hex_utils.h"

#include <QtCore/QElapsedTimer>
#include <QtCore/QMutexLocker>
#include <QtCore/QRegularExpression>
#include <QtCore/QThread>
#include <QtCore/QVariantMap>
#include <QtQml/QJSEngine>
#include <QtQml/QJSValue>

#include <utility>

namespace {

QString normalizedLineEnding(QString value)
{
    value = value.trimmed().toLower();
    if (value == QStringLiteral("cr") || value == QStringLiteral("lf") || value == QStringLiteral("crlf")) {
        return value;
    }
    return QStringLiteral("none");
}

ScriptBridge::SendWithIdCallback wrapSendCallback(ScriptBridge::SendCallback callback)
{
    if (!callback) {
        return {};
    }
    return [cb = std::move(callback)](const QString &payload, const QString &lineEnding, qint64 *txRecordId,
                                      QString *error) {
        if (txRecordId) {
            *txRecordId = -1;
        }
        return cb(payload, lineEnding, error);
    };
}

} // namespace

ScriptBridge::ScriptBridge(QObject *parent) : QObject(parent) {}

void ScriptBridge::setSendTextCallback(SendCallback callback)
{
    m_sendTextCallback = wrapSendCallback(std::move(callback));
}

void ScriptBridge::setSendHexCallback(SendCallback callback)
{
    m_sendHexCallback = wrapSendCallback(std::move(callback));
}

void ScriptBridge::setSendTextWithIdCallback(SendWithIdCallback callback) { m_sendTextCallback = std::move(callback); }

void ScriptBridge::setSendHexWithIdCallback(SendWithIdCallback callback) { m_sendHexCallback = std::move(callback); }

void ScriptBridge::setReceivedTextCallback(StringCallback callback) { m_receivedTextCallback = std::move(callback); }

void ScriptBridge::setReceivedHexCallback(StringCallback callback) { m_receivedHexCallback = std::move(callback); }

void ScriptBridge::setLastRxTextCallback(StringCallback callback) { m_lastRxTextCallback = std::move(callback); }

void ScriptBridge::setLastRxHexCallback(StringCallback callback) { m_lastRxHexCallback = std::move(callback); }

void ScriptBridge::setRecordsCallback(RecordsCallback callback) { m_recordsCallback = std::move(callback); }

void ScriptBridge::setRecordsSinceCallback(RecordsSinceCallback callback)
{
    m_recordsSinceCallback = std::move(callback);
}

void ScriptBridge::setNextRecordIdCallback(NextRecordIdCallback callback)
{
    m_nextRecordIdCallback = std::move(callback);
}

void ScriptBridge::setStopCallback(StopCallback callback) { m_stopCallback = std::move(callback); }

void ScriptBridge::initializeWaitCursor()
{
    m_lastWaitCursorId = m_nextRecordIdCallback ? (m_nextRecordIdCallback() - 1) : -1;
}

bool ScriptBridge::sendText(const QString &payload, const QString &lineEnding)
{
    return sendWithCallback(m_sendTextCallback, payload, lineEnding);
}

bool ScriptBridge::sendHex(const QString &payload, const QString &lineEnding)
{
    return sendWithCallback(m_sendHexCallback, payload, lineEnding);
}

QString ScriptBridge::receivedText() const { return stringFromCallback(m_receivedTextCallback); }

QString ScriptBridge::receivedHex() const { return stringFromCallback(m_receivedHexCallback); }

QString ScriptBridge::lastRxText() const { return stringFromCallback(m_lastRxTextCallback); }

QString ScriptBridge::lastRxHex() const { return stringFromCallback(m_lastRxHexCallback); }

QVariantList ScriptBridge::records() const { return m_recordsCallback ? m_recordsCallback() : QVariantList(); }

QVariant ScriptBridge::waitFor(const QString &pattern, int timeoutMs, const QString &mode, qint64 afterRecordId)
{
    if (stopRequested()) {
        m_lastError = AppI18n::text("脚本已停止");
        return {};
    }
    if (!m_recordsSinceCallback) {
        m_lastError = AppI18n::text("脚本等待接口不可用");
        return {};
    }

    const QString normalizedMode = mode.trimmed().toLower();
    if (normalizedMode != QStringLiteral("text") && normalizedMode != QStringLiteral("hex") &&
        normalizedMode != QStringLiteral("regex")) {
        m_lastError = AppI18n::text("等待匹配模式无效");
        return {};
    }
    if (pattern.isEmpty()) {
        m_lastError = AppI18n::text("等待匹配内容不能为空");
        return {};
    }

    QString compactHexPattern;
    QRegularExpression regex;
    if (normalizedMode == QStringLiteral("hex")) {
        const HexParseResult parsed = parseHexPayload(pattern);
        if (!parsed.ok || parsed.bytes.isEmpty()) {
            m_lastError = parsed.errorMessage.isEmpty() ? AppI18n::text("HEX 匹配内容无效") : parsed.errorMessage;
            return {};
        }
        compactHexPattern = QString::fromLatin1(parsed.bytes.toHex()).toUpper();
    } else if (normalizedMode == QStringLiteral("regex")) {
        regex = QRegularExpression(pattern);
        if (!regex.isValid()) {
            m_lastError = AppI18n::text("正则表达式无效：%1").arg(regex.errorString());
            return {};
        }
    }

    const int boundedTimeout = qBound(1, timeoutMs, 600000);
    qint64 cursor = (afterRecordId >= 0) ? afterRecordId : m_lastWaitCursorId;
    QElapsedTimer timer;
    timer.start();

    while (true) {
        const QVariantList records = m_recordsSinceCallback(cursor);
        for (const QVariant &entry : records) {
            const QVariantMap map = entry.toMap();
            const qint64 recordId = map.value(QStringLiteral("id"), -1).toLongLong();
            if (recordId > cursor) {
                cursor = recordId;
            }
            if (map.value(QStringLiteral("direction")).toString() != QStringLiteral("rx")) {
                continue;
            }

            bool matched = false;
            if (normalizedMode == QStringLiteral("text")) {
                matched = map.value(QStringLiteral("text")).toString().contains(pattern);
            } else if (normalizedMode == QStringLiteral("hex")) {
                QString compactRecordHex = map.value(QStringLiteral("hex")).toString();
                compactRecordHex.remove(QLatin1Char(' '));
                matched = compactRecordHex.contains(compactHexPattern, Qt::CaseInsensitive);
            } else if (normalizedMode == QStringLiteral("regex")) {
                matched = regex.match(map.value(QStringLiteral("text")).toString()).hasMatch();
            }

            if (matched) {
                if (recordId >= 0) {
                    m_lastWaitCursorId = recordId;
                }
                m_lastError.clear();
                return map;
            }
        }

        if (stopRequested()) {
            m_lastError = AppI18n::text("脚本已停止");
            return {};
        }
        const qint64 elapsed = timer.elapsed();
        if (elapsed >= boundedTimeout) {
            m_lastError = AppI18n::text("等待响应超时");
            return {};
        }
        const int remaining = static_cast<int>(boundedTimeout - elapsed);
        QThread::msleep(static_cast<unsigned long>(qMin(remaining, 10)));
    }
}

void ScriptBridge::log(const QString &message)
{
    // Only sends set lastError, so a script can log before checking it.
    emit logMessage(message);
}

void ScriptBridge::sleep(int milliseconds)
{
    const int duration = qBound(0, milliseconds, 600000);
    QElapsedTimer timer;
    timer.start();
    while (!stopRequested() && timer.elapsed() < duration) {
        const int remaining = duration - static_cast<int>(timer.elapsed());
        QThread::msleep(static_cast<unsigned long>(qMin(remaining, 50)));
    }
}

bool ScriptBridge::stopRequested() const { return m_stopCallback ? m_stopCallback() : false; }

QString ScriptBridge::lastError() const { return m_lastError; }

bool ScriptBridge::sendWithCallback(const SendWithIdCallback &callback, const QString &payload,
                                    const QString &lineEnding)
{
    if (stopRequested()) {
        m_lastError = AppI18n::text("脚本已停止");
        emit logMessage(QStringLiteral("[ERROR] %1").arg(m_lastError));
        return false;
    }
    if (!callback) {
        m_lastError = AppI18n::text("脚本发送接口不可用");
        emit logMessage(QStringLiteral("[ERROR] %1").arg(m_lastError));
        return false;
    }

    qint64 txRecordId = -1;
    QString error;
    const bool ok = callback(payload, normalizedLineEnding(lineEnding), &txRecordId, &error);
    if (!ok) {
        m_lastError = error.isEmpty() ? AppI18n::text("发送失败") : error;
        emit logMessage(QStringLiteral("[ERROR] %1").arg(m_lastError));
        return false;
    }
    if (txRecordId >= 0) {
        m_lastWaitCursorId = txRecordId;
    } else if (m_nextRecordIdCallback) {
        m_lastWaitCursorId = m_nextRecordIdCallback() - 1;
    }
    m_lastError.clear();
    return true;
}

QString ScriptBridge::stringFromCallback(const StringCallback &callback) const
{
    return callback ? callback() : QString();
}

ScriptRunner::ScriptRunner(QObject *parent) : QObject(parent) {}

ScriptRunner::~ScriptRunner() { requestStop(); }

void ScriptRunner::setSendTextCallback(ScriptBridge::SendCallback callback)
{
    m_sendTextCallback = wrapSendCallback(std::move(callback));
}

void ScriptRunner::setSendHexCallback(ScriptBridge::SendCallback callback)
{
    m_sendHexCallback = wrapSendCallback(std::move(callback));
}

void ScriptRunner::setSendTextWithIdCallback(ScriptBridge::SendWithIdCallback callback)
{
    m_sendTextCallback = std::move(callback);
}

void ScriptRunner::setSendHexWithIdCallback(ScriptBridge::SendWithIdCallback callback)
{
    m_sendHexCallback = std::move(callback);
}

void ScriptRunner::setReceivedTextCallback(ScriptBridge::StringCallback callback)
{
    m_receivedTextCallback = std::move(callback);
}

void ScriptRunner::setReceivedHexCallback(ScriptBridge::StringCallback callback)
{
    m_receivedHexCallback = std::move(callback);
}

void ScriptRunner::setLastRxTextCallback(ScriptBridge::StringCallback callback)
{
    m_lastRxTextCallback = std::move(callback);
}

void ScriptRunner::setLastRxHexCallback(ScriptBridge::StringCallback callback)
{
    m_lastRxHexCallback = std::move(callback);
}

void ScriptRunner::setRecordsCallback(ScriptBridge::RecordsCallback callback)
{
    m_recordsCallback = std::move(callback);
}

void ScriptRunner::setRecordsSinceCallback(ScriptBridge::RecordsSinceCallback callback)
{
    m_recordsSinceCallback = std::move(callback);
}

void ScriptRunner::setNextRecordIdCallback(ScriptBridge::NextRecordIdCallback callback)
{
    m_nextRecordIdCallback = std::move(callback);
}

void ScriptRunner::requestStop()
{
    m_stopRequested->store(true);
    QMutexLocker locker(&m_engineMutex);
    if (m_engine) {
        m_engine->setInterrupted(true);
    }
}

void ScriptRunner::runScript(const QString &script, const QString &fileName)
{
    // Each workbench run owns a new runner. Preserve cancellation requested
    // before the worker thread has entered this method.
    emit started();

    if (script.trimmed().isEmpty()) {
        emit finished(false, AppI18n::text("脚本为空"));
        return;
    }

    QJSEngine engine;
    {
        QMutexLocker locker(&m_engineMutex);
        m_engine = &engine;
        if (stopRequested()) {
            engine.setInterrupted(true);
        }
    }

    ScriptBridge bridge;
    bridge.setSendTextWithIdCallback(m_sendTextCallback);
    bridge.setSendHexWithIdCallback(m_sendHexCallback);
    bridge.setReceivedTextCallback(m_receivedTextCallback);
    bridge.setReceivedHexCallback(m_receivedHexCallback);
    bridge.setLastRxTextCallback(m_lastRxTextCallback);
    bridge.setLastRxHexCallback(m_lastRxHexCallback);
    bridge.setRecordsCallback(m_recordsCallback);
    bridge.setRecordsSinceCallback(m_recordsSinceCallback);
    bridge.setNextRecordIdCallback(m_nextRecordIdCallback);
    bridge.setStopCallback([this]() { return stopRequested(); });
    bridge.initializeWaitCursor();
    connect(&bridge, &ScriptBridge::logMessage, this, &ScriptRunner::logMessage);

    engine.globalObject().setProperty(QStringLiteral("serial"), engine.newQObject(&bridge));

    QStringList stackTrace;
    const QString effectiveName = fileName.trimmed().isEmpty() ? QStringLiteral("script.js") : fileName;
    const QJSValue result = engine.evaluate(script, effectiveName, 1, &stackTrace);
    {
        QMutexLocker locker(&m_engineMutex);
        m_engine = nullptr;
    }

    if (stopRequested()) {
        emit finished(false, AppI18n::text("脚本已停止"));
        return;
    }
    if (result.isError()) {
        emit finished(false, errorText(result, stackTrace));
        return;
    }

    emit finished(true, AppI18n::text("脚本执行完成"));
}

std::shared_ptr<const std::atomic_bool> ScriptRunner::stopFlag() const { return m_stopRequested; }

bool ScriptRunner::stopRequested() const { return m_stopRequested->load(); }

QString ScriptRunner::errorText(const QJSValue &value, const QStringList &stackTrace) const
{
    const int line = value.property(QStringLiteral("lineNumber")).toInt();
    QString message = line > 0 ? AppI18n::text("第 %1 行：%2").arg(line).arg(value.toString()) : value.toString();
    if (!stackTrace.isEmpty()) {
        message.append(QStringLiteral("\n"));
        message.append(stackTrace.join(QLatin1Char('\n')));
    }
    return message;
}
