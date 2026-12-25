#include "app/core/app_i18n.h"
#include "app/view/workbench/workbench_page_internal.h"

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

void WorkbenchPage::exportRecords(ExportFormat format)
{
    if (m_records.isEmpty()) {
        showWarning(AppI18n::text("没有可导出的记录"), AppI18n::text("当前会话还没有收发数据"));
        return;
    }

    AppSettings settings;
    const QString initialFolder = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    const QString folder =
        QDir::cleanPath(QFileDialog::getExistingDirectory(window(), AppI18n::text("选择目录"), initialFolder));
    if (folder.isEmpty()) {
        return;
    }
    settings.setValue(QStringLiteral("export/folder"), folder);

    const QString fileName =
        QStringLiteral("serial_session_%1.%2")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")), exportSuffix(format));
    const QString path = QDir(folder).filePath(fileName);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        showError(AppI18n::text("导出失败"), file.errorString());
        return;
    }

    if (format == ExportFormat::Bin) {
        for (const SessionRecord &record : m_records) {
            file.write(record.bytes);
        }
    } else if (format == ExportFormat::Csv) {
        QByteArray output("\xEF\xBB\xBF", 3);
        output.append("timestamp,direction,source,length,hex,text\n");
        for (const SessionRecord &record : m_records) {
            const QString line = QStringLiteral("%1,%2,%3,%4,%5,%6\n")
                                     .arg(csvEscape(record.timestamp.toString(Qt::ISODateWithMs)),
                                          csvEscape(directionText(record.direction)), csvEscape(record.sourceLabel))
                                     .arg(record.bytes.size())
                                     .arg(csvEscape(bytesToHex(record.bytes)), csvEscape(record.displayText));
            output.append(line.toUtf8());
        }
        file.write(output);
    } else {
        QStringList lines;
        lines.reserve(m_records.size());
        for (const SessionRecord &record : m_records) {
            lines.append(formatRecordLine(record));
        }
        file.write(lines.join(QLatin1Char('\n')).toUtf8());
    }

    file.close();
    showSuccess(AppI18n::text("导出完成"), path);
}

QString WorkbenchPage::autoLogFormatKey() const
{
    return m_autoLogFormatCombo ? m_autoLogFormatCombo->currentData().toString() : QStringLiteral("txt");
}

WorkbenchPage::ExportFormat WorkbenchPage::autoLogFormat() const
{
    const QString format = autoLogFormatKey();
    if (format == QStringLiteral("csv")) {
        return ExportFormat::Csv;
    }
    if (format == QStringLiteral("bin")) {
        return ExportFormat::Bin;
    }
    return ExportFormat::Txt;
}

qint64 WorkbenchPage::autoLogMaxFileBytes() const
{
    const qint64 megabytes = numberEditValue(m_autoLogMaxSizeEdit, 16, 1, 4096);
    return megabytes * 1024 * 1024;
}

void WorkbenchPage::updateAutoLog(bool enabled)
{
    AppSettings settings;
    settings.setValue(QStringLiteral("log/enabled"), enabled);

    if (!enabled) {
        closeAutoLog();
        return;
    }

    resetAutoLogSession();
    updateAutoLogStatus();
}

void WorkbenchPage::resetAutoLogSession()
{
    if (m_autoLogWriter.isOpen()) {
        m_autoLogWriter.flushAndClose();
    }
    m_autoLogSessionStamp.clear();
    m_autoLogFileIndex = 1;
    m_autoLogCurrentSize = 0;
}

void WorkbenchPage::closeAutoLog()
{
    if (m_autoLogWriter.isOpen()) {
        m_autoLogWriter.flushAndClose();
    }
    updateAutoLogStatus();
}

