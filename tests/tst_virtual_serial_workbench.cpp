#include "app/control/control_protocol.h"
#include "app/control/workbench_control_service.h"
#include "app/core/app_settings.h"
#include "app/core/checksum_utils.h"
#include "app/core/script_runner.h"
#include "app/serial/virtual_serial_pair.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/settings_page.h"
#include "app/view/workbench_page.h"
#include "app/view/workbench_sessions_page.h"

#include <FluentQtWidgets/FluentQtWidgets.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtCore/QTranslator>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <cmath>

class VirtualSerialWorkbenchTest : public QObject
{
    Q_OBJECT

  private:
    static FluentQt::SwitchSettingCard *pairSwitch(SettingsPage &settings)
    {
        return settings.findChild<FluentQt::SwitchSettingCard *>(QStringLiteral("virtualSerialPairSwitch"));
    }

    static void connectUi(WorkbenchPage &page, const QString &port)
    {
        page.m_portCombo->setCurrentIndex(page.m_portCombo->findData(port));
        page.m_connectButton->click();
    }

    static void addReply(WorkbenchPage &page, const QString &pattern, const QString &response, int delayMs = 0)
    {
        WorkbenchPage::AutoReplyRule rule;
        rule.name = QStringLiteral("virtual test");
        rule.enabled = true;
        rule.matchMode = QStringLiteral("text");
        rule.pattern = pattern;
        rule.responseMode = QStringLiteral("text");
        rule.responsePayload = response;
        rule.lineEnding = QStringLiteral("none");
        rule.delayMs = delayMs;
        page.m_autoReplyRules.append(rule);
    }

  private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(app);
        Q_INIT_RESOURCE(fluentqtwidgets);
        FluentQt::FluentConfig::instance()->setFileName(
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

    void settingCreatesPortsInTwoRealSessions()
    {
        WorkbenchSessionsPage sessions;
        auto *tabs = sessions.findChild<FluentQt::TabWidget *>();
        QVERIFY(tabs);
        QCOMPARE(sessions.controlSessions().size(), 1);
        tabs->tabAddRequested();
        QCOMPARE(sessions.controlSessions().size(), 2);
        auto *first = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(0).control);
        auto *second = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(1).control);
        QVERIFY(first);
        QVERIFY(second);
        SettingsPage settings;
        auto *toggle = pairSwitch(settings);
        QVERIFY(toggle);
        QVERIFY(!toggle->isChecked());
        QCOMPARE(first->m_portCombo->findData(VirtualSerialPair::portAName()), -1);
        toggle->switchButton()->toggle();
        QVERIFY(VirtualSerialPair::instance()->isEnabled());
        QVERIFY(AppSettings().value(QStringLiteral("serial/virtualPairEnabled")).toBool());
        QVERIFY(first->m_portCombo->findData(VirtualSerialPair::portAName()) >= 0);
        QVERIFY(second->m_portCombo->findData(VirtualSerialPair::portBName()) >= 0);

        connectUi(*first, VirtualSerialPair::portAName());
        connectUi(*second, VirtualSerialPair::portBName());
        QVERIFY(first->controlStatus().connected);
        QVERIFY(second->controlStatus().connected);
        first->m_hexSendCheck->setChecked(true);
        first->m_sendEdit->setPlainText(QStringLiteral("00 FF 01 80 0D 0A"));
        first->m_sendButton->click();
        QTRY_COMPARE(second->controlStatus().receivedBytes, 6);
        QCOMPARE(second->controlRecords(1, QStringLiteral("rx")).first().bytes, QByteArray::fromHex("00ff01800d0a"));
        QString error;
        QVERIFY2(second->controlSendBytes(QByteArray("hello A"), QString(), &error), qPrintable(error));
        QTRY_COMPARE(first->controlStatus().receivedBytes, 7);
        QCOMPARE(first->controlRecords(1, QStringLiteral("rx")).first().bytes, QByteArray("hello A"));
        QTRY_VERIFY(second->m_terminalView->document()->blockCount() >= 1);

