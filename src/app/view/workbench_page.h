#pragma once

#include "app/control/session_control.h"
#include "app/core/anomaly_trigger.h"
#include "app/core/ansi_text_processor.h"
#include "app/core/async_file_writer.h"
#include "app/core/checksum_utils.h"
#include "app/core/modbus_utils.h"
#include "app/core/protocol_template.h"
#include "app/core/session_capture.h"
#include "app/core/terminal_color_rules.h"
#include "app/core/text_encoding.h"
#include "app/serial/serial_controller.h"
#include "app/view/app_page.h"

#include <QtCore/QDateTime>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtCore/QVariantList>
#include <QtCore/QVector>
#include <QtGui/QColor>

class QEvent;
class QHideEvent;
class QTextCharFormat;
class QTextCursor;
class QThread;
class QWheelEvent;
class DataTableWindow;
class ScriptRunner;
struct DataTableRecord;
class QuickPlotWindow;
class ProtocolTemplateWindow;
class ProtocolPayloadEditor;
class ProtocolAnalysisWindow;

class WorkbenchPage : public AppPage, public AppControl::SessionControl
{
    Q_OBJECT

    friend class WorkbenchDataTableTest;
    friend class WorkbenchQuickPlotTest;
    friend class ProtocolWindowsTest;
    friend class ProtocolAnalysisTest;
    friend class TerminalViewTest;
    friend class TerminalColorsTest;
    friend class WorkbenchReliabilityTest;

  public:
    explicit WorkbenchPage(QWidget *parent = nullptr, bool restoreSavedSession = true, bool allowAutoOpen = true);
    ~WorkbenchPage() override;

    void saveSettings() const;
    void copySessionConfigFrom(const WorkbenchPage &source);
    QJsonObject sessionConfigToJson() const;
    void restoreSessionConfigFromJson(const QJsonObject &json, bool allowAutoOpen = false);
    QString customAlias() const;
    void setCustomAlias(const QString &alias);
    QString displayPortSummary() const;
    bool isReconnecting() const;
    bool hasActiveTransferOrConnection() const;
    void setTerminalRecordByteLimit(qint64 bytes);

    AppControl::SessionStatus controlStatus() const override;
    bool controlConnect(const SerialPortConfig &config, QString *error) override;
    void controlDisconnect() override;
    bool controlSendBytes(const QByteArray &data, const QString &source, QString *error) override;
    QList<AppControl::RecordSnapshot> controlRecords(int limit, const QString &direction) const override;
    AppControl::ReadSinceResult controlReadSince(qint64 afterRecordId, int limit, qint64 maxBytes,
                                                 const QString &direction) const override;
    void controlWaitFor(const AppControl::WaitForRequest &request,
                        std::function<void(const AppControl::WaitForResult &)> callback) override;
    QList<AppControl::ProtocolSnapshot> controlProtocols() const override;
    bool controlSelectProtocol(const QString &name, bool enabled, QString *error) override;
    AppControl::ProtocolValuesSnapshot controlProtocolValues(const QString &templateName,
                                                             QString *error) const override;
    bool controlShowPlot(const AppPlot::ParserConfig &config, bool clear, QString *error) override;
    QVector<AppControl::PlotChannelStats> controlPlotStats() const override;
    void controlSetLines(std::optional<bool> dtr, std::optional<bool> rts, int pulseMs,
                         std::function<void(bool ok, const QString &error)> callback) override;
    AppControl::ClearResult controlClearRecords() override;
    void controlRunMacro(int loops, std::function<void(const AppControl::MacroRunReport &)> callback) override;
    bool controlConfigureTrigger(bool armed, const AppTrigger::Config &config, const QString &snapshotDir,
                                 QString *error) override;
    AppControl::TriggerStatusSnapshot controlTriggerStatus() const override;
    AppControl::CaptureSaveResult controlSaveCapture(const QString &path) const override;
    AppControl::CaptureLoadResult controlLoadCapture(const QString &path, bool instantReplay) override;

  public slots:
    void setTerminalFontFamily(const QString &family);
    void setTerminalRecordLimit(int count);
    void reloadTerminalColors();

  signals:
    void settingsRequested();
    void sessionSummaryChanged();

  private:
    friend class AutoReplyTest;
    friend class VirtualSerialWorkbenchTest;

    bool eventFilter(QObject *watched, QEvent *event) override;
    void hideEvent(QHideEvent *event) override;

    QWidget *createWorkbench();
    QWidget *createConnectionSection();
    QWidget *createReceiveSettingsSection();
    QWidget *createProtocolTemplateSection();
    QWidget *createSendSettingsSection();
    QWidget *createModbusSection();
    QWidget *createPacketSection();
    QWidget *createMacroSection();
    QWidget *createScriptSection();
    QWidget *createAutoReplySection();
    QWidget *createFileSendSection();
    QWidget *createTriggerSection();
    QWidget *createSessionCaptureSection();
    QWidget *createTerminalSection();
    QWidget *createSendSection();
    QWidget *createCheckRow(const QStringList &labels, const QList<FluentQt::CheckBox **> &targets, QWidget *parent);
    void installSidePanelWheelFilters(QWidget *root);
    bool forwardSidePanelWheelEvent(QObject *watched, QWheelEvent *event);

    enum class RecordDirection
    {
        Rx,
        Tx
    };

    enum class ExportFormat
    {
        Txt,
        Csv,
        Bin
    };

    struct SessionRecord
    {
        QDateTime timestamp;
        RecordDirection direction = RecordDirection::Rx;
        QByteArray bytes;
        QString rawDecodedText;
        QString terminalText;
        QString displayText;
        QString sourceLabel;
        bool receivedAsStream = false;
    };