QByteArray WorkbenchPage::serializeLogRecord(const SessionRecord &record, ExportFormat format) const
{
    if (format == ExportFormat::Bin) {
        return record.bytes;
    }

    if (format == ExportFormat::Csv) {
        const QString line = QStringLiteral("%1,%2,%3,%4,%5,%6\n")
                                 .arg(csvEscape(record.timestamp.toString(Qt::ISODateWithMs)),
                                      csvEscape(directionText(record.direction)), csvEscape(record.sourceLabel))
                                 .arg(record.bytes.size())
                                 .arg(csvEscape(bytesToHex(record.bytes)), csvEscape(record.displayText));
        return line.toUtf8();
    }

    const QString source =
        record.sourceLabel.trimmed().isEmpty() ? QString() : QStringLiteral(" [%1]").arg(record.sourceLabel.trimmed());
    const QString line = QStringLiteral("%1 %2%3 len=%4 hex=%5 text=%6\n")
                             .arg(record.timestamp.toString(Qt::ISODateWithMs), directionText(record.direction), source)
                             .arg(record.bytes.size())
                             .arg(bytesToHex(record.bytes), record.displayText);
    return line.toUtf8();
}

bool WorkbenchPage::ensureAutoLogFile(ExportFormat format, qint64 nextBytes)
{
    const qint64 maxBytes = autoLogMaxFileBytes();
    if (m_autoLogWriter.isOpen() && m_autoLogCurrentSize > 0 && m_autoLogCurrentSize + nextBytes > maxBytes) {
        m_autoLogWriter.flushAndClose();
        ++m_autoLogFileIndex;
        m_autoLogCurrentSize = 0;
    }

    if (m_autoLogWriter.isOpen()) {
        return true;
    }

    AppSettings settings;
    const QString folderPath = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    QDir folder(folderPath);
    if (!folder.exists() && !folder.mkpath(QStringLiteral("."))) {
        const QSignalBlocker blocker(m_autoLogCheck);
        if (m_autoLogCheck) {
            m_autoLogCheck->setChecked(false);
        }
        settings.setValue(QStringLiteral("log/enabled"), false);
        showError(AppI18n::text("自动日志失败"), AppI18n::text("无法创建目录：%1").arg(folderPath));
        updateAutoLogStatus();
        return false;
    }

    if (m_autoLogSessionStamp.isEmpty()) {
        m_autoLogSessionStamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    }

    QString portName = m_lastConfig.portName;
    if (portName.isEmpty() && m_portCombo) {
        portName = m_portCombo->currentData().toString();
    }
    const QString baudRate = m_lastConfig.baudRate > 0
                                 ? QString::number(m_lastConfig.baudRate)
                                 : (m_baudCombo ? m_baudCombo->currentText().trimmed() : QStringLiteral("baud"));
    const QString fileName = QStringLiteral("serial_log_%1_%2_%3_%4.%5")
                                 .arg(m_autoLogSessionStamp, safeFileNamePart(portName), safeFileNamePart(baudRate))
                                 .arg(m_autoLogFileIndex, 3, 10, QLatin1Char('0'))
                                 .arg(exportSuffix(format));
    const QString path = folder.filePath(fileName);

    QString error;
    if (!m_autoLogWriter.open(path, QIODevice::WriteOnly | QIODevice::Truncate, &error)) {
        const QSignalBlocker blocker(m_autoLogCheck);
        if (m_autoLogCheck) {
            m_autoLogCheck->setChecked(false);
        }
        settings.setValue(QStringLiteral("log/enabled"), false);
        showError(AppI18n::text("自动日志失败"), error);
        updateAutoLogStatus();
        return false;
    }

    m_autoLogCurrentSize = 0;
    if (format == ExportFormat::Csv) {
        const QByteArray header("\xEF\xBB\xBFtimestamp,direction,source,length,hex,text\n");
        m_autoLogWriter.append(header);
        m_autoLogCurrentSize += header.size();
    }
    updateAutoLogStatus();
    return true;
}

