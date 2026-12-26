#include "app/core/app_i18n.h"
#include "app/serial/virtual_serial_pair.h"
#include "app/view/workbench/workbench_page_internal.h"

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

void WorkbenchPage::scheduleReconnect()
{
    if (VirtualSerialPair::isVirtualPort(m_lastConfig.portName) && !VirtualSerialPair::instance()->isEnabled()) {
        m_reconnectTimer.stop();
        updateReconnectBar();
        return;
    }
    if (m_lastConfig.portName.isEmpty() || m_manualDisconnect || !m_autoReconnectCheck->isChecked()) {
        updateReconnectBar();
        return;
    }
    if (!m_reconnectTimer.isActive()) {
        m_reconnectTimer.start();
    }
    m_lastReconnectError.clear();
    updateReconnectBar();
    showWarning(AppI18n::text("连接中断"), AppI18n::text("正在尝试自动重连"));
}

void WorkbenchPage::attemptReconnect()
{
    if (VirtualSerialPair::isVirtualPort(m_lastConfig.portName) && !VirtualSerialPair::instance()->isEnabled()) {
        m_reconnectTimer.stop();
        updateReconnectBar();
        return;
    }
    if (m_serial.isOpen()) {
        m_reconnectTimer.stop();
        updateReconnectBar();
        return;
    }
    if (m_lastConfig.portName.isEmpty() || !m_autoReconnectCheck->isChecked()) {
        m_reconnectTimer.stop();
        updateReconnectBar();
        return;
    }

    refreshPorts();
    if (!m_serial.openPort(m_lastConfig)) {
        updateReconnectBar(m_serial.errorString());
    } else {
        updateReconnectBar();
    }
}

void WorkbenchPage::cancelReconnect()
{
    m_manualDisconnect = true;
    const bool wasActive = m_reconnectTimer.isActive();
    m_reconnectTimer.stop();
    m_lastReconnectError.clear();
    updateReconnectBar();
    if (wasActive) {
        emit sessionSummaryChanged();
    }
}

void WorkbenchPage::updateReconnectBar(const QString &lastError)
{
    if (!lastError.isEmpty()) {
        m_lastReconnectError = lastError;
    }
    if (!m_reconnectBar || !m_reconnectStatusLabel) {
        return;
    }
    const bool active = m_reconnectTimer.isActive();
    if (!active) {
        m_lastReconnectError.clear();
        m_reconnectBar->setVisible(false);
        return;
    }
    const QString port = m_lastConfig.portName;
    if (!m_lastReconnectError.isEmpty()) {
        m_reconnectStatusLabel->setText(AppI18n::text("正在重连 %1：%2").arg(port, m_lastReconnectError));
    } else {
        m_reconnectStatusLabel->setText(AppI18n::text("正在尝试自动重连 %1...").arg(port));
    }
    m_reconnectBar->setVisible(true);
}

void WorkbenchPage::applyOnlineBaudRate()
{
    if (!m_serial.isOpen() || !m_baudCombo) {
        return;
    }

    bool ok = false;
    const qint32 baud = m_baudCombo->currentText().trimmed().toInt(&ok);
    if (ok && baud > 0 && baud == m_lastConfig.baudRate) {
        return;
    }

    QString err;
    if (m_serial.setBaudRate((ok && baud > 0) ? baud : 0, &err)) {
        m_lastConfig.baudRate = baud;
        AppSettings().setValue(QStringLiteral("serial/baudRate"), baud);
        emit sessionSummaryChanged();
        showInfo(AppI18n::text("波特率已切换"), QString::number(baud));
    } else {
        {
            const QSignalBlocker blocker(m_baudCombo);
            m_baudCombo->setCurrentText(QString::number(m_lastConfig.baudRate));
        }
        showWarning(AppI18n::text("切换波特率失败"), err);
    }
}