    struct TerminalRecordRange
    {
        int position = 0;
        int length = 0;
    };

    struct SendHistoryItem
    {
        QString mode;
        QString payload;
        QString lineEnding;
    };

    struct SendPacket
    {
        QString group;
        QString name;
        QString note;
        QString mode;
        QString payload;
        QString lineEnding;
        bool enabled = true;
    };

    struct MacroStep
    {
        QString name;
        QString mode;
        QString payload;
        QString lineEnding;
        QString responseMode;
        QString expectedResponse;
        int timeoutMs = 1000;
        int delayMs = 0;
    };

    struct MacroRunResult
    {
        QDateTime timestamp;
        int loop = 0;
        int step = 0;
        QString stepName;
        QString status;
        QString message;
        QByteArray txBytes;
        QByteArray rxBytes;
        int elapsedMs = 0;
    };

    struct AutoReplyRule
    {
        QString name;
        bool enabled = true;
        QString matchMode;
        QString pattern;
        QString responseMode;
        QString responsePayload;
        QString lineEnding;
        int delayMs = 0;
    };

    struct SearchMatchRange
    {
        int start = 0;
        int length = 0;
    };

    struct TerminalSearchQuery
    {
        QString text;
        Qt::CaseSensitivity caseSensitivity = Qt::CaseInsensitive;
        bool regexEnabled = false;
        bool valid = true;
        QString errorMessage;
        QRegularExpression regex;
    };

    struct TerminalSearchMatch
    {
        int position = 0;
        int length = 0;
    };

    void setupSerialSignals();
    void refreshPorts();
    void updatePortComboToolTip();
    int findMatchingPortIndex(const QString &portName, int vid, int pid, const QString &sn) const;
    void selectOfflinePortPlaceholder(const QString &portName);
    void restoreSettings();
    void applyTerminalFont(const QString &family = QString());
    void updateConnectionUi(bool connected);
    void updateCounters();
    void resetCounters();
    void updateRateStats();
    void updateReceiveModeButton();
    void updateSendModeButton();
    void updateHistoryCombo();
    void applyHistoryItem(int index);
    void updatePacketTable(int selectedRow = -1);
    void updatePacketActionState();
    QList<int> selectedPacketRows() const;
    void previewPacket(int row);
    void applyPacket(int row);
    void saveCurrentPacket();
    void removeSelectedPacket();
    void moveSelectedPacket(int direction);
    void sendSelectedPacket();
    void sendSelectedPackets();
    void sendNextPendingBatchPacket();
    void cancelPendingBatchPackets();
    void sendPacket(int row);
    bool sendPacketPayload(const SendPacket &packet);
    void importSendPackets();
    void exportSendPackets();
    void showInfo(const QString &title, const QString &message);
    void showSuccess(const QString &title, const QString &message);
    void showWarning(const QString &title, const QString &message);
    void showError(const QString &title, const QString &message);