void WorkbenchPage::writeAutoLogRecord(const SessionRecord &record)
{
    if (!m_autoLogCheck || !m_autoLogCheck->isChecked()) {
        return;
    }

    const ExportFormat format = autoLogFormat();
    const QByteArray output = serializeLogRecord(record, format);
    if (output.isEmpty() && format != ExportFormat::Bin) {
        return;
    }
    if (!ensureAutoLogFile(format, output.size())) {
        return;
    }

    m_autoLogWriter.append(output);
    m_autoLogCurrentSize += output.size();
    updateAutoLogStatus();
}

void WorkbenchPage::updateAutoLogStatus()
{
    if (!m_autoLogStatusLabel) {
        return;
    }

    m_autoLogStatusLabel->setAccessibleDescription(QString());
    if (!m_autoLogCheck || !m_autoLogCheck->isChecked()) {
        m_autoLogStatusLabel->setText(AppI18n::text("自动日志未启用"));
        return;
    }

    if (m_autoLogWriter.isOpen()) {
        const QString path = m_autoLogWriter.fileName();
        m_autoLogStatusLabel->setText(AppI18n::text("自动日志：%1 · %2 / %3")
                                          .arg(QFileInfo(path).fileName(), formatBytes(m_autoLogCurrentSize),
                                               formatBytes(autoLogMaxFileBytes())));
        m_autoLogStatusLabel->setAccessibleDescription(path);
        return;
    }

    m_autoLogStatusLabel->setText(m_serial.isOpen() ? AppI18n::text("自动日志已启用，等待数据写入")
                                                    : AppI18n::text("自动日志已启用，连接后写入"));
}

void WorkbenchPage::updateReceiveCapture(bool enabled)
{
    AppSettings settings;
    settings.setValue(QStringLiteral("receive/saveToFile"), enabled);

    // Restoring the option at startup must not create an empty file; the
    // connection opens it.
    if (!enabled || !m_serial.isOpen()) {
        closeReceiveCapture();
        return;
    }
    if (m_receiveCaptureWriter.isOpen()) {
        return;
    }

    const QString folderPath = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    QDir folder(folderPath);
    if (!folder.exists() && !folder.mkpath(QStringLiteral("."))) {
        const QSignalBlocker blocker(m_saveReceiveCheck);
        m_saveReceiveCheck->setChecked(false);
        settings.setValue(QStringLiteral("receive/saveToFile"), false);
        showError(AppI18n::text("接收保存失败"), AppI18n::text("无法创建目录：%1").arg(folderPath));
        return;
    }

    QString portName = m_serial.portName();
    if (portName.isEmpty()) {
        portName = m_lastConfig.portName;
    }
    if (portName.isEmpty()) {
        portName = QStringLiteral("port");
    }
    const QString safePort = safeFileNamePart(portName);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    QString path = folder.filePath(QStringLiteral("serial_rx_%1_%2.bin").arg(safePort, stamp));
    for (int suffix = 2; QFileInfo::exists(path); ++suffix) {
        path = folder.filePath(QStringLiteral("serial_rx_%1_%2_%3.bin").arg(safePort, stamp).arg(suffix));
    }
    QString error;
    if (!m_receiveCaptureWriter.open(path, QIODevice::WriteOnly | QIODevice::Truncate, &error)) {
        const QSignalBlocker blocker(m_saveReceiveCheck);
        m_saveReceiveCheck->setChecked(false);
        settings.setValue(QStringLiteral("receive/saveToFile"), false);
        showError(AppI18n::text("接收保存失败"), error);
        return;
    }

    m_receiveCaptureLabel->setText(AppI18n::text("保存至：%1").arg(path));
}

void WorkbenchPage::writeReceiveCaptureData(const QByteArray &data)
{
    if (!m_saveReceiveCheck || !m_saveReceiveCheck->isChecked() || data.isEmpty()) {
        return;
    }
    if (!m_receiveCaptureWriter.isOpen()) {
        updateReceiveCapture(true);
    }
    if (!m_receiveCaptureWriter.isOpen()) {
        return;
    }
    m_receiveCaptureWriter.append(data);
}

