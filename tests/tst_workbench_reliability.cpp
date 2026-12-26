#include "app/core/script_runner.h"
#include "app/serial/virtual_serial_pair.h"
#include "app/view/data_table_window.h"
#include "app/view/plot_measurement_overlay.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/settings_page.h"
#include "app/view/workbench/workbench_page_internal.h"
#include "app/view/workbench_sessions_page.h"

#include <FluentQtWidgets/ConfigItem.h>
#include <FluentQtWidgets/Settings/SettingCard.h>

#include <QtCore/QElapsedTimer>
#include <QtCore/QScopeGuard>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtTest/QTest>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#endif

using namespace WorkbenchPagePrivate;

class WorkbenchReliabilityTest : public QObject
{
    Q_OBJECT

  private:
    static void connectVirtualPort(WorkbenchPage &page, const QString &port = VirtualSerialPair::portAName())
    {
        VirtualSerialPair::instance()->setEnabled(true);
        page.refreshPorts();
        page.m_portCombo->setCurrentIndex(page.m_portCombo->findData(port));
        page.m_connectButton->click();
        QVERIFY(page.m_serial.isOpen());
    }

    static void savePacket(WorkbenchPage &page, const QString &name)
    {
        page.m_packetNameEdit->setText(name);
        page.m_packetPayloadEdit->setPlainText(name + QStringLiteral(" payload"));
        page.saveCurrentPacket();
    }

    static void saveMacroStep(WorkbenchPage &page, const QString &name)
    {
        page.m_macroList->setCurrentRow(-1);
        page.m_macroNameEdit->setText(name);
        page.m_macroPayloadEdit->setPlainText(name + QStringLiteral(" payload"));
        page.saveCurrentMacroStep();
    }

    static void saveAutoReplyRule(WorkbenchPage &page, const QString &name)
    {
        page.startNewAutoReplyRule();
        page.m_autoReplyNameEdit->setText(name);
        page.m_autoReplyPatternEdit->setText(name + QStringLiteral(" request"));
        page.m_autoReplyPayloadEdit->setPlainText(name + QStringLiteral(" response"));
        page.saveCurrentAutoReplyRule();
    }

    static QStringList packetNames(const WorkbenchPage &page)
    {
        QStringList names;
        for (const WorkbenchPage::SendPacket &packet : page.m_sendPackets) {
            names.append(packet.name);
        }
        return names;
    }

    static QStringList macroNames(const WorkbenchPage &page)
    {
        QStringList names;
        for (const WorkbenchPage::MacroStep &step : page.m_macroSteps) {
            names.append(step.name);
        }
        return names;
    }

    static QStringList autoReplyNames(const WorkbenchPage &page)
    {
        QStringList names;
        for (const WorkbenchPage::AutoReplyRule &rule : page.m_autoReplyRules) {
            names.append(rule.name);
        }
        return names;
    }

    static QString receivedText(const WorkbenchPage &page)
    {
        QString text;
        for (const WorkbenchPage::SessionRecord &record : page.m_records) {
            if (record.direction == WorkbenchPage::RecordDirection::Rx) {
                text += record.terminalText;
            }
        }
        return text;
    }

