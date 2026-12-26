#include "app/view/workbench/workbench_page_internal.h"

#include "app/core/script_runner.h"

#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QSemaphore>
#include <QtCore/QThread>
#include <QtCore/QTime>
#include <QtCore/QVariantMap>

#include <memory>

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

namespace {

using StopFlag = std::shared_ptr<const std::atomic_bool>;

struct ScriptSendResult
{
    bool ok = false;
    qint64 txRecordId = -1;
    QString error;
};

// Runs a script request on the page's thread and waits for the result. The
// wait ends once the script is stopped: a page being destroyed stops the script
// and then waits for this thread, so a blocking wait here would deadlock.
template <typename Result, typename Function>
bool callOnPage(const QPointer<WorkbenchPage> &page, const StopFlag &stopped, Function function, Result *result)
{
    struct Call
    {
        QSemaphore done;
        Result value{};
    };
    const auto call = std::make_shared<Call>();
    if (!page || !QMetaObject::invokeMethod(
                     page.data(),
                     [call, function]() {
                         call->value = function();
                         call->done.release();
                     },
                     Qt::QueuedConnection)) {
        return false;
    }
    while (!call->done.tryAcquire(1, 20)) {
        if (stopped->load()) {
            return false;
        }
    }
    *result = std::move(call->value);
    return true;
}

template <typename Result>
std::function<Result()> pageSnapshot(const QPointer<WorkbenchPage> &page, const StopFlag &stopped,
                                     Result (WorkbenchPage::*snapshot)() const)
{
    return [page, stopped, snapshot]() {
        Result value;
        callOnPage(page, stopped, [page, snapshot]() { return (page.data()->*snapshot)(); }, &value);
        return value;
    };
}

QString normalizedScriptLineEnding(QString value)
{
    value = value.trimmed().toLower();
    if (value == QStringLiteral("cr") || value == QStringLiteral("lf") || value == QStringLiteral("crlf")) {
        return value;
    }
    return QStringLiteral("none");
}

QString scriptFileFilter() { return AppI18n::text("JavaScript 文件 (*.js);;所有文件 (*)"); }

QString scriptExample()
{
    return QStringLiteral("// serial.sendText(text, lineEnding)  lineEnding: none | cr | lf | crlf\n"
                          "// serial.sendHex(hex, lineEnding)\n"
                          "// serial.receivedText(), serial.receivedHex(), serial.lastRxText(), serial.records()\n"
                          "serial.log('records: ' + serial.records().length);\n"
                          "serial.sendText('AT', 'crlf');\n"
                          "serial.sleep(200);\n"
                          "serial.log('last rx: ' + serial.lastRxText());\n");
}

QString timestampedScriptLog(const QString &message)
{
    return QStringLiteral("[%1] %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message);
}

} // namespace

void WorkbenchPage::updateScriptActionState()
{
    const bool running = m_scriptRunning || m_scriptRunner != nullptr;
    const bool hasScript = m_scriptEdit && !m_scriptEdit->toPlainText().trimmed().isEmpty();

    if (m_scriptEdit) {
        m_scriptEdit->setEnabled(!running);
    }
    if (m_scriptLoadButton) {
        m_scriptLoadButton->setEnabled(!running);
    }
    if (m_scriptSaveButton) {
        m_scriptSaveButton->setEnabled(!running && hasScript);
    }
    if (m_scriptExampleButton) {
        m_scriptExampleButton->setEnabled(!running);
    }
    if (m_scriptRunButton) {
        m_scriptRunButton->setEnabled(!running && hasScript);
    }
    if (m_scriptStopButton) {
        m_scriptStopButton->setEnabled(running);
    }
    if (m_scriptClearLogButton) {
        m_scriptClearLogButton->setEnabled(m_scriptLogEdit && !m_scriptLogEdit->toPlainText().isEmpty());
    }
}

void WorkbenchPage::loadScriptFile()
{
    const QString path = QFileDialog::getOpenFileName(
        this, AppI18n::text("载入脚本"),
        m_scriptFilePath.isEmpty() ? defaultExportFolder() : QFileInfo(m_scriptFilePath).path(), scriptFileFilter());
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        showError(AppI18n::text("载入脚本失败"), file.errorString());
        return;
    }