void WorkbenchPage::closeReceiveCapture()
{
    if (m_receiveCaptureWriter.isOpen()) {
        m_receiveCaptureWriter.flushAndClose();
    }
    if (m_receiveCaptureLabel) {
        m_receiveCaptureLabel->setText(m_saveReceiveCheck && m_saveReceiveCheck->isChecked()
                                           ? AppI18n::text("连接后继续保存接收")
                                           : AppI18n::text("接收保存未启用"));
    }
}

void WorkbenchPage::browseSendFile()
{
    AppSettings settings;
    const QString initialPath = m_filePathEdit && !m_filePathEdit->text().isEmpty()
                                    ? QFileInfo(m_filePathEdit->text()).absolutePath()
                                    : settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    const QString path = QFileDialog::getOpenFileName(window(), AppI18n::text("选择发送文件"), initialPath);
    if (path.isEmpty()) {
        return;
    }

    const QFileInfo info(path);
    settings.setValue(QStringLiteral("fileSend/path"), path);
    settings.setValue(QStringLiteral("export/folder"), info.absolutePath());
    m_filePathEdit->setText(path);
    m_fileStatusLabel->setText(QStringLiteral("%1 · %2").arg(info.fileName(), formatBytes(info.size())));
    updateFileProgress();
}

bool WorkbenchPage::rejectIfFileSendActive(const QString &title, QString *error)
{
    if (!isFileSendActive()) {
        return false;
    }
    const QString message = AppI18n::text("文件发送进行中，请等待完成或先取消文件发送");
    if (error) {
        *error = message;
    } else {
        showWarning(title.isEmpty() ? AppI18n::text("无法发送") : title, message);
    }
    return true;
}

void WorkbenchPage::startFileSend()
{
    if (!m_serial.isOpen()) {
        showWarning(AppI18n::text("无法发送文件"), AppI18n::text("请先连接串口"));
        return;
    }
    if (m_fileSendFile.isOpen()) {
        return;
    }

    const QString path = m_filePathEdit->text().trimmed();
    if (path.isEmpty()) {
        showWarning(AppI18n::text("未选择文件"), AppI18n::text("请先选择待发送文件"));
        return;
    }

    QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        showError(AppI18n::text("文件不可用"), AppI18n::text("无法读取：%1").arg(path));
        return;
    }
    if (info.size() <= 0) {
        showWarning(AppI18n::text("文件为空"), AppI18n::text("请选择包含数据的文件"));
        return;
    }

    m_fileSendFile.setFileName(path);
    if (!m_fileSendFile.open(QIODevice::ReadOnly)) {
        showError(AppI18n::text("打开文件失败"), m_fileSendFile.errorString());
        return;
    }

    if (m_loopCheck && m_loopCheck->isChecked()) {
        m_loopCheck->setChecked(false);
    }
    m_loopTimer.stop();
    m_fileSendWaitingForDrain = false;

    AppSettings settings;
    settings.setValue(QStringLiteral("fileSend/path"), path);
    settings.setValue(QStringLiteral("fileSend/chunkSize"),
                      numberEditValue(m_fileChunkSizeEdit, DefaultFileChunkSize, 1, 65536));
    settings.setValue(QStringLiteral("fileSend/intervalMs"),
                      numberEditValue(m_fileIntervalEdit, DefaultFileChunkIntervalMs, 0, 60000));

    m_fileSendTotal = m_fileSendFile.size();
    m_fileSendSent = 0;
    updateFileSendUi(true);
    updateFileProgress();
    sendNextFileChunk();
}

void WorkbenchPage::cancelFileSend()
{
    if (!m_fileSendFile.isOpen()) {
        return;
    }
    m_fileSendTimer.stop();
    m_fileSendWaitingForDrain = false;
    m_fileSendFile.close();
    updateFileSendUi(false);
    updateFileProgress();
    showInfo(AppI18n::text("文件发送已取消"), AppI18n::text("已停止发送当前文件"));
}

