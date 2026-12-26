#pragma once

#include <QtCore/QMutex>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QVariant>
#include <QtCore/QVariantList>

#include <atomic>
#include <functional>
#include <memory>

class QJSEngine;
class QJSValue;

class ScriptBridge : public QObject
{
    Q_OBJECT

  public:
    using SendCallback = std::function<bool(const QString &payload, const QString &lineEnding, QString *error)>;
    using SendWithIdCallback =
        std::function<bool(const QString &payload, const QString &lineEnding, qint64 *txRecordId, QString *error)>;
    using StringCallback = std::function<QString()>;
    using RecordsCallback = std::function<QVariantList()>;
    using RecordsSinceCallback = std::function<QVariantList(qint64 afterRecordId)>;
    using NextRecordIdCallback = std::function<qint64()>;
    using StopCallback = std::function<bool()>;

    explicit ScriptBridge(QObject *parent = nullptr);

    void setSendTextCallback(SendCallback callback);
    void setSendHexCallback(SendCallback callback);
    void setSendTextWithIdCallback(SendWithIdCallback callback);
    void setSendHexWithIdCallback(SendWithIdCallback callback);
    void setReceivedTextCallback(StringCallback callback);
    void setReceivedHexCallback(StringCallback callback);
    void setLastRxTextCallback(StringCallback callback);
    void setLastRxHexCallback(StringCallback callback);
    void setRecordsCallback(RecordsCallback callback);
    void setRecordsSinceCallback(RecordsSinceCallback callback);
    void setNextRecordIdCallback(NextRecordIdCallback callback);
    void setStopCallback(StopCallback callback);
    void initializeWaitCursor();

    Q_INVOKABLE bool sendText(const QString &payload, const QString &lineEnding = QString());
    Q_INVOKABLE bool sendHex(const QString &payload, const QString &lineEnding = QString());
    Q_INVOKABLE QString receivedText() const;
    Q_INVOKABLE QString receivedHex() const;
    Q_INVOKABLE QString lastRxText() const;
    Q_INVOKABLE QString lastRxHex() const;
    Q_INVOKABLE QVariantList records() const;
    Q_INVOKABLE QVariant waitFor(const QString &pattern, int timeoutMs = 5000,
                                 const QString &mode = QStringLiteral("text"), qint64 afterRecordId = -1);
    Q_INVOKABLE void log(const QString &message);
    Q_INVOKABLE void sleep(int milliseconds);
    Q_INVOKABLE bool stopRequested() const;
    Q_INVOKABLE QString lastError() const;

  signals:
    void logMessage(const QString &message);

  private:
    bool sendWithCallback(const SendWithIdCallback &callback, const QString &payload, const QString &lineEnding);
    QString stringFromCallback(const StringCallback &callback) const;

    SendWithIdCallback m_sendTextCallback;
    SendWithIdCallback m_sendHexCallback;
    StringCallback m_receivedTextCallback;
    StringCallback m_receivedHexCallback;
    StringCallback m_lastRxTextCallback;
    StringCallback m_lastRxHexCallback;
    RecordsCallback m_recordsCallback;
    RecordsSinceCallback m_recordsSinceCallback;
    NextRecordIdCallback m_nextRecordIdCallback;
    StopCallback m_stopCallback;
    qint64 m_lastWaitCursorId = -1;
    QString m_lastError;
};

class ScriptRunner : public QObject
{
    Q_OBJECT

  public:
    explicit ScriptRunner(QObject *parent = nullptr);
    ~ScriptRunner() override;

    void setSendTextCallback(ScriptBridge::SendCallback callback);
    void setSendHexCallback(ScriptBridge::SendCallback callback);
    void setSendTextWithIdCallback(ScriptBridge::SendWithIdCallback callback);
    void setSendHexWithIdCallback(ScriptBridge::SendWithIdCallback callback);
    void setReceivedTextCallback(ScriptBridge::StringCallback callback);
    void setReceivedHexCallback(ScriptBridge::StringCallback callback);
    void setLastRxTextCallback(ScriptBridge::StringCallback callback);
    void setLastRxHexCallback(ScriptBridge::StringCallback callback);
    void setRecordsCallback(ScriptBridge::RecordsCallback callback);
    void setRecordsSinceCallback(ScriptBridge::RecordsSinceCallback callback);
    void setNextRecordIdCallback(ScriptBridge::NextRecordIdCallback callback);
    void requestStop();
    // Shared with callbacks so they can stop waiting on another thread once the
    // script is stopped, even after this runner has been destroyed.
    std::shared_ptr<const std::atomic_bool> stopFlag() const;

  public slots:
    void runScript(const QString &script, const QString &fileName);

  signals:
    void started();
    void logMessage(const QString &message);
    void finished(bool ok, const QString &message);

  private:
    bool stopRequested() const;
    QString errorText(const QJSValue &value, const QStringList &stackTrace) const;

    ScriptBridge::SendWithIdCallback m_sendTextCallback;
    ScriptBridge::SendWithIdCallback m_sendHexCallback;
    ScriptBridge::StringCallback m_receivedTextCallback;
    ScriptBridge::StringCallback m_receivedHexCallback;
    ScriptBridge::StringCallback m_lastRxTextCallback;
    ScriptBridge::StringCallback m_lastRxHexCallback;
    ScriptBridge::RecordsCallback m_recordsCallback;
    ScriptBridge::RecordsSinceCallback m_recordsSinceCallback;
    ScriptBridge::NextRecordIdCallback m_nextRecordIdCallback;
    mutable QMutex m_engineMutex;
    QJSEngine *m_engine = nullptr;
    std::shared_ptr<std::atomic_bool> m_stopRequested = std::make_shared<std::atomic_bool>(false);
};
