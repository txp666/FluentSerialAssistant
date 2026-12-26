#include "app/core/app_i18n.h"
#include "app/core/script_runner.h"
#include "app/view/quick_plot_window.h"
#include "app/view/workbench/workbench_page_internal.h"

#include <QtCore/QPointer>
#include <QtCore/QThread>
#include <QtGui/QHideEvent>

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

namespace {

QList<WorkbenchPage *> &openWorkbenchPages()
{
    static QList<WorkbenchPage *> pages;
    return pages;
}

} // namespace

WorkbenchPage::WorkbenchPage(QWidget *parent, bool restoreSavedSession, bool allowAutoOpen)
    : AppPage(AppI18n::text("终端"), AppI18n::text("连接串口设备，查看收发记录，并执行文本或 HEX 数据发送。"), parent,
              false)
{
    contentLayout()->setAlignment(Qt::Alignment());
    contentLayout()->addWidget(createWorkbench(), 1);
    reloadTerminalColors();

    setupSerialSignals();
    setupCaptureAndTriggerRuntime();

    connect(&m_flushTimer, &QTimer::timeout, this, [this]() {
        flushPendingLines();
        if (m_countersDirty) {
            updateCounters();
            if (m_pauseCheck && m_pauseCheck->isChecked()) {
                updateTerminalFollowButton();
            }
        }
    });
    m_flushTimer.start(FlushIntervalMs);
    if (m_terminalFollowButton) {
        disconnect(m_terminalFollowButton, &PushButton::clicked, this, nullptr);
        connect(m_terminalFollowButton, &PushButton::clicked, this, [this]() {
            if (m_pauseCheck && m_pauseCheck->isChecked()) {
                m_pauseCheck->setChecked(false);
            }
            resumeTerminalFollow(true);
        });
    }
    connect(&m_loopTimer, &QTimer::timeout, this, [this]() {
        // A failed send fails again at every interval, so report it once and
        // stop the loop.
        if (!sendCurrentPayload()) {
            m_loopCheck->setChecked(false);
        }
    });
    m_reconnectTimer.setInterval(ReconnectIntervalMs);
    connect(&m_reconnectTimer, &QTimer::timeout, this, [this]() {
        const bool wasActive = m_reconnectTimer.isActive();
        attemptReconnect();
        if (wasActive != m_reconnectTimer.isActive()) {
            emit sessionSummaryChanged();
        }
    });
    m_portHotplugTimer.setInterval(2000);
    connect(&m_portHotplugTimer, &QTimer::timeout, this, &WorkbenchPage::pollHotplugPorts);
    m_pinStatusTimer.setInterval(500);
    connect(&m_pinStatusTimer, &QTimer::timeout, this, [this]() {
        if (!m_serial.isOpen() || !m_signalPanel || !m_signalPanel->isVisible()) {
            m_pinStatusTimer.stop();
            return;
        }
        updatePinStatusLabel();
    });
    m_packetBatchTimer.setSingleShot(true);
    connect(&m_packetBatchTimer, &QTimer::timeout, this, &WorkbenchPage::sendNextPendingBatchPacket);
    connect(&m_receiveCaptureWriter, &AsyncFileWriter::writeFailed, this, [this](const QString &error) {
        if (m_saveReceiveCheck) {
            const QSignalBlocker blocker(m_saveReceiveCheck);
            m_saveReceiveCheck->setChecked(false);
        }
        AppSettings().setValue(QStringLiteral("receive/saveToFile"), false);
        closeReceiveCapture();
        showError(AppI18n::text("接收保存失败"), error.isEmpty() ? AppI18n::text("写入不完整") : error);
    });
    connect(&m_autoLogWriter, &AsyncFileWriter::writeFailed, this, [this](const QString &error) {
        if (m_autoLogCheck) {
            const QSignalBlocker blocker(m_autoLogCheck);
            m_autoLogCheck->setChecked(false);
        }
        AppSettings().setValue(QStringLiteral("log/enabled"), false);
        closeAutoLog();
        showError(AppI18n::text("自动日志失败"), error.isEmpty() ? AppI18n::text("写入不完整") : error);
    });
    m_statsTimer.setInterval(1000);
    connect(&m_statsTimer, &QTimer::timeout, this, &WorkbenchPage::updateRateStats);
    m_fileSendTimer.setSingleShot(true);
    connect(&m_fileSendTimer, &QTimer::timeout, this, &WorkbenchPage::sendNextFileChunk);
    m_macroTimer.setSingleShot(true);
    connect(&m_macroTimer, &QTimer::timeout, this, &WorkbenchPage::handleMacroTimer);
    m_rxFrameIdleTimer.setSingleShot(true);
    connect(&m_rxFrameIdleTimer, &QTimer::timeout, this, &WorkbenchPage::flushRxFrameBuffer);
    m_protocolStatusTimer.setSingleShot(true);
    m_protocolStatusTimer.setInterval(150);
    connect(&m_protocolStatusTimer, &QTimer::timeout, this, &WorkbenchPage::flushPendingProtocolStatus);
    connect(ThemeManager::instance(), &ThemeManager::effectiveThemeChanged, this, [this]() { renderTerminal(); });
    connect(FluentConfig::instance(), &FluentConfig::localeNameChanged, this, [this]() {
        updateConnectionUi(m_serial.isOpen());
        updateReconnectBar();
        updatePinStatusLabel();
        updateCounters();
        updateHistoryCombo();
        updateReceiveModeButton();
        updateSendModeButton();
        updatePacketTable(m_packetList ? m_packetList->currentRow() : -1);
        updateMacroTable(m_macroList ? m_macroList->currentRow() : -1);
        updateProtocolTemplateCombo(m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1);
        updateProtocolTemplateActionState();
        updateScriptActionState();
        updateAutoReplyTable(m_autoReplyList ? m_autoReplyList->currentRow() : -1);
        updateModbusUi();
        updateFrameControlState();
        updateAutoLogStatus();
        updateFileSendUi(m_fileSendFile.isOpen());
        updateFileProgress();
        updateTriggerUi();
        updateTriggerStatusUi();
        updateSessionCaptureUi();
        updateReplayUi();
        renderTerminal();
        updateTerminalFollowButton();
    });

    refreshPorts();
    // The lists are shared by all sessions. A blank session that skipped them
    // would erase them the next time it saves its settings.
    loadSendHistory();
    loadSendPackets();
    loadMacroSteps();
    loadProtocolTemplates();
    loadAutoReplyRules();
    applyAutoReplyRule(m_autoReplyList->currentRow());
    if (restoreSavedSession) {
        restoreSettings();
    } else {
        updateFrameControlState();
        updateModbusUi();
        updateProtocolTemplateActionState();
        updateScriptActionState();
        updatePacketActionState();
        updateMacroActionState();
        updateAutoReplyActionState();
        updateFileSendUi(false);
        updateFileProgress();
        updateAutoLogStatus();
    }
    updateConnectionUi(false);
    updateReconnectBar();
    updatePinStatusLabel();
    updateCounters();
    updateRateStats();
    updateHistoryCombo();
    if (!m_serial.isOpen()) {
        m_portHotplugTimer.start();
    }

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
    openWorkbenchPages().append(this);
}
WorkbenchPage::~WorkbenchPage()
{
    blockSignals(true);
    openWorkbenchPages().removeAll(this);
    const auto plotWindows = m_quickPlotWindows;
    m_quickPlotWindows.clear();
    m_quickPlotWindow = nullptr;
    for (QuickPlotWindow *plotWindow : plotWindows) {
        disconnect(plotWindow, nullptr, this, nullptr);
        delete plotWindow;
    }
    if (m_scriptRunner) {
        m_scriptRunner->requestStop();
    }
    if (m_scriptThread) {
        // Stopping interrupts the engine and releases any request waiting on
        // this page, so the script thread finishes on its own.
        m_scriptThread->quit();
        if (!m_scriptThread->wait(5000)) {
            // Never terminate a thread inside the JS engine. Let it finish and
            // delete itself; its callbacks no longer reach this page.
            qWarning("Script thread did not stop before the session closed");
            m_scriptThread->setParent(nullptr);
        }
    }
    m_fileSendTimer.stop();
    m_fileSendWaitingForDrain = false;
    if (m_fileSendFile.isOpen()) {
        m_fileSendFile.close();
    }
    m_reconnectTimer.stop();
    m_portHotplugTimer.stop();
    m_pinStatusTimer.stop();
    cancelPendingBatchPackets();
    m_macroTimer.stop();
    m_protocolStatusTimer.stop();
    m_triggerPostTimer.stop();
    m_triggerIdleTimer.stop();
    m_replayTimer.stop();
    stopSessionCapture();
    closeAutoLog();
    closeReceiveCapture();
    m_serial.closePort();
}