    SerialPortConfig currentSerialConfig() const;
    QByteArray currentPayload(bool *ok = nullptr);
    QByteArray payloadFromText(const QString &payloadText, const QString &mode, const QString &lineEndingKey,
                               bool focusEditorOnError, bool *ok = nullptr);
    QByteArray selectedLineEnding() const;
    QByteArray lineEndingForKey(const QString &key) const;
    QString currentDisplayMode() const;
    AppAnsi::Mode currentAnsiMode() const;
    QString selectedLineEndingKey() const;
    QString receiveEncodingKey() const;
    QString sendEncodingKey() const;
    QString frameBreakModeKey() const;
    QByteArray frameBoundaryPattern(bool *ok = nullptr) const;
    QString checksumAlgorithmKey() const;
    AppChecksum::ByteOrder checksumByteOrder() const;
    void updateTerminalHeaderLayout();
    void positionTerminalSearchBar();
    void showTerminalSearchBar();
    void hideTerminalSearchBar();
    QString terminalSearchText() const;
    QString terminalDirectionFilter() const;
    bool terminalSearchCaseSensitive() const;
    bool terminalSearchRegexEnabled() const;
    TerminalSearchQuery terminalSearchQuery() const;
    QList<SearchMatchRange> terminalSearchRanges(const QString &text, const TerminalSearchQuery &query) const;
    QString directionText(RecordDirection direction) const;
    QString historyLabel(const SendHistoryItem &item) const;
    QString exportSuffix(ExportFormat format) const;
    QString autoLogFormatKey() const;
    ExportFormat autoLogFormat() const;
    qint64 autoLogMaxFileBytes() const;
    QString formatRecordLine(const SessionRecord &record, int *contentStart = nullptr) const;
    void applyTerminalColorConfig(const AppTerminal::ColorConfig &config);
    QColor selectedTxColor() const;
    // Puts the checksum in front of the bytes skipped at the end and the line
    // ending. A failure goes to error, or to a warning when error is null.
    QByteArray payloadWithOptionalChecksum(const QByteArray &payload, const QString &lineEndingKey, bool *ok = nullptr,
                                           QString *error = nullptr);
    // The checksum of the send settings' range of payload; trailingBytes
    // receives how many bytes follow the checksum.
    AppChecksum::ChecksumResult sendChecksum(const QByteArray &payload, const QString &lineEndingKey,
                                             int *trailingBytes = nullptr);
    void calculateChecksumForCurrentPayload();
    void setChecksumResultText(const QString &text);
    AppModbus::RequestConfig currentModbusConfig() const;
    QByteArray currentModbusFrame(bool *ok = nullptr);
    void fillModbusRequest();
    void sendModbusRequest();
    void updateModbusUi();
    void updateModbusResponseStatus(const QByteArray &data);
    void setModbusStatusText(const QString &text);
    bool recordMatchesTerminalFilter(const SessionRecord &record) const;
    void handleReceivedData(const QByteArray &data);
    void recordReceivedBytes(const QByteArray &data);
    void processBufferedFrameData(const QByteArray &data);
    void flushRxFrameBuffer();
    void resetProtocolStreams();
    void updateFrameControlState();
    void loadProtocolTemplates(bool restoreSavedSelection = true);
    void saveProtocolTemplates() const;
    void updateProtocolTemplateCombo(int selectedIndex = -1, bool applyToEditor = true);
    void updateProtocolTemplateUi();
    void updateProtocolTemplateActionState();
    void showProtocolTemplateWindow();
    void editProtocolTemplate(const QString &name);
    void showProtocolAnalysisWindow();
    void updateProtocolTemplatePreview();
    // Why the template editor's fields cannot form a template, or empty.
    QString protocolTemplateInputError() const;
    AppProtocol::ProtocolTemplate currentProtocolTemplateFromUi() const;
    // The saved template selected in the sidebar. Live parsing uses it, so
    // unsaved editor changes take effect only once saved.
    AppProtocol::ProtocolTemplate selectedProtocolTemplate() const;
    void applyProtocolTemplate(int index);
    void fillProtocolTemplateEditor(const AppProtocol::ProtocolTemplate &item);
    void saveCurrentProtocolTemplate();
    void deleteCurrentProtocolTemplate();
    void insertProtocolTemplateExample();
    void setProtocolStatusText(const QString &text, bool immediate = false);
    void flushPendingProtocolStatus();
    QString protocolParseSourceLabel(const QByteArray &data, bool receivedAsStream = false);
    void appendRecord(RecordDirection direction, const QByteArray &data, bool updateStats = true,
                      const QString &sourceLabel = QString(), bool receivedAsStream = false,
                      const QDateTime &overrideTimestamp = QDateTime());
    void trimRecords();
    void clearTerminal();
    void renderTerminal(bool navigateToMatch = false);
    void trimTerminalDocument();
    void insertTextWithSearchHighlights(QTextCursor &cursor, const QString &line, int start, int length,
                                        const QTextCharFormat &format, const QList<SearchMatchRange> &ranges);
    bool appendRecordToTerminal(QTextCursor &cursor, const SessionRecord &record, qint64 recordId, bool hasPrevious,
                                const TerminalSearchQuery &query);
    bool appendStreamRecordToTerminal(QTextCursor &cursor, const SessionRecord &record, qint64 recordId,
                                      bool hasPrevious, const TerminalSearchQuery &query);
    void appendStyledTerminalText(QTextCursor &cursor, const SessionRecord &record, const QString &line,
                                  int contentStart, const TerminalSearchQuery &query,
                                  const QVector<AppAnsi::Span> &ansiSpans = {});
    void resetTerminalStream();
    void resetTerminalSearchNavigation();
    void moveTerminalSearchMatch(int direction);
    void selectTerminalSearchMatch();
    bool shouldAutoScrollTerminal() const;
    void scrollTerminalToEnd();
    void beginTerminalReview();
    void resumeTerminalFollow(bool scrollToBottom = true);
    void handleTerminalScrollValueChanged();
    void updateTerminalFollowButton();
    void positionTerminalFollowButton();
    void scheduleTerminalTailScroll();
    void flushPendingLines();
    // Returns whether the payload was sent; failures have already been shown.
    bool sendCurrentPayload();
    void addSendHistory(const SendHistoryItem &item);
    void loadSendHistory();
    void saveSendHistory() const;
    void loadSendPackets();
    void saveSendPackets() const;
    void updateMacroTable(int selectedRow = -1);
    void updateMacroActionState();
    void startNewMacroStep();
    void copySelectedMacroStep();
    void applyMacroStep(int row);
    void saveCurrentMacroStep();
    void removeSelectedMacroStep();
    void moveSelectedMacroStep(int direction);
    void startMacroSequence();
    void stopMacroSequence(const QString &message = QString(), bool userRequested = true);
    void runMacroCurrentStep();
    void handleMacroTimer();
    void handleMacroReceivedData(const QByteArray &data);
    void completeMacroStep(bool passed, const QString &message, const QByteArray &rxBytes = QByteArray());
    void finishMacroSequence(const QString &message, bool passed);
    QByteArray expectedMacroResponseBytes(const MacroStep &step, bool *ok = nullptr, QString *error = nullptr) const;
    bool macroResponseMatches(const MacroStep &step, const QByteArray &buffer) const;
    void loadMacroSteps(bool applySelection = true);
    void saveMacroSteps() const;
    void exportMacroResults();
    void updateScriptActionState();
    void loadScriptFile();
    void saveScriptFile();
    void insertScriptExample();
    void startScript();
    void stopScript();
    void appendScriptLog(const QString &message);
    void clearScriptLog();
    void finishScriptRun(bool ok, const QString &message);
    bool sendScriptPayload(const QString &payloadText, const QString &mode, const QString &lineEndingKey,
                           QString *error, qint64 *txRecordId = nullptr);
    QString scriptReceivedTextSnapshot() const;
    QString scriptReceivedHexSnapshot() const;
    QString scriptLastRxTextSnapshot() const;
    QString scriptLastRxHexSnapshot() const;
    QVariantList scriptRecordSnapshot() const;
    QVariantList scriptRecordsSinceSnapshot(qint64 afterRecordId) const;
    qint64 scriptNextRecordId() const;
    void updateAutoReplyTable(int selectedRow = -1);
    void updateAutoReplyActionState();
    void startNewAutoReplyRule();
    void copySelectedAutoReplyRule();
    void applyAutoReplyRule(int row);
    void saveCurrentAutoReplyRule();
    void removeSelectedAutoReplyRule();
    void moveSelectedAutoReplyRule(int direction);
    void handleAutoReplyReceivedData(const QByteArray &data);
    int autoReplyMatchEndOffset(const AutoReplyRule &rule, const QByteArray &buffer) const;
    bool autoReplyRuleMatches(const AutoReplyRule &rule, const QByteArray &buffer) const;
    void sendAutoReplyRule(const AutoReplyRule &rule);
    void loadAutoReplyRules();
    void saveAutoReplyRules() const;