    m_scriptEdit->setPlainText(QString::fromUtf8(file.readAll()));
    m_scriptFilePath = path;
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(QFileInfo(path).fileName());
    }
    appendScriptLog(AppI18n::text("已载入脚本：%1").arg(path));
    updateScriptActionState();
}

void WorkbenchPage::saveScriptFile()
{
    if (!m_scriptEdit) {
        return;
    }

    QString path = m_scriptFilePath;
    if (path.isEmpty()) {
        path = QFileDialog::getSaveFileName(this, AppI18n::text("保存脚本"), defaultExportFolder(), scriptFileFilter());
        if (path.isEmpty()) {
            return;
        }
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        showError(AppI18n::text("保存脚本失败"), file.errorString());
        return;
    }

    file.write(m_scriptEdit->toPlainText().toUtf8());
    if (file.error() != QFile::NoError) {
        showError(AppI18n::text("保存脚本失败"), file.errorString());
        return;
    }

    m_scriptFilePath = path;
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(QFileInfo(path).fileName());
    }
    appendScriptLog(AppI18n::text("已保存脚本：%1").arg(path));
}

void WorkbenchPage::insertScriptExample()
{
    if (!m_scriptEdit || m_scriptRunning) {
        return;
    }
    m_scriptEdit->setPlainText(scriptExample());
    m_scriptFilePath.clear();
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(AppI18n::text("示例脚本"));
    }
    updateScriptActionState();
}