void WorkbenchPage::reloadTerminalColors() { applyTerminalColorConfig(AppTerminal::loadColorConfig()); }

void WorkbenchPage::publishSharedList(SharedList list) const
{
    for (WorkbenchPage *page : openWorkbenchPages()) {
        if (page != this) {
            page->reloadSharedList(list);
        }
    }
}

void WorkbenchPage::reloadSharedList(SharedList list)
{
    // The editors keep their contents. A selection survives only if the same
    // item is still listed, so a later save cannot overwrite a different item.
    switch (list) {
    case SharedList::SendHistory:
        loadSendHistory();
        updateHistoryCombo();
        break;
    case SharedList::SendPackets: {
        const int row = m_packetList ? m_packetList->currentRow() : -1;
        const SendPacket selected = row >= 0 && row < m_sendPackets.size() ? m_sendPackets.at(row) : SendPacket();
        loadSendPackets();
        for (int index = 0; row >= 0 && index < m_sendPackets.size(); ++index) {
            if (m_sendPackets.at(index).group == selected.group && m_sendPackets.at(index).name == selected.name) {
                updatePacketTable(index);
                break;
            }
        }
        break;
    }
    case SharedList::MacroSteps: {
        if (m_macroRunning) {
            // The running sequence indexes these steps; reload once it ends.
            m_macroStepsReloadPending = true;
            break;
        }
        const int row = m_macroList ? m_macroList->currentRow() : -1;
        const MacroStep selected = row >= 0 && row < m_macroSteps.size() ? m_macroSteps.at(row) : MacroStep();
        loadMacroSteps(false);
        int selectedRow = -1;
        for (int index = 0; row >= 0 && index < m_macroSteps.size(); ++index) {
            const MacroStep &step = m_macroSteps.at(index);
            if (step.name == selected.name && step.mode == selected.mode && step.payload == selected.payload &&
                step.lineEnding == selected.lineEnding && step.responseMode == selected.responseMode &&
                step.expectedResponse == selected.expectedResponse && step.timeoutMs == selected.timeoutMs &&
                step.delayMs == selected.delayMs) {
                selectedRow = index;
                break;
            }
        }
        updateMacroTable(selectedRow);
        break;
    }
    case SharedList::AutoReplyRules: {
        const int row = m_autoReplyList ? m_autoReplyList->currentRow() : -1;
        const AutoReplyRule selected =
            row >= 0 && row < m_autoReplyRules.size() ? m_autoReplyRules.at(row) : AutoReplyRule();
        loadAutoReplyRules();
        int selectedRow = -1;
        for (int index = 0; row >= 0 && index < m_autoReplyRules.size(); ++index) {
            const AutoReplyRule &rule = m_autoReplyRules.at(index);
            if (rule.name == selected.name && rule.enabled == selected.enabled &&
                rule.matchMode == selected.matchMode && rule.pattern == selected.pattern &&
                rule.responseMode == selected.responseMode && rule.responsePayload == selected.responsePayload &&
                rule.lineEnding == selected.lineEnding && rule.delayMs == selected.delayMs) {
                selectedRow = index;
                break;
            }
        }
        updateAutoReplyTable(selectedRow);
        break;
    }
    case SharedList::ProtocolTemplates:
        loadProtocolTemplates(false);
        break;
    }
}

