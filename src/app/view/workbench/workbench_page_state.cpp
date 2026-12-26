#include "app/core/app_i18n.h"
#include "app/serial/virtual_serial_pair.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/workbench/workbench_page_internal.h"

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

void WorkbenchPage::setupSerialSignals()
{
    connect(&m_serial, &SerialController::opened, this, [this](const QString &portName) {
        ++m_connectionGeneration;
        m_autoReplyBuffer.clear();
        m_reconnectTimer.stop();
        m_portHotplugTimer.stop();
        updateReconnectBar();
        m_manualDisconnect = false;
        m_modbusSessionActive = false;
        m_rxFrameBuffer.clear();
        m_rxStreamDecoder.reset();
        resetProtocolStreams();
        m_connectionStartedAt = QDateTime::currentDateTime();
        m_lastStatsRxCount = m_rxCount;
        m_lastStatsTxCount = m_txCount;
        m_statsTimer.start();
        resetAutoLogSession();
        updateConnectionUi(true);
        updateRateStats();
        updateAutoLogStatus();
        if (m_saveReceiveCheck->isChecked()) {
            updateReceiveCapture(true);
        }
        emit sessionSummaryChanged();
        showSuccess(AppI18n::text("连接成功"), AppI18n::text("%1 已打开").arg(portName));
    });
    connect(&m_serial, &SerialController::closed, this, [this]() {
        ++m_connectionGeneration;
        m_autoReplyBuffer.clear();
        cancelPendingBatchPackets();
        m_modbusSessionActive = false;
        if (VirtualSerialPair::isVirtualPort(m_lastConfig.portName) && !VirtualSerialPair::instance()->isEnabled()) {
            m_manualDisconnect = true;
            m_reconnectTimer.stop();
            updateReconnectBar();
            stopScript();
        }
        flushRxFrameBuffer();
        resetProtocolStreams();
        if (m_fileSendFile.isOpen()) {
            m_fileSendTimer.stop();
            m_fileSendWaitingForDrain = false;
            m_fileSendFile.close();
            updateFileSendUi(false);
            updateFileProgress();
        }
        m_statsTimer.stop();
        m_portHotplugTimer.start();
        closeAutoLog();
        closeReceiveCapture();
        updateConnectionUi(false);
        updateRateStats();
        if (!m_manualDisconnect && m_autoReconnectCheck && m_autoReconnectCheck->isChecked()) {
            scheduleReconnect();
            emit sessionSummaryChanged();
            return;
        }
        updateReconnectBar();
        emit sessionSummaryChanged();
        showInfo(AppI18n::text("连接已关闭"), AppI18n::text("串口已断开"));
    });
    connect(&m_serial, &SerialController::dataReceived, this,
            [this](const QByteArray &data) { handleReceivedData(data); });
    connect(&m_serial, &SerialController::writeQueued, this, [this](qint64) {
        if (m_fileSendFile.isOpen() && m_fileSendWaitingForDrain && m_serial.bytesToWrite() == 0) {
            m_fileSendWaitingForDrain = false;
            m_fileSendTimer.start(0);
        }
    });
    connect(&m_serial, &SerialController::errorOccurred, this, [this](const QString &message) {
        if (!message.isEmpty()) {
            if (m_reconnectTimer.isActive()) {
                return;
            }
            showError(AppI18n::text("串口错误"), message);
        }
    });
    connect(VirtualSerialPair::instance(), &VirtualSerialPair::enabledChanged, this, [this](bool enabled) {
        bool reconnectStopped = false;
        if (!enabled && VirtualSerialPair::isVirtualPort(m_lastConfig.portName)) {
            m_manualDisconnect = true;
            reconnectStopped = m_reconnectTimer.isActive();
            m_reconnectTimer.stop();
            updateReconnectBar();
        }
        refreshPorts();
        if (reconnectStopped) {
            emit sessionSummaryChanged();
        }
    });
}

void WorkbenchPage::resetProtocolStreams()
{
    m_rxProtocolLabelBuffer.clear();
    m_protocolParsedFrameCount = 0;
    m_protocolErrorFrameCount = 0;
    for (auto *plot : m_quickPlotWindows)
        plot->resetStream();
    if (m_protocolAnalysisWindow)
        m_protocolAnalysisWindow->resetStream();
}

int WorkbenchPage::findMatchingPortIndex(const QString &portName, int vid, int pid, const QString &sn) const
{
    if (!sn.isEmpty()) {
        int matchIndex = -1;
        int matchCount = 0;
        for (int i = 0; i < m_ports.size(); ++i) {
            const SerialPortDescriptor &descriptor = m_ports.at(i);
            if (descriptor.serialNumber != sn) {
                continue;
            }
            const bool vidPidMatches = vid < 0 || pid < 0 ||
                                       (descriptor.hasVendorIdentifier && descriptor.hasProductIdentifier &&
                                        static_cast<int>(descriptor.vendorIdentifier) == vid &&
                                        static_cast<int>(descriptor.productIdentifier) == pid);
            if (vidPidMatches) {
                matchIndex = i;
                ++matchCount;
            }
        }
        if (matchCount == 1) {
            return matchIndex;
        }
    }

    for (int i = 0; i < m_ports.size(); ++i) {
        const SerialPortDescriptor &descriptor = m_ports.at(i);
        if (descriptor.portName != portName) {
            continue;
        }
        if (!sn.isEmpty() && !descriptor.serialNumber.isEmpty() && descriptor.serialNumber != sn) {
            return -1;
        }
        if (vid >= 0 && pid >= 0 && descriptor.hasVendorIdentifier && descriptor.hasProductIdentifier &&
            (static_cast<int>(descriptor.vendorIdentifier) != vid ||
             static_cast<int>(descriptor.productIdentifier) != pid)) {
            return -1;
        }
        return i;
    }
    return -1;
}

void WorkbenchPage::updatePortComboToolTip()
{
    if (!m_portCombo) {
        return;
    }
    const QString currentPort = m_portCombo->currentData().toString();
    QString tip;
    if (!currentPort.isEmpty()) {
        for (const SerialPortDescriptor &descriptor : m_ports) {
            if (descriptor.portName == currentPort) {
                tip = descriptor.detailText();
                break;
            }
        }
    } else if (!m_missingPortName.isEmpty()) {
        tip = AppI18n::text("上次连接的端口 %1 当前未接入，已避免误连其他串口").arg(m_missingPortName);
    }
    m_portCombo->setToolTip(tip);
}

void WorkbenchPage::selectOfflinePortPlaceholder(const QString &portName)
{
    if (!m_portCombo || portName.isEmpty()) {
        return;
    }
    const QSignalBlocker blocker(m_portCombo);
    const QString label = AppI18n::text("%1（已离线）").arg(portName);
    int placeholderIndex = -1;
    for (int i = 0; i < m_portCombo->count(); ++i) {
        if (m_portCombo->itemData(i).toString().isEmpty() && m_portCombo->itemText(i) == label) {
            placeholderIndex = i;
            break;
        }
    }
    if (placeholderIndex < 0) {
        m_portCombo->addItem(label, QIcon(), QString());
        placeholderIndex = m_portCombo->count() - 1;
    }
    m_portCombo->setCurrentIndex(placeholderIndex);
    updatePortComboToolTip();
}