void WorkbenchPage::sendNextFileChunk()
{
    if (!m_fileSendFile.isOpen()) {
        return;
    }
    if (!m_serial.isOpen()) {
        cancelFileSend();
        showWarning(AppI18n::text("文件发送中止"), AppI18n::text("串口已断开"));
        return;
    }
    // Queue the next chunk only after the port has taken the previous one, so
    // progress, cancellation and completion follow what was actually sent.
    if (m_serial.bytesToWrite() > 0) {
        m_fileSendWaitingForDrain = true;
        m_fileSendTimer.start(FileSendDrainPollMs);
        return;
    }
    m_fileSendWaitingForDrain = false;

    if (m_fileSendFile.atEnd()) {
        const QString name = QFileInfo(m_fileSendFile.fileName()).fileName();
        m_fileSendFile.close();
        updateFileSendUi(false);
        updateFileProgress();
        showSuccess(AppI18n::text("文件发送完成"), name);
        return;
    }

    const int chunkSize = numberEditValue(m_fileChunkSizeEdit, DefaultFileChunkSize, 1, 65536);
    const QByteArray data = m_fileSendFile.read(chunkSize);
    if (data.isEmpty()) {
        const QString error = m_fileSendFile.errorString();
        m_fileSendFile.close();
        updateFileSendUi(false);
        updateFileProgress();
        showError(AppI18n::text("读取文件失败"), error);
        return;
    }

    QString error;
    if (!m_serial.writeData(data, &error)) {
        m_fileSendFile.close();
        updateFileSendUi(false);
        updateFileProgress();
        showError(AppI18n::text("文件发送失败"), error);
        return;
    }

    m_fileSendSent += data.size();
    appendRecord(RecordDirection::Tx, data);
    updateFileProgress();

    m_fileSendTimer.start(
        m_fileSendFile.atEnd() ? 0 : numberEditValue(m_fileIntervalEdit, DefaultFileChunkIntervalMs, 0, 60000));
}

void WorkbenchPage::updateFileSendUi(bool sending)
{
    if (m_fileBrowseButton) {
        m_fileBrowseButton->setEnabled(!sending);
    }
    if (m_filePathEdit) {
        m_filePathEdit->setEnabled(!sending);
    }
    if (m_fileChunkSizeEdit) {
        m_fileChunkSizeEdit->setEnabled(!sending);
    }
    if (m_fileIntervalEdit) {
        m_fileIntervalEdit->setEnabled(!sending);
    }
    if (m_fileSendButton) {
        m_fileSendButton->setEnabled(!sending && m_serial.isOpen());
    }
    if (m_fileCancelButton) {
        m_fileCancelButton->setEnabled(sending);
    }
}

void WorkbenchPage::updateFileProgress()
{
    const int percent = m_fileSendTotal > 0 ? static_cast<int>((m_fileSendSent * 100) / m_fileSendTotal) : 0;
    if (m_fileProgressBar) {
        m_fileProgressBar->setValue(qBound(0, percent, 100));
    }
    if (!m_fileStatusLabel) {
        return;
    }

    if (m_fileSendFile.isOpen()) {
        m_fileStatusLabel->setText(
            AppI18n::text("发送中：%1 / %2").arg(formatBytes(m_fileSendSent), formatBytes(m_fileSendTotal)));
        return;
    }

    const QString path = m_filePathEdit ? m_filePathEdit->text().trimmed() : QString();
    if (path.isEmpty()) {
        m_fileStatusLabel->setText(AppI18n::text("未选择文件"));
        return;
    }
    const QFileInfo info(path);
    m_fileStatusLabel->setText(info.exists() ? QStringLiteral("%1 · %2").arg(info.fileName(), formatBytes(info.size()))
                                             : AppI18n::text("文件不存在：%1").arg(path));
}