void WorkbenchPage::pollHotplugPorts()
{
    if (!isVisible() || m_serial.isOpen()) {
        return;
    }

    const QList<SerialPortDescriptor> current = SerialController::availablePorts();
    bool unchanged = current.size() == m_ports.size();
    for (int i = 0; unchanged && i < current.size(); ++i) {
        const SerialPortDescriptor &lhs = current.at(i);
        const SerialPortDescriptor &rhs = m_ports.at(i);
        if (lhs.portName != rhs.portName || lhs.hasVendorIdentifier != rhs.hasVendorIdentifier ||
            lhs.hasProductIdentifier != rhs.hasProductIdentifier || lhs.vendorIdentifier != rhs.vendorIdentifier ||
            lhs.productIdentifier != rhs.productIdentifier || lhs.serialNumber != rhs.serialNumber) {
            unchanged = false;
        }
    }
    if (!unchanged) {
        refreshPorts();
    }
}

void WorkbenchPage::updatePinStatusLabel()
{
    if (!m_pinStatusLabel) {
        return;
    }
    if (!m_serial.isOpen()) {
        m_pinStatusLabel->setText(QStringLiteral("—"));
        return;
    }
    const QSerialPort::PinoutSignals state = m_serial.pinoutSignals();
    const auto mark = [&state](QSerialPort::PinoutSignal bit) {
        return state.testFlag(bit) ? QStringLiteral("●") : QStringLiteral("○");
    };
    m_pinStatusLabel->setText(QStringLiteral("CTS %1  DSR %2  DCD %3  RI %4")
                                  .arg(mark(QSerialPort::ClearToSendSignal), mark(QSerialPort::DataSetReadySignal),
                                       mark(QSerialPort::DataCarrierDetectSignal),
                                       mark(QSerialPort::RingIndicatorSignal)));
}

void WorkbenchPage::syncPinStatusTimer()
{
    updatePinStatusLabel();
    const bool shouldPoll = m_serial.isOpen() && m_signalPanel && m_signalPanel->isVisible();
    if (shouldPoll) {
        if (!m_pinStatusTimer.isActive()) {
            m_pinStatusTimer.start();
        }
    } else {
        m_pinStatusTimer.stop();
    }
}

void WorkbenchPage::triggerResetPulse()
{
    if (!m_serial.isOpen()) {
        showWarning(AppI18n::text("无法发送脉冲"), AppI18n::text("请先连接串口"));
        return;
    }
    const bool priorDtr = m_dtrCheck ? m_dtrCheck->isChecked() : m_lastConfig.dataTerminalReady;
    const bool priorRts = m_rtsCheck ? m_rtsCheck->isChecked() : m_lastConfig.requestToSend;
    const bool hwFlow = currentSerialConfig().flowControl == QSerialPort::HardwareControl;
    const std::optional<bool> targetDtr = !priorDtr;
    const std::optional<bool> targetRts = hwFlow ? std::nullopt : std::optional<bool>(!priorRts);
    if (m_resetPulseButton) {
        m_resetPulseButton->setEnabled(false);
    }
    QPointer<WorkbenchPage> safeThis(this);
    controlSetLines(targetDtr, targetRts, 100, [safeThis](bool ok, const QString &error) {
        if (!safeThis) {
            return;
        }
        if (safeThis->m_resetPulseButton) {
            safeThis->m_resetPulseButton->setEnabled(safeThis->m_serial.isOpen());
        }
        if (ok) {
            safeThis->showInfo(AppI18n::text("复位脉冲已发送"), AppI18n::text("已完成 100 ms DTR/RTS 脉冲"));
        } else {
            safeThis->showWarning(AppI18n::text("复位脉冲失败"), error);
        }
    });
}

void WorkbenchPage::triggerBreakPulse()
{
    if (!m_serial.isOpen()) {
        showWarning(AppI18n::text("无法发送 Break"), AppI18n::text("请先连接串口"));
        return;
    }
    QString err;
    if (!m_serial.sendBreakPulse(100, &err)) {
        showWarning(AppI18n::text("发送 Break 失败"), err);
        return;
    }
    showInfo(AppI18n::text("Break 信号已发送"), QStringLiteral("100 ms"));
}