void WorkbenchPage::refreshPorts()
{
    const QString previousSummary = displayPortSummary();
    const QString previousPort = m_portCombo->currentData().toString();
    const QString targetPort = !previousPort.isEmpty() ? previousPort : m_missingPortName;
    const auto finishRefresh = [this, previousSummary]() {
        updatePortComboToolTip();
        if (displayPortSummary() != previousSummary) {
            emit sessionSummaryChanged();
        }
    };
    {
        const QSignalBlocker blocker(m_portCombo);
        m_ports = SerialController::availablePorts();
        m_portCombo->clear();

        for (int i = 0; i < m_ports.size(); ++i) {
            const SerialPortDescriptor &descriptor = m_ports.at(i);
            m_portCombo->addItem(descriptor.displayName(), QIcon(), descriptor.portName);
        }

        // Refreshing an unrelated virtual pair must preserve a manually opened device.
        if (m_serial.isOpen()) {
            int openIndex = m_portCombo->findData(m_serial.portName());
            if (openIndex < 0) {
                m_portCombo->addItem(m_serial.portName(), QIcon(), m_serial.portName());
                openIndex = m_portCombo->count() - 1;
            }
            m_missingPortName.clear();
            m_portCombo->setCurrentIndex(openIndex);
            finishRefresh();
            return;
        }

        if (!m_missingPortName.isEmpty()) {
            const int reattached = findMatchingPortIndex(m_missingPortName, m_savedPortVendorId, m_savedPortProductId,
                                                         m_savedPortSerialNumber);
            if (reattached >= 0) {
                m_missingPortName.clear();
                const SerialPortDescriptor &descriptor = m_ports.at(reattached);
                if (descriptor.hasVendorIdentifier && descriptor.hasProductIdentifier) {
                    m_savedPortVendorId = static_cast<int>(descriptor.vendorIdentifier);
                    m_savedPortProductId = static_cast<int>(descriptor.productIdentifier);
                } else {
                    m_savedPortVendorId = -1;
                    m_savedPortProductId = -1;
                }
                m_savedPortSerialNumber = descriptor.serialNumber;
                m_portCombo->setCurrentIndex(reattached);
                finishRefresh();
                return;
            }
        }

        if (!targetPort.isEmpty()) {
            if (VirtualSerialPair::isVirtualPort(targetPort)) {
                m_missingPortName.clear();
                const int match = m_portCombo->findData(targetPort);
                if (match >= 0) {
                    m_portCombo->setCurrentIndex(match);
                } else if (m_ports.isEmpty()) {
                    m_portCombo->addItem(AppI18n::text("未发现串口"));
                    m_portCombo->setItemEnabled(0, false);
                    m_portCombo->setCurrentIndex(0);
                } else {
                    m_portCombo->setCurrentIndex(-1);
                }
                finishRefresh();
                return;
            }

            const int match =
                findMatchingPortIndex(targetPort, m_savedPortVendorId, m_savedPortProductId, m_savedPortSerialNumber);
            if (match >= 0) {
                m_missingPortName.clear();
                const SerialPortDescriptor &descriptor = m_ports.at(match);
                if (descriptor.hasVendorIdentifier && descriptor.hasProductIdentifier) {
                    m_savedPortVendorId = static_cast<int>(descriptor.vendorIdentifier);
                    m_savedPortProductId = static_cast<int>(descriptor.productIdentifier);
                } else {
                    m_savedPortVendorId = -1;
                    m_savedPortProductId = -1;
                }
                m_savedPortSerialNumber = descriptor.serialNumber;
                m_portCombo->setCurrentIndex(match);
            } else {
                m_missingPortName = targetPort;
                selectOfflinePortPlaceholder(targetPort);
            }
            finishRefresh();
            return;
        }

        if (m_ports.isEmpty()) {
            m_portCombo->addItem(AppI18n::text("未发现串口"));
            m_portCombo->setItemEnabled(0, false);
            m_portCombo->setCurrentIndex(0);
            finishRefresh();
            return;
        }

        m_portCombo->setCurrentIndex(0);
        const SerialPortDescriptor &first = m_ports.first();
        if (first.hasVendorIdentifier && first.hasProductIdentifier) {
            m_savedPortVendorId = static_cast<int>(first.vendorIdentifier);
            m_savedPortProductId = static_cast<int>(first.productIdentifier);
        } else {
            m_savedPortVendorId = -1;
            m_savedPortProductId = -1;
        }
        m_savedPortSerialNumber = first.serialNumber;
    }
    finishRefresh();
}

void WorkbenchPage::restoreSettings()
{
    AppSettings settings;
    const QString portName = settings.value(QStringLiteral("serial/portName")).toString();
    m_savedPortVendorId = settings.value(QStringLiteral("serial/portVendorId"), -1).toInt();
    m_savedPortProductId = settings.value(QStringLiteral("serial/portProductId"), -1).toInt();
    m_savedPortSerialNumber = settings.value(QStringLiteral("serial/portSerialNumber")).toString();
    const QString baudRate = settings.value(QStringLiteral("serial/baudRate"), QStringLiteral("115200")).toString();
    const QString dataBits = settings.value(QStringLiteral("serial/dataBits"), QStringLiteral("8")).toString();
    const int parity = settings.value(QStringLiteral("serial/parity"), static_cast<int>(QSerialPort::NoParity)).toInt();
    const int stopBits =
        settings.value(QStringLiteral("serial/stopBits"), static_cast<int>(QSerialPort::OneStop)).toInt();
    const int flow =
        settings.value(QStringLiteral("serial/flowControl"), static_cast<int>(QSerialPort::NoFlowControl)).toInt();
    const QString displayMode =
        settings.value(QStringLiteral("terminal/displayMode"), QStringLiteral("text")).toString();
    const QString ansiMode = settings.value(QStringLiteral("receive/ansiMode"), QStringLiteral("color")).toString();
    const QString receiveEncoding =
        settings.value(QStringLiteral("receive/encoding"), AppTextEncoding::defaultKey()).toString();
    const QString sendMode = settings.value(QStringLiteral("send/mode"), QStringLiteral("text")).toString();
    const QString sendEncoding =
        settings.value(QStringLiteral("send/encoding"), AppTextEncoding::defaultKey()).toString();
    const QString checksumAlgorithm =
        settings.value(QStringLiteral("checksum/algorithm"), AppChecksum::defaultAlgorithmKey()).toString();
    const QString checksumByteOrder = settings
                                          .value(QStringLiteral("checksum/byteOrder"),
                                                 AppChecksum::byteOrderKey(AppChecksum::ByteOrder::LittleEndian))
                                          .toString();
    const QString lineEnding = settings.value(QStringLiteral("send/lineEnding"), QStringLiteral("none")).toString();
    const int loopInterval = settings.value(QStringLiteral("send/loopIntervalMs"), 1000).toInt();
    const QString frameMode = settings.value(QStringLiteral("receive/frameMode"), QStringLiteral("timeout")).toString();
    const QString framePattern = settings.value(QStringLiteral("receive/framePattern")).toString();
    const int frameFixedLength = settings.value(QStringLiteral("receive/frameFixedLength"), 8).toInt();
    const int frameBreakMs = settings.value(QStringLiteral("receive/frameBreakMs"), 20).toInt();
    const QString sendPayload = settings.value(QStringLiteral("send/currentPayload")).toString();
    const QString packetGroup = settings.value(QStringLiteral("send/currentPacketGroup")).toString();
    const QString packetName = settings.value(QStringLiteral("send/currentPacketName")).toString();
    const QString packetNote = settings.value(QStringLiteral("send/currentPacketNote")).toString();
    const QString packetPayload = settings.value(QStringLiteral("send/currentPacketPayload")).toString();
    const QString packetMode =
        settings.value(QStringLiteral("send/currentPacketMode"), QStringLiteral("text")).toString();
    const QString packetLineEnding =
        settings.value(QStringLiteral("send/currentPacketLineEnding"), QStringLiteral("none")).toString();
    const bool packetEnabled = settings.value(QStringLiteral("send/currentPacketEnabled"), true).toBool();
    const QString modbusFunction =
        settings.value(QStringLiteral("modbus/function"), AppModbus::defaultFunctionKey()).toString();
    const int modbusSlave = settings.value(QStringLiteral("modbus/slave"), 1).toInt();
    const int modbusAddress = settings.value(QStringLiteral("modbus/address"), 0).toInt();
    const int modbusQuantity = settings.value(QStringLiteral("modbus/quantity"), 1).toInt();
    const QString modbusValues = settings.value(QStringLiteral("modbus/values")).toString();
    const int macroLoopCount = settings.value(QStringLiteral("macro/loopCount"), 1).toInt();
    const bool macroAbortOnFailure = settings.value(QStringLiteral("macro/abortOnFailure"), true).toBool();
    const QString scriptText = settings.value(QStringLiteral("script/current")).toString();
    const QString scriptPath = settings.value(QStringLiteral("script/path")).toString();
    const QString filePath = settings.value(QStringLiteral("fileSend/path")).toString();
    const int fileChunkSize = settings.value(QStringLiteral("fileSend/chunkSize"), DefaultFileChunkSize).toInt();
    const int fileInterval = settings.value(QStringLiteral("fileSend/intervalMs"), DefaultFileChunkIntervalMs).toInt();
    const QString autoLogFormat = settings.value(QStringLiteral("log/format"), QStringLiteral("txt")).toString();
    const int autoLogMaxFileSizeMb = settings.value(QStringLiteral("log/maxFileSizeMb"), 16).toInt();

    if (!portName.isEmpty()) {
        if (VirtualSerialPair::isVirtualPort(portName)) {
            m_missingPortName.clear();
            const int portIndex = m_portCombo->findData(portName);
            m_portCombo->setCurrentIndex(portIndex >= 0 ? portIndex : -1);
        } else {
            const int match =
                findMatchingPortIndex(portName, m_savedPortVendorId, m_savedPortProductId, m_savedPortSerialNumber);
            if (match >= 0) {
                m_missingPortName.clear();
                m_portCombo->setCurrentIndex(match);
            } else {
                m_missingPortName = portName;
                selectOfflinePortPlaceholder(portName);
            }
        }
    }
    updatePortComboToolTip();
    {
        const QSignalBlocker baudBlocker(m_baudCombo);
        m_baudCombo->setCurrentText(baudRate);
    }
    m_dataBitsCombo->setCurrentText(dataBits);
    const int parityIndex = m_parityCombo->findData(parity);
    if (parityIndex >= 0) {
        m_parityCombo->setCurrentIndex(parityIndex);
    }
    const int stopIndex = m_stopBitsCombo->findData(stopBits);
    if (stopIndex >= 0) {
        m_stopBitsCombo->setCurrentIndex(stopIndex);
    }
    const int flowIndex = m_flowControlCombo->findData(flow);
    if (flowIndex >= 0) {
        m_flowControlCombo->setCurrentIndex(flowIndex);
    }
    if (m_displayModeSegment->contains(displayMode)) {
        m_displayModeSegment->setCurrentItem(displayMode);
    }
    if (m_ansiModeCombo) {
        const int ansiIndex = m_ansiModeCombo->findData(AppAnsi::modeKey(AppAnsi::modeFromKey(ansiMode)));
        m_ansiModeCombo->setCurrentIndex(ansiIndex >= 0 ? ansiIndex : 0);
    }
    selectEncodingOption(m_receiveEncodingCombo, receiveEncoding);
    m_hexSendCheck->setChecked(sendMode == QStringLiteral("hex"));
    selectEncodingOption(m_sendEncodingCombo, sendEncoding);
    selectChecksumAlgorithm(m_checksumAlgorithmCombo, checksumAlgorithm);
    const int checksumByteOrderIndex =
        m_checksumByteOrderCombo->findData(AppChecksum::byteOrderKey(AppChecksum::byteOrderFromKey(checksumByteOrder)));
    if (checksumByteOrderIndex >= 0) {
        m_checksumByteOrderCombo->setCurrentIndex(checksumByteOrderIndex);
    }
    m_checksumAppendCheck->setChecked(settings.value(QStringLiteral("checksum/autoAppend"), false).toBool());
    setNumberEditValue(m_checksumSkipLeadingEdit, settings.value(QStringLiteral("checksum/skipLeading"), 0).toInt(), 0,
                       MaxChecksumSkipBytes);
    setNumberEditValue(m_checksumSkipTrailingEdit, settings.value(QStringLiteral("checksum/skipTrailing"), 0).toInt(),
                       0, MaxChecksumSkipBytes);
    const int eolIndex = m_lineEndingCombo->findData(lineEnding);
    if (eolIndex >= 0) {
        m_lineEndingCombo->setCurrentIndex(eolIndex);
    }
    setNumberEditValue(m_loopIntervalEdit, loopInterval, 10, 600000);
    m_rtsCheck->setChecked(settings.value(QStringLiteral("serial/rts"), false).toBool());
    m_dtrCheck->setChecked(settings.value(QStringLiteral("serial/dtr"), false).toBool());
    m_autoOpenCheck->setChecked(settings.value(QStringLiteral("serial/autoOpen"), false).toBool());
    m_saveReceiveCheck->setChecked(settings.value(QStringLiteral("receive/saveToFile"), false).toBool());
    m_autoScrollCheck->setChecked(settings.value(QStringLiteral("receive/autoScroll"), true).toBool());
    m_timestampCheck->setChecked(settings.value(QStringLiteral("receive/timestamp"), false).toBool());
    const int frameModeIndex = m_frameModeCombo->findData(frameMode);
    m_frameModeCombo->setCurrentIndex(frameModeIndex >= 0 ? frameModeIndex
                                                          : m_frameModeCombo->findData(QStringLiteral("timeout")));
    m_framePatternEdit->setText(framePattern);
    setNumberEditValue(m_frameFixedLengthEdit, frameFixedLength, 1, 65536);
    m_autoFrameBreakCheck->setChecked(settings.value(QStringLiteral("receive/autoFrameBreak"), false).toBool());
    setNumberEditValue(m_frameBreakIntervalEdit, frameBreakMs, 1, 60000);
    updateFrameControlState();
    const int autoLogFormatIndex = m_autoLogFormatCombo->findData(autoLogFormat);
    if (autoLogFormatIndex >= 0) {
        m_autoLogFormatCombo->setCurrentIndex(autoLogFormatIndex);
    }
    setNumberEditValue(m_autoLogMaxSizeEdit, autoLogMaxFileSizeMb, 1, 4096);
    m_autoLogCheck->setChecked(settings.value(QStringLiteral("log/enabled"), false).toBool());
    updateAutoLogStatus();
    m_showTxCheck->setChecked(settings.value(QStringLiteral("send/showTx"), true).toBool());
    const QColor txColor(
        settings.value(QStringLiteral("send/txColor"), defaultTxColor().name(QColor::HexRgb)).toString());
    m_txColorButton->setColor(txColor.isValid() ? txColor : defaultTxColor());
    m_txColorButton->setEnabled(m_showTxCheck->isChecked());
    m_autoReconnectCheck->setChecked(settings.value(QStringLiteral("serial/autoReconnect"), true).toBool());
    m_sendEdit->setPlainText(sendPayload);
    m_packetGroupEdit->setText(packetGroup);
    m_packetNameEdit->setText(packetName);
    m_packetNoteEdit->setText(packetNote);
    m_packetEnabledCheck->setChecked(packetEnabled);
    m_packetPayloadEdit->setPlainText(packetPayload);
    const int packetModeIndex = m_packetModeCombo->findData(packetMode);
    if (packetModeIndex >= 0) {
        m_packetModeCombo->setCurrentIndex(packetModeIndex);
    }
    const int packetEolIndex = m_packetLineEndingCombo->findData(packetLineEnding);
    if (packetEolIndex >= 0) {
        m_packetLineEndingCombo->setCurrentIndex(packetEolIndex);
    }
    setNumberEditValue(m_packetBatchDelayEdit, settings.value(QStringLiteral("send/packetBatchDelayMs"), 0).toInt(), 0,
                       60000);
    const int modbusFunctionIndex = m_modbusFunctionCombo->findData(AppModbus::normalizedFunctionKey(modbusFunction));
    if (modbusFunctionIndex >= 0) {
        m_modbusFunctionCombo->setCurrentIndex(modbusFunctionIndex);
    }
    setNumberEditValue(m_modbusSlaveEdit, modbusSlave, 1, 247);
    setNumberEditValue(m_modbusAddressEdit, modbusAddress, 0, 65535);
    setNumberEditValue(m_modbusQuantityEdit, modbusQuantity, 1, 2000);
    m_modbusValuesEdit->setPlainText(modbusValues);
    updateModbusUi();
    setNumberEditValue(m_macroLoopCountEdit, macroLoopCount, 1, 100000);
    m_macroAbortOnFailureCheck->setChecked(macroAbortOnFailure);
    updateMacroActionState();
    m_scriptEdit->setPlainText(scriptText);
    m_scriptFilePath = scriptPath;
    updateScriptActionState();
    m_filePathEdit->setText(filePath);
    setNumberEditValue(m_fileChunkSizeEdit, fileChunkSize, 1, 65536);
    setNumberEditValue(m_fileIntervalEdit, fileInterval, 0, 60000);
    if (!filePath.isEmpty()) {
        const QFileInfo info(filePath);
        m_fileStatusLabel->setText(info.exists()
                                       ? QStringLiteral("%1 · %2").arg(info.fileName(), formatBytes(info.size()))
                                       : AppI18n::text("文件不存在：%1").arg(filePath));
    }
    m_terminalView->document()->setMaximumBlockCount(maxRecordCount());
    applyTerminalFont();
}