  private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(app);
        Q_INIT_RESOURCE(fluentqtwidgets);
        FluentConfig::instance()->setFileName(
            QDir(AppSettings::directoryPath()).filePath(QStringLiteral("fluent.json")));
    }

    void init()
    {
        VirtualSerialPair::instance()->setEnabled(false);
        AppSettings settings;
        settings.clear();
        settings.sync();
    }

    void cleanup()
    {
        VirtualSerialPair::instance()->setEnabled(false);
        QCoreApplication::processEvents();
    }

    void longMacroSequenceRunsStepsFromTheEventLoop()
    {
        WorkbenchPage page(nullptr, false, false);
        connectVirtualPort(page);
        WorkbenchPage::MacroStep step;
        step.name = QStringLiteral("ping");
        step.mode = QStringLiteral("text");
        step.payload = QStringLiteral("ping");
        step.lineEnding = QStringLiteral("none");
        step.responseMode = QStringLiteral("text");
        page.m_macroSteps = {step, step};
        constexpr int Loops = 1000;
        setNumberEditValue(page.m_macroLoopCountEdit, Loops, 1, 100000);

        page.startMacroSequence();
        // Steps without a response or delay used to run recursively inside this
        // call, one stack frame chain per step.
        QVERIFY(page.m_macroRunning);
        QVERIFY(page.m_macroResults.size() < 2 * Loops);
        QTRY_VERIFY_WITH_TIMEOUT(!page.m_macroRunning, 60000);
        QCOMPARE(page.m_macroResults.size(), 2 * Loops);
        for (const WorkbenchPage::MacroRunResult &result : page.m_macroResults) {
            QCOMPARE(result.status, AppI18n::text("通过"));
        }
    }

    void closingSessionDoesNotWaitForBlockedScriptRequest()
    {
        auto *page = new WorkbenchPage(nullptr, false, false);
        page->m_scriptEdit->setPlainText(QStringLiteral("while (true) { serial.lastRxText(); serial.records(); }"));
        page->startScript();
        QVERIFY(page->m_scriptRunning);
        // Let the script make requests that wait for the page's thread.
        QTest::qWait(200);
        QVERIFY(page->m_scriptRunner);

        QElapsedTimer timer;
        timer.start();
        delete page;
        QVERIFY2(timer.elapsed() < 1500, qPrintable(QStringLiteral("Closing took %1 ms").arg(timer.elapsed())));
    }

    void stoppedScriptDoesNotSendQueuedRequest()
    {
        WorkbenchPage page(nullptr, false, false);
        connectVirtualPort(page);
        page.m_scriptEdit->setPlainText(QStringLiteral("while (true) { serial.sendText('x'); }"));
        page.startScript();
        QTRY_VERIFY(page.controlStatus().transmittedBytes > 0);
        // Without processing events, let the script queue its next send request.
        QThread::msleep(50);
        const qint64 sent = page.controlStatus().transmittedBytes;
        page.stopScript();
        QTRY_VERIFY(!page.m_scriptRunning && page.m_scriptRunner == nullptr);
        QCOMPARE(page.controlStatus().transmittedBytes, sent);
    }

    void sessionsKeepEachOthersSavedLists()
    {
        WorkbenchPage first(nullptr, true, false);
        WorkbenchPage second(nullptr, false, false);

        savePacket(first, QStringLiteral("first packet"));
        savePacket(second, QStringLiteral("second packet"));
        saveMacroStep(first, QStringLiteral("first step"));
        saveMacroStep(second, QStringLiteral("second step"));
        saveAutoReplyRule(first, QStringLiteral("first rule"));
        saveAutoReplyRule(second, QStringLiteral("second rule"));

        const QStringList packets = {QStringLiteral("first packet"), QStringLiteral("second packet")};
        const QStringList steps = {QStringLiteral("first step"), QStringLiteral("second step")};
        const QStringList rules = {QStringLiteral("first rule"), QStringLiteral("second rule")};
        QCOMPARE(packetNames(first), packets);
        QCOMPARE(macroNames(first), steps);
        QCOMPARE(autoReplyNames(first), rules);

        // Closing a session saves its settings. Neither session may drop the
        // other's items, and a blank session starts from the saved lists.
        first.saveSettings();
        second.saveSettings();
        WorkbenchPage blank(nullptr, false, false);
        blank.saveSettings();
        WorkbenchPage restored(nullptr, true, false);
        QCOMPARE(packetNames(restored), packets);
        QCOMPARE(macroNames(restored), steps);
        QCOMPARE(autoReplyNames(restored), rules);
    }

    void reloadedSelectionFollowsTheSameItem()
    {
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        saveMacroStep(first, QStringLiteral("removed"));
        saveMacroStep(first, QStringLiteral("kept"));
        second.m_macroList->setCurrentRow(1);
        QCOMPARE(second.m_macroNameEdit->text(), QStringLiteral("kept"));

        first.m_macroList->setCurrentRow(0);
        first.removeSelectedMacroStep();
        QCOMPARE(macroNames(second), QStringList{QStringLiteral("kept")});
        QCOMPARE(second.m_macroList->currentRow(), 0);

        // Saving the selected step updates it instead of overwriting another one.
        second.m_macroPayloadEdit->setPlainText(QStringLiteral("edited"));
        second.saveCurrentMacroStep();
        QCOMPARE(first.m_macroSteps.size(), 1);
        QCOMPARE(first.m_macroSteps.first().payload, QStringLiteral("edited"));

        // A selection whose item another session replaced is cleared, so the
        // next save adds a step.
        first.m_macroList->setCurrentRow(0);
        first.m_macroPayloadEdit->setPlainText(QStringLiteral("changed elsewhere"));
        first.saveCurrentMacroStep();
        QCOMPARE(second.m_macroList->currentRow(), -1);
    }

    void protocolTemplatesSyncWithoutChangingSelection()
    {
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        const QString selected = second.m_protocolNameEdit->text();

        first.m_protocolNameEdit->setText(QStringLiteral("Shared protocol"));
        first.m_protocolHeaderEdit->setText(QStringLiteral("AA BB"));
        first.saveCurrentProtocolTemplate();

        QCOMPARE(second.m_protocolTemplates.size(), first.m_protocolTemplates.size());
        QCOMPARE(second.m_protocolTemplates.last().name, QStringLiteral("Shared protocol"));
        QCOMPARE(second.m_protocolNameEdit->text(), selected);
        QCOMPARE(second.m_protocolTemplateCombo->currentIndex(), 0);

        second.saveSettings();
        WorkbenchPage restored(nullptr, true, false);
        QCOMPARE(restored.m_protocolTemplates.last().name, QStringLiteral("Shared protocol"));
    }

    void multibyteCharactersSplitAcrossReadsDecode_data()
    {
        QTest::addColumn<QString>("encoding");
        QTest::newRow("utf-8") << QStringLiteral("utf-8");
        QTest::newRow("gbk") << QStringLiteral("gbk");
    }

    void multibyteCharactersSplitAcrossReadsDecode()
    {
        QFETCH(QString, encoding);
        WorkbenchPage page(nullptr, false, false);
        selectEncodingOption(page.m_receiveEncodingCombo, encoding);
        const QString text = QStringLiteral("温度=25 湿度=60");
        const QByteArray bytes = AppTextEncoding::encode(text, encoding).bytes;
        for (int offset = 0; offset < bytes.size(); offset += 3) {
            // Odd-sized reads split two- and three-byte characters.
            page.handleReceivedData(bytes.mid(offset, 3));
        }
        QCOMPARE(receivedText(page), text);
    }

    void headerFramesEndWhenTheLineGoesQuiet()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_autoFrameBreakCheck->setChecked(true);
        page.m_frameModeCombo->setCurrentIndex(page.m_frameModeCombo->findData(QStringLiteral("header")));
        page.m_framePatternEdit->setText(QStringLiteral("AA 55"));
        setNumberEditValue(page.m_frameBreakIntervalEdit, 30, 1, 60000);
        QVERIFY(page.m_frameBreakIntervalEdit->isEnabled());

        // The next header ends the first frame; only a quiet line ends the last one.
        page.handleReceivedData(QByteArray::fromHex("AA5501AA5502"));
        QCOMPARE(page.m_records.size(), 1);
        QCOMPARE(page.m_records.first().bytes, QByteArray::fromHex("AA5501"));
        QTRY_COMPARE(page.m_records.size(), 2);
        QCOMPARE(page.m_records.last().bytes, QByteArray::fromHex("AA5502"));

        // A frame continued within the timeout stays whole.
        page.handleReceivedData(QByteArray::fromHex("AA55"));
        page.handleReceivedData(QByteArray::fromHex("0304"));
        QTRY_COMPARE(page.m_records.size(), 3);
        QCOMPARE(page.m_records.last().bytes, QByteArray::fromHex("AA550304"));
    }

    void timeoutFramesJoinReadsUntilTheLineGoesQuiet()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_autoFrameBreakCheck->setChecked(true);
        page.m_frameModeCombo->setCurrentIndex(page.m_frameModeCombo->findData(QStringLiteral("timeout")));
        setNumberEditValue(page.m_frameBreakIntervalEdit, 30, 1, 60000);

        // At low baud rates each read can be a single byte (issue #15).
        const QByteArray frame = QByteArray::fromHex("01040001004CA03F");
        for (const char byte : frame) {
            page.handleReceivedData(QByteArray(1, byte));
        }
        QVERIFY(page.m_records.isEmpty());
        QCOMPARE(page.m_rxCount, qint64(frame.size()));
        QTRY_COMPARE(page.m_records.size(), 1);
        QCOMPARE(page.m_records.first().bytes, frame);

        // Sending ends the frame, so the request is logged before its reply.
        page.handleReceivedData(QByteArray::fromHex("0102"));
        page.appendRecord(WorkbenchPage::RecordDirection::Tx, QByteArray::fromHex("AA"));
        QCOMPARE(page.m_records.size(), 3);
        QCOMPARE(page.m_records.at(1).bytes, QByteArray::fromHex("0102"));
        QCOMPARE(page.m_records.at(2).direction, WorkbenchPage::RecordDirection::Tx);
    }

    void autoReplyIsRecordedAfterItsRequest()
    {
        WorkbenchPage device(nullptr, false, false);
        WorkbenchPage responder(nullptr, false, false);
        connectVirtualPort(device);
        connectVirtualPort(responder, VirtualSerialPair::portBName());
        WorkbenchPage::AutoReplyRule rule;
        rule.matchMode = QStringLiteral("text");
        rule.pattern = QStringLiteral("PING");
        rule.responseMode = QStringLiteral("text");
        rule.responsePayload = QStringLiteral("PONG");
        rule.lineEnding = QStringLiteral("none");
        responder.m_autoReplyRules = {rule};

        QString error;
        QVERIFY2(device.controlSendBytes(QByteArrayLiteral("PING"), QString(), &error), qPrintable(error));
        QTRY_COMPARE(device.controlStatus().receivedBytes, 4);
        const auto records = responder.controlRecords(10, QStringLiteral("all"));
        QCOMPARE(records.size(), 2);
        QCOMPARE(records.at(0).direction, QStringLiteral("rx"));
        QCOMPARE(records.at(0).bytes, QByteArrayLiteral("PING"));
        QCOMPARE(records.at(1).direction, QStringLiteral("tx"));
        QCOMPARE(records.at(1).bytes, QByteArrayLiteral("PONG"));
        QVERIFY(records.at(0).timestamp <= records.at(1).timestamp);
    }

    void sendChecksumSkipsBytesAndPrecedesTheLineEnding()
    {
        WorkbenchPage device(nullptr, false, false);
        WorkbenchPage peer(nullptr, false, false);
        connectVirtualPort(device);
        connectVirtualPort(peer, VirtualSerialPair::portBName());
        device.m_checksumAlgorithmCombo->setCurrentIndex(
            device.m_checksumAlgorithmCombo->findData(QStringLiteral("sum8")));
        device.m_checksumAppendCheck->setChecked(true);
        device.m_hexSendCheck->setChecked(true);
        device.m_lineEndingCombo->setCurrentIndex(device.m_lineEndingCombo->findData(QStringLiteral("crlf")));
        const auto lastReceived = [&peer]() { return peer.controlRecords(1, QStringLiteral("rx")).first().bytes; };

        device.m_sendEdit->setPlainText(QStringLiteral("01 02 03"));
        QVERIFY(device.sendCurrentPayload());
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 6);
        QCOMPARE(lastReceived(), QByteArray::fromHex("010203060D0A"));

        device.m_checksumSkipLeadingEdit->setText(QStringLiteral("2"));
        device.m_checksumSkipTrailingEdit->setText(QStringLiteral("1"));
        device.m_sendEdit->setPlainText(QStringLiteral("AA 55 01 02 03 7E"));
        QVERIFY(device.sendCurrentPayload());
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 15);
        QCOMPARE(lastReceived(), QByteArray::fromHex("AA55010203067E0D0A"));
        QVERIFY(device.m_checksumResultLabel->text().contains(AppI18n::text("覆盖字节 %1–%2").arg(2).arg(4)));

        // Packets, macros and replies carry their own line ending.
        bool ok = false;
        QCOMPARE(device.payloadWithOptionalChecksum(QByteArray::fromHex("AA5504057E0A"), QStringLiteral("lf"), &ok),
                 QByteArray::fromHex("AA550405097E0A"));
        QVERIFY(ok);

        const int sentRecords = device.controlRecords(1000, QStringLiteral("tx")).size();
        device.m_sendEdit->setPlainText(QStringLiteral("AA 55 7E"));
        QVERIFY(!device.sendCurrentPayload());
        QCOMPARE(device.controlRecords(1000, QStringLiteral("tx")).size(), sentRecords);
        QString error;
        device.payloadWithOptionalChecksum(QByteArray::fromHex("AA557E"), QStringLiteral("none"), &ok, &error);
        QVERIFY(!ok);
        QCOMPARE(error, AppChecksum::calculate(QByteArray::fromHex("AA557E"), QStringLiteral("sum8"),
                                               AppChecksum::ByteOrder::LittleEndian, 2, 1)
                            .errorMessage);

        WorkbenchPage restored(nullptr, true, false);
        QCOMPARE(restored.m_checksumSkipLeadingEdit->text(), QStringLiteral("2"));
        QCOMPARE(restored.m_checksumSkipTrailingEdit->text(), QStringLiteral("1"));
    }

    void sidePanelEditsKeepTheirBottomBorder()
    {
        WorkbenchPage page(nullptr, false, false);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        const auto cards = page.m_sidePanel->findChildren<FluentQt::ExpandSettingCard *>();
        for (auto *card : cards) {
            card->setExpanded(true);
        }
        for (auto *card : cards) {
            auto *animation = card->findChild<QVariantAnimation *>(QStringLiteral("expandSettingCardAnimation"));
            QVERIFY(animation);
            QTRY_COMPARE(animation->state(), QAbstractAnimation::Stopped);
        }
        QCoreApplication::processEvents();

        // The style sheet makes edits taller than their fixed height, so a
        // wrapper sized to the controls clips the bottom border and leaves
        // only its rounded ends.
        const auto edits = page.m_sidePanel->findChildren<LineEdit *>();
        QVERIFY(edits.contains(page.m_checksumSkipLeadingEdit));
        for (const LineEdit *edit : edits) {
            if (edit->isVisibleTo(page.m_sidePanel)) {
                const QRect geometry = edit->geometry();
                const QRect parentRect = edit->parentWidget()->rect();
                QVERIFY2(parentRect.contains(geometry), qPrintable(QStringLiteral("%1 spans y %2–%3, parent ends at %4")
                                                                       .arg(edit->objectName())
                                                                       .arg(geometry.top())
                                                                       .arg(geometry.bottom())
                                                                       .arg(parentRect.bottom())));
            }
        }
    }

    void scriptLogKeepsTheLastSendError()
    {
        ScriptBridge bridge;
        bridge.setSendTextCallback([](const QString &, const QString &, QString *error) {
            *error = QStringLiteral("port closed");
            return false;
        });
        QVERIFY(!bridge.sendText(QStringLiteral("x")));
        bridge.log(QStringLiteral("send failed"));
        QCOMPARE(bridge.lastError(), QStringLiteral("port closed"));
    }

    void invalidLoopPayloadWarnsOnceAndStops()
    {
        WorkbenchPage page(nullptr, false, false);
        connectVirtualPort(page);
        page.m_hexSendCheck->setChecked(true);
        page.m_sendEdit->setPlainText(QStringLiteral("ZZ"));
        page.m_loopIntervalEdit->setText(QStringLiteral("10"));
        const int barsBefore = page.findChildren<InfoBar *>().size();
        page.m_loopCheck->setChecked(true);
        QTRY_VERIFY(!page.m_loopCheck->isChecked());
        QVERIFY(!page.m_loopTimer.isActive());
        QTest::qWait(100);
        QCOMPARE(page.findChildren<InfoBar *>().size(), barsBefore + 1);
    }

    void hardwareFlowControlLeavesRtsToTheDriver()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_flowControlCombo->setCurrentIndex(
            page.m_flowControlCombo->findData(static_cast<int>(QSerialPort::HardwareControl)));
        connectVirtualPort(page);
        QVERIFY(!page.m_rtsCheck->isEnabled());
        QVERIFY(page.m_dtrCheck->isEnabled());
        page.m_connectButton->click();
        page.m_flowControlCombo->setCurrentIndex(
            page.m_flowControlCombo->findData(static_cast<int>(QSerialPort::NoFlowControl)));
        connectVirtualPort(page);
        QVERIFY(page.m_rtsCheck->isEnabled());
    }

    void savedReceiveCaptureWaitsForAConnection()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        AppSettings settings;
        settings.setValue(QStringLiteral("receive/saveToFile"), true);
        settings.setValue(QStringLiteral("export/folder"), folder.path());
        settings.sync();
        const auto files = [&folder]() { return QDir(folder.path()).entryList(QDir::Files); };

        WorkbenchPage page(nullptr, true, false);
        QVERIFY(page.m_saveReceiveCheck->isChecked());
        QVERIFY(files().isEmpty());

        SerialController device;
        connectVirtualPort(page, VirtualSerialPair::portBName());
        SerialPortConfig config;
        config.portName = VirtualSerialPair::portAName();
        QVERIFY(device.openPort(config));
        QVERIFY(device.writeData(QByteArrayLiteral("captured")));
        QTRY_COMPARE(page.controlStatus().receivedBytes, 8);
        page.m_connectButton->click();
        QVERIFY(!page.m_serial.isOpen());
        QCOMPARE(files().size(), 1);
        QFile capture(QDir(folder.path()).filePath(files().first()));
        QVERIFY(capture.open(QIODevice::ReadOnly));
        QCOMPARE(capture.readAll(), QByteArrayLiteral("captured"));
    }

    void fileSendWaitsForThePortToTakeEachChunk()
    {
#ifdef Q_OS_UNIX
        const int terminal = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        QVERIFY(terminal >= 0);
        const auto closeTerminal = qScopeGuard([terminal]() { ::close(terminal); });
        QCOMPARE(grantpt(terminal), 0);
        QCOMPARE(unlockpt(terminal), 0);
        const char *portName = ptsname(terminal);
        QVERIFY(portName);

        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QByteArray contents(256 * 1024, Qt::Uninitialized);
        for (int index = 0; index < contents.size(); ++index) {
            contents[index] = static_cast<char>(index % 251);
        }
        QFile file(folder.filePath(QStringLiteral("payload.bin")));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size());
        file.close();

        WorkbenchPage page(nullptr, false, false);
        SerialPortConfig config;
        config.portName = QString::fromLocal8Bit(portName);
        QVERIFY2(page.m_serial.openPort(config), qPrintable(page.m_serial.errorString()));
        page.m_filePathEdit->setText(file.fileName());
        constexpr int ChunkSize = 4096;
        setNumberEditValue(page.m_fileChunkSizeEdit, ChunkSize, 1, 65536);
        setNumberEditValue(page.m_fileIntervalEdit, 0, 0, 60000);
        page.startFileSend();

        // Nobody reads the other end yet, so the pseudo-terminal fills up. Sending
        // must pause with at most one chunk waiting instead of queueing the file.
        QTest::qWait(300);
        QVERIFY(page.m_fileSendFile.isOpen());
        QVERIFY(page.m_fileSendSent < page.m_fileSendTotal);
        QVERIFY(page.m_serial.bytesToWrite() <= ChunkSize);

        // Drain the other end promptly; a macOS pseudo-terminal buffers only 1 KiB.
        QByteArray received;
        QElapsedTimer timer;
        timer.start();
        while ((received.size() < contents.size() || page.m_fileSendFile.isOpen()) && timer.elapsed() < 20000) {
            char buffer[16384];
            qint64 count = 0;
            while ((count = ::read(terminal, buffer, sizeof(buffer))) > 0) {
                received.append(buffer, int(count));
            }
            QTest::qWait(1);
        }
        QVERIFY(!page.m_fileSendFile.isOpen());
        QCOMPARE(received, contents);
        QCOMPARE(page.m_fileSendSent, page.m_fileSendTotal);
        page.m_serial.closePort();