void WorkbenchPage::onConnectClicked()
{
    if (m_serial.isOpen()) {
        m_manualDisconnect = true;
        m_reconnectTimer.stop();
        updateReconnectBar();
        m_serial.closePort();
        return;
    }

    const SerialPortConfig config = currentSerialConfig();
    if (config.portName.isEmpty()) {
        showWarning(AppI18n::text("未选择端口"), AppI18n::text("请先刷新并选择可用串口"));
        return;
    }

    bool baudOk = false;
    const int baud = m_baudCombo->currentText().trimmed().toInt(&baudOk);
    if (!baudOk || baud <= 0) {
        showWarning(AppI18n::text("波特率无效"), AppI18n::text("请输入大于 0 的波特率"));
        return;
    }

    if (m_replayLoaded) {
        closeReplay();
    }
    m_manualDisconnect = false;
    m_lastConfig = config;
    m_serial.openPort(config);
}

void WorkbenchPage::onLoopChanged(bool checked)
{
    m_loopIntervalEdit->setEnabled(checked);
    if (!checked) {
        m_loopTimer.stop();
        return;
    }
    if (!m_serial.isOpen()) {
        m_loopCheck->setChecked(false);
        showWarning(AppI18n::text("无法循环发送"), AppI18n::text("请先连接串口"));
        return;
    }
    m_loopTimer.start(numberEditValue(m_loopIntervalEdit, 1000, 10, 600000));
}

void WorkbenchPage::setControlsEnabledForConnection(bool connected)
{
    if (!connected && m_macroRunning) {
        stopMacroSequence(AppI18n::text("串口已断开"), false);
    }

    m_sendButton->setEnabled(connected);
    m_sendEdit->setEnabled(connected);
    m_loopCheck->setEnabled(connected);
    m_loopIntervalEdit->setEnabled(connected && m_loopCheck->isChecked());
    updatePacketActionState();
    if (m_fileSendButton) {
        m_fileSendButton->setEnabled(connected && !m_fileSendFile.isOpen());
    }
    if (m_fileCancelButton) {
        m_fileCancelButton->setEnabled(m_fileSendFile.isOpen());
    }
    updateMacroActionState();
    m_rtsCheck->setEnabled(flowControlFromData(m_flowControlCombo->currentData()) != QSerialPort::HardwareControl);
    m_dtrCheck->setEnabled(true);

    m_portCombo->setEnabled(!connected);
    m_baudCombo->setEnabled(true);
    m_dataBitsCombo->setEnabled(!connected);
    m_parityCombo->setEnabled(!connected);
    m_stopBitsCombo->setEnabled(!connected);
    m_flowControlCombo->setEnabled(!connected);
    m_refreshButton->setEnabled(!connected);
    if (m_resetPulseButton) {
        m_resetPulseButton->setEnabled(connected);
    }
    if (m_sendBreakButton) {
        m_sendBreakButton->setEnabled(connected);
    }

    if (!connected) {
        cancelPendingBatchPackets();
        m_loopCheck->setChecked(false);
        m_loopTimer.stop();
        m_triggerIdleTimer.stop();
    } else if (m_triggerArmed && m_triggerConfig.mode == AppTrigger::Mode::IdleTimeout && !m_triggerPostPending) {
        m_triggerIdleTimer.start(qMax(10, m_triggerConfig.idleTimeoutMs));
    }
    syncPinStatusTimer();
    updateTriggerStatusUi();
    updateSessionCaptureUi();
}

int WorkbenchPage::maxRecordCount() const { return m_maxRecordCount; }

int WorkbenchPage::savedMaxRecordCount()
{
    AppSettings settings;
    return qBound(1000, settings.value(QStringLiteral("terminal/maxRecords"), DefaultMaxTerminalRecords).toInt(),
                  50000);
}

void WorkbenchPage::setTerminalRecordLimit(int count)
{
    m_maxRecordCount = qBound(1000, count, 50000);
    trimRecords();
    if (m_terminalView) {
        const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
        trimTerminalDocument();
        updateTerminalFollowButton();
    }
}