void WorkbenchPage::saveSettings() const
{
    AppSettings settings;
    const QString currentPort = m_portCombo->currentData().toString();
    settings.setValue(QStringLiteral("serial/portName"), !currentPort.isEmpty() ? currentPort : m_missingPortName);
    settings.setValue(QStringLiteral("serial/portVendorId"), m_savedPortVendorId);
    settings.setValue(QStringLiteral("serial/portProductId"), m_savedPortProductId);
    settings.setValue(QStringLiteral("serial/portSerialNumber"), m_savedPortSerialNumber);
    settings.setValue(QStringLiteral("serial/baudRate"), m_baudCombo->currentText());
    settings.setValue(QStringLiteral("serial/dataBits"), m_dataBitsCombo->currentText());
    settings.setValue(QStringLiteral("serial/parity"), m_parityCombo->currentData().toInt());
    settings.setValue(QStringLiteral("serial/stopBits"), m_stopBitsCombo->currentData().toInt());
    settings.setValue(QStringLiteral("serial/flowControl"), m_flowControlCombo->currentData().toInt());
    settings.setValue(QStringLiteral("serial/rts"), m_rtsCheck->isChecked());
    settings.setValue(QStringLiteral("serial/dtr"), m_dtrCheck->isChecked());
    settings.setValue(QStringLiteral("serial/autoOpen"), m_autoOpenCheck->isChecked());
    settings.setValue(QStringLiteral("receive/saveToFile"), m_saveReceiveCheck->isChecked());
    settings.setValue(QStringLiteral("receive/autoScroll"), m_autoScrollCheck->isChecked());
    settings.setValue(QStringLiteral("receive/timestamp"), m_timestampCheck->isChecked());
    settings.setValue(QStringLiteral("receive/autoFrameBreak"), m_autoFrameBreakCheck->isChecked());
    settings.setValue(QStringLiteral("receive/frameMode"), frameBreakModeKey());
    settings.setValue(QStringLiteral("receive/framePattern"), m_framePatternEdit->text());
    settings.setValue(QStringLiteral("receive/frameFixedLength"), numberEditValue(m_frameFixedLengthEdit, 8, 1, 65536));
    settings.setValue(QStringLiteral("receive/frameBreakMs"), numberEditValue(m_frameBreakIntervalEdit, 20, 1, 60000));
    settings.setValue(QStringLiteral("receive/encoding"), receiveEncodingKey());
    settings.setValue(QStringLiteral("receive/ansiMode"), AppAnsi::modeKey(currentAnsiMode()));
    settings.setValue(QStringLiteral("log/enabled"), m_autoLogCheck->isChecked());
    settings.setValue(QStringLiteral("log/format"), autoLogFormatKey());
    settings.setValue(QStringLiteral("log/maxFileSizeMb"), numberEditValue(m_autoLogMaxSizeEdit, 16, 1, 4096));
    settings.setValue(QStringLiteral("terminal/displayMode"), currentDisplayMode());
    settings.setValue(QStringLiteral("send/mode"),
                      m_hexSendCheck->isChecked() ? QStringLiteral("hex") : QStringLiteral("text"));
    settings.setValue(QStringLiteral("send/encoding"), sendEncodingKey());
    settings.setValue(QStringLiteral("checksum/algorithm"), checksumAlgorithmKey());
    settings.setValue(QStringLiteral("checksum/byteOrder"), AppChecksum::byteOrderKey(checksumByteOrder()));
    settings.setValue(QStringLiteral("checksum/autoAppend"), m_checksumAppendCheck->isChecked());
    settings.setValue(QStringLiteral("checksum/skipLeading"),
                      numberEditValue(m_checksumSkipLeadingEdit, 0, 0, MaxChecksumSkipBytes));
    settings.setValue(QStringLiteral("checksum/skipTrailing"),
                      numberEditValue(m_checksumSkipTrailingEdit, 0, 0, MaxChecksumSkipBytes));
    settings.setValue(QStringLiteral("send/lineEnding"), selectedLineEndingKey());
    settings.setValue(QStringLiteral("send/showTx"), m_showTxCheck->isChecked());
    settings.setValue(QStringLiteral("send/txColor"), selectedTxColor().name(QColor::HexRgb));
    settings.setValue(QStringLiteral("send/loopIntervalMs"), numberEditValue(m_loopIntervalEdit, 1000, 10, 600000));
    settings.setValue(QStringLiteral("send/currentPayload"), m_sendEdit->toPlainText());
    settings.setValue(QStringLiteral("send/currentPacketGroup"), m_packetGroupEdit->text());
    settings.setValue(QStringLiteral("send/currentPacketName"), m_packetNameEdit->text());
    settings.setValue(QStringLiteral("send/currentPacketNote"), m_packetNoteEdit->text());
    settings.setValue(QStringLiteral("send/currentPacketEnabled"), m_packetEnabledCheck->isChecked());
    settings.setValue(QStringLiteral("send/currentPacketPayload"), m_packetPayloadEdit->toPlainText());
    settings.setValue(QStringLiteral("send/currentPacketMode"), m_packetModeCombo->currentData().toString());
    settings.setValue(QStringLiteral("send/currentPacketLineEnding"),
                      m_packetLineEndingCombo->currentData().toString());
    settings.setValue(QStringLiteral("send/packetBatchDelayMs"), numberEditValue(m_packetBatchDelayEdit, 0, 0, 60000));
    settings.setValue(QStringLiteral("modbus/function"), m_modbusFunctionCombo->currentData().toString());
    settings.setValue(QStringLiteral("modbus/slave"), numberEditValue(m_modbusSlaveEdit, 1, 1, 247));
    settings.setValue(QStringLiteral("modbus/address"), numberEditValue(m_modbusAddressEdit, 0, 0, 65535));
    settings.setValue(QStringLiteral("modbus/quantity"), numberEditValue(m_modbusQuantityEdit, 1, 1, 2000));
    settings.setValue(QStringLiteral("modbus/values"), m_modbusValuesEdit->toPlainText());
    settings.setValue(QStringLiteral("macro/loopCount"), numberEditValue(m_macroLoopCountEdit, 1, 1, 100000));
    settings.setValue(QStringLiteral("macro/abortOnFailure"), m_macroAbortOnFailureCheck->isChecked());
    saveProtocolTemplates();
    settings.setValue(QStringLiteral("script/current"), m_scriptEdit->toPlainText());
    settings.setValue(QStringLiteral("script/path"), m_scriptFilePath);
    settings.setValue(QStringLiteral("serial/autoReconnect"), m_autoReconnectCheck->isChecked());
    settings.setValue(QStringLiteral("fileSend/path"), m_filePathEdit->text());
    settings.setValue(QStringLiteral("fileSend/chunkSize"),
                      numberEditValue(m_fileChunkSizeEdit, DefaultFileChunkSize, 1, 65536));
    settings.setValue(QStringLiteral("fileSend/intervalMs"),
                      numberEditValue(m_fileIntervalEdit, DefaultFileChunkIntervalMs, 0, 60000));
    saveSendHistory();
    saveSendPackets();
    saveMacroSteps();
    saveAutoReplyRules();
}