void WorkbenchPage::startScript()
{
    if (!m_scriptEdit || m_scriptRunner || m_scriptRunning) {
        return;
    }

    const QString script = m_scriptEdit->toPlainText();
    if (script.trimmed().isEmpty()) {
        showWarning(AppI18n::text("无法运行脚本"), AppI18n::text("脚本为空"));
        updateScriptActionState();
        return;
    }

    auto *thread = new QThread(this);
    auto *runner = new ScriptRunner;
    const QString fileName = m_scriptFilePath.isEmpty() ? QStringLiteral("script.js") : m_scriptFilePath;
    QPointer<WorkbenchPage> page(this);
    const quint64 generation = m_connectionGeneration;
    const StopFlag stopped = runner->stopFlag();

    const auto sendCallback = [page, generation, stopped](const QString &mode) {
        return [page, generation, stopped, mode](const QString &payload, const QString &lineEnding, qint64 *txRecordId,
                                                 QString *error) {
            ScriptSendResult result;
            const auto send = [page, generation, stopped, mode, payload, lineEnding]() {
                ScriptSendResult sendResult;
                // A request queued just before the script stopped must not send.
                if (stopped->load()) {
                    sendResult.error = AppI18n::text("脚本已停止");
                } else if (generation != page->m_connectionGeneration || !page->m_serial.isOpen()) {
                    sendResult.error = AppI18n::text("串口已断开");
                } else {
                    sendResult.ok =
                        page->sendScriptPayload(payload, mode, lineEnding, &sendResult.error, &sendResult.txRecordId);
                }
                return sendResult;
            };
            if (!callOnPage(page, stopped, send, &result)) {
                result.error = stopped->load() ? AppI18n::text("脚本已停止") : AppI18n::text("脚本窗口已关闭");
            }
            if (txRecordId) {
                *txRecordId = result.txRecordId;
            }
            if (error) {
                *error = result.error;
            }
            return result.ok;
        };
    };
    runner->setSendTextWithIdCallback(sendCallback(QStringLiteral("text")));
    runner->setSendHexWithIdCallback(sendCallback(QStringLiteral("hex")));
    runner->setReceivedTextCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptReceivedTextSnapshot));
    runner->setReceivedHexCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptReceivedHexSnapshot));
    runner->setLastRxTextCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptLastRxTextSnapshot));
    runner->setLastRxHexCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptLastRxHexSnapshot));
    runner->setRecordsCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptRecordSnapshot));
    runner->setRecordsSinceCallback([page, stopped](qint64 afterRecordId) {
        QVariantList value;
        callOnPage(
            page, stopped, [page, afterRecordId]() { return page->scriptRecordsSinceSnapshot(afterRecordId); }, &value);
        return value;
    });
    runner->setNextRecordIdCallback(pageSnapshot(page, stopped, &WorkbenchPage::scriptNextRecordId));

    runner->moveToThread(thread);
    m_scriptThread = thread;
    m_scriptRunner = runner;
    m_scriptRunning = true;
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(AppI18n::text("脚本运行中"));
    }
    appendScriptLog(AppI18n::text("开始运行脚本"));
    updateScriptActionState();

    connect(thread, &QThread::started, runner, [runner, script, fileName]() { runner->runScript(script, fileName); });
    connect(runner, &ScriptRunner::logMessage, this, &WorkbenchPage::appendScriptLog);
    connect(runner, &ScriptRunner::finished, this, &WorkbenchPage::finishScriptRun);
    connect(runner, &ScriptRunner::finished, thread, &QThread::quit);
    connect(thread, &QThread::finished, runner, &QObject::deleteLater);
    connect(thread, &QThread::finished, this, [this, thread, runner]() {
        if (m_scriptRunner == runner) {
            m_scriptRunner = nullptr;
        }
        if (m_scriptThread == thread) {
            m_scriptThread = nullptr;
        }
        updateScriptActionState();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void WorkbenchPage::stopScript()
{
    if (!m_scriptRunner) {
        return;
    }
    appendScriptLog(AppI18n::text("正在停止脚本..."));
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(AppI18n::text("正在停止脚本..."));
    }
    m_scriptRunner->requestStop();
}

void WorkbenchPage::appendScriptLog(const QString &message)
{
    if (!m_scriptLogEdit) {
        return;
    }
    m_scriptLogEdit->appendPlainText(timestampedScriptLog(message));
    updateScriptActionState();
}

void WorkbenchPage::clearScriptLog()
{
    if (m_scriptLogEdit) {
        m_scriptLogEdit->clear();
    }
    updateScriptActionState();
}

void WorkbenchPage::finishScriptRun(bool ok, const QString &message)
{
    m_scriptRunning = false;
    appendScriptLog((ok ? AppI18n::text("脚本完成：%1") : AppI18n::text("脚本失败：%1")).arg(message));
    if (m_scriptStatusLabel) {
        m_scriptStatusLabel->setText(ok ? AppI18n::text("脚本执行完成") : AppI18n::text("脚本执行失败"));
    }
    if (ok) {
        showSuccess(AppI18n::text("脚本执行完成"), message);
    } else if (message == AppI18n::text("脚本已停止")) {
        showInfo(AppI18n::text("脚本已停止"), message);
    } else {
        showError(AppI18n::text("脚本执行失败"), message);
    }
    updateScriptActionState();
}

bool WorkbenchPage::sendScriptPayload(const QString &payloadText, const QString &mode, const QString &lineEndingKey,
                                      QString *error, qint64 *txRecordId)
{
    if (error) {
        error->clear();
    }
    if (txRecordId) {
        *txRecordId = -1;
    }
    if (!m_serial.isOpen()) {
        if (error) {
            *error = AppI18n::text("请先连接串口");
        }
        return false;
    }
    if (rejectIfFileSendActive(QString(), error)) {
        return false;
    }

    QByteArray payload;
    if (mode == QStringLiteral("hex")) {
        const HexParseResult result = parseHexPayload(payloadText);
        if (!result.ok) {
            if (error) {
                *error = result.errorOffset >= 0
                             ? AppI18n::text("%1，位置 %2").arg(result.errorMessage).arg(result.errorOffset + 1)
                             : result.errorMessage;
            }
            return false;
        }
        payload = result.bytes;
    } else {
        const AppTextEncoding::EncodeResult result = AppTextEncoding::encode(payloadText, sendEncodingKey());
        if (!result.ok) {
            if (error) {
                *error = result.errorMessage;
            }
            return false;
        }
        payload = result.bytes;
    }

    payload.append(lineEndingForKey(normalizedScriptLineEnding(lineEndingKey)));
    if (payload.isEmpty()) {
        if (error) {
            *error = AppI18n::text("发送内容为空");
        }
        return false;
    }

    QString writeError;
    if (!m_serial.writeData(payload, &writeError)) {
        if (error) {
            *error = writeError;
        }
        return false;
    }

    SendHistoryItem historyItem;
    historyItem.mode = mode == QStringLiteral("hex") ? QStringLiteral("hex") : QStringLiteral("text");
    historyItem.payload = payloadText;
    historyItem.lineEnding = normalizedScriptLineEnding(lineEndingKey);
    addSendHistory(historyItem);
    appendRecord(RecordDirection::Tx, payload, true, AppI18n::text("脚本"));
    if (txRecordId && !m_records.isEmpty()) {
        *txRecordId = m_firstRecordIndex + m_records.size() - 1;
    }
    appendScriptLog(AppI18n::text("脚本发送 %1").arg(formatBytes(payload.size())));
    return true;
}

QString WorkbenchPage::scriptReceivedTextSnapshot() const
{
    QStringList lines;
    for (const SessionRecord &record : m_records) {
        if (record.direction == RecordDirection::Rx) {
            lines.append(record.displayText);
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString WorkbenchPage::scriptReceivedHexSnapshot() const
{
    QStringList lines;
    for (const SessionRecord &record : m_records) {
        if (record.direction == RecordDirection::Rx) {
            lines.append(bytesToHex(record.bytes));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QString WorkbenchPage::scriptLastRxTextSnapshot() const
{
    for (int i = m_records.size() - 1; i >= 0; --i) {
        const SessionRecord &record = m_records.at(i);
        if (record.direction == RecordDirection::Rx) {
            return record.displayText;
        }
    }
    return {};
}

QString WorkbenchPage::scriptLastRxHexSnapshot() const
{
    for (int i = m_records.size() - 1; i >= 0; --i) {
        const SessionRecord &record = m_records.at(i);
        if (record.direction == RecordDirection::Rx) {
            return bytesToHex(record.bytes);
        }
    }
    return {};
}

QVariantList WorkbenchPage::scriptRecordSnapshot() const
{
    QVariantList records;
    records.reserve(m_records.size());
    for (int i = 0; i < m_records.size(); ++i) {
        const SessionRecord &record = m_records.at(i);
        QVariantMap item;
        item.insert(QStringLiteral("id"), m_firstRecordIndex + i);
        item.insert(QStringLiteral("time"), record.timestamp.toString(Qt::ISODateWithMs));
        item.insert(QStringLiteral("direction"),
                    record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx"));
        item.insert(QStringLiteral("source"), record.sourceLabel);
        item.insert(QStringLiteral("length"), record.bytes.size());
        item.insert(QStringLiteral("hex"), bytesToHex(record.bytes));
        item.insert(QStringLiteral("text"), record.displayText);
        records.append(item);
    }
    return records;
}

QVariantList WorkbenchPage::scriptRecordsSinceSnapshot(qint64 afterRecordId) const
{
    QVariantList records;
    const qint64 startId = afterRecordId < 0 ? m_firstRecordIndex : qMax(m_firstRecordIndex, afterRecordId + 1);
    const int startIndex = static_cast<int>(startId - m_firstRecordIndex);
    if (startIndex >= m_records.size()) {
        return records;
    }
    records.reserve(m_records.size() - startIndex);
    for (int i = startIndex; i < m_records.size(); ++i) {
        const SessionRecord &record = m_records.at(i);
        QVariantMap item;
        item.insert(QStringLiteral("id"), m_firstRecordIndex + i);
        item.insert(QStringLiteral("time"), record.timestamp.toString(Qt::ISODateWithMs));
        item.insert(QStringLiteral("direction"),
                    record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx"));
        item.insert(QStringLiteral("source"), record.sourceLabel);
        item.insert(QStringLiteral("length"), record.bytes.size());
        item.insert(QStringLiteral("hex"), bytesToHex(record.bytes));
        item.insert(QStringLiteral("text"), record.displayText);
        records.append(item);
    }
    return records;
}

qint64 WorkbenchPage::scriptNextRecordId() const { return m_firstRecordIndex + m_records.size(); }