void WorkbenchPage::hideEvent(QHideEvent *event)
{
    if (m_terminalSearchBar) {
        m_terminalSearchBar->hide();
    }
    m_pinStatusTimer.stop();
    AppPage::hideEvent(event);
}

bool WorkbenchPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_signalPanel && (event->type() == QEvent::Show || event->type() == QEvent::Hide)) {
        syncPinStatusTimer();
    }
    if (watched == m_terminalStatsWidget && (event->type() == QEvent::Resize || event->type() == QEvent::FontChange)) {
        updateTerminalHeaderLayout();
    }
    if ((watched == m_terminalView || watched == m_terminalSearchEdit) && event->type() == QEvent::KeyPress &&
        m_terminalSearchBar && m_terminalSearchBar->isVisible() &&
        static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
        hideTerminalSearchBar();
        return true;
    }
    if (watched == m_terminalView && event->type() == QEvent::Resize) {
        positionTerminalFollowButton();
    }
    if (m_terminalView && watched == m_terminalView->viewport() && event->type() == QEvent::Resize) {
        positionTerminalSearchBar();
        positionTerminalFollowButton();
        scheduleTerminalTailScroll();
    }
    if (m_terminalView && watched == m_terminalView->viewport() && event->type() == QEvent::Wheel) {
        auto *wheelEvent = static_cast<QWheelEvent *>(event);
        if (wheelEvent->modifiers() & Qt::ControlModifier) {
            scheduleTerminalTailScroll();
        } else if (wheelEvent->angleDelta().isNull() && wheelEvent->pixelDelta().y() != 0) {
            if (auto *scrollBar = m_terminalView->verticalScrollBar()) {
                scrollBar->setValue(scrollBar->value() - wheelEvent->pixelDelta().y());
                wheelEvent->accept();
                return true;
            }
        }
    }
    if (watched == m_terminalSearchEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            moveTerminalSearchMatch(keyEvent->modifiers().testFlag(Qt::ShiftModifier) ? -1 : 1);
            return true;
        }
    }
    if (event->type() == QEvent::Wheel) {
        if (forwardSidePanelWheelEvent(watched, static_cast<QWheelEvent *>(event))) {
            return true;
        }
    }

    if (watched == m_sendEdit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        const bool enterKey = keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter;
        if (enterKey && keyEvent->modifiers().testFlag(Qt::ControlModifier)) {
            sendCurrentPayload();
            return true;
        }
    }
    return AppPage::eventFilter(watched, event);
}