void WorkbenchPage::copySessionConfigFrom(const WorkbenchPage &source)
{
    refreshPorts();

    m_savedPortVendorId = source.m_savedPortVendorId;
    m_savedPortProductId = source.m_savedPortProductId;
    m_savedPortSerialNumber = source.m_savedPortSerialNumber;
    const int portIndex = m_portCombo->findData(source.m_portCombo->currentData());
    if (portIndex >= 0 && !source.m_portCombo->currentData().toString().isEmpty()) {
        m_missingPortName.clear();
        m_portCombo->setCurrentIndex(portIndex);
    } else if (!source.m_missingPortName.isEmpty()) {
        m_missingPortName = source.m_missingPortName;
        selectOfflinePortPlaceholder(m_missingPortName);
    }
    updatePortComboToolTip();
    {
        const QSignalBlocker baudBlocker(m_baudCombo);
        m_baudCombo->setCurrentText(source.m_baudCombo->currentText());
    }
    m_dataBitsCombo->setCurrentText(source.m_dataBitsCombo->currentText());
    const int parityIndex = m_parityCombo->findData(source.m_parityCombo->currentData());
    if (parityIndex >= 0) {
        m_parityCombo->setCurrentIndex(parityIndex);
    }
    const int stopIndex = m_stopBitsCombo->findData(source.m_stopBitsCombo->currentData());
    if (stopIndex >= 0) {
        m_stopBitsCombo->setCurrentIndex(stopIndex);
    }
    const int flowIndex = m_flowControlCombo->findData(source.m_flowControlCombo->currentData());
    if (flowIndex >= 0) {
        m_flowControlCombo->setCurrentIndex(flowIndex);
    }
    m_rtsCheck->setChecked(source.m_rtsCheck->isChecked());
    m_dtrCheck->setChecked(source.m_dtrCheck->isChecked());
    m_autoOpenCheck->setChecked(source.m_autoOpenCheck->isChecked());

    if (m_displayModeSegment->contains(source.currentDisplayMode())) {
        m_displayModeSegment->setCurrentItem(source.currentDisplayMode());
    }
    if (m_ansiModeCombo) {
        const int ansiIndex = m_ansiModeCombo->findData(AppAnsi::modeKey(source.currentAnsiMode()));
        if (ansiIndex >= 0) {
            m_ansiModeCombo->setCurrentIndex(ansiIndex);
        }
    }
    selectEncodingOption(m_receiveEncodingCombo, source.receiveEncodingKey());
    {
        const QSignalBlocker blocker(m_saveReceiveCheck);
        m_saveReceiveCheck->setChecked(source.m_saveReceiveCheck->isChecked());
    }
    closeReceiveCapture();
    m_autoScrollCheck->setChecked(source.m_autoScrollCheck->isChecked());
    m_timestampCheck->setChecked(source.m_timestampCheck->isChecked());
    m_pauseCheck->setChecked(false);
    const int frameModeIndex = m_frameModeCombo->findData(source.frameBreakModeKey());
    if (frameModeIndex >= 0) {
        m_frameModeCombo->setCurrentIndex(frameModeIndex);
    }
    m_framePatternEdit->setText(source.m_framePatternEdit->text());
    setNumberEditValue(m_frameFixedLengthEdit, numberEditValue(source.m_frameFixedLengthEdit, 8, 1, 65536), 1, 65536);
    setNumberEditValue(m_frameBreakIntervalEdit, numberEditValue(source.m_frameBreakIntervalEdit, 20, 1, 60000), 1,
                       60000);
    m_autoFrameBreakCheck->setChecked(source.m_autoFrameBreakCheck->isChecked());
    updateFrameControlState();

    const int autoLogFormatIndex = m_autoLogFormatCombo->findData(source.autoLogFormatKey());
    if (autoLogFormatIndex >= 0) {
        m_autoLogFormatCombo->setCurrentIndex(autoLogFormatIndex);
    }
    setNumberEditValue(m_autoLogMaxSizeEdit, numberEditValue(source.m_autoLogMaxSizeEdit, 16, 1, 4096), 1, 4096);
    {
        const QSignalBlocker blocker(m_autoLogCheck);
        m_autoLogCheck->setChecked(source.m_autoLogCheck->isChecked());
    }
    resetAutoLogSession();
    updateAutoLogStatus();

    m_hexSendCheck->setChecked(source.m_hexSendCheck->isChecked());
    m_showTxCheck->setChecked(source.m_showTxCheck->isChecked());
    m_txColorButton->setColor(source.selectedTxColor());
    m_txColorButton->setEnabled(m_showTxCheck->isChecked());
    m_loopCheck->setChecked(false);
    m_autoReconnectCheck->setChecked(source.m_autoReconnectCheck->isChecked());
    setNumberEditValue(m_loopIntervalEdit, numberEditValue(source.m_loopIntervalEdit, 1000, 10, 600000), 10, 600000);
    selectEncodingOption(m_sendEncodingCombo, source.sendEncodingKey());
    const int checksumAlgorithmIndex = m_checksumAlgorithmCombo->findData(source.checksumAlgorithmKey());
    if (checksumAlgorithmIndex >= 0) {
        m_checksumAlgorithmCombo->setCurrentIndex(checksumAlgorithmIndex);
    }
    const int checksumByteOrderIndex =
        m_checksumByteOrderCombo->findData(AppChecksum::byteOrderKey(source.checksumByteOrder()));
    if (checksumByteOrderIndex >= 0) {
        m_checksumByteOrderCombo->setCurrentIndex(checksumByteOrderIndex);
    }
    m_checksumAppendCheck->setChecked(source.m_checksumAppendCheck->isChecked());
    setNumberEditValue(m_checksumSkipLeadingEdit,
                       numberEditValue(source.m_checksumSkipLeadingEdit, 0, 0, MaxChecksumSkipBytes), 0,
                       MaxChecksumSkipBytes);
    setNumberEditValue(m_checksumSkipTrailingEdit,
                       numberEditValue(source.m_checksumSkipTrailingEdit, 0, 0, MaxChecksumSkipBytes), 0,
                       MaxChecksumSkipBytes);
    const int lineEndingIndex = m_lineEndingCombo->findData(source.selectedLineEndingKey());
    if (lineEndingIndex >= 0) {
        m_lineEndingCombo->setCurrentIndex(lineEndingIndex);
    }

    m_sendEdit->setPlainText(source.m_sendEdit->toPlainText());
    m_sendHistory = source.m_sendHistory;
    updateHistoryCombo();

    m_sendPackets = source.m_sendPackets;
    m_packetGroupEdit->setText(source.m_packetGroupEdit->text());
    m_packetNameEdit->setText(source.m_packetNameEdit->text());
    m_packetNoteEdit->setText(source.m_packetNoteEdit->text());
    m_packetPayloadEdit->setPlainText(source.m_packetPayloadEdit->toPlainText());
    const int packetModeIndex = m_packetModeCombo->findData(source.m_packetModeCombo->currentData());
    if (packetModeIndex >= 0) {
        m_packetModeCombo->setCurrentIndex(packetModeIndex);
    }
    const int packetLineEndingIndex = m_packetLineEndingCombo->findData(source.m_packetLineEndingCombo->currentData());
    if (packetLineEndingIndex >= 0) {
        m_packetLineEndingCombo->setCurrentIndex(packetLineEndingIndex);
    }
    m_packetEnabledCheck->setChecked(source.m_packetEnabledCheck->isChecked());
    setNumberEditValue(m_packetBatchDelayEdit, numberEditValue(source.m_packetBatchDelayEdit, 0, 0, 60000), 0, 60000);
    updatePacketTable();

    const int modbusFunctionIndex = m_modbusFunctionCombo->findData(source.m_modbusFunctionCombo->currentData());
    if (modbusFunctionIndex >= 0) {
        m_modbusFunctionCombo->setCurrentIndex(modbusFunctionIndex);
    }
    setNumberEditValue(m_modbusSlaveEdit, numberEditValue(source.m_modbusSlaveEdit, 1, 1, 247), 1, 247);
    setNumberEditValue(m_modbusAddressEdit, numberEditValue(source.m_modbusAddressEdit, 0, 0, 65535), 0, 65535);
    setNumberEditValue(m_modbusQuantityEdit, numberEditValue(source.m_modbusQuantityEdit, 1, 1, 2000), 1, 2000);
    m_modbusValuesEdit->setPlainText(source.m_modbusValuesEdit->toPlainText());
    updateModbusUi();

    m_macroSteps = source.m_macroSteps;
    m_macroNameEdit->setText(source.m_macroNameEdit->text());
    m_macroPayloadEdit->setPlainText(source.m_macroPayloadEdit->toPlainText());
    m_macroExpectedEdit->setText(source.m_macroExpectedEdit->text());
    const int macroModeIndex = m_macroModeCombo->findData(source.m_macroModeCombo->currentData());
    if (macroModeIndex >= 0) {
        m_macroModeCombo->setCurrentIndex(macroModeIndex);
    }
    const int macroLineEndingIndex = m_macroLineEndingCombo->findData(source.m_macroLineEndingCombo->currentData());
    if (macroLineEndingIndex >= 0) {
        m_macroLineEndingCombo->setCurrentIndex(macroLineEndingIndex);
    }
    const int macroResponseModeIndex =
        m_macroResponseModeCombo->findData(source.m_macroResponseModeCombo->currentData());
    if (macroResponseModeIndex >= 0) {
        m_macroResponseModeCombo->setCurrentIndex(macroResponseModeIndex);
    }
    setNumberEditValue(m_macroTimeoutEdit, numberEditValue(source.m_macroTimeoutEdit, 1000, 1, 600000), 1, 600000);
    setNumberEditValue(m_macroDelayEdit, numberEditValue(source.m_macroDelayEdit, 0, 0, 600000), 0, 600000);
    setNumberEditValue(m_macroLoopCountEdit, numberEditValue(source.m_macroLoopCountEdit, 1, 1, 100000), 1, 100000);
    m_macroAbortOnFailureCheck->setChecked(source.m_macroAbortOnFailureCheck->isChecked());
    updateMacroTable(source.m_macroList ? source.m_macroList->currentRow() : -1);

    m_protocolTemplates = source.m_protocolTemplates;
    updateProtocolTemplateCombo(source.m_protocolTemplateCombo ? source.m_protocolTemplateCombo->currentIndex() : -1);
    if (m_protocolEnabledCheck && source.m_protocolEnabledCheck) {
        m_protocolEnabledCheck->setChecked(source.m_protocolEnabledCheck->isChecked());
    }
    updateProtocolTemplateActionState();

    m_scriptEdit->setPlainText(source.m_scriptEdit->toPlainText());
    m_scriptFilePath = source.m_scriptFilePath;
    clearScriptLog();
    updateScriptActionState();

    m_autoReplyRules = source.m_autoReplyRules;
    m_autoReplyNameEdit->setText(source.m_autoReplyNameEdit->text());
    m_autoReplyPatternEdit->setText(source.m_autoReplyPatternEdit->text());
    m_autoReplyPayloadEdit->setPlainText(source.m_autoReplyPayloadEdit->toPlainText());
    const int autoReplyMatchIndex =
        m_autoReplyMatchModeCombo->findData(source.m_autoReplyMatchModeCombo->currentData());
    if (autoReplyMatchIndex >= 0) {
        m_autoReplyMatchModeCombo->setCurrentIndex(autoReplyMatchIndex);
    }
    const int autoReplyResponseIndex =
        m_autoReplyResponseModeCombo->findData(source.m_autoReplyResponseModeCombo->currentData());
    if (autoReplyResponseIndex >= 0) {
        m_autoReplyResponseModeCombo->setCurrentIndex(autoReplyResponseIndex);
    }
    const int autoReplyLineEndingIndex =
        m_autoReplyLineEndingCombo->findData(source.m_autoReplyLineEndingCombo->currentData());
    if (autoReplyLineEndingIndex >= 0) {
        m_autoReplyLineEndingCombo->setCurrentIndex(autoReplyLineEndingIndex);
    }
    setNumberEditValue(m_autoReplyDelayEdit, numberEditValue(source.m_autoReplyDelayEdit, 0, 0, 600000), 0, 600000);
    m_autoReplyEnabledCheck->setChecked(source.m_autoReplyEnabledCheck->isChecked());
    updateAutoReplyTable(source.m_autoReplyList->currentRow());

    m_filePathEdit->setText(source.m_filePathEdit->text());
    setNumberEditValue(m_fileChunkSizeEdit, numberEditValue(source.m_fileChunkSizeEdit, DefaultFileChunkSize, 1, 65536),
                       1, 65536);
    setNumberEditValue(m_fileIntervalEdit,
                       numberEditValue(source.m_fileIntervalEdit, DefaultFileChunkIntervalMs, 0, 60000), 0, 60000);
    updateFileSendUi(false);
    updateFileProgress();

    m_records.clear();
    m_retainedRecordBytes = 0;
    m_firstRecordIndex = 0;
    for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
        plotWindow->clearData();
    }
    m_pendingRecordIndexes.clear();
    m_terminalSearchMatches.clear();
    m_terminalRecordRanges.clear();
    resetTerminalStream();
    m_terminalCurrentSearchMatch = -1;
    m_terminalStartRecord = 0;
    m_terminalPausedEndRecordId = -1;
    m_terminalDirtyWhilePaused = false;
    m_rxProtocolLabelBuffer.clear();
    m_protocolParsedFrameCount = 0;
    m_protocolErrorFrameCount = 0;
    m_rxCount = 0;
    m_txCount = 0;
    m_lastStatsRxCount = 0;
    m_lastStatsTxCount = 0;
    m_terminalView->clear();
    refreshDataTableWindow();
    updateCounters();
    updateRateStats();
    emit sessionSummaryChanged();
}