#else
        QSKIP("Pseudo-terminal serial integration is available on Unix platforms");
#endif
    }

    void recordLimitChangesReachOpenSessions()
    {
        AppSettings settings;
        settings.setValue(QStringLiteral("terminal/maxRecords"), 1000);
        settings.sync();
        WorkbenchSessionsPage sessions;
        auto *tabs = sessions.findChild<FluentQt::TabWidget *>();
        QVERIFY(tabs);
        tabs->tabAddRequested();
        const auto pages = sessions.findChildren<WorkbenchPage *>();
        QCOMPARE(pages.size(), 2);
        for (auto *page : pages) {
            page->m_pauseCheck->setChecked(true);
            for (int index = 0; index < 1500; ++index) {
                page->appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArray::number(index));
            }
            QCOMPARE(page->m_records.size(), 1000);
        }

        // Sessions read the limit once; the settings page pushes later changes.
        SettingsPage settingsPage;
        connect(&settingsPage, &SettingsPage::terminalRecordLimitChanged, &sessions,
                &WorkbenchSessionsPage::setTerminalRecordLimit);
        auto *card = settingsPage.findChild<FluentQt::RangeSettingCard *>(QStringLiteral("terminalMaxRecordsCard"));
        QVERIFY(card);
        card->setValue(1200);
        QCOMPARE(settings.value(QStringLiteral("terminal/maxRecords")).toInt(), 1200);
        for (auto *page : pages) {
            QCOMPARE(page->maxRecordCount(), 1200);
            for (int index = 0; index < 500; ++index) {
                page->appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArray::number(index));
            }
            QCOMPARE(page->m_records.size(), 1200);
        }
        card->setValue(1000);
        for (auto *page : pages) {
            QCOMPARE(page->m_records.size(), 1000);
        }
    }

    void settingsComboCardsSaveAndFollowTheirSettings()
    {
        AppSettings settings;
        settings.setValue(QStringLiteral("send/lineEnding"), QStringLiteral("crlf"));
        settings.sync();
        const FluentQt::Theme originalTheme = FluentQt::FluentConfig::instance()->themeMode();
        const auto restoreTheme = qScopeGuard([originalTheme]() {
            FluentQt::FluentConfig::instance()->setThemeMode(originalTheme);
            FluentQt::ThemeManager::instance()->setTheme(originalTheme);
        });
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Light);

        SettingsPage settingsPage;
        const auto card = [&settingsPage](const QString &key) -> FluentQt::ComboBoxSettingCard * {
            for (auto *card : settingsPage.findChildren<FluentQt::ComboBoxSettingCard *>()) {
                if (card->configItem() && card->configItem()->key() == key) {
                    return card;
                }
            }
            return nullptr;
        };
        auto *displayMode = card(QStringLiteral("Terminal.DisplayMode"));
        auto *lineEnding = card(QStringLiteral("Send.LineEnding"));
        auto *themeMode = card(QStringLiteral("Personalization.ThemeMode"));
        auto *language = card(QStringLiteral("Personalization.Language"));
        QVERIFY(displayMode && lineEnding && themeMode && language);

        QCOMPARE(displayMode->comboBox()->currentData().toString(), QStringLiteral("text"));
        QCOMPARE(lineEnding->comboBox()->currentData().toString(), QStringLiteral("crlf"));
        QCOMPARE(language->comboBox()->currentData().toString(),
                 AppI18n::normalizedLocaleName(FluentQt::FluentConfig::instance()->localeName()));

        displayMode->comboBox()->setCurrentIndex(displayMode->comboBox()->findData(QStringLiteral("hex")));
        QCOMPARE(settings.value(QStringLiteral("terminal/displayMode")).toString(), QStringLiteral("hex"));
        lineEnding->comboBox()->setCurrentIndex(lineEnding->comboBox()->findData(QStringLiteral("none")));
        QCOMPARE(settings.value(QStringLiteral("send/lineEnding")).toString(), QStringLiteral("none"));

        // The theme card follows theme changes made elsewhere and applies its own.
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Dark);
        QCOMPARE(themeMode->comboBox()->currentData().value<FluentQt::Theme>(), FluentQt::Theme::Dark);
        themeMode->comboBox()->setCurrentIndex(
            themeMode->comboBox()->findData(QVariant::fromValue(FluentQt::Theme::Auto)));
        QCOMPARE(FluentQt::ThemeManager::instance()->theme(), FluentQt::Theme::Auto);
        QCOMPARE(FluentQt::FluentConfig::instance()->themeMode(), FluentQt::Theme::Auto);

        // The font cards list the families themselves.
        int fontCards = 0;
        for (auto *fontCard : settingsPage.findChildren<FluentQt::ComboBoxSettingCard *>()) {
            if (!fontCard->configItem()) {
                QVERIFY(fontCard->comboBox()->count() > 0);
                QVERIFY(fontCard->comboBox()->currentIndex() >= 0);
                ++fontCards;
            }
        }
        QCOMPARE(fontCards, 2);
    }

    void createThreeMacroStepsCopyAndEdit()
    {
        WorkbenchPage page(nullptr, false, false);
        QCOMPARE(page.m_macroList->currentRow(), -1);
        QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("添加"));
        QVERIFY(!page.m_macroCopyButton->isEnabled());

        for (int number = 1; number <= 3; ++number) {
            page.m_macroNameEdit->setText(QStringLiteral("Step %1").arg(number));
            page.m_macroPayloadEdit->setPlainText(QStringLiteral("CMD%1").arg(number));
            page.m_macroSaveButton->click();
            QCOMPARE(page.m_macroSteps.size(), number);
            QCOMPARE(page.m_macroList->count(), number);
            QCOMPARE(page.m_macroList->currentRow(), -1);
            QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("添加"));
            QVERIFY(page.m_macroNameEdit->text().isEmpty());
            QVERIFY(page.m_macroPayloadEdit->toPlainText().isEmpty());
        }

        page.m_macroList->setCurrentRow(1);
        QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("保存"));
        QVERIFY(page.m_macroCopyButton->isEnabled());
        QCOMPARE(page.m_macroNameEdit->text(), QStringLiteral("Step 2"));
        page.m_macroPayloadEdit->setPlainText(QStringLiteral("CMD2_EDITED"));
        page.m_macroSaveButton->click();
        QCOMPARE(page.m_macroSteps.size(), 3);
        QCOMPARE(page.m_macroSteps.at(1).payload, QStringLiteral("CMD2_EDITED"));
        QCOMPARE(page.m_macroList->currentRow(), 1);

        page.m_macroCopyButton->click();
        QCOMPARE(page.m_macroList->currentRow(), -1);
        QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("添加"));
        QVERIFY(!page.m_macroCopyButton->isEnabled());
        QCOMPARE(page.m_macroNameEdit->text(), AppI18n::text("%1 副本").arg(QStringLiteral("Step 2")));
        QCOMPARE(page.m_macroPayloadEdit->toPlainText(), QStringLiteral("CMD2_EDITED"));
        page.m_macroSaveButton->click();
        QCOMPARE(page.m_macroSteps.size(), 4);

        page.m_macroList->setCurrentRow(0);
        QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("保存"));
        page.m_macroNewButton->click();
        QCOMPARE(page.m_macroList->currentRow(), -1);
        QCOMPARE(page.m_macroSaveButton->text(), AppI18n::text("添加"));
        QVERIFY(page.m_macroNameEdit->text().isEmpty());

        WorkbenchPage restored(nullptr, true, false);
        QCOMPARE(restored.m_macroSteps.size(), 4);
        QCOMPARE(restored.m_macroList->currentRow(), 0);
        QCOMPARE(restored.m_macroNameEdit->text(), QStringLiteral("Step 1"));
        QCOMPARE(restored.m_macroSteps.at(1).payload, QStringLiteral("CMD2_EDITED"));
        QCOMPARE(restored.m_macroSteps.at(3).name, AppI18n::text("%1 副本").arg(QStringLiteral("Step 2")));
    }

    void offlineSavedPortDoesNotAutoConnectOtherPort()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        AppSettings settings;
        settings.setValue(QStringLiteral("serial/portName"), QStringLiteral("COM999"));
        settings.setValue(QStringLiteral("serial/autoOpen"), true);
        settings.sync();

        WorkbenchPage page(nullptr, true, true);
        QTest::qWait(350);
        QVERIFY(!page.m_serial.isOpen());
        QVERIFY(page.currentSerialConfig().portName.isEmpty());
        QVERIFY2(page.m_portCombo->currentText().contains(QStringLiteral("COM999")),
                 qPrintable(page.m_portCombo->currentText()));
    }

    void checksumAutoAppendAppliesOnlyToManualSend()
    {
        WorkbenchPage device(nullptr, false, false);
        WorkbenchPage peer(nullptr, false, false);
        connectVirtualPort(device, VirtualSerialPair::portAName());
        connectVirtualPort(peer, VirtualSerialPair::portBName());
        device.m_checksumAlgorithmCombo->setCurrentIndex(
            device.m_checksumAlgorithmCombo->findData(QStringLiteral("sum8")));
        device.m_checksumAppendCheck->setChecked(true);
        device.m_hexSendCheck->setChecked(true);
        device.m_lineEndingCombo->setCurrentIndex(device.m_lineEndingCombo->findData(QStringLiteral("none")));
        const auto lastRx = [&peer]() { return peer.controlRecords(1, QStringLiteral("rx")).first().bytes; };

        device.m_sendEdit->setPlainText(QStringLiteral("01 02 03"));
        QVERIFY(device.sendCurrentPayload());
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 4);
        QCOMPARE(lastRx(), QByteArray::fromHex("01020306"));

        WorkbenchPage::SendPacket packet;
        packet.name = QStringLiteral("pkt");
        packet.mode = QStringLiteral("hex");
        packet.payload = QStringLiteral("01 02 03");
        packet.lineEnding = QStringLiteral("none");
        QVERIFY(device.sendPacketPayload(packet));
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 7);
        QCOMPARE(lastRx(), QByteArray::fromHex("010203"));

        WorkbenchPage::MacroStep step;
        step.name = QStringLiteral("macro");
        step.mode = QStringLiteral("hex");
        step.payload = QStringLiteral("04 05 06");
        step.lineEnding = QStringLiteral("none");
        step.responseMode = QStringLiteral("text");
        device.m_macroSteps = {step};
        device.startMacroSequence();
        QTRY_VERIFY(!device.m_macroRunning);
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 10);
        QCOMPARE(lastRx(), QByteArray::fromHex("040506"));

        WorkbenchPage::AutoReplyRule rule;
        rule.name = QStringLiteral("reply");
        rule.responseMode = QStringLiteral("hex");
        rule.responsePayload = QStringLiteral("07 08 09");
        rule.lineEnding = QStringLiteral("none");
        device.sendAutoReplyRule(rule);
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 13);
        QCOMPARE(lastRx(), QByteArray::fromHex("070809"));

        QString error;
        QVERIFY2(
            device.sendScriptPayload(QStringLiteral("0A 0B 0C"), QStringLiteral("hex"), QStringLiteral("none"), &error),
            qPrintable(error));
        QTRY_COMPARE(peer.controlStatus().receivedBytes, 16);
        QCOMPARE(lastRx(), QByteArray::fromHex("0A0B0C"));
    }

    void preConnectionLineStatesAndReceiveCaptureFilename()
    {
        WorkbenchPage page(nullptr, false, false);
        QVERIFY(!page.m_serial.isOpen());
        QVERIFY(page.m_dtrCheck->isEnabled());
        QVERIFY(page.m_rtsCheck->isEnabled());

        page.m_dtrCheck->setChecked(true);
        page.m_rtsCheck->setChecked(true);
        QVERIFY(page.currentSerialConfig().dataTerminalReady);
        QVERIFY(page.currentSerialConfig().requestToSend);
        QVERIFY(AppSettings().value(QStringLiteral("serial/dtr")).toBool());
        QVERIFY(AppSettings().value(QStringLiteral("serial/rts")).toBool());

        page.m_flowControlCombo->setCurrentIndex(
            page.m_flowControlCombo->findData(static_cast<int>(QSerialPort::HardwareControl)));
        QVERIFY(!page.m_rtsCheck->isEnabled());
        QVERIFY(page.m_dtrCheck->isEnabled());
        page.m_flowControlCombo->setCurrentIndex(
            page.m_flowControlCombo->findData(static_cast<int>(QSerialPort::NoFlowControl)));
        QVERIFY(page.m_rtsCheck->isEnabled());

        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        AppSettings settings;
        settings.setValue(QStringLiteral("export/folder"), folder.path());
        settings.sync();
        page.m_saveReceiveCheck->setChecked(true);
        connectVirtualPort(page, VirtualSerialPair::portBName());
        const QStringList files = QDir(folder.path()).entryList(QDir::Files);
        QCOMPARE(files.size(), 1);
        const QRegularExpression pattern(QStringLiteral("^serial_rx_VIRTUAL-B_\\d{8}_\\d{6}_\\d{3}\\.bin$"));
        QVERIFY2(pattern.match(files.first()).hasMatch(), qPrintable(files.first()));
    }

    void multiTabWorkspacePersistsOrderAliasesAndDoesNotClobberOnOtherTabClose()
    {
        {
            WorkbenchSessionsPage sessions;
            auto *tabs = sessions.findChild<FluentQt::TabWidget *>();
            QVERIFY(tabs);
            QCOMPARE(tabs->count(), 1);

            auto *tab0 = qobject_cast<WorkbenchPage *>(tabs->widget(0));
            QVERIFY(tab0);
            tab0->m_baudCombo->setCurrentText(QStringLiteral("921600"));
            tab0->m_displayModeSegment->setCurrentItem(QStringLiteral("hex"));
            sessions.renameSession(0, QStringLiteral("Bootloader"));

            WorkbenchPage *tab1 = sessions.addBlankSession();
            QVERIFY(tab1);
            tab1->m_baudCombo->setCurrentText(QStringLiteral("460800"));
            tab1->m_displayModeSegment->setCurrentItem(QStringLiteral("mixed"));
            sessions.renameSession(1, QStringLiteral("MotorBus"));

            WorkbenchPage *tab2 = sessions.addBlankSession();
            QVERIFY(tab2);
            tab2->m_baudCombo->setCurrentText(QStringLiteral("57600"));
            tab2->m_displayModeSegment->setCurrentItem(QStringLiteral("text"));
            sessions.renameSession(2, QStringLiteral("SensorLog"));

            tabs->setCurrentIndex(0);
            sessions.saveSettings();
            QCOMPARE(AppSettings().value(QStringLiteral("serial/baudRate")).toString(), QStringLiteral("921600"));

            // Closing a non-current tab must not clobber the active tab's legacy settings.
            QVERIFY(sessions.closeSession(2, false));
            QCOMPARE(tabs->count(), 2);
            QCOMPARE(AppSettings().value(QStringLiteral("serial/baudRate")).toString(), QStringLiteral("921600"));
        }

        WorkbenchSessionsPage restored;
        auto *tabs = restored.findChild<FluentQt::TabWidget *>();
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 0);

        auto *restored0 = qobject_cast<WorkbenchPage *>(tabs->widget(0));
        auto *restored1 = qobject_cast<WorkbenchPage *>(tabs->widget(1));
        QVERIFY(restored0 && restored1);
        QCOMPARE(restored0->customAlias(), QStringLiteral("Bootloader"));
        QCOMPARE(restored0->m_baudCombo->currentText(), QStringLiteral("921600"));
        QCOMPARE(restored0->currentDisplayMode(), QStringLiteral("hex"));
        QVERIFY(tabs->tabText(0).startsWith(QStringLiteral("Bootloader")));

        QCOMPARE(restored1->customAlias(), QStringLiteral("MotorBus"));
        QCOMPARE(restored1->m_baudCombo->currentText(), QStringLiteral("460800"));
        QCOMPARE(restored1->currentDisplayMode(), QStringLiteral("mixed"));
        QVERIFY(tabs->tabText(1).startsWith(QStringLiteral("MotorBus")));
    }

    void dualCapByteBudgetEvictsOversizedRecords()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_pauseCheck->setChecked(true);
        page.setTerminalRecordLimit(20000);
        page.setTerminalRecordByteLimit(16 * 1024);

        const QByteArray chunk(1024, 'A');
        for (int i = 0; i < 20; ++i) {
            page.appendRecord(WorkbenchPage::RecordDirection::Rx, chunk);
        }
        QVERIFY(page.m_records.size() > 0);
        QVERIFY(page.m_records.size() < 20);
        QVERIFY(page.m_retainedRecordBytes <= 16 * 1024);

        // Even a single record exceeding the byte cap is kept rather than emptying the buffer.
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArray(32 * 1024, 'B'));
        QCOMPARE(page.m_records.size(), 1);
        QCOMPARE(page.m_records.first().bytes.size(), qsizetype(32 * 1024));
    }

    void fileSendBlocksConcurrentManualAndAutomationWrites()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QFile file(folder.filePath(QStringLiteral("firmware.bin")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray payload(4096, 'Z');
        QCOMPARE(file.write(payload), qint64(payload.size()));
        file.close();

        WorkbenchPage page(nullptr, false, false);
        WorkbenchPage peer(nullptr, false, false);
        connectVirtualPort(page, VirtualSerialPair::portAName());
        connectVirtualPort(peer, VirtualSerialPair::portBName());

        page.m_loopIntervalEdit->setText(QStringLiteral("50"));
        page.m_loopCheck->setChecked(true);
        QVERIFY(page.m_loopTimer.isActive());

        page.m_filePathEdit->setText(file.fileName());
        setNumberEditValue(page.m_fileChunkSizeEdit, 64, 1, 65536);
        setNumberEditValue(page.m_fileIntervalEdit, 500, 0, 60000);
        page.startFileSend();

        QVERIFY(page.isFileSendActive());
        QVERIFY(!page.m_loopCheck->isChecked());
        QVERIFY(!page.m_loopTimer.isActive());

        const qint64 txBefore = page.controlStatus().transmittedBytes;
        page.m_sendEdit->setPlainText(QStringLiteral("manual"));
        QVERIFY(!page.sendCurrentPayload());

        QString error;
        QVERIFY(!page.controlSendBytes(QByteArrayLiteral("ctrl"), QString(), &error));
        QVERIFY(!error.isEmpty());

        error.clear();
        QVERIFY(
            !page.sendScriptPayload(QStringLiteral("script"), QStringLiteral("text"), QStringLiteral("none"), &error));
        QVERIFY(!error.isEmpty());

        page.sendModbusRequest();
        savePacket(page, QStringLiteral("pkt"));
        page.sendPacket(0);
        page.sendSelectedPackets();
        saveMacroStep(page, QStringLiteral("step"));
        page.startMacroSequence();
        QVERIFY(!page.m_macroRunning);

        QCOMPARE(page.controlStatus().transmittedBytes, txBefore);

        page.cancelFileSend();
        QVERIFY(!page.isFileSendActive());
        QVERIFY(page.sendCurrentPayload());
        QVERIFY(page.controlStatus().transmittedBytes > txBefore);
    }

    void anomalyTriggerCapturesPrePostSnapshotFreezesAndMarksPlots()
    {
        QTemporaryDir snapshotDir;
        QVERIFY(snapshotDir.isValid());

        WorkbenchPage page(nullptr, false, false);
        AppProtocol::ProtocolTemplate proto;
        proto.name = QStringLiteral("TriggerProto");
        proto.format = AppProtocol::FrameFormat::Binary;
        proto.header = QByteArray::fromHex("AA55");
        proto.lengthOffset = 2;
        proto.lengthSize = 1;
        proto.lengthMode = AppProtocol::LengthMode::PayloadLength;
        proto.commandOffset = 3;
        proto.commandSize = 1;
        proto.payloadOffset = 4;
        proto.payloadLength = 2;
        proto.checksumAlgorithm = QStringLiteral("crc16-modbus");
        proto.checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
        proto.checksumStart = 0;
        proto.payloadFields = {
            {QStringLiteral("temp"), 0, AppPlot::BinaryType::UInt16, AppPlot::ByteOrder::LittleEndian, 0.1, 0.0}};
        page.m_protocolTemplates = {proto};
        page.updateProtocolTemplateCombo(0);
        page.m_protocolEnabledCheck->setChecked(true);
        page.m_triggerSnapshotDir = snapshotDir.path();

        page.showDataTableWindow();
        QVERIFY(page.m_dataTableWindow);
        QVERIFY(!page.m_dataTableWindow->isPaused());
        auto *plotWindow = page.createQuickPlotWindow(AppProtocol::payloadParserConfig(proto), &proto);
        QVERIFY(plotWindow);
        page.showProtocolAnalysisWindow();
        QVERIFY(page.m_protocolAnalysisWindow);

        const auto buildFrame = [](quint16 rawTemp) {
            QByteArray frame;
            frame.append(QByteArray::fromHex("AA55"));
            frame.append(char(2));
            frame.append(char(0x01));
            frame.append(static_cast<char>(rawTemp & 0xFF));
            frame.append(static_cast<char>((rawTemp >> 8) & 0xFF));
            const auto crc =
                AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian);
            frame.append(crc.bytes);
            return frame;
        };

        // 1. CRC error trigger with pre/post window snapshot + auto-freeze.
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, buildFrame(200));
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, buildFrame(250));

        AppTrigger::Config crcConfig;
        crcConfig.mode = AppTrigger::Mode::ProtocolError;
        crcConfig.preWindowMs = 5000;
        crcConfig.postWindowMs = 60;
        crcConfig.singleShot = true;
        crcConfig.autoFreeze = true;
        crcConfig.autoSaveSnapshot = true;
        QString err;
        QVERIFY2(page.armAnomalyTrigger(crcConfig, &err), qPrintable(err));
        QVERIFY(page.m_triggerArmed);

        QByteArray badFrame = buildFrame(260);
        badFrame[badFrame.size() - 1] = static_cast<char>(badFrame.back() ^ 0xFF);
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, badFrame);
        QVERIFY(page.m_triggerPostPending);
        QCOMPARE(plotWindow->measurementOverlay()->eventMarkers().size(), 1);
        QVERIFY(plotWindow->measurementOverlay()->eventMarkers().first().label.startsWith(QStringLiteral("⚡ ")));
        QCOMPARE(page.m_protocolAnalysisWindow->measurementOverlay()->eventMarkers().size(), 1);

        // Append a post-trigger frame inside the post-window.
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, buildFrame(300));
        QTRY_VERIFY_WITH_TIMEOUT(!page.m_triggerPostPending && page.m_triggerEvents.size() == 1, 2000);
        QVERIFY(!page.m_triggerArmed);
        QVERIFY(page.m_pauseCheck->isChecked());
        QVERIFY(page.m_dataTableWindow->isPaused());
        QVERIFY(plotWindow->isPaused());
        QVERIFY(page.m_protocolAnalysisWindow->isPaused());

        const AppTrigger::TriggerEvent &crcEvent = page.m_triggerEvents.first();
        QCOMPARE(crcEvent.mode, AppTrigger::Mode::ProtocolError);
        QVERIFY(!crcEvent.snapshotPath.isEmpty());
        QVERIFY(QFileInfo::exists(crcEvent.snapshotPath));
        QCOMPARE(crcEvent.capturedRecordCount, 4);

        AppCapture::CaptureDocument snapDoc;
        QVERIFY2(AppCapture::loadFromFile(crcEvent.snapshotPath, &snapDoc, &err), qPrintable(err));
        int snapRecords = 0;
        int snapTriggerEvents = 0;
        for (const AppCapture::CaptureEntry &entry : snapDoc.entries) {
            if (entry.kind == AppCapture::EntryKind::Record) {
                ++snapRecords;
            } else if (entry.kind == AppCapture::EntryKind::Event && entry.eventType == QStringLiteral("trigger")) {
                ++snapTriggerEvents;
            }
        }
        QCOMPARE(snapRecords, 4);
        QCOMPARE(snapTriggerEvents, 1);

        // 2. Field out-of-range trigger.
        page.m_pauseCheck->setChecked(false);
        page.m_dataTableWindow->setPaused(false);
        plotWindow->setPaused(false);
        page.m_protocolAnalysisWindow->setPaused(false);
        AppTrigger::Config rangeConfig;
        rangeConfig.mode = AppTrigger::Mode::FieldOutOfRange;
        rangeConfig.fieldName = QStringLiteral("temp");
        rangeConfig.minValue = 0.0;
        rangeConfig.maxValue = 50.0;
        rangeConfig.postWindowMs = 0;
        rangeConfig.singleShot = true;
        rangeConfig.autoFreeze = false;
        rangeConfig.autoSaveSnapshot = false;
        QVERIFY2(page.armAnomalyTrigger(rangeConfig, &err), qPrintable(err));

        page.appendRecord(WorkbenchPage::RecordDirection::Rx, buildFrame(450)); // 45.0 -> in range
        QCOMPARE(page.m_triggerEvents.size(), 1);
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, buildFrame(850)); // 85.0 -> out of range
        QCOMPARE(page.m_triggerEvents.size(), 2);
        QCOMPARE(page.m_triggerEvents.last().mode, AppTrigger::Mode::FieldOutOfRange);

        // 3. Receive idle timeout trigger.
        connectVirtualPort(page, VirtualSerialPair::portAName());
        AppTrigger::Config timeoutConfig;
        timeoutConfig.mode = AppTrigger::Mode::IdleTimeout;
        timeoutConfig.idleTimeoutMs = 120;
        timeoutConfig.postWindowMs = 0;
        timeoutConfig.singleShot = true;
        timeoutConfig.autoFreeze = false;
        timeoutConfig.autoSaveSnapshot = false;
        QVERIFY2(page.armAnomalyTrigger(timeoutConfig, &err), qPrintable(err));
        QVERIFY(page.m_triggerIdleTimer.isActive());
        QTRY_COMPARE_WITH_TIMEOUT(page.m_triggerEvents.size(), 3, 2000);
        QCOMPARE(page.m_triggerEvents.last().mode, AppTrigger::Mode::IdleTimeout);
    }

    void captureReplayTimelineAndOfflineReparseUpdatesDecodedDataAndPlots()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const QString capturePath = folder.filePath(QStringLiteral("offline_reparse.fsacap"));

        AppProtocol::ProtocolTemplate proto;
        proto.name = QStringLiteral("ReplayProto");
        proto.format = AppProtocol::FrameFormat::Binary;
        proto.header = QByteArray::fromHex("AA55");
        proto.lengthOffset = 2;
        proto.lengthSize = 1;
        proto.lengthMode = AppProtocol::LengthMode::PayloadLength;
        proto.commandOffset = 3;
        proto.commandSize = 1;
        proto.payloadOffset = 4;
        proto.payloadLength = 2;
        proto.checksumAlgorithm = QStringLiteral("crc16-modbus");
        proto.checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
        proto.checksumStart = 0;
        proto.payloadFields = {
            {QStringLiteral("temp"), 0, AppPlot::BinaryType::UInt16, AppPlot::ByteOrder::LittleEndian, 0.1, 0.0}};

        const auto buildFrame = [](quint16 rawTemp) {
            QByteArray frame;
            frame.append(QByteArray::fromHex("AA55"));
            frame.append(char(2));
            frame.append(char(0x01));
            frame.append(static_cast<char>(rawTemp & 0xFF));
            frame.append(static_cast<char>((rawTemp >> 8) & 0xFF));
            const auto crc =
                AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian);
            frame.append(crc.bytes);
            return frame;
        };

        const QDateTime t0 = QDateTime::currentDateTime();
        AppCapture::CaptureHeader header;
        header.version = 1;
        header.createdAt = t0;
        header.protocolTemplateName = proto.name;
        header.protocolEnabled = true;

        QVector<AppCapture::CaptureEntry> entries;
        for (int i = 0; i < 3; ++i) {
            AppCapture::CaptureEntry rec;
            rec.kind = AppCapture::EntryKind::Record;
            rec.offsetMs = i * 100;
            rec.timestamp = t0.addMSecs(rec.offsetMs);
            rec.direction = QStringLiteral("rx");
            rec.bytes = buildFrame(static_cast<quint16>((i + 1) * 100)); // 10.0, 20.0, 30.0
            entries.append(rec);
            if (i == 1) {
                AppCapture::CaptureEntry ev;
                ev.kind = AppCapture::EntryKind::Event;
                ev.offsetMs = 150;
                ev.timestamp = t0.addMSecs(150);
                ev.eventType = QStringLiteral("trigger");
                ev.detail = QStringLiteral("Manual marker");
                entries.append(ev);
            }
        }
        QString err;
        QVERIFY2(AppCapture::saveToFile(capturePath, header, entries, &err), qPrintable(err));

        WorkbenchPage page(nullptr, false, false);
        page.m_protocolTemplates = {proto};
        page.updateProtocolTemplateCombo(0);
        page.m_protocolEnabledCheck->setChecked(true);
        auto *plotWindow = page.createQuickPlotWindow(AppProtocol::payloadParserConfig(proto), &proto);
        QVERIFY(plotWindow);
        auto *plot = plotWindow->findChild<FluentQt::RealtimePlotWidget *>();
        QVERIFY(plot);

        QVERIFY2(page.loadCaptureFile(capturePath, &err, false), qPrintable(err));
        QVERIFY(page.m_replayLoaded);
        QVERIFY(page.m_replayBar && !page.m_replayBar->isHidden());
        QCOMPARE(page.m_replayPlayButton->height(), 32);
        QCOMPARE(page.m_replayStepButton->height(), 32);
        QCOMPARE(page.m_replayResetButton->height(), 32);
        QCOMPARE(page.m_replaySpeedCombo->height(), 32);
        QCOMPARE(page.m_replayReparseButton->height(), 32);
        QCOMPARE(page.m_replayCloseButton->height(), 32);
        QCOMPARE(page.m_replaySlider->maximum(), 3);
        QCOMPARE(page.m_replaySlider->value(), 0);
        QVERIFY(page.m_records.isEmpty());

        // Step one record forward.
        page.m_replayStepButton->click();
        QCOMPARE(page.m_replayRecordCursor, 1);
        QCOMPARE(page.m_replaySlider->value(), 1);
        QCOMPARE(page.m_records.size(), 1);
        QCOMPARE(plot->points(), QVector<QPointF>({QPointF(0, 10.0)}));

        // Seek via slider to the end (3 records).
        page.m_replaySlider->setValue(3);
        QCOMPARE(page.m_replayRecordCursor, 3);
        QCOMPARE(page.m_records.size(), 3);
        QCOMPARE(plot->points(), QVector<QPointF>({QPointF(0, 10.0), QPointF(1, 20.0), QPointF(2, 30.0)}));
        QCOMPARE(plotWindow->measurementOverlay()->eventMarkers().size(), 1);
        QVERIFY(
            plotWindow->measurementOverlay()->eventMarkers().first().label.contains(QStringLiteral("Manual marker")));

        // Edit the protocol template scale (0.1 -> 1.0) and save -> automatic offline re-parse.
        AppProtocol::ProtocolTemplate updatedProto = proto;
        updatedProto.payloadFields[0].scale = 1.0;
        page.fillProtocolTemplateEditor(updatedProto);
        page.saveCurrentProtocolTemplate();

        QCOMPARE(page.m_records.size(), 3);
        QCOMPARE(plot->points(), QVector<QPointF>({QPointF(0, 100.0), QPointF(1, 200.0), QPointF(2, 300.0)}));

        page.m_replayCloseButton->click();
        QVERIFY(!page.m_replayLoaded);
        QVERIFY(page.m_replayBar->isHidden());
    }

    void onlineBaudSwitchAndSignalPulseControlsWorkWhileConnected()
    {
        WorkbenchPage page(nullptr, false, false);
        QVERIFY(page.m_signalPanel && page.m_signalPanel->isHidden());
        QVERIFY(page.m_pinStatusLabel && page.m_pinStatusLabel->text() == QStringLiteral("—"));
        QVERIFY(page.m_resetPulseButton && !page.m_resetPulseButton->isEnabled());
        QVERIFY(page.m_sendBreakButton && !page.m_sendBreakButton->isEnabled());
        QCOMPARE(page.m_signalPanelToggle->height(), 32);
        QCOMPARE(page.m_resetPulseButton->height(), 32);
        QCOMPARE(page.m_sendBreakButton->height(), 32);
        QCOMPARE(page.m_cancelReconnectButton->height(), 32);

        connectVirtualPort(page, VirtualSerialPair::portAName());
        QVERIFY(page.m_baudCombo->isEnabled());
        QVERIFY(!page.m_portCombo->isEnabled());
        QVERIFY(page.m_resetPulseButton->isEnabled());
        QVERIFY(page.m_sendBreakButton->isEnabled());

        page.m_baudCombo->setCurrentText(QStringLiteral("921600"));
        QVERIFY(page.m_serial.isOpen());
        QCOMPARE(page.m_lastConfig.baudRate, 921600);
        QCOMPARE(AppSettings().value(QStringLiteral("serial/baudRate")).toInt(), 921600);

        page.m_baudCombo->setCurrentText(QStringLiteral("0"));
        QVERIFY(page.m_serial.isOpen());
        QCOMPARE(page.m_lastConfig.baudRate, 921600);
        QCOMPARE(page.m_baudCombo->currentText(), QStringLiteral("921600"));

        page.m_signalPanelToggle->click();
        QVERIFY(!page.m_signalPanel->isHidden());
        QVERIFY(page.m_pinStatusLabel->text().contains(QStringLiteral("CTS")));
        QVERIFY(page.m_pinStatusLabel->text().contains(QStringLiteral("DSR")));
        QVERIFY(page.m_pinStatusLabel->text().contains(QStringLiteral("DCD")));
        QVERIFY(page.m_pinStatusLabel->text().contains(QStringLiteral("RI")));

        QString err;
        QVERIFY2(page.m_serial.sendBreakPulse(100, &err), qPrintable(err));
        QVERIFY(err.isEmpty());
        page.m_sendBreakButton->click();
        QVERIFY(page.m_serial.isOpen());

        const bool initialDtr = page.m_dtrCheck->isChecked();
        page.m_resetPulseButton->click();
        QVERIFY(!page.m_resetPulseButton->isEnabled());
        QCOMPARE(page.m_dtrCheck->isChecked(), !initialDtr);
        QTRY_VERIFY_WITH_TIMEOUT(page.m_resetPulseButton->isEnabled(), 1000);
        QCOMPARE(page.m_dtrCheck->isChecked(), initialDtr);

        page.m_connectButton->click();
        QVERIFY(!page.m_serial.isOpen());
        QCOMPARE(page.m_pinStatusLabel->text(), QStringLiteral("—"));
        QVERIFY(!page.m_resetPulseButton->isEnabled());
        QVERIFY(!page.m_sendBreakButton->isEnabled());
    }

    void persistentReconnectBarAppearsAndCancelsAutoReconnect()
    {
        WorkbenchPage page(nullptr, false, false);
        connectVirtualPort(page, VirtualSerialPair::portAName());
        QVERIFY(page.m_reconnectBar && page.m_reconnectBar->isHidden());

        page.m_autoReconnectCheck->setChecked(true);
        page.m_manualDisconnect = false;
        page.m_serial.closePort();

        QVERIFY(page.m_reconnectTimer.isActive());
        QVERIFY(!page.m_reconnectBar->isHidden());
        QVERIFY(page.m_reconnectStatusLabel->text().contains(VirtualSerialPair::portAName()));

        page.m_cancelReconnectButton->click();
        QVERIFY(!page.m_reconnectTimer.isActive());
        QVERIFY(page.m_reconnectBar->isHidden());
    }

    void savedPacketsProtectDraftSupportDoubleClickBatchDelayAndCap()
    {
        WorkbenchPage page(nullptr, false, false);
        WorkbenchPage peer(nullptr, false, false);
        connectVirtualPort(page, VirtualSerialPair::portAName());
        connectVirtualPort(peer, VirtualSerialPair::portBName());

        page.m_packetNameEdit->setText(QStringLiteral("P1"));
        page.m_packetPayloadEdit->setPlainText(QStringLiteral("HELLO_1"));
        page.saveCurrentPacket();
        page.m_packetNameEdit->setText(QStringLiteral("P2"));
        page.m_packetPayloadEdit->setPlainText(QStringLiteral("HELLO_2"));
        page.saveCurrentPacket();
        QCOMPARE(page.m_sendPackets.size(), 2);

        page.m_sendEdit->setPlainText(QStringLiteral("UNSAVED_DRAFT"));
        page.m_hexSendCheck->setChecked(false);

        page.m_packetList->setCurrentRow(0);
        QCOMPARE(page.m_packetPayloadEdit->toPlainText(), QStringLiteral("HELLO_1"));
        QCOMPARE(page.m_sendEdit->toPlainText(), QStringLiteral("UNSAVED_DRAFT"));

        page.m_packetList->setCurrentRow(1);
        QCOMPARE(page.m_packetPayloadEdit->toPlainText(), QStringLiteral("HELLO_2"));
        QCOMPARE(page.m_sendEdit->toPlainText(), QStringLiteral("UNSAVED_DRAFT"));

        page.m_packetLoadButton->click();
        QCOMPARE(page.m_sendEdit->toPlainText(), QStringLiteral("HELLO_2"));

        emit page.m_packetList->itemDoubleClicked(page.m_packetList->item(0));
        QTRY_COMPARE(peer.controlRecords(10, QStringLiteral("rx")).size(), 1);
        QCOMPARE(peer.controlRecords(10, QStringLiteral("rx")).last().bytes, QByteArrayLiteral("HELLO_1"));

        const int rxBefore = peer.controlRecords(100, QStringLiteral("rx")).size();
        page.m_packetList->selectAll();
        setNumberEditValue(page.m_packetBatchDelayEdit, 40, 0, 60000);
        QElapsedTimer batchTimer;
        batchTimer.start();
        page.m_packetBatchSendButton->click();
        QCOMPARE(page.m_pendingBatchPackets.size(), 1);
        QVERIFY(page.m_packetBatchTimer.isActive());

        QTRY_VERIFY_WITH_TIMEOUT(page.m_pendingBatchPackets.isEmpty(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(peer.controlRecords(100, QStringLiteral("rx")).size(), rxBefore + 2, 2000);
        QVERIFY2(batchTimer.elapsed() >= 30,
                 qPrintable(QStringLiteral("Batch elapsed %1 ms").arg(batchTimer.elapsed())));
        const auto rxAfter = peer.controlRecords(100, QStringLiteral("rx"));
        QCOMPARE(rxAfter.at(rxBefore).bytes, QByteArrayLiteral("HELLO_1"));
        QCOMPARE(rxAfter.at(rxBefore + 1).bytes, QByteArrayLiteral("HELLO_2"));

        for (int i = page.m_sendPackets.size(); i < MaxSendPacketItems; ++i) {
            WorkbenchPage::SendPacket pkt;
            pkt.name = QStringLiteral("Cap_%1").arg(i + 1);
            pkt.mode = QStringLiteral("text");
            pkt.payload = QStringLiteral("DATA_%1").arg(i + 1);
            pkt.lineEnding = QStringLiteral("none");
            pkt.enabled = true;
            page.m_sendPackets.append(pkt);
        }
        page.updatePacketTable();
        QCOMPARE(page.m_sendPackets.size(), MaxSendPacketItems);
        const QStringList existingNames = packetNames(page);

        page.m_packetGroupEdit->clear();
        page.m_packetNameEdit->setText(QStringLiteral("Overflow101"));
        page.m_packetPayloadEdit->setPlainText(QStringLiteral("SHOULD_NOT_REPLACE"));
        page.saveCurrentPacket();
        QCOMPARE(page.m_sendPackets.size(), MaxSendPacketItems);
        QCOMPARE(packetNames(page), existingNames);
    }
};

QTEST_MAIN(WorkbenchReliabilityTest)
#include "tst_workbench_reliability.moc"