bool WorkbenchPage::forwardSidePanelWheelEvent(QObject *watched, QWheelEvent *event)
{
    if (!m_sideScroll || !m_sidePanel || !event) {
        return false;
    }

    auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || (widget != m_sidePanel && !m_sidePanel->isAncestorOf(widget))) {
        return false;
    }
    if (widget == m_sideScroll->viewport()) {
        return false;
    }

    auto *viewport = m_sideScroll->viewport();
    if (!viewport) {
        return false;
    }

    // Lists and editors in the panel scroll themselves until they reach an
    // end, then the panel takes the wheel. Cards are scroll areas only for
    // their expand animation.
    const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y() : event->pixelDelta().y();
    for (QWidget *ancestor = widget; delta != 0 && ancestor != m_sidePanel; ancestor = ancestor->parentWidget()) {
        const auto *area = qobject_cast<QAbstractScrollArea *>(ancestor);
        const QScrollBar *scrollBar =
            area && !qobject_cast<const ExpandSettingCard *>(area) ? area->verticalScrollBar() : nullptr;
        if (scrollBar &&
            (delta > 0 ? scrollBar->value() > scrollBar->minimum() : scrollBar->value() < scrollBar->maximum())) {
            return false;
        }
    }

    const QPointF viewportPosition = viewport->mapFromGlobal(event->globalPosition().toPoint());
    QWheelEvent forwarded(viewportPosition, event->globalPosition(), event->pixelDelta(), event->angleDelta(),
                          event->buttons(), event->modifiers(), event->phase(), event->inverted(), event->source(),
                          event->pointingDevice());
    QCoreApplication::sendEvent(viewport, &forwarded);
    event->setAccepted(forwarded.isAccepted());
    return forwarded.isAccepted();
}