QString WorkbenchPage::customAlias() const { return m_customAlias; }

void WorkbenchPage::setCustomAlias(const QString &alias)
{
    const QString trimmed = alias.trimmed();
    if (m_customAlias == trimmed) {
        return;
    }
    m_customAlias = trimmed;
    emit sessionSummaryChanged();
}

QString WorkbenchPage::displayPortSummary() const
{
    if (m_serial.isOpen() && !m_serial.portName().isEmpty()) {
        return m_serial.portName();
    }
    const QString currentPort = m_portCombo ? m_portCombo->currentData().toString() : QString();
    if (!currentPort.isEmpty()) {
        return currentPort;
    }
    return m_missingPortName;
}

bool WorkbenchPage::isReconnecting() const { return m_reconnectTimer.isActive(); }

bool WorkbenchPage::hasActiveTransferOrConnection() const
{
    return m_serial.isOpen() || m_reconnectTimer.isActive() || m_fileSendFile.isOpen() || m_macroRunning ||
           m_scriptRunning;
}

QJsonObject WorkbenchPage::sessionConfigToJson() const
{
    QJsonObject json;
    json.insert(QStringLiteral("alias"), m_customAlias);
    const QString currentPort = m_portCombo ? m_portCombo->currentData().toString() : QString();
    json.insert(QStringLiteral("portName"), !currentPort.isEmpty() ? currentPort : m_missingPortName);
    json.insert(QStringLiteral("portVendorId"), m_savedPortVendorId);
    json.insert(QStringLiteral("portProductId"), m_savedPortProductId);
    json.insert(QStringLiteral("portSerialNumber"), m_savedPortSerialNumber);
    json.insert(QStringLiteral("baudRate"), m_baudCombo ? m_baudCombo->currentText() : QStringLiteral("115200"));
    json.insert(QStringLiteral("dataBits"), m_dataBitsCombo ? m_dataBitsCombo->currentText() : QStringLiteral("8"));
    json.insert(QStringLiteral("parity"),
                m_parityCombo ? m_parityCombo->currentData().toInt() : static_cast<int>(QSerialPort::NoParity));
    json.insert(QStringLiteral("stopBits"),
                m_stopBitsCombo ? m_stopBitsCombo->currentData().toInt() : static_cast<int>(QSerialPort::OneStop));
    json.insert(QStringLiteral("flowControl"), m_flowControlCombo ? m_flowControlCombo->currentData().toInt()
                                                                  : static_cast<int>(QSerialPort::NoFlowControl));
    json.insert(QStringLiteral("rts"), m_rtsCheck && m_rtsCheck->isChecked());
    json.insert(QStringLiteral("dtr"), m_dtrCheck && m_dtrCheck->isChecked());
    json.insert(QStringLiteral("autoOpen"), m_autoOpenCheck && m_autoOpenCheck->isChecked());
    json.insert(QStringLiteral("autoReconnect"), !m_autoReconnectCheck || m_autoReconnectCheck->isChecked());
    json.insert(QStringLiteral("displayMode"), currentDisplayMode());
    json.insert(QStringLiteral("ansiMode"), AppAnsi::modeKey(currentAnsiMode()));
    json.insert(QStringLiteral("receiveEncoding"), receiveEncodingKey());
    json.insert(QStringLiteral("saveToFile"), m_saveReceiveCheck && m_saveReceiveCheck->isChecked());
    json.insert(QStringLiteral("autoScroll"), !m_autoScrollCheck || m_autoScrollCheck->isChecked());
    json.insert(QStringLiteral("timestamp"), m_timestampCheck && m_timestampCheck->isChecked());
    json.insert(QStringLiteral("autoFrameBreak"), m_autoFrameBreakCheck && m_autoFrameBreakCheck->isChecked());
    json.insert(QStringLiteral("frameMode"), frameBreakModeKey());
    json.insert(QStringLiteral("framePattern"), m_framePatternEdit ? m_framePatternEdit->text() : QString());
    json.insert(QStringLiteral("frameFixedLength"), numberEditValue(m_frameFixedLengthEdit, 8, 1, 65536));
    json.insert(QStringLiteral("frameBreakMs"), numberEditValue(m_frameBreakIntervalEdit, 20, 1, 60000));
    json.insert(QStringLiteral("logEnabled"), m_autoLogCheck && m_autoLogCheck->isChecked());
    json.insert(QStringLiteral("logFormat"), autoLogFormatKey());
    json.insert(QStringLiteral("logMaxFileSizeMb"), numberEditValue(m_autoLogMaxSizeEdit, 16, 1, 4096));
    json.insert(QStringLiteral("sendMode"),
                m_hexSendCheck && m_hexSendCheck->isChecked() ? QStringLiteral("hex") : QStringLiteral("text"));
    json.insert(QStringLiteral("sendEncoding"), sendEncodingKey());
    json.insert(QStringLiteral("lineEnding"), selectedLineEndingKey());
    json.insert(QStringLiteral("showTx"), !m_showTxCheck || m_showTxCheck->isChecked());
    json.insert(QStringLiteral("txColor"), selectedTxColor().name(QColor::HexRgb));
    json.insert(QStringLiteral("loopIntervalMs"), numberEditValue(m_loopIntervalEdit, 1000, 10, 600000));
    json.insert(QStringLiteral("currentPayload"), m_sendEdit ? m_sendEdit->toPlainText() : QString());
    json.insert(QStringLiteral("checksumAlgorithm"), checksumAlgorithmKey());
    json.insert(QStringLiteral("checksumByteOrder"), AppChecksum::byteOrderKey(checksumByteOrder()));
    json.insert(QStringLiteral("checksumAutoAppend"), m_checksumAppendCheck && m_checksumAppendCheck->isChecked());
    json.insert(QStringLiteral("checksumSkipLeading"),
                numberEditValue(m_checksumSkipLeadingEdit, 0, 0, MaxChecksumSkipBytes));
    json.insert(QStringLiteral("checksumSkipTrailing"),
                numberEditValue(m_checksumSkipTrailingEdit, 0, 0, MaxChecksumSkipBytes));
    json.insert(QStringLiteral("selectedProtocolTemplate"),
                m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0
                    ? m_protocolTemplateCombo->currentText()
                    : QString());
    json.insert(QStringLiteral("protocolEnabled"), m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked());
    json.insert(QStringLiteral("modbusFunction"), m_modbusFunctionCombo
                                                      ? m_modbusFunctionCombo->currentData().toString()
                                                      : AppModbus::defaultFunctionKey());
    json.insert(QStringLiteral("modbusSlave"), numberEditValue(m_modbusSlaveEdit, 1, 1, 247));
    json.insert(QStringLiteral("modbusAddress"), numberEditValue(m_modbusAddressEdit, 0, 0, 65535));
    json.insert(QStringLiteral("modbusQuantity"), numberEditValue(m_modbusQuantityEdit, 1, 1, 2000));
    json.insert(QStringLiteral("modbusValues"), m_modbusValuesEdit ? m_modbusValuesEdit->toPlainText() : QString());
    json.insert(QStringLiteral("macroLoopCount"), numberEditValue(m_macroLoopCountEdit, 1, 1, 100000));
    json.insert(QStringLiteral("macroAbortOnFailure"),
                !m_macroAbortOnFailureCheck || m_macroAbortOnFailureCheck->isChecked());
    json.insert(QStringLiteral("scriptText"), m_scriptEdit ? m_scriptEdit->toPlainText() : QString());
    json.insert(QStringLiteral("scriptPath"), m_scriptFilePath);
    json.insert(QStringLiteral("filePath"), m_filePathEdit ? m_filePathEdit->text() : QString());
    json.insert(QStringLiteral("fileChunkSize"), numberEditValue(m_fileChunkSizeEdit, DefaultFileChunkSize, 1, 65536));
    json.insert(QStringLiteral("fileInterval"),
                numberEditValue(m_fileIntervalEdit, DefaultFileChunkIntervalMs, 0, 60000));
    return json;
}