        first->m_autoReconnectCheck->setChecked(true);
        second->m_autoReconnectCheck->setChecked(true);
        first->m_loopCheck->setChecked(true);
        QVERIFY(first->m_loopTimer.isActive());
        toggle->switchButton()->toggle();
        QVERIFY(!first->controlStatus().connected);
        QVERIFY(!second->controlStatus().connected);
        QVERIFY(!first->m_loopTimer.isActive());
        QVERIFY(!first->m_reconnectTimer.isActive());
        QVERIFY(!second->m_reconnectTimer.isActive());
        QCOMPARE(first->m_portCombo->findData(VirtualSerialPair::portAName()), -1);
        QCOMPARE(second->m_portCombo->findData(VirtualSerialPair::portBName()), -1);
        QVERIFY(first->currentSerialConfig().portName.isEmpty());
        QVERIFY(second->currentSerialConfig().portName.isEmpty());
        QVERIFY(!AppSettings().value(QStringLiteral("serial/virtualPairEnabled")).toBool());
        toggle->switchButton()->toggle();
        QVERIFY(!first->controlStatus().connected);
        QVERIFY(!second->controlStatus().connected);
        connectUi(*first, VirtualSerialPair::portAName());
        connectUi(*second, VirtualSerialPair::portBName());
        QVERIFY(first->controlStatus().connected);
        QVERIFY(second->controlStatus().connected);
    }

    void reconnectingDiscardsPartialProtocolFramesAndKeepsHistory()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        WorkbenchPage sender(nullptr, false, false);
        WorkbenchPage receiver(nullptr, false, false);
        AppProtocol::ProtocolTemplate item;
        item.name = QStringLiteral("Raw16");
        item.lengthSize = 0;
        item.commandSize = 0;
        item.payloadOffset = 0;
        item.payloadLength = 2;
        item.payloadFields = {{QStringLiteral("value"), 0, AppPlot::BinaryType::UInt16}};
        receiver.m_protocolTemplates = {item};
        receiver.updateProtocolTemplateCombo(0);
        receiver.m_protocolEnabledCheck->setChecked(true);
        auto *window = receiver.createQuickPlotWindow(AppProtocol::payloadParserConfig(item), &item);
        auto *plot = window->findChild<FluentQt::RealtimePlotWidget *>();
        auto *values = receiver.m_protocolAnalysisWindow->findChild<FluentQt::TableWidget *>(
            QStringLiteral("protocolAnalysisValues"));
        connectUi(sender, VirtualSerialPair::portAName());
        connectUi(receiver, VirtualSerialPair::portBName());
        QString error;
        QVERIFY(sender.controlSendBytes(QByteArray::fromHex("341201"), {}, &error));
        QTRY_COMPARE(receiver.controlStatus().receivedBytes, 3);
        QCOMPARE(plot->points(), QVector<QPointF>({QPointF(0, 4660)}));

        receiver.controlDisconnect();
        connectUi(receiver, VirtualSerialPair::portBName());
        QVERIFY(sender.controlSendBytes(QByteArray::fromHex("0203"), {}, &error));
        QTRY_COMPARE(receiver.controlStatus().receivedBytes, 5);
        QCOMPARE(plot->points(), QVector<QPointF>({QPointF(0, 4660), QPointF(1, 770)}));
        QTRY_COMPARE(values->item(0, 3)->text(), QStringLiteral("770"));
    }

    void autoReplyWorksAcrossThePair()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        addReply(second, QStringLiteral("PING"), QStringLiteral("PONG"));
        QString error;
        QVERIFY(first.controlSendBytes(QByteArray("PING"), QString(), &error));
        QTRY_COMPARE(first.controlStatus().receivedBytes, 4);
        QCOMPARE(first.controlRecords(1, QStringLiteral("rx")).first().bytes, QByteArray("PONG"));
        QCOMPARE(second.controlRecords(1, QStringLiteral("rx")).first().bytes, QByteArray("PING"));
    }

    void delayedReplyAndPartialMatchDoNotCrossConnections()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        addReply(second, QStringLiteral("PING"), QStringLiteral("OLD"), 180);
        QString error;
        QVERIFY(first.controlSendBytes(QByteArray("PING"), QString(), &error));
        QTRY_COMPARE(second.controlStatus().receivedBytes, 4);
        VirtualSerialPair::instance()->setEnabled(false);
        VirtualSerialPair::instance()->setEnabled(true);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        QTest::qWait(220);
        QCOMPARE(first.controlStatus().receivedBytes, 0);

        second.m_autoReplyRules.first().delayMs = 0;
        QVERIFY(first.controlSendBytes(QByteArray("PI"), QString(), &error));
        QTRY_COMPARE(second.m_autoReplyBuffer, QByteArray("PI"));
        VirtualSerialPair::instance()->setEnabled(false);
        VirtualSerialPair::instance()->setEnabled(true);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        QVERIFY(first.controlSendBytes(QByteArray("NG"), QString(), &error));
        QTRY_COMPARE(second.m_autoReplyBuffer, QByteArray("NG"));
        QCOMPARE(first.controlStatus().receivedBytes, 0);
    }

    void stoppedScriptCannotSendToReopenedPair()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        first.m_scriptEdit->setPlainText(QStringLiteral("serial.sleep(200); serial.sendText('OLD');"));
        first.startScript();
        QVERIFY(first.m_scriptRunning);
        VirtualSerialPair::instance()->setEnabled(false);
        VirtualSerialPair::instance()->setEnabled(true);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        QTRY_VERIFY(!first.m_scriptRunning && first.m_scriptRunner == nullptr);
        QCOMPARE(second.controlStatus().receivedBytes, 0);
    }

    void preStartScriptCancellationIsPreserved()
    {
        ScriptRunner runner;
        QSignalSpy finished(&runner, &ScriptRunner::finished);
        runner.requestStop();
        runner.runScript(QStringLiteral("while (true) {}"), QStringLiteral("cancelled.js"));
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().first().toBool());
    }

    void startupDoesNotOpenAReplacedSelection()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        AppSettings config;
        config.setValue(QStringLiteral("serial/portName"), VirtualSerialPair::portAName());
        config.setValue(QStringLiteral("serial/autoOpen"), true);
        config.sync();
        WorkbenchPage page(nullptr, true, true);
        page.m_portCombo->setCurrentIndex(page.m_portCombo->findData(VirtualSerialPair::portBName()));
        QTest::qWait(300);
        QVERIFY(!page.m_serial.isOpen());
        VirtualSerialPair::instance()->setEnabled(false);
        WorkbenchPage disabled(nullptr, true, true);
        QVERIFY(disabled.currentSerialConfig().portName.isEmpty());
        QTest::qWait(300);
        QVERIFY(!disabled.m_serial.isOpen());
    }

    void settingsSwitchStaysSynchronizedAndTranslates()
    {
        SettingsPage first;
        auto *firstSwitch = pairSwitch(first);
        QVERIFY(firstSwitch);
        firstSwitch->setChecked(true);
        SettingsPage second;
        auto *secondSwitch = pairSwitch(second);
        QVERIFY(secondSwitch);
        QVERIFY(secondSwitch->isChecked());
        secondSwitch->setChecked(false);
        QVERIFY(!firstSwitch->isChecked());
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/app/i18n/fluentserialassistant.en_US.qm")));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        SettingsPage english;
        auto *englishSwitch = pairSwitch(english);
        QVERIFY(englishSwitch);
        QCOMPARE(englishSwitch->title(), QStringLiteral("Built-in virtual serial pair"));
        QVERIFY(englishSwitch->content().contains(QStringLiteral("VIRTUAL-A")));
        QVERIFY(!englishSwitch->content().contains(QStringLiteral("两个会话")));
        english.resize(1040, 800);
        english.show();
        QCoreApplication::processEvents();
        const auto *label = englishSwitch->contentLabel();
        const QRect textBounds =
            label->fontMetrics().boundingRect(QRect(0, 0, label->width(), 1000), Qt::TextWordWrap, label->text());
        QVERIFY2(englishSwitch->rect().contains(englishSwitch->titleLabel()->geometry()),
                 qPrintable(QStringLiteral("Title bounds: %1,%2 %3x%4")
                                .arg(englishSwitch->titleLabel()->x())
                                .arg(englishSwitch->titleLabel()->y())
                                .arg(englishSwitch->titleLabel()->width())
                                .arg(englishSwitch->titleLabel()->height())));
        QVERIFY2(label->height() >= textBounds.height(),
                 qPrintable(QStringLiteral("Label %1x%2 requires height %3; card %4x%5")
                                .arg(label->width())
                                .arg(label->height())
                                .arg(textBounds.height())
                                .arg(englishSwitch->width())
                                .arg(englishSwitch->height())));
        QCoreApplication::removeTranslator(&translator);
    }

    void controlServiceClosedLoopToolchainAndFaultRecovery()
    {
        WorkbenchSessionsPage sessions;
        auto *tabs = sessions.findChild<FluentQt::TabWidget *>();
        QVERIFY(tabs);
        tabs->tabAddRequested();
        QCOMPARE(sessions.controlSessions().size(), 2);

        const QString session1Id = sessions.controlSessions().at(0).control->controlStatus().id;
        const QString session2Id = sessions.controlSessions().at(1).control->controlStatus().id;
        auto *page1 = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(0).control);
        auto *page2 = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(1).control);
        QVERIFY(page1 && page2);

        AppControl::WorkbenchControlService service(&sessions);
        const auto makeReq = [](const QString &action, const QJsonObject &params = {}) {
            QJsonObject req;
            req.insert(QStringLiteral("id"), QStringLiteral("req-1"));
            req.insert(QStringLiteral("version"), AppControl::ProtocolVersion);
            req.insert(QStringLiteral("action"), action);
            req.insert(QStringLiteral("params"), params);
            return req;
        };

        // 1. Enable virtual pair via virtual.faults (no session needed).
        const QJsonObject enableRes = service.handleRequest(
            makeReq(QStringLiteral("virtual.faults"), QJsonObject{{QStringLiteral("enablePair"), true}}));
        QVERIFY(enableRes.value(QStringLiteral("ok")).toBool());
        QVERIFY(enableRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("enabled")).toBool());

        // Connect session-1 -> VIRTUAL-A, session-2 -> VIRTUAL-B
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("serial.connect"),
                                           QJsonObject{{QStringLiteral("session"), session1Id},
                                                       {QStringLiteral("port"), VirtualSerialPair::portAName()}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("serial.connect"),
                                           QJsonObject{{QStringLiteral("session"), session2Id},
                                                       {QStringLiteral("port"), VirtualSerialPair::portBName()}}))
                    .value(QStringLiteral("ok"))
                    .toBool());

        // 2. serial.read_since: incremental cursor + maxBytes pagination + droppedBeforeCursor
        const QByteArray chunk600(600, 'A');
        QString sendError;
        QVERIFY(page2->controlSendBytes(chunk600, QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 1);
        QVERIFY(page2->controlSendBytes(chunk600, QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 2);
        QVERIFY(page2->controlSendBytes(chunk600, QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 3);

        const QJsonObject pageRes1 = service.handleRequest(makeReq(
            QStringLiteral("serial.read_since"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                             {QStringLiteral("afterRecordId"), -1},
                                                             {QStringLiteral("direction"), QStringLiteral("rx")},
                                                             {QStringLiteral("maxBytes"), 1024}}));
        QVERIFY(pageRes1.value(QStringLiteral("ok")).toBool());
        const QJsonObject r1 = pageRes1.value(QStringLiteral("result")).toObject();
        QCOMPARE(r1.value(QStringLiteral("records")).toArray().size(), 1);
        QCOMPARE(r1.value(QStringLiteral("hasMore")).toBool(), true);
        QCOMPARE(r1.value(QStringLiteral("droppedBeforeCursor")).toBool(), false);
        const qint64 firstId =
            r1.value(QStringLiteral("records")).toArray().at(0).toObject().value(QStringLiteral("id")).toInteger(-1);
        QCOMPARE(firstId, 0);

        const QJsonObject pageRes2 = service.handleRequest(makeReq(
            QStringLiteral("serial.read_since"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                             {QStringLiteral("afterRecordId"), firstId},
                                                             {QStringLiteral("direction"), QStringLiteral("rx")},
                                                             {QStringLiteral("maxBytes"), 1024}}));
        QVERIFY(pageRes2.value(QStringLiteral("ok")).toBool());
        const QJsonObject r2 = pageRes2.value(QStringLiteral("result")).toObject();
        QCOMPARE(r2.value(QStringLiteral("records")).toArray().size(), 1);
        QCOMPARE(
            r2.value(QStringLiteral("records")).toArray().at(0).toObject().value(QStringLiteral("id")).toInteger(-1),
            1);
        QCOMPARE(r2.value(QStringLiteral("hasMore")).toBool(), true);

        // 3. serial.clear preserves monotonic nextRecordId & triggers droppedBeforeCursor on old cursors
        const QJsonObject clearRes = service.handleRequest(
            makeReq(QStringLiteral("serial.clear"), QJsonObject{{QStringLiteral("session"), session1Id}}));
        QVERIFY(clearRes.value(QStringLiteral("ok")).toBool());
        const QJsonObject clearObj = clearRes.value(QStringLiteral("result")).toObject();
        QCOMPARE(clearObj.value(QStringLiteral("clearedRecords")).toInt(), 3);
        QCOMPARE(clearObj.value(QStringLiteral("firstRecordId")).toInteger(-1), 3);
        QCOMPARE(clearObj.value(QStringLiteral("nextRecordId")).toInteger(-1), 3);
        QCOMPARE(page1->controlStatus().receivedBytes, 0);

        const QJsonObject afterClearRead = service.handleRequest(
            makeReq(QStringLiteral("serial.read_since"),
                    QJsonObject{{QStringLiteral("session"), session1Id}, {QStringLiteral("afterRecordId"), 0}}));
        QVERIFY(afterClearRead.value(QStringLiteral("ok")).toBool());
        QCOMPARE(afterClearRead.value(QStringLiteral("result"))
                     .toObject()
                     .value(QStringLiteral("droppedBeforeCursor"))
                     .toBool(),
                 true);

        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("AFTER_CLEAR"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 1);
        QCOMPARE(page1->controlRecords(1, QStringLiteral("rx")).first().id, 3);
        QCOMPARE(page1->controlStatus().nextRecordId, 4);

        // 4. serial.set_lines direct + async pulse
        const QJsonObject setLinesRes = service.handleRequest(
            makeReq(QStringLiteral("serial.set_lines"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                    {QStringLiteral("dtr"), true},
                                                                    {QStringLiteral("rts"), true}}));
        QVERIFY(setLinesRes.value(QStringLiteral("ok")).toBool());
        QCOMPARE(setLinesRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("pulsed")).toBool(),
                 false);
        QCOMPARE(page1->m_dtrCheck->isChecked(), true);
        QCOMPARE(page1->m_rtsCheck->isChecked(), true);

        QJsonObject pulseResponse;
        bool pulseDone = false;
        service.handleRequest(
            makeReq(QStringLiteral("serial.set_lines"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                    {QStringLiteral("dtr"), false},
                                                                    {QStringLiteral("pulseMs"), 60}}),
            [&](const QJsonObject &resp) {
                pulseResponse = resp;
                pulseDone = true;
            });
        QVERIFY(!pulseDone);
        QCOMPARE(page1->m_dtrCheck->isChecked(), false);
        QTRY_VERIFY_WITH_TIMEOUT(pulseDone, 2000);
        QVERIFY(pulseResponse.value(QStringLiteral("ok")).toBool());
        QCOMPARE(pulseResponse.value(QStringLiteral("result")).toObject().value(QStringLiteral("pulsed")).toBool(),
                 true);
        QCOMPARE(page1->m_dtrCheck->isChecked(), true);

        // 5. Async serial.wait_for: text, hex, regex, timeout
        QJsonObject waitTextResp;
        bool waitTextDone = false;
        service.handleRequest(
            makeReq(QStringLiteral("serial.wait_for"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                   {QStringLiteral("mode"), QStringLiteral("text")},
                                                                   {QStringLiteral("pattern"), QStringLiteral("READY")},
                                                                   {QStringLiteral("timeoutMs"), 1500}}),
            [&](const QJsonObject &resp) {
                waitTextResp = resp;
                waitTextDone = true;
            });
        QTimer::singleShot(30, this, [&]() {
            QString err;
            page2->controlSendBytes(QByteArrayLiteral("BOOT READY\n"), QString(), &err);
        });
        QTRY_VERIFY_WITH_TIMEOUT(waitTextDone, 2000);
        QVERIFY(waitTextResp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(waitTextResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("matched")).toBool(),
                 true);
        QCOMPARE(waitTextResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("timedOut")).toBool(),
                 false);

        QJsonObject waitHexResp;
        bool waitHexDone = false;
        service.handleRequest(makeReq(QStringLiteral("serial.wait_for"),
                                      QJsonObject{{QStringLiteral("session"), session1Id},
                                                  {QStringLiteral("mode"), QStringLiteral("hex")},
                                                  {QStringLiteral("pattern"), QStringLiteral("DE AD BE EF")},
                                                  {QStringLiteral("timeoutMs"), 1500}}),
                              [&](const QJsonObject &resp) {
                                  waitHexResp = resp;
                                  waitHexDone = true;
                              });
        QTimer::singleShot(30, this, [&]() {
            QString err;
            page2->controlSendBytes(QByteArray::fromHex("00deadbeef11"), QString(), &err);
        });
        QTRY_VERIFY_WITH_TIMEOUT(waitHexDone, 2000);
        QVERIFY(waitHexResp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(waitHexResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("matched")).toBool(),
                 true);

        QJsonObject waitRegexResp;
        bool waitRegexDone = false;
        service.handleRequest(makeReq(QStringLiteral("serial.wait_for"),
                                      QJsonObject{{QStringLiteral("session"), session1Id},
                                                  {QStringLiteral("mode"), QStringLiteral("regex")},
                                                  {QStringLiteral("pattern"), QStringLiteral("TEMP=[0-9]+\\.[0-9]+")},
                                                  {QStringLiteral("timeoutMs"), 1500}}),
                              [&](const QJsonObject &resp) {
                                  waitRegexResp = resp;
                                  waitRegexDone = true;
                              });
        QTimer::singleShot(30, this, [&]() {
            QString err;
            page2->controlSendBytes(QByteArrayLiteral("TEMP=24.5\n"), QString(), &err);
        });
        QTRY_VERIFY_WITH_TIMEOUT(waitRegexDone, 2000);
        QVERIFY(waitRegexResp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(waitRegexResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("matched")).toBool(),
                 true);

        QJsonObject waitTimeoutResp;
        bool waitTimeoutDone = false;
        service.handleRequest(makeReq(QStringLiteral("serial.wait_for"),
                                      QJsonObject{{QStringLiteral("session"), session1Id},
                                                  {QStringLiteral("mode"), QStringLiteral("text")},
                                                  {QStringLiteral("pattern"), QStringLiteral("WILL_NOT_ARRIVE")},
                                                  {QStringLiteral("timeoutMs"), 80}}),
                              [&](const QJsonObject &resp) {
                                  waitTimeoutResp = resp;
                                  waitTimeoutDone = true;
                              });
        QTRY_VERIFY_WITH_TIMEOUT(waitTimeoutDone, 2000);
        QVERIFY(waitTimeoutResp.value(QStringLiteral("ok")).toBool());
        QCOMPARE(waitTimeoutResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("matched")).toBool(),
                 false);
        QCOMPARE(waitTimeoutResp.value(QStringLiteral("result")).toObject().value(QStringLiteral("timedOut")).toBool(),
                 true);

        // 6. plot.stats over keyValue records
        QVERIFY(service
                    .handleRequest(
                        makeReq(QStringLiteral("serial.clear"), QJsonObject{{QStringLiteral("session"), session1Id}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("plot.open"),
                                           QJsonObject{{QStringLiteral("session"), session1Id},
                                                       {QStringLiteral("protocol"), QStringLiteral("keyValue")},
                                                       {QStringLiteral("clear"), true}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("v=10\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 1);
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("v=20\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 2);
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("v=30\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 3);

        const QJsonObject plotStatsRes = service.handleRequest(
            makeReq(QStringLiteral("plot.stats"), QJsonObject{{QStringLiteral("session"), session1Id}}));
        QVERIFY(plotStatsRes.value(QStringLiteral("ok")).toBool());
        const QJsonArray channels =
            plotStatsRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("channels")).toArray();
        QCOMPARE(channels.size(), 1);
        const QJsonObject ch = channels.at(0).toObject();
        QCOMPARE(ch.value(QStringLiteral("name")).toString(), QStringLiteral("v"));
        QCOMPARE(ch.value(QStringLiteral("count")).toInteger(), 3);
        QCOMPARE(ch.value(QStringLiteral("latest")).toDouble(), 30.0);
        QCOMPARE(ch.value(QStringLiteral("min")).toDouble(), 10.0);
        QCOMPARE(ch.value(QStringLiteral("max")).toDouble(), 30.0);
        QCOMPARE(ch.value(QStringLiteral("avg")).toDouble(), 20.0);
        QCOMPARE(ch.value(QStringLiteral("peakToPeak")).toDouble(), 20.0);

        // 7. Protocol template + virtual.faults (fragmentation + corruption) + protocol.values + wait_for
        // protocol_field
        QVERIFY(service
                    .handleRequest(
                        makeReq(QStringLiteral("serial.clear"), QJsonObject{{QStringLiteral("session"), session1Id}}))
                    .value(QStringLiteral("ok"))
                    .toBool());

        AppProtocol::ProtocolTemplate proto;
        proto.name = QStringLiteral("SensorCrc");
        proto.format = AppProtocol::FrameFormat::Binary;
        proto.header = QByteArray::fromHex("AA55");
        proto.lengthOffset = 2;
        proto.lengthSize = 1;
        proto.lengthMode = AppProtocol::LengthMode::PayloadLength;
        proto.commandOffset = 3;
        proto.commandSize = 1;
        proto.addressOffset = 3;
        proto.addressSize = 1;
        proto.payloadOffset = 4;
        proto.payloadLength = 2;
        proto.checksumAlgorithm = QStringLiteral("crc16-modbus");
        proto.checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
        proto.checksumStart = 0;
        proto.payloadFields = {
            {QStringLiteral("temp"), 0, AppPlot::BinaryType::UInt16, AppPlot::ByteOrder::LittleEndian, 0.1, 0.0}};
        page1->m_protocolTemplates = {proto};
        page1->updateProtocolTemplateCombo(0);
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("protocol.select"),
                                           QJsonObject{{QStringLiteral("session"), session1Id},
                                                       {QStringLiteral("name"), QStringLiteral("SensorCrc")},
                                                       {QStringLiteral("enabled"), true}}))
                    .value(QStringLiteral("ok"))
                    .toBool());

        const auto buildFrame = [](quint8 addr, quint16 rawTemp) {
            QByteArray frame;
            frame.append(QByteArray::fromHex("AA55"));
            frame.append(char(2)); // payload len
            frame.append(static_cast<char>(addr));
            frame.append(static_cast<char>(rawTemp & 0xFF));
            frame.append(static_cast<char>((rawTemp >> 8) & 0xFF));
            const auto crc =
                AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian);
            frame.append(crc.bytes);
            return frame; // 8 bytes total
        };

        // Fragment into 4-byte chunks (2 chunks per 8-byte frame) and corrupt every 3rd chunk:
        // Frame 1 (chunks 1, 2): valid -> temp = 25.0
        // Frame 2 (chunks 3*, 4): chunk 3 corrupted -> CRC error!
        // Frame 3 (chunks 5, 6*): chunk 6 corrupted -> CRC error!
        // Frame 4 (chunks 7, 8): valid -> temp = 42.5
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("virtual.faults"),
                                           QJsonObject{{QStringLiteral("fragmentMaxBytes"), 4},
                                                       {QStringLiteral("corruptEveryNthChunk"), 3}}))
                    .value(QStringLiteral("ok"))
                    .toBool());

        QJsonObject waitFieldResp;
        bool waitFieldDone = false;
        service.handleRequest(makeReq(QStringLiteral("serial.wait_for"),
                                      QJsonObject{{QStringLiteral("session"), session1Id},
                                                  {QStringLiteral("mode"), QStringLiteral("protocol_field")},
                                                  {QStringLiteral("field"), QStringLiteral("temp")},
                                                  {QStringLiteral("address"), QStringLiteral("01")},
                                                  {QStringLiteral("minValue"), 40.0},
                                                  {QStringLiteral("maxValue"), 50.0},
                                                  {QStringLiteral("timeoutMs"), 2000}}),
                              [&](const QJsonObject &resp) {
                                  waitFieldResp = resp;
                                  waitFieldDone = true;
                              });

        QVERIFY(page2->controlSendBytes(buildFrame(0x01, 250), QString(), &sendError)); // 25.0 (below minValue)
        QVERIFY(page2->controlSendBytes(buildFrame(0x01, 450), QString(), &sendError)); // corrupted
        QVERIFY(page2->controlSendBytes(buildFrame(0x01, 460), QString(), &sendError)); // corrupted
        QVERIFY(page2->controlSendBytes(buildFrame(0x01, 425), QString(), &sendError)); // 42.5 (matches!)

        QTRY_VERIFY_WITH_TIMEOUT(waitFieldDone, 3000);
        QVERIFY(waitFieldResp.value(QStringLiteral("ok")).toBool());
        const QJsonObject waitFieldResult = waitFieldResp.value(QStringLiteral("result")).toObject();
        QCOMPARE(waitFieldResult.value(QStringLiteral("matched")).toBool(), true);
        QVERIFY(std::abs(waitFieldResult.value(QStringLiteral("fieldValue")).toDouble() - 42.5) < 1e-6);

        const QJsonObject protoValsRes = service.handleRequest(
            makeReq(QStringLiteral("protocol.values"), QJsonObject{{QStringLiteral("session"), session1Id}}));
        QVERIFY(protoValsRes.value(QStringLiteral("ok")).toBool());
        const QJsonObject protoVals = protoValsRes.value(QStringLiteral("result")).toObject();
        QCOMPARE(protoVals.value(QStringLiteral("template")).toString(), QStringLiteral("SensorCrc"));
        QCOMPARE(protoVals.value(QStringLiteral("format")).toString(), QStringLiteral("binary"));
        QCOMPARE(protoVals.value(QStringLiteral("enabled")).toBool(), true);
        QCOMPARE(protoVals.value(QStringLiteral("validFrames")).toInteger(), 2);
        QVERIFY(protoVals.value(QStringLiteral("errorFrames")).toInteger() >= 2);
        const QJsonArray devices = protoVals.value(QStringLiteral("devices")).toArray();
        QCOMPARE(devices.size(), 1);
        QCOMPARE(devices.at(0).toObject().value(QStringLiteral("address")).toString(), QStringLiteral("01"));
        QVERIFY(std::abs(devices.at(0)
                             .toObject()
                             .value(QStringLiteral("fields"))
                             .toObject()
                             .value(QStringLiteral("temp"))
                             .toDouble() -
                         42.5) < 1e-6);

        QVERIFY(
            service
                .handleRequest(makeReq(QStringLiteral("virtual.faults"), QJsonObject{{QStringLiteral("reset"), true}}))
                .value(QStringLiteral("ok"))
                .toBool());

        // 8. Async macro.run returning structured step report
        addReply(*page2, QStringLiteral("PING"), QStringLiteral("PONG"));
        WorkbenchPage::MacroStep step;
        step.name = QStringLiteral("PingCheck");
        step.mode = QStringLiteral("text");
        step.payload = QStringLiteral("PING");
        step.lineEnding = QStringLiteral("none");
        step.responseMode = QStringLiteral("text");
        step.expectedResponse = QStringLiteral("PONG");
        step.timeoutMs = 1000;
        step.delayMs = 0;
        page1->m_macroSteps = {step};
        page1->updateMacroTable(0);

        QJsonObject macroResp;
        bool macroDone = false;
        service.handleRequest(makeReq(QStringLiteral("macro.run"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                               {QStringLiteral("loops"), 2}}),
                              [&](const QJsonObject &resp) {
                                  macroResp = resp;
                                  macroDone = true;
                              });
        QTRY_VERIFY_WITH_TIMEOUT(macroDone, 4000);
        QVERIFY(macroResp.value(QStringLiteral("ok")).toBool());
        const QJsonObject macroResult = macroResp.value(QStringLiteral("result")).toObject();
        QCOMPARE(macroResult.value(QStringLiteral("passed")).toBool(), true);
        QCOMPARE(macroResult.value(QStringLiteral("totalSteps")).toInt(), 2);
        QCOMPARE(macroResult.value(QStringLiteral("failedSteps")).toInt(), 0);
        const QJsonArray macroStepsArray = macroResult.value(QStringLiteral("results")).toArray();
        QCOMPARE(macroStepsArray.size(), 2);
        QCOMPARE(macroStepsArray.at(0).toObject().value(QStringLiteral("status")).toString(), QStringLiteral("passed"));
        QCOMPARE(macroStepsArray.at(1).toObject().value(QStringLiteral("loop")).toInt(), 2);
    }

    void scriptWaitForWorksOverVirtualSerialPair()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        WorkbenchPage first(nullptr, false, false);
        WorkbenchPage second(nullptr, false, false);
        connectUi(first, VirtualSerialPair::portAName());
        connectUi(second, VirtualSerialPair::portBName());
        addReply(second, QStringLiteral("PING"), QStringLiteral("PONG"));
        addReply(second, QStringLiteral("STAT"), QStringLiteral("OK:42"));

        // Pre-seed history so we verify waitFor initializes its cursor after pre-script records.
        QString err;
        QVERIFY(second.controlSendBytes(QByteArrayLiteral("PONG"), QString(), &err));
        QTRY_COMPARE(first.controlStatus().recordCount, 1);

        first.m_scriptEdit->setPlainText(
            QStringLiteral("var sent1 = serial.sendText('PING');\n"
                           "var r1 = serial.waitFor('PONG', 2000, 'text');\n"
                           "if (!sent1 || !r1 || r1.text !== 'PONG' || r1.id <= 0) {\n"
                           "    throw new Error('text waitFor failed: ' + serial.lastError());\n"
                           "}\n"
                           "var sent2 = serial.sendText('STAT');\n"
                           "var r2 = serial.waitFor('OK:\\\\d+', 2000, 'regex');\n"
                           "if (!sent2 || !r2 || r2.text !== 'OK:42' || r2.id <= r1.id) {\n"
                           "    throw new Error('regex waitFor failed: ' + serial.lastError());\n"
                           "}\n"
                           "var r3 = serial.waitFor('4f 4b 3a 34 32', 500, 'hex', r1.id);\n"
                           "if (!r3 || r3.id !== r2.id) {\n"
                           "    throw new Error('hex waitFor with afterRecordId failed: ' + serial.lastError());\n"
                           "}\n"
                           "var r4 = serial.waitFor('NO_SUCH_REPLY', 80, 'text');\n"
                           "if (r4 !== undefined || !serial.lastError()) {\n"
                           "    throw new Error('timeout did not return undefined');\n"
                           "}\n"
                           "serial.log('SCRIPT_WAITFOR_PASSED');\n"));
        first.startScript();
        QTRY_VERIFY_WITH_TIMEOUT(!first.m_scriptRunning && first.m_scriptRunner == nullptr, 5000);
        QVERIFY2(first.m_scriptLogEdit->toPlainText().contains(QStringLiteral("SCRIPT_WAITFOR_PASSED")),
                 qPrintable(first.m_scriptLogEdit->toPlainText()));
    }

    void controlServiceTriggerAndCaptureRoundTrip()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        WorkbenchSessionsPage sessions;
        auto *tabs = sessions.findChild<FluentQt::TabWidget *>();
        QVERIFY(tabs);
        tabs->tabAddRequested();
        QCOMPARE(sessions.controlSessions().size(), 2);

        const QString session1Id = sessions.controlSessions().at(0).control->controlStatus().id;
        const QString session2Id = sessions.controlSessions().at(1).control->controlStatus().id;
        auto *page1 = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(0).control);
        auto *page2 = dynamic_cast<WorkbenchPage *>(sessions.controlSessions().at(1).control);
        QVERIFY(page1 && page2);

        AppControl::WorkbenchControlService service(&sessions);
        const auto makeReq = [](const QString &action, const QJsonObject &params = {}) {
            QJsonObject req;
            req.insert(QStringLiteral("id"), QStringLiteral("req-cap"));
            req.insert(QStringLiteral("version"), AppControl::ProtocolVersion);
            req.insert(QStringLiteral("action"), action);
            req.insert(QStringLiteral("params"), params);
            return req;
        };

        QVERIFY(service
                    .handleRequest(
                        makeReq(QStringLiteral("virtual.faults"), QJsonObject{{QStringLiteral("enablePair"), true}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("serial.connect"),
                                           QJsonObject{{QStringLiteral("session"), session1Id},
                                                       {QStringLiteral("port"), VirtualSerialPair::portAName()}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QVERIFY(service
                    .handleRequest(makeReq(QStringLiteral("serial.connect"),
                                           QJsonObject{{QStringLiteral("session"), session2Id},
                                                       {QStringLiteral("port"), VirtualSerialPair::portBName()}}))
                    .value(QStringLiteral("ok"))
                    .toBool());

        // 1. Arm text trigger via trigger.configure with custom snapshotDir.
        const QJsonObject armRes = service.handleRequest(makeReq(
            QStringLiteral("trigger.configure"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                             {QStringLiteral("armed"), true},
                                                             {QStringLiteral("mode"), QStringLiteral("text")},
                                                             {QStringLiteral("pattern"), QStringLiteral("FAULT_CODE")},
                                                             {QStringLiteral("preWindowMs"), 5000},
                                                             {QStringLiteral("postWindowMs"), 60},
                                                             {QStringLiteral("singleShot"), true},
                                                             {QStringLiteral("autoFreeze"), true},
                                                             {QStringLiteral("autoSaveSnapshot"), true},
                                                             {QStringLiteral("snapshotDir"), tempDir.path()}}));
        QVERIFY(armRes.value(QStringLiteral("ok")).toBool());
        QCOMPARE(armRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("armed")).toBool(), true);
        QCOMPARE(armRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("hitCount")).toInt(), 0);

        // Send pre-trigger, trigger, and post-trigger traffic.
        QString sendError;
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("BOOT_OK\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 1);
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("FAULT_CODE=42\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 2);
        QVERIFY(page2->controlSendBytes(QByteArrayLiteral("POST_INFO\n"), QString(), &sendError));
        QTRY_COMPARE(page1->controlStatus().recordCount, 3);

        // Wait for post-window finalization and verify trigger.status.
        QTRY_VERIFY_WITH_TIMEOUT(service.handleRequest(makeReq(QStringLiteral("trigger.status"),
                                                               QJsonObject{{QStringLiteral("session"), session1Id}}))
                                         .value(QStringLiteral("result"))
                                         .toObject()
                                         .value(QStringLiteral("hitCount"))
                                         .toInt() == 1,
                                 3000);

        const QJsonObject statusRes = service.handleRequest(
            makeReq(QStringLiteral("trigger.status"), QJsonObject{{QStringLiteral("session"), session1Id}}));
        QVERIFY(statusRes.value(QStringLiteral("ok")).toBool());
        const QJsonObject statusObj = statusRes.value(QStringLiteral("result")).toObject();
        QCOMPARE(statusObj.value(QStringLiteral("armed")).toBool(), false);
        QCOMPARE(statusObj.value(QStringLiteral("capturingPostWindow")).toBool(), false);
        QCOMPARE(statusObj.value(QStringLiteral("hitCount")).toInt(), 1);
        const QString snapPath = statusObj.value(QStringLiteral("lastSnapshotPath")).toString();
        QVERIFY(!snapPath.isEmpty());
        QVERIFY(QFileInfo::exists(snapPath));
        const QJsonArray events = statusObj.value(QStringLiteral("events")).toArray();
        QCOMPARE(events.size(), 1);
        QVERIFY(events.at(0).toObject().value(QStringLiteral("capturedRecordCount")).toInt() >= 2);
        QVERIFY(page1->m_pauseCheck->isChecked());

        // 2. Save current session via capture.save.
        const QString exportedPath = tempDir.filePath(QStringLiteral("exported.fsacap"));
        const QJsonObject saveRes = service.handleRequest(
            makeReq(QStringLiteral("capture.save"),
                    QJsonObject{{QStringLiteral("session"), session1Id}, {QStringLiteral("path"), exportedPath}}));
        QVERIFY(saveRes.value(QStringLiteral("ok")).toBool());
        const QJsonObject saveObj = saveRes.value(QStringLiteral("result")).toObject();
        QCOMPARE(saveObj.value(QStringLiteral("recordCount")).toInt(), 3);
        QVERIFY(saveObj.value(QStringLiteral("bytesWritten")).toInteger() > 0);
        QVERIFY(QFileInfo::exists(exportedPath));

        // 3. Clear session and reload via capture.load (instantReplay = true).
        QVERIFY(service
                    .handleRequest(
                        makeReq(QStringLiteral("serial.clear"), QJsonObject{{QStringLiteral("session"), session1Id}}))
                    .value(QStringLiteral("ok"))
                    .toBool());
        QCOMPARE(page1->controlStatus().recordCount, 0);

        const QJsonObject loadRes = service.handleRequest(
            makeReq(QStringLiteral("capture.load"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                {QStringLiteral("path"), exportedPath},
                                                                {QStringLiteral("instantReplay"), true}}));
        QVERIFY(loadRes.value(QStringLiteral("ok")).toBool());
        const QJsonObject loadObj = loadRes.value(QStringLiteral("result")).toObject();
        QCOMPARE(loadObj.value(QStringLiteral("recordCount")).toInt(), 3);
        QCOMPARE(loadObj.value(QStringLiteral("replayedRecords")).toInt(), 3);
        QCOMPARE(page1->controlStatus().recordCount, 3);

        const QJsonObject recordsRes = service.handleRequest(
            makeReq(QStringLiteral("serial.records"),
                    QJsonObject{{QStringLiteral("session"), session1Id}, {QStringLiteral("limit"), 10}}));
        QVERIFY(recordsRes.value(QStringLiteral("ok")).toBool());
        const QJsonArray recs =
            recordsRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("records")).toArray();
        QCOMPARE(recs.size(), 3);
        QVERIFY(recs.at(0).toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("BOOT_OK")));
        QVERIFY(
            recs.at(1).toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("FAULT_CODE=42")));
        QVERIFY(recs.at(2).toObject().value(QStringLiteral("text")).toString().contains(QStringLiteral("POST_INFO")));

        // 4. Reload paused (instantReplay = false) and test disarm via trigger.configure.
        const QJsonObject loadPausedRes = service.handleRequest(
            makeReq(QStringLiteral("capture.load"), QJsonObject{{QStringLiteral("session"), session1Id},
                                                                {QStringLiteral("path"), exportedPath},
                                                                {QStringLiteral("instantReplay"), false}}));
        QVERIFY(loadPausedRes.value(QStringLiteral("ok")).toBool());
        QCOMPARE(
            loadPausedRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("replayedRecords")).toInt(),
            0);
        QCOMPARE(loadPausedRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("recordCount")).toInt(),
                 3);

        const QJsonObject disarmRes = service.handleRequest(
            makeReq(QStringLiteral("trigger.configure"),
                    QJsonObject{{QStringLiteral("session"), session1Id}, {QStringLiteral("armed"), false}}));
        QVERIFY(disarmRes.value(QStringLiteral("ok")).toBool());
        QCOMPARE(disarmRes.value(QStringLiteral("result")).toObject().value(QStringLiteral("armed")).toBool(), false);
    }
};

QTEST_MAIN(VirtualSerialWorkbenchTest)
#include "tst_virtual_serial_workbench.moc"