    enum class SharedList
    {
        SendHistory,
        SendPackets,
        MacroSteps,
        AutoReplyRules,
        ProtocolTemplates
    };
    // All sessions persist these lists under the same settings keys. Each save
    // reloads the other sessions so none of them writes back a stale copy.
    void publishSharedList(SharedList list) const;
    void reloadSharedList(SharedList list);
    void exportRecords(ExportFormat format);
    void updateReceiveCapture(bool enabled);
    void writeReceiveCaptureData(const QByteArray &data);
    void closeReceiveCapture();
    void updateAutoLog(bool enabled);
    void resetAutoLogSession();
    void closeAutoLog();
    void writeAutoLogRecord(const SessionRecord &record);
    bool ensureAutoLogFile(ExportFormat format, qint64 nextBytes);
    QByteArray serializeLogRecord(const SessionRecord &record, ExportFormat format) const;
    void updateAutoLogStatus();
    void showQuickPlotWindow();
    QuickPlotWindow *createQuickPlotWindow(const AppPlot::ParserConfig &config,
                                           const AppProtocol::ProtocolTemplate *protocolTemplate = nullptr);
    void appendQuickPlotRecord(const SessionRecord &record, qint64 recordId = -1);
    void locateRecordFromPlot(qint64 recordId);
    void showDataTableWindow();
    void refreshDataTableWindow();
    void flushDataTableWindow();
    QVector<DataTableRecord> dataTableRecords() const;
    DataTableRecord dataTableRecord(int recordIndex, const SessionRecord &record, bool eagerFormat = true) const;
    void locateRecordInTerminal(qint64 recordId);
    void browseSendFile();
    void startFileSend();
    void cancelFileSend();
    void sendNextFileChunk();
    void updateFileSendUi(bool sending);
    void updateFileProgress();
    bool isFileSendActive() const { return m_fileSendFile.isOpen(); }
    bool rejectIfFileSendActive(const QString &title = QString(), QString *error = nullptr);
    void scheduleReconnect();
    void attemptReconnect();
    void cancelReconnect();
    void updateReconnectBar(const QString &lastError = QString());
    void applyOnlineBaudRate();
    void pollHotplugPorts();
    void updatePinStatusLabel();
    void syncPinStatusTimer();
    void triggerResetPulse();
    void triggerBreakPulse();
    void onConnectClicked();
    void onLoopChanged(bool checked);
    void setControlsEnabledForConnection(bool connected);
    void setupCaptureAndTriggerRuntime();
    void updateTriggerUi();
    void updateTriggerStatusUi();
    AppTrigger::Config currentTriggerConfigFromUi() const;
    void applyTriggerConfigToUi(const AppTrigger::Config &config);
    bool armAnomalyTrigger(const AppTrigger::Config &config, QString *error = nullptr);
    void disarmAnomalyTrigger();
    void evaluateTriggerOnRecord(qint64 recordId, const SessionRecord &record);
    void handleTriggerIdleTimeout();
    void onTriggerMatched(qint64 recordId, const QDateTime &timestamp, const QString &reason);
    void finalizeTriggerCapture();
    void locateLastTriggerRecord();
    void replayLastTriggerSnapshot();
    AppCapture::CaptureHeader buildCaptureHeader() const;
    AppCapture::CaptureEntry recordToCaptureEntry(const SessionRecord &record, const QDateTime &baseTime) const;
    void startSessionCapture();
    void stopSessionCapture();
    void recordCaptureLifecycleEvent(const QString &eventType, const QString &detail);
    void recordCaptureTriggerEvent(const QString &detail, const QDateTime &timestamp);
    void exportCurrentSessionCapture();
    bool saveCurrentSessionCaptureToPath(const QString &path, int *recordCountOut = nullptr,
                                         qint64 *bytesWrittenOut = nullptr, QString *error = nullptr) const;
    void browseAndLoadCaptureFile();
    bool loadCaptureFile(const QString &path, QString *error = nullptr, bool instantReplay = false);
    void startReplay();
    void pauseReplay();
    void stepReplay();
    void seekReplay(int targetRecords);
    void reparseLoadedCapture();
    void closeReplay();
    void scheduleNextReplayTick();
    void feedReplayEntry(const AppCapture::CaptureEntry &entry);
    void updateReplayUi();
    void updateSessionCaptureUi();
    void clearSessionForReplay();
    int maxRecordCount() const;
    static int savedMaxRecordCount();
    static qint64 savedMaxRecordBytes();
    static qint64 recordByteSize(const SessionRecord &record);