void WorkbenchPage::restoreSessionConfigFromJson(const QJsonObject &json, bool allowAutoOpen)
{
    m_customAlias = json.value(QStringLiteral("alias")).toString().trimmed();

    const QString portName = json.value(QStringLiteral("portName")).toString();
    m_savedPortVendorId = json.value(QStringLiteral("portVendorId")).toInt(-1);
    m_savedPortProductId = json.value(QStringLiteral("portProductId")).toInt(-1);
    m_savedPortSerialNumber = json.value(QStringLiteral("portSerialNumber")).toString();

    if (!portName.isEmpty()) {
        const QSignalBlocker portBlocker(m_portCombo);
        if (VirtualSerialPair::isVirtualPort(portName)) {
            m_missingPortName.clear();
            const int portIndex = m_portCombo->findData(portName);
            m_portCombo->setCurrentIndex(portIndex >= 0 ? portIndex : -1);
        } else {
            const int match =
                findMatchingPortIndex(portName, m_savedPortVendorId, m_savedPortProductId, m_savedPortSerialNumber);
            if (match >= 0) {
                m_missingPortName.clear();
                m_portCombo->setCurrentIndex(match);
            } else {
                m_missingPortName = portName;
                selectOfflinePortPlaceholder(portName);
            }
        }
    }
    updatePortComboToolTip();

    {
        const QSignalBlocker b1(m_baudCombo);
        const QSignalBlocker b2(m_dataBitsCombo);
        const QSignalBlocker b3(m_parityCombo);
        const QSignalBlocker b4(m_stopBitsCombo);
        const QSignalBlocker b5(m_flowControlCombo);
        const QSignalBlocker b6(m_rtsCheck);
        const QSignalBlocker b7(m_dtrCheck);
        const QSignalBlocker b8(m_autoOpenCheck);
        const QSignalBlocker b9(m_autoReconnectCheck);
        m_baudCombo->setCurrentText(json.value(QStringLiteral("baudRate")).toString(QStringLiteral("115200")));
        m_dataBitsCombo->setCurrentText(json.value(QStringLiteral("dataBits")).toString(QStringLiteral("8")));
        const int parityIdx = m_parityCombo->findData(
            json.value(QStringLiteral("parity")).toInt(static_cast<int>(QSerialPort::NoParity)));
        if (parityIdx >= 0) {
            m_parityCombo->setCurrentIndex(parityIdx);
        }
        const int stopIdx = m_stopBitsCombo->findData(
            json.value(QStringLiteral("stopBits")).toInt(static_cast<int>(QSerialPort::OneStop)));
        if (stopIdx >= 0) {
            m_stopBitsCombo->setCurrentIndex(stopIdx);
        }
        const int flowIdx = m_flowControlCombo->findData(
            json.value(QStringLiteral("flowControl")).toInt(static_cast<int>(QSerialPort::NoFlowControl)));
        if (flowIdx >= 0) {
            m_flowControlCombo->setCurrentIndex(flowIdx);
        }
        m_rtsCheck->setChecked(json.value(QStringLiteral("rts")).toBool(false));
        m_dtrCheck->setChecked(json.value(QStringLiteral("dtr")).toBool(false));
        m_autoOpenCheck->setChecked(json.value(QStringLiteral("autoOpen")).toBool(false));
        m_autoReconnectCheck->setChecked(json.value(QStringLiteral("autoReconnect")).toBool(true));
    }
    if (m_rtsCheck) {
        m_rtsCheck->setEnabled(flowControlFromData(m_flowControlCombo->currentData()) != QSerialPort::HardwareControl);
    }

    {
        const QSignalBlocker b1(m_displayModeSegment);
        const QSignalBlocker b2(m_ansiModeCombo);
        const QSignalBlocker b3(m_receiveEncodingCombo);
        const QSignalBlocker b4(m_saveReceiveCheck);
        const QSignalBlocker b5(m_autoScrollCheck);
        const QSignalBlocker b6(m_timestampCheck);
        const QSignalBlocker b7(m_autoFrameBreakCheck);
        const QSignalBlocker b8(m_frameModeCombo);
        const QSignalBlocker b9(m_framePatternEdit);
        const QSignalBlocker b10(m_frameFixedLengthEdit);
        const QSignalBlocker b11(m_frameBreakIntervalEdit);
        const QSignalBlocker b12(m_autoLogCheck);
        const QSignalBlocker b13(m_autoLogFormatCombo);
        const QSignalBlocker b14(m_autoLogMaxSizeEdit);

        const QString displayMode = json.value(QStringLiteral("displayMode")).toString(QStringLiteral("text"));
        if (m_displayModeSegment->contains(displayMode)) {
            m_displayModeSegment->setCurrentItem(displayMode);
        }
        if (m_ansiModeCombo) {
            const QString ansiKey = AppAnsi::modeKey(
                AppAnsi::modeFromKey(json.value(QStringLiteral("ansiMode")).toString(QStringLiteral("color"))));
            const int ansiIdx = m_ansiModeCombo->findData(ansiKey);
            m_ansiModeCombo->setCurrentIndex(ansiIdx >= 0 ? ansiIdx : 0);
        }
        selectEncodingOption(m_receiveEncodingCombo,
                             json.value(QStringLiteral("receiveEncoding")).toString(AppTextEncoding::defaultKey()));
        m_saveReceiveCheck->setChecked(json.value(QStringLiteral("saveToFile")).toBool(false));
        m_autoScrollCheck->setChecked(json.value(QStringLiteral("autoScroll")).toBool(true));
        m_timestampCheck->setChecked(json.value(QStringLiteral("timestamp")).toBool(false));
        m_autoFrameBreakCheck->setChecked(json.value(QStringLiteral("autoFrameBreak")).toBool(false));
        const int frameModeIdx =
            m_frameModeCombo->findData(json.value(QStringLiteral("frameMode")).toString(QStringLiteral("timeout")));
        m_frameModeCombo->setCurrentIndex(frameModeIdx >= 0 ? frameModeIdx
                                                            : m_frameModeCombo->findData(QStringLiteral("timeout")));
        m_framePatternEdit->setText(json.value(QStringLiteral("framePattern")).toString());
        setNumberEditValue(m_frameFixedLengthEdit, json.value(QStringLiteral("frameFixedLength")).toInt(8), 1, 65536);
        setNumberEditValue(m_frameBreakIntervalEdit, json.value(QStringLiteral("frameBreakMs")).toInt(20), 1, 60000);
        const int logFmtIdx =
            m_autoLogFormatCombo->findData(json.value(QStringLiteral("logFormat")).toString(QStringLiteral("txt")));
        if (logFmtIdx >= 0) {
            m_autoLogFormatCombo->setCurrentIndex(logFmtIdx);
        }
        setNumberEditValue(m_autoLogMaxSizeEdit, json.value(QStringLiteral("logMaxFileSizeMb")).toInt(16), 1, 4096);
        m_autoLogCheck->setChecked(json.value(QStringLiteral("logEnabled")).toBool(false));
    }
    closeReceiveCapture();
    resetAutoLogSession();
    updateAutoLogStatus();
    updateReceiveModeButton();
    updateFrameControlState();

    {
        const QSignalBlocker b1(m_hexSendCheck);
        const QSignalBlocker b2(m_sendEncodingCombo);
        const QSignalBlocker b3(m_lineEndingCombo);
        const QSignalBlocker b4(m_showTxCheck);
        const QSignalBlocker b5(m_txColorButton);
        const QSignalBlocker b6(m_loopIntervalEdit);
        const QSignalBlocker b7(m_checksumAlgorithmCombo);
        const QSignalBlocker b8(m_checksumByteOrderCombo);
        const QSignalBlocker b9(m_checksumAppendCheck);
        const QSignalBlocker b10(m_checksumSkipLeadingEdit);
        const QSignalBlocker b11(m_checksumSkipTrailingEdit);

        m_hexSendCheck->setChecked(json.value(QStringLiteral("sendMode")).toString(QStringLiteral("text")) ==
                                   QStringLiteral("hex"));
        selectEncodingOption(m_sendEncodingCombo,
                             json.value(QStringLiteral("sendEncoding")).toString(AppTextEncoding::defaultKey()));
        const int eolIdx =
            m_lineEndingCombo->findData(json.value(QStringLiteral("lineEnding")).toString(QStringLiteral("none")));
        if (eolIdx >= 0) {
            m_lineEndingCombo->setCurrentIndex(eolIdx);
        }
        m_showTxCheck->setChecked(json.value(QStringLiteral("showTx")).toBool(true));
        const QColor txColor(json.value(QStringLiteral("txColor")).toString(defaultTxColor().name(QColor::HexRgb)));
        m_txColorButton->setColor(txColor.isValid() ? txColor : defaultTxColor());
        m_txColorButton->setEnabled(m_showTxCheck->isChecked());
        setNumberEditValue(m_loopIntervalEdit, json.value(QStringLiteral("loopIntervalMs")).toInt(1000), 10, 600000);
        m_sendEdit->setPlainText(json.value(QStringLiteral("currentPayload")).toString());
        selectChecksumAlgorithm(
            m_checksumAlgorithmCombo,
            json.value(QStringLiteral("checksumAlgorithm")).toString(AppChecksum::defaultAlgorithmKey()));
        const QString boKey = AppChecksum::byteOrderKey(AppChecksum::byteOrderFromKey(
            json.value(QStringLiteral("checksumByteOrder"))
                .toString(AppChecksum::byteOrderKey(AppChecksum::ByteOrder::LittleEndian))));
        const int boIdx = m_checksumByteOrderCombo->findData(boKey);
        if (boIdx >= 0) {
            m_checksumByteOrderCombo->setCurrentIndex(boIdx);
        }
        m_checksumAppendCheck->setChecked(json.value(QStringLiteral("checksumAutoAppend")).toBool(false));
        setNumberEditValue(m_checksumSkipLeadingEdit, json.value(QStringLiteral("checksumSkipLeading")).toInt(0), 0,
                           MaxChecksumSkipBytes);
        setNumberEditValue(m_checksumSkipTrailingEdit, json.value(QStringLiteral("checksumSkipTrailing")).toInt(0), 0,
                           MaxChecksumSkipBytes);
    }
    updateSendModeButton();

    const QString selectedProtocol = json.value(QStringLiteral("selectedProtocolTemplate")).toString();
    if (m_protocolTemplateCombo && !selectedProtocol.isEmpty()) {
        int found = -1;
        for (int i = 0; i < m_protocolTemplates.size(); ++i) {
            if (m_protocolTemplates.at(i).name == selectedProtocol) {
                found = i;
                break;
            }
        }
        if (found >= 0) {
            const QSignalBlocker protoComboBlocker(m_protocolTemplateCombo);
            m_protocolTemplateCombo->setCurrentIndex(found);
            fillProtocolTemplateEditor(m_protocolTemplates.at(found));
        }
    }
    if (m_protocolEnabledCheck) {
        const QSignalBlocker protoEnableBlocker(m_protocolEnabledCheck);
        m_protocolEnabledCheck->setChecked(json.value(QStringLiteral("protocolEnabled")).toBool(false));
    }
    updateProtocolTemplateActionState();

    {
        const QSignalBlocker b1(m_modbusFunctionCombo);
        const QSignalBlocker b2(m_modbusSlaveEdit);
        const QSignalBlocker b3(m_modbusAddressEdit);
        const QSignalBlocker b4(m_modbusQuantityEdit);
        const QSignalBlocker b5(m_modbusValuesEdit);
        const int modbusIdx = m_modbusFunctionCombo->findData(AppModbus::normalizedFunctionKey(
            json.value(QStringLiteral("modbusFunction")).toString(AppModbus::defaultFunctionKey())));
        if (modbusIdx >= 0) {
            m_modbusFunctionCombo->setCurrentIndex(modbusIdx);
        }
        setNumberEditValue(m_modbusSlaveEdit, json.value(QStringLiteral("modbusSlave")).toInt(1), 1, 247);
        setNumberEditValue(m_modbusAddressEdit, json.value(QStringLiteral("modbusAddress")).toInt(0), 0, 65535);
        setNumberEditValue(m_modbusQuantityEdit, json.value(QStringLiteral("modbusQuantity")).toInt(1), 1, 2000);
        m_modbusValuesEdit->setPlainText(json.value(QStringLiteral("modbusValues")).toString());
    }
    updateModbusUi();

    setNumberEditValue(m_macroLoopCountEdit, json.value(QStringLiteral("macroLoopCount")).toInt(1), 1, 100000);
    m_macroAbortOnFailureCheck->setChecked(json.value(QStringLiteral("macroAbortOnFailure")).toBool(true));
    updateMacroActionState();

    m_scriptEdit->setPlainText(json.value(QStringLiteral("scriptText")).toString());
    m_scriptFilePath = json.value(QStringLiteral("scriptPath")).toString();
    updateScriptActionState();

    const QString filePath = json.value(QStringLiteral("filePath")).toString();
    m_filePathEdit->setText(filePath);
    setNumberEditValue(m_fileChunkSizeEdit, json.value(QStringLiteral("fileChunkSize")).toInt(DefaultFileChunkSize), 1,
                       65536);
    setNumberEditValue(m_fileIntervalEdit, json.value(QStringLiteral("fileInterval")).toInt(DefaultFileChunkIntervalMs),
                       0, 60000);
    updateFileSendUi(false);
    updateFileProgress();

    renderTerminal();
    emit sessionSummaryChanged();

    if (allowAutoOpen && m_autoOpenCheck && m_autoOpenCheck->isChecked()) {
        const QString autoOpenPort = currentSerialConfig().portName;
        if (!autoOpenPort.isEmpty()) {
            QTimer::singleShot(250, this, [this, autoOpenPort]() {
                if (!m_serial.isOpen() && currentSerialConfig().portName == autoOpenPort) {
                    onConnectClicked();
                }
            });
        } else if (!m_missingPortName.isEmpty()) {
            const QString missingPort = m_missingPortName;
            QTimer::singleShot(250, this, [this, missingPort]() {
                if (!m_serial.isOpen() && m_missingPortName == missingPort) {
                    showInfo(AppI18n::text("端口离线"),
                             AppI18n::text("上次连接的端口 %1 当前未接入，已避免误连其他串口").arg(missingPort));
                }
            });
        }
    }
}

void WorkbenchPage::setTerminalFontFamily(const QString &family) { applyTerminalFont(family); }

void WorkbenchPage::applyTerminalFont(const QString &family)
{
    if (m_terminalView) {
        const QScopedValueRollback<bool> scrollGuard(m_updatingTerminalScroll, true);
        const QFont font = AppFontPreferences::terminalFont(family);
        m_terminalView->setFont(font);
        m_terminalView->setCurrentFont(font);
        m_terminalView->document()->setDefaultFont(font);

        const QString qss = QStringLiteral("QTextBrowser[fqw=\"TextBrowser\"] { font-family: %1; font-size: %2pt; }")
                                .arg(qssString(font.family()))
                                .arg(font.pointSize());
        FluentStyleSheet::setCustomStyleSheet(m_terminalView, qss, qss);
        m_terminalView->viewport()->update();
        scheduleTerminalTailScroll();
    }
}

void WorkbenchPage::updateConnectionUi(bool connected)
{
    m_connectButton->setText(connected ? AppI18n::text("断开") : AppI18n::text("连接"));
    m_connectButton->setIcon(icon(connected ? FluentIcon::PowerButton : FluentIcon::Connect));
    setControlsEnabledForConnection(connected);
}

void WorkbenchPage::updateCounters()
{
    m_countersDirty = false;
    m_rxCounterLabel->setText(formatBytes(m_rxCount));
    m_txCounterLabel->setText(formatBytes(m_txCount));
    updateTerminalHeaderLayout();
    if (m_terminalSummaryLabel) {
        const TerminalSearchQuery query = terminalSearchQuery();
        m_terminalSearchEdit->setError(!query.valid);
        const bool canNavigate = !query.text.isEmpty() && query.valid && !m_terminalSearchMatches.isEmpty();
        if (m_terminalSearchPrevButton) {
            m_terminalSearchPrevButton->setEnabled(canNavigate);
        }
        if (m_terminalSearchNextButton) {
            m_terminalSearchNextButton->setEnabled(canNavigate);
        }

        if (query.text.isEmpty()) {
            m_terminalSummaryLabel->clear();
        } else if (!query.valid) {
            m_terminalSummaryLabel->setText(AppI18n::text("正则无效"));
        } else if (m_terminalSearchMatches.isEmpty()) {
            m_terminalSummaryLabel->setText(AppI18n::text("无结果"));
        } else {
            const int current = qBound(-1, m_terminalCurrentSearchMatch, m_terminalSearchMatches.size() - 1) + 1;
            m_terminalSummaryLabel->setText(QStringLiteral("%1/%2").arg(current).arg(m_terminalSearchMatches.size()));
        }
    }
}