    SerialController m_serial;
    QList<SerialPortDescriptor> m_ports;
    QString m_customAlias;
    QString m_missingPortName;
    int m_savedPortVendorId = -1;
    int m_savedPortProductId = -1;
    QString m_savedPortSerialNumber;
    QList<SessionRecord> m_records;
    // Stable table IDs survive removal of old session records.
    qint64 m_firstRecordIndex = 0;
    // Read once: every received record checks it.
    int m_maxRecordCount = savedMaxRecordCount();
    qint64 m_retainedRecordBytes = 0;
    qint64 m_maxRecordBytes = savedMaxRecordBytes();
    qint64 m_dataTableNextRecordIndex = 0;
    QList<qint64> m_pendingRecordIndexes;
    QList<SendHistoryItem> m_sendHistory;
    QList<SendPacket> m_sendPackets;
    QList<SendPacket> m_pendingBatchPackets;
    int m_batchPacketDelayMs = 0;
    int m_batchPacketSentCount = 0;
    int m_batchPacketSkippedCount = 0;
    QList<MacroStep> m_macroSteps;
    QList<MacroRunResult> m_macroResults;
    QList<std::function<void(const AppControl::MacroRunReport &)>> m_macroCompletionCallbacks;
    QList<AutoReplyRule> m_autoReplyRules;
    QList<AppProtocol::ProtocolTemplate> m_protocolTemplates;
    QList<TerminalSearchMatch> m_terminalSearchMatches;
    QHash<qint64, TerminalRecordRange> m_terminalRecordRanges;
    QString m_terminalStreamSource;
    int m_terminalStreamContentStart = 0;
    int m_terminalStreamBreaks = 0;
    bool m_terminalStreamOpen = false;
    bool m_terminalStreamLastCR = false;
    AppAnsi::StreamState m_terminalAnsiState;
    QString m_terminalStreamContentText;
    QVector<AppAnsi::Span> m_terminalStreamContentSpans;
    AppTerminal::ColorConfig m_terminalColorConfig;
    AppTerminal::ColorMatcher m_terminalColorMatcher;
    SerialPortConfig m_lastConfig;
    QByteArray m_rxFrameBuffer;
    QByteArray m_rxProtocolLabelBuffer;
    qint64 m_protocolParsedFrameCount = 0;
    qint64 m_protocolErrorFrameCount = 0;
    QString m_pendingProtocolStatusText;
    QString m_lastProtocolStatusText;
    AppTextEncoding::StreamDecoder m_rxStreamDecoder;
    QByteArray m_autoReplyBuffer;
    qint64 m_rxCount = 0;
    qint64 m_txCount = 0;
    quint64 m_connectionGeneration = 0;
    qint64 m_lastStatsRxCount = 0;
    qint64 m_lastStatsTxCount = 0;
    qint64 m_fileSendTotal = 0;
    qint64 m_fileSendSent = 0;
    int m_terminalStartRecord = 0;
    qint64 m_terminalPausedEndRecordId = -1;
    bool m_terminalDirtyWhilePaused = false;
    int m_terminalCurrentSearchMatch = -1;
    bool m_terminalReviewingHistory = false;
    bool m_terminalMissedNewData = false;
    bool m_updatingTerminalScroll = false;
    QDateTime m_connectionStartedAt;
    QTimer m_flushTimer;
    QTimer m_dataTableTimer;
    QTimer m_loopTimer;
    QTimer m_reconnectTimer;
    QTimer m_portHotplugTimer;
    QTimer m_pinStatusTimer;
    QTimer m_packetBatchTimer;
    QTimer m_statsTimer;
    QString m_lastReconnectError;
    QTimer m_fileSendTimer;
    QTimer m_macroTimer;
    QTimer m_rxFrameIdleTimer;
    QTimer m_protocolStatusTimer;
    QThread *m_scriptThread = nullptr;
    ScriptRunner *m_scriptRunner = nullptr;
    AsyncFileWriter m_receiveCaptureWriter;
    AsyncFileWriter m_autoLogWriter;
    AsyncFileWriter m_sessionCaptureWriter;
    QDateTime m_sessionCaptureStartTime;
    QString m_sessionCaptureFilePath;
    int m_sessionCaptureRecordCount = 0;
    AppCapture::CaptureDocument m_replayDoc;
    QString m_replayFilePath;
    QVector<int> m_replayRecordEntryIndices;
    int m_replayEntryCursor = 0;
    int m_replayRecordCursor = 0;
    bool m_replayLoaded = false;
    bool m_replayPlaying = false;
    bool m_replayingCapture = false;
    QTimer m_replayTimer;
    bool m_triggerArmed = false;
    bool m_triggerPostPending = false;
    AppTrigger::Config m_triggerConfig;
    QString m_triggerSnapshotDir;
    QDateTime m_pendingTriggerTimestamp;
    qint64 m_pendingTriggerRecordId = -1;
    QString m_pendingTriggerReason;
    int m_nextTriggerEventId = 1;
    QVector<AppTrigger::TriggerEvent> m_triggerEvents;
    QTimer m_triggerPostTimer;
    QTimer m_triggerIdleTimer;
    QFile m_fileSendFile;
    bool m_fileSendWaitingForDrain = false;
    bool m_modbusSessionActive = false;
    QByteArray m_macroWaitBuffer;
    QString m_autoLogSessionStamp;
    QElapsedTimer m_macroStepClock;
    int m_macroLoopTotal = 1;
    int m_macroCurrentLoop = 0;
    int m_macroCurrentStep = 0;
    int m_macroActiveResult = -1;
    int m_autoLogFileIndex = 1;
    qint64 m_autoLogCurrentSize = 0;
    bool m_countersDirty = false;
    bool m_manualDisconnect = false;
    bool m_macroRunning = false;
    bool m_macroStepsReloadPending = false;
    bool m_macroWaitingForResponse = false;
    bool m_scriptRunning = false;
    bool m_updatingProtocolTemplateUi = false;