void WorkbenchPage::resetCounters()
{
    m_rxCount = 0;
    m_txCount = 0;
    m_lastStatsRxCount = 0;
    m_lastStatsTxCount = 0;
    updateCounters();
    updateRateStats();
}

void WorkbenchPage::updateRateStats()
{
    if (m_rxRateLabel) {
        m_rxRateLabel->setText(formatBytesPerSecond(qMax<qint64>(0, m_rxCount - m_lastStatsRxCount)));
    }
    if (m_txRateLabel) {
        m_txRateLabel->setText(formatBytesPerSecond(qMax<qint64>(0, m_txCount - m_lastStatsTxCount)));
    }
    m_lastStatsRxCount = m_rxCount;
    m_lastStatsTxCount = m_txCount;

    if (!m_connectionTimeLabel) {
        return;
    }
    if (m_serial.isOpen() && m_connectionStartedAt.isValid()) {
        const qint64 seconds = m_connectionStartedAt.secsTo(QDateTime::currentDateTime());
        m_connectionStatusLabel->setText(AppI18n::text("已连接"));
        m_connectionTimeLabel->setText(formatDuration(seconds));
    } else {
        m_connectionStatusLabel->setText(AppI18n::text("未连接"));
        m_connectionTimeLabel->setText(QStringLiteral("—"));
    }
    updateTerminalHeaderLayout();
}

void WorkbenchPage::updateHistoryCombo()
{
    if (!m_historyCombo) {
        return;
    }

    const QSignalBlocker blocker(m_historyCombo);
    m_historyCombo->clear();
    m_historyCombo->addItem(AppI18n::text("发送历史"), QIcon(), QVariant());
    m_historyCombo->setItemEnabled(0, false);
    for (int i = 0; i < m_sendHistory.size(); ++i) {
        m_historyCombo->addItem(historyLabel(m_sendHistory.at(i)), QIcon(), i);
    }
    m_historyCombo->setCurrentIndex(0);
}

void WorkbenchPage::applyHistoryItem(int index)
{
    bool ok = false;
    const int historyIndex = m_historyCombo->itemData(index).toInt(&ok);
    if (!ok || historyIndex < 0 || historyIndex >= m_sendHistory.size()) {
        return;
    }

    const SendHistoryItem item = m_sendHistory.at(historyIndex);
    m_hexSendCheck->setChecked(item.mode == QStringLiteral("hex"));
    const int lineEndingIndex = m_lineEndingCombo->findData(item.lineEnding);
    if (lineEndingIndex >= 0) {
        m_lineEndingCombo->setCurrentIndex(lineEndingIndex);
    }
    m_sendEdit->setPlainText(item.payload);
}

void WorkbenchPage::showInfo(const QString &title, const QString &message)
{
    InfoBar::info(title, message, Qt::Horizontal, true, 1800, InfoBarPosition::TopRight, window());
}

void WorkbenchPage::showSuccess(const QString &title, const QString &message)
{
    InfoBar::success(title, message, Qt::Horizontal, true, 1800, InfoBarPosition::TopRight, window());
}

void WorkbenchPage::showWarning(const QString &title, const QString &message)
{
    InfoBar::warning(title, message, Qt::Horizontal, true, 2500, InfoBarPosition::TopRight, window());
}

void WorkbenchPage::showError(const QString &title, const QString &message)
{
    InfoBar::error(title, message, Qt::Horizontal, true, 3500, InfoBarPosition::TopRight, window());
}