    FluentQt::ScrollArea *m_sideScroll = nullptr;
    QWidget *m_sidePanel = nullptr;
    FluentQt::ComboBox *m_portCombo = nullptr;
    FluentQt::EditableComboBox *m_baudCombo = nullptr;
    FluentQt::ComboBox *m_dataBitsCombo = nullptr;
    FluentQt::ComboBox *m_parityCombo = nullptr;
    FluentQt::ComboBox *m_stopBitsCombo = nullptr;
    FluentQt::ComboBox *m_flowControlCombo = nullptr;
    FluentQt::SegmentedWidget *m_displayModeSegment = nullptr;
    QWidget *m_terminalStatsWidget = nullptr;
    QList<FluentQt::FluentLabelBase *> m_terminalStatsLabels;
    QList<QWidget *> m_terminalStatsGroups;
    FluentQt::LineEdit *m_terminalSearchEdit = nullptr;
    QWidget *m_terminalSearchBar = nullptr;
    FluentQt::PushButton *m_terminalFollowButton = nullptr;
    FluentQt::ComboBox *m_terminalFilterCombo = nullptr;
    FluentQt::ComboBox *m_receiveEncodingCombo = nullptr;
    FluentQt::ComboBox *m_ansiModeCombo = nullptr;
    FluentQt::ExpandSettingCard *m_modbusCard = nullptr;
    FluentQt::ComboBox *m_frameModeCombo = nullptr;
    FluentQt::ComboBox *m_protocolTemplateCombo = nullptr;
    FluentQt::ComboBox *m_protocolLengthSizeCombo = nullptr;
    FluentQt::ComboBox *m_protocolLengthModeCombo = nullptr;
    FluentQt::ComboBox *m_protocolLengthByteOrderCombo = nullptr;
    FluentQt::ComboBox *m_protocolChecksumAlgorithmCombo = nullptr;
    FluentQt::ComboBox *m_protocolChecksumByteOrderCombo = nullptr;
    FluentQt::ComboBox *m_lineEndingCombo = nullptr;
    FluentQt::ComboBox *m_sendEncodingCombo = nullptr;
    FluentQt::ComboBox *m_checksumAlgorithmCombo = nullptr;
    FluentQt::ComboBox *m_checksumByteOrderCombo = nullptr;
    FluentQt::ComboBox *m_modbusFunctionCombo = nullptr;
    FluentQt::ComboBox *m_autoLogFormatCombo = nullptr;
    FluentQt::ComboBox *m_historyCombo = nullptr;
    FluentQt::LineEdit *m_packetNameEdit = nullptr;
    FluentQt::LineEdit *m_packetGroupEdit = nullptr;
    FluentQt::LineEdit *m_packetNoteEdit = nullptr;
    FluentQt::LineEdit *m_macroNameEdit = nullptr;
    FluentQt::LineEdit *m_macroExpectedEdit = nullptr;
    FluentQt::LineEdit *m_autoReplyNameEdit = nullptr;
    FluentQt::LineEdit *m_autoReplyPatternEdit = nullptr;
    FluentQt::LineEdit *m_framePatternEdit = nullptr;
    FluentQt::LineEdit *m_protocolNameEdit = nullptr;
    FluentQt::LineEdit *m_protocolHeaderEdit = nullptr;
    FluentQt::LineEdit *m_protocolTrailerEdit = nullptr;
    FluentQt::PlainTextEdit *m_modbusValuesEdit = nullptr;
    FluentQt::PlainTextEdit *m_packetPayloadEdit = nullptr;
    FluentQt::PlainTextEdit *m_macroPayloadEdit = nullptr;
    FluentQt::PlainTextEdit *m_scriptEdit = nullptr;
    FluentQt::PlainTextEdit *m_scriptLogEdit = nullptr;
    FluentQt::PlainTextEdit *m_autoReplyPayloadEdit = nullptr;
    FluentQt::ComboBox *m_packetModeCombo = nullptr;
    FluentQt::ComboBox *m_packetLineEndingCombo = nullptr;
    FluentQt::ComboBox *m_macroModeCombo = nullptr;
    FluentQt::ComboBox *m_macroLineEndingCombo = nullptr;
    FluentQt::ComboBox *m_macroResponseModeCombo = nullptr;
    FluentQt::ComboBox *m_autoReplyMatchModeCombo = nullptr;
    FluentQt::ComboBox *m_autoReplyResponseModeCombo = nullptr;
    FluentQt::ComboBox *m_autoReplyLineEndingCombo = nullptr;
    FluentQt::ListWidget *m_packetList = nullptr;
    FluentQt::ListWidget *m_macroList = nullptr;
    FluentQt::ListWidget *m_autoReplyList = nullptr;
    FluentQt::PlainTextEdit *m_sendEdit = nullptr;
    FluentQt::TextBrowser *m_terminalView = nullptr;
    DataTableWindow *m_dataTableWindow = nullptr;
    QuickPlotWindow *m_quickPlotWindow = nullptr;
    // The window opened through the control interface. Control requests reuse
    // only this one so they never reconfigure a window the user set up.
    QPointer<QuickPlotWindow> m_controlPlotWindow;
    QList<QuickPlotWindow *> m_quickPlotWindows;
    int m_nextPlotWindowNumber = 1;
    ProtocolTemplateWindow *m_protocolTemplateWindow = nullptr;
    ProtocolPayloadEditor *m_protocolPayloadEditor = nullptr;
    ProtocolAnalysisWindow *m_protocolAnalysisWindow = nullptr;
    FluentQt::PrimaryPushButton *m_connectButton = nullptr;
    QWidget *m_reconnectBar = nullptr;
    FluentQt::CaptionLabel *m_reconnectStatusLabel = nullptr;
    FluentQt::PushButton *m_cancelReconnectButton = nullptr;
    FluentQt::TransparentPushButton *m_signalPanelToggle = nullptr;
    QWidget *m_signalPanel = nullptr;
    FluentQt::CaptionLabel *m_pinStatusLabel = nullptr;
    FluentQt::PushButton *m_resetPulseButton = nullptr;
    FluentQt::PushButton *m_sendBreakButton = nullptr;
    FluentQt::PrimaryPushButton *m_sendButton = nullptr;
    FluentQt::TransparentToolButton *m_receiveModeButton = nullptr;
    FluentQt::PushButton *m_sendModeButton = nullptr;
    FluentQt::PrimaryPushButton *m_packetSendButton = nullptr;
    FluentQt::PrimaryPushButton *m_macroRunButton = nullptr;
    FluentQt::PrimaryPushButton *m_scriptRunButton = nullptr;
    FluentQt::PrimaryPushButton *m_fileSendButton = nullptr;
    FluentQt::ToolButton *m_refreshButton = nullptr;
    FluentQt::ToolButton *m_packetUpButton = nullptr;
    FluentQt::ToolButton *m_packetDownButton = nullptr;
    FluentQt::ToolButton *m_macroUpButton = nullptr;
    FluentQt::ToolButton *m_macroDownButton = nullptr;
    FluentQt::ToolButton *m_autoReplyUpButton = nullptr;
    FluentQt::ToolButton *m_autoReplyDownButton = nullptr;
    FluentQt::PushButton *m_clearButton = nullptr;
    FluentQt::PushButton *m_resetCountersButton = nullptr;
    FluentQt::PushButton *m_exportTxtButton = nullptr;
    FluentQt::PushButton *m_exportCsvButton = nullptr;
    FluentQt::PushButton *m_exportBinButton = nullptr;
    FluentQt::PushButton *m_protocolSaveButton = nullptr;
    FluentQt::PushButton *m_protocolDeleteButton = nullptr;
    FluentQt::PushButton *m_protocolExampleButton = nullptr;
    FluentQt::PushButton *m_packetSaveButton = nullptr;
    FluentQt::PushButton *m_packetLoadButton = nullptr;
    FluentQt::PushButton *m_packetDeleteButton = nullptr;
    FluentQt::PushButton *m_packetBatchSendButton = nullptr;
    FluentQt::PushButton *m_packetImportButton = nullptr;
    FluentQt::PushButton *m_packetExportButton = nullptr;
    FluentQt::PushButton *m_macroSaveButton = nullptr;
    FluentQt::PushButton *m_macroNewButton = nullptr;
    FluentQt::PushButton *m_macroCopyButton = nullptr;
    FluentQt::PushButton *m_macroDeleteButton = nullptr;
    FluentQt::PushButton *m_macroStopButton = nullptr;
    FluentQt::PushButton *m_macroExportButton = nullptr;
    FluentQt::PushButton *m_scriptLoadButton = nullptr;
    FluentQt::PushButton *m_scriptSaveButton = nullptr;
    FluentQt::PushButton *m_scriptExampleButton = nullptr;
    FluentQt::PushButton *m_scriptStopButton = nullptr;
    FluentQt::PushButton *m_scriptClearLogButton = nullptr;
    FluentQt::PushButton *m_autoReplySaveButton = nullptr;
    FluentQt::PushButton *m_autoReplyNewButton = nullptr;
    FluentQt::PushButton *m_autoReplyCopyButton = nullptr;
    FluentQt::PushButton *m_autoReplyDeleteButton = nullptr;
    FluentQt::PushButton *m_checksumCalcButton = nullptr;
    FluentQt::PushButton *m_modbusFillButton = nullptr;
    FluentQt::PushButton *m_modbusSendButton = nullptr;
    FluentQt::PushButton *m_fileBrowseButton = nullptr;
    FluentQt::PushButton *m_fileCancelButton = nullptr;
    FluentQt::ToolButton *m_terminalSearchPrevButton = nullptr;
    FluentQt::ToolButton *m_terminalSearchNextButton = nullptr;
    FluentQt::CheckBox *m_saveReceiveCheck = nullptr;
    FluentQt::CheckBox *m_autoLogCheck = nullptr;
    FluentQt::CheckBox *m_autoScrollCheck = nullptr;
    FluentQt::CheckBox *m_timestampCheck = nullptr;
    FluentQt::CheckBox *m_pauseCheck = nullptr;
    FluentQt::CheckBox *m_autoFrameBreakCheck = nullptr;
    FluentQt::CheckBox *m_protocolEnabledCheck = nullptr;
    FluentQt::CheckBox *m_hexSendCheck = nullptr;
    FluentQt::CheckBox *m_showTxCheck = nullptr;
    FluentQt::CheckBox *m_loopCheck = nullptr;
    FluentQt::CheckBox *m_packetEnabledCheck = nullptr;
    FluentQt::CheckBox *m_macroAbortOnFailureCheck = nullptr;
    FluentQt::CheckBox *m_autoReplyEnabledCheck = nullptr;
    FluentQt::CheckBox *m_checksumAppendCheck = nullptr;
    FluentQt::CheckBox *m_autoReconnectCheck = nullptr;
    FluentQt::ToolButton *m_terminalSearchCaseCheck = nullptr;
    FluentQt::ToolButton *m_terminalSearchRegexCheck = nullptr;
    FluentQt::CheckBox *m_autoOpenCheck = nullptr;
    FluentQt::CheckBox *m_rtsCheck = nullptr;
    FluentQt::CheckBox *m_dtrCheck = nullptr;
    FluentQt::LineEdit *m_frameBreakIntervalEdit = nullptr;
    FluentQt::LineEdit *m_frameFixedLengthEdit = nullptr;
    FluentQt::LineEdit *m_protocolLengthOffsetEdit = nullptr;
    FluentQt::LineEdit *m_protocolCommandOffsetEdit = nullptr;
    FluentQt::LineEdit *m_protocolCommandSizeEdit = nullptr;
    FluentQt::LineEdit *m_protocolPayloadOffsetEdit = nullptr;
    FluentQt::LineEdit *m_protocolPayloadLengthEdit = nullptr;
    FluentQt::LineEdit *m_protocolChecksumStartEdit = nullptr;
    FluentQt::LineEdit *m_modbusSlaveEdit = nullptr;
    FluentQt::LineEdit *m_modbusAddressEdit = nullptr;
    FluentQt::LineEdit *m_modbusQuantityEdit = nullptr;
    FluentQt::LineEdit *m_loopIntervalEdit = nullptr;
    FluentQt::LineEdit *m_packetBatchDelayEdit = nullptr;
    FluentQt::LineEdit *m_checksumSkipLeadingEdit = nullptr;
    FluentQt::LineEdit *m_checksumSkipTrailingEdit = nullptr;
    FluentQt::LineEdit *m_macroTimeoutEdit = nullptr;
    FluentQt::LineEdit *m_macroDelayEdit = nullptr;
    FluentQt::LineEdit *m_macroLoopCountEdit = nullptr;
    FluentQt::LineEdit *m_autoReplyDelayEdit = nullptr;
    FluentQt::LineEdit *m_fileChunkSizeEdit = nullptr;
    FluentQt::LineEdit *m_fileIntervalEdit = nullptr;
    FluentQt::LineEdit *m_autoLogMaxSizeEdit = nullptr;
    FluentQt::ColorPickerButton *m_txColorButton = nullptr;
    FluentQt::LineEdit *m_filePathEdit = nullptr;
    FluentQt::ProgressBar *m_fileProgressBar = nullptr;
    FluentQt::CaptionLabel *m_receiveCaptureLabel = nullptr;
    FluentQt::CaptionLabel *m_autoLogStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_protocolStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_checksumResultLabel = nullptr;
    FluentQt::CaptionLabel *m_modbusStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_macroStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_scriptStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_autoReplyStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_terminalSummaryLabel = nullptr;
    FluentQt::CaptionLabel *m_connectionStatusLabel = nullptr;
    FluentQt::CaptionLabel *m_connectionTimeLabel = nullptr;
    FluentQt::CaptionLabel *m_fileStatusLabel = nullptr;
    FluentQt::StrongBodyLabel *m_rxCounterLabel = nullptr;
    FluentQt::StrongBodyLabel *m_txCounterLabel = nullptr;
    FluentQt::StrongBodyLabel *m_rxRateLabel = nullptr;
    FluentQt::StrongBodyLabel *m_txRateLabel = nullptr;
    FluentQt::ComboBox *m_triggerModeCombo = nullptr;
    QWidget *m_triggerPatternRow = nullptr;
    FluentQt::LineEdit *m_triggerPatternEdit = nullptr;
    QWidget *m_triggerFieldRow = nullptr;
    FluentQt::LineEdit *m_triggerFieldEdit = nullptr;
    QWidget *m_triggerRangeRow = nullptr;
    FluentQt::LineEdit *m_triggerMinEdit = nullptr;
    FluentQt::LineEdit *m_triggerMaxEdit = nullptr;
    QWidget *m_triggerTimeoutRow = nullptr;
    FluentQt::LineEdit *m_triggerIdleTimeoutEdit = nullptr;
    FluentQt::LineEdit *m_triggerPreWindowEdit = nullptr;
    FluentQt::LineEdit *m_triggerPostWindowEdit = nullptr;
    FluentQt::CheckBox *m_triggerAutoFreezeCheck = nullptr;
    FluentQt::CheckBox *m_triggerAutoSaveCheck = nullptr;
    FluentQt::CheckBox *m_triggerSingleShotCheck = nullptr;
    FluentQt::PrimaryPushButton *m_triggerArmButton = nullptr;
    FluentQt::PushButton *m_triggerLocateButton = nullptr;
    FluentQt::PushButton *m_triggerReplayButton = nullptr;
    FluentQt::CaptionLabel *m_triggerStatusLabel = nullptr;
    FluentQt::PrimaryPushButton *m_captureRecordButton = nullptr;
    FluentQt::PushButton *m_captureExportButton = nullptr;
    FluentQt::PushButton *m_captureOpenButton = nullptr;
    FluentQt::CaptionLabel *m_captureStatusLabel = nullptr;
    FluentQt::SimpleCardWidget *m_replayBar = nullptr;
    FluentQt::StrongBodyLabel *m_replayFileLabel = nullptr;
    FluentQt::TransparentToolButton *m_replayPlayButton = nullptr;
    FluentQt::PushButton *m_replayStepButton = nullptr;
    FluentQt::TransparentToolButton *m_replayResetButton = nullptr;
    FluentQt::ComboBox *m_replaySpeedCombo = nullptr;
    FluentQt::Slider *m_replaySlider = nullptr;
    FluentQt::CaptionLabel *m_replayProgressLabel = nullptr;
    FluentQt::PushButton *m_replayReparseButton = nullptr;
    FluentQt::TransparentToolButton *m_replayCloseButton = nullptr;
    QString m_scriptFilePath;
};
