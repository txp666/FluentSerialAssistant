#include "app/serial/virtual_serial_pair.h"
#include "app/view/workbench/workbench_page_internal.h"

#include <QtCore/QTranslator>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

using namespace WorkbenchPagePrivate;

class AutoReplyTest : public QObject
{
    Q_OBJECT

  private:
    static void fillRule(WorkbenchPage &page, const QString &name, const QString &pattern, const QString &payload)
    {
        page.m_autoReplyNameEdit->setText(name);
        page.m_autoReplyPatternEdit->setText(pattern);
        page.m_autoReplyPayloadEdit->setPlainText(payload);
    }

    static void addRule(WorkbenchPage &page, int number)
    {
        page.m_autoReplyNewButton->click();
        fillRule(page, QStringLiteral("Rule %1").arg(number), QStringLiteral("request%1").arg(number),
                 QStringLiteral("response%1").arg(number));
        page.m_autoReplySaveButton->click();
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

    void createFourRulesAndEditSelectedRule()
    {
        WorkbenchPage page(nullptr, false, false);
        QCOMPARE(page.m_autoReplyList->currentRow(), -1);
        QCOMPARE(page.m_autoReplySaveButton->text(), AppI18n::text("添加"));
        for (int number = 1; number <= 4; ++number) {
            addRule(page, number);
            QCOMPARE(page.m_autoReplyRules.size(), number);
            QCOMPARE(page.m_autoReplyList->count(), number);
            // Adding leaves a blank editor for the next rule.
            QCOMPARE(page.m_autoReplyList->currentRow(), -1);
            QCOMPARE(page.m_autoReplySaveButton->text(), AppI18n::text("添加"));
            QVERIFY(page.m_autoReplyNameEdit->text().isEmpty());
            QVERIFY(page.m_autoReplyPatternEdit->text().isEmpty());
            QVERIFY(page.m_autoReplyPayloadEdit->toPlainText().isEmpty());
        }

        page.m_autoReplyList->setCurrentRow(1);
        QCOMPARE(page.m_autoReplyPatternEdit->text(), QStringLiteral("request2"));
        QCOMPARE(page.m_autoReplySaveButton->text(), AppI18n::text("保存"));
        fillRule(page, QStringLiteral("Edited"), QStringLiteral("changed"), QStringLiteral("new reply"));
        page.m_autoReplySaveButton->click();
        QCOMPARE(page.m_autoReplyRules.size(), 4);
        QCOMPARE(page.m_autoReplyRules.at(1).pattern, QStringLiteral("changed"));
        QCOMPARE(page.m_autoReplyRules.at(0).pattern, QStringLiteral("request1"));
        QCOMPARE(page.m_autoReplyRules.at(2).pattern, QStringLiteral("request3"));
        QCOMPARE(page.m_autoReplyRules.at(3).pattern, QStringLiteral("request4"));
    }

    void newRuleResetsEditorAndSurvivesRefresh()
    {
        WorkbenchPage page(nullptr, false, false);
        addRule(page, 1);
        page.m_autoReplyEnabledCheck->setChecked(false);
        page.m_autoReplyMatchModeCombo->setCurrentIndex(1);
        page.m_autoReplyResponseModeCombo->setCurrentIndex(1);
        page.m_autoReplyLineEndingCombo->setCurrentIndex(3);
        setNumberEditValue(page.m_autoReplyDelayEdit, 123, 0, 600000);
        page.m_autoReplyNewButton->click();

        QCOMPARE(page.m_autoReplyList->currentRow(), -1);
        QVERIFY(page.m_autoReplyNameEdit->text().isEmpty());
        QVERIFY(page.m_autoReplyPatternEdit->text().isEmpty());
        QVERIFY(page.m_autoReplyPayloadEdit->toPlainText().isEmpty());
        QVERIFY(page.m_autoReplyEnabledCheck->isChecked());
        QCOMPARE(page.m_autoReplyMatchModeCombo->currentIndex(), 0);
        QCOMPARE(page.m_autoReplyResponseModeCombo->currentIndex(), 0);
        QCOMPARE(page.m_autoReplyLineEndingCombo->currentIndex(), 0);
        QCOMPARE(numberEditValue(page.m_autoReplyDelayEdit, -1, 0, 600000), 0);
        QVERIFY(!page.m_autoReplyDeleteButton->isEnabled());
        QVERIFY(!page.m_autoReplyUpButton->isEnabled());
        QVERIFY(!page.m_autoReplyDownButton->isEnabled());

        fillRule(page, QStringLiteral("Rule 1"), QStringLiteral("second"), QStringLiteral("second reply"));
        page.updateAutoReplyTable(page.m_autoReplyList->currentRow());
        QCOMPARE(page.m_autoReplyList->currentRow(), -1);
        QCOMPARE(page.m_autoReplyPatternEdit->text(), QStringLiteral("second"));
        page.m_autoReplySaveButton->click();
        QCOMPARE(page.m_autoReplyRules.size(), 2);
        QCOMPARE(page.m_autoReplyRules.at(0).pattern, QStringLiteral("request1"));
        QCOMPARE(page.m_autoReplyRules.at(1).pattern, QStringLiteral("second"));
    }

    void savedRulesReloadAndReorder()
    {
        WorkbenchPage page(nullptr, false, false);
        for (int number = 1; number <= 4; ++number) {
            addRule(page, number);
        }
        page.m_autoReplyList->setCurrentRow(3);
        page.m_autoReplyUpButton->click();
        QCOMPARE(page.m_autoReplyList->currentRow(), 2);
        QCOMPARE(page.m_autoReplyRules.at(2).pattern, QStringLiteral("request4"));

        WorkbenchPage restored(nullptr, true, false);
        QCOMPARE(restored.m_autoReplyRules.size(), 4);
        QCOMPARE(restored.m_autoReplyList->count(), 4);
        QCOMPARE(restored.m_autoReplyList->currentRow(), 0);
        QCOMPARE(restored.m_autoReplyPatternEdit->text(), QStringLiteral("request1"));
        for (int row = 0; row < 4; ++row) {
            QCOMPARE(restored.m_autoReplyRules.at(row).pattern, page.m_autoReplyRules.at(row).pattern);
            QCOMPARE(restored.m_autoReplyRules.at(row).responsePayload, page.m_autoReplyRules.at(row).responsePayload);
            QVERIFY(restored.autoReplyRuleMatches(restored.m_autoReplyRules.at(row),
                                                  page.m_autoReplyRules.at(row).pattern.toUtf8()));
        }
    }

    void deleteKeepsSelectionAndEditorInSync()
    {
        WorkbenchPage page(nullptr, false, false);
        for (int number = 1; number <= 3; ++number) {
            addRule(page, number);
        }
        page.m_autoReplyList->setCurrentRow(1);
        page.m_autoReplyDeleteButton->click();
        QCOMPARE(page.m_autoReplyRules.size(), 2);
        QCOMPARE(page.m_autoReplyList->currentRow(), 1);
        QCOMPARE(page.m_autoReplyPatternEdit->text(), QStringLiteral("request3"));
        page.m_autoReplySaveButton->click();
        QCOMPARE(page.m_autoReplyRules.at(1).pattern, QStringLiteral("request3"));
        page.m_autoReplyDeleteButton->click();
        QCOMPARE(page.m_autoReplyPatternEdit->text(), QStringLiteral("request1"));
        page.m_autoReplyDeleteButton->click();
        QCOMPARE(page.m_autoReplyList->currentRow(), -1);
        QVERIFY(page.m_autoReplyPatternEdit->text().isEmpty());
        QCOMPARE(page.m_autoReplySaveButton->text(), AppI18n::text("添加"));
    }

    void copyStartsANewRuleFromTheSelectedOne()
    {
        WorkbenchPage page(nullptr, false, false);
        QVERIFY(!page.m_autoReplyCopyButton->isEnabled());
        addRule(page, 1);
        addRule(page, 2);
        page.m_autoReplyList->setCurrentRow(0);
        page.m_autoReplyMatchModeCombo->setCurrentIndex(
            page.m_autoReplyMatchModeCombo->findData(QStringLiteral("hex")));
        fillRule(page, QStringLiteral("Rule 1"), QStringLiteral("51 31 0D"), QStringLiteral("response1"));
        setNumberEditValue(page.m_autoReplyDelayEdit, 20, 0, 600000);
        page.m_autoReplySaveButton->click();
        QVERIFY(page.m_autoReplyCopyButton->isEnabled());

        // Unsaved edits stay with the original; the copy starts from what was saved.
        page.m_autoReplyPayloadEdit->setPlainText(QStringLiteral("unsaved"));
        page.m_autoReplyCopyButton->click();
        QCOMPARE(page.m_autoReplyRules.size(), 2);
        QCOMPARE(page.m_autoReplyList->currentRow(), -1);
        QCOMPARE(page.m_autoReplySaveButton->text(), AppI18n::text("添加"));
        QVERIFY(!page.m_autoReplyCopyButton->isEnabled());
        QCOMPARE(page.m_autoReplyNameEdit->text(), AppI18n::text("%1 副本").arg(QStringLiteral("Rule 1")));
        QCOMPARE(page.m_autoReplyMatchModeCombo->currentData().toString(), QStringLiteral("hex"));
        QCOMPARE(page.m_autoReplyPatternEdit->text(), QStringLiteral("51 31 0D"));
        QCOMPARE(page.m_autoReplyPayloadEdit->toPlainText(), QStringLiteral("response1"));
        QCOMPARE(numberEditValue(page.m_autoReplyDelayEdit, -1, 0, 600000), 20);

        page.m_autoReplyPatternEdit->setText(QStringLiteral("51 32 0D"));
        page.m_autoReplySaveButton->click();
        QCOMPARE(page.m_autoReplyRules.size(), 3);
        const WorkbenchPage::AutoReplyRule &copy = page.m_autoReplyRules.at(2);
        QCOMPARE(copy.name, AppI18n::text("%1 副本").arg(QStringLiteral("Rule 1")));
        QCOMPARE(copy.matchMode, QStringLiteral("hex"));
        QCOMPARE(copy.pattern, QStringLiteral("51 32 0D"));
        QCOMPARE(copy.responsePayload, QStringLiteral("response1"));
        QCOMPARE(copy.delayMs, 20);
        QCOMPARE(page.m_autoReplyRules.at(0).pattern, QStringLiteral("51 31 0D"));
        QCOMPARE(page.m_autoReplyRules.at(0).responsePayload, QStringLiteral("response1"));
    }

    void wheelScrollsTheRuleListBeforeTheSidePanel()
    {
        WorkbenchPage page(nullptr, false, false);
        for (int number = 1; number <= 8; ++number) {
            addRule(page, number);
        }
        page.resize(1200, 720);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        FluentQt::ExpandSettingCard *card = nullptr;
        for (QWidget *parent = page.m_autoReplyList; !card && parent; parent = parent->parentWidget()) {
            card = qobject_cast<FluentQt::ExpandSettingCard *>(parent);
        }
        QVERIFY(card);
        card->setExpanded(true);
        auto *animation = card->findChild<QVariantAnimation *>(QStringLiteral("expandSettingCardAnimation"));
        QVERIFY(animation);
        QTRY_COMPARE(animation->state(), QAbstractAnimation::Stopped);

        auto *listBar = page.m_autoReplyList->verticalScrollBar();
        auto *panelBar = page.m_sideScroll->verticalScrollBar();
        QTRY_VERIFY(listBar->maximum() > 0);
        listBar->setValue(0);
        panelBar->setValue(0);
        QTRY_VERIFY(panelBar->maximum() > 0);
        const auto scrollDown = [&page]() {
            QWidget *viewport = page.m_autoReplyList->viewport();
            const QPointF position = QRectF(viewport->rect()).center();
            QWheelEvent event(position, viewport->mapToGlobal(position), QPoint(), QPoint(0, -120), Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(viewport, &event);
        };

        scrollDown();
        QTRY_VERIFY(listBar->value() > 0);
        QCOMPARE(panelBar->value(), 0);

        // At the end of the list the panel takes over.
        listBar->setValue(listBar->maximum());
        scrollDown();
        QTRY_VERIFY(panelBar->value() > 0);
        QCOMPARE(listBar->value(), listBar->maximum());
    }

    void copyingSessionPreservesDraftOrSelectedRule()
    {
        WorkbenchPage source(nullptr, false, false);
        addRule(source, 1);
        addRule(source, 2);
        source.m_autoReplyList->setCurrentRow(1);
        WorkbenchPage copied(nullptr, false, false);
        copied.copySessionConfigFrom(source);
        QCOMPARE(copied.m_autoReplyList->currentRow(), 1);
        fillRule(copied, QStringLiteral("Edited"), QStringLiteral("edited"), QStringLiteral("reply"));
        copied.m_autoReplySaveButton->click();
        QCOMPARE(copied.m_autoReplyRules.size(), 2);
        QCOMPARE(copied.m_autoReplyRules.at(1).pattern, QStringLiteral("edited"));
        // Sessions share the saved rules, so the source sees the edit too.
        QCOMPARE(source.m_autoReplyRules.at(1).pattern, QStringLiteral("edited"));

        source.m_autoReplyNewButton->click();
        fillRule(source, QStringLiteral("Draft"), QStringLiteral("draft"), QStringLiteral("reply"));
        copied.copySessionConfigFrom(source);
        QCOMPARE(copied.m_autoReplyList->currentRow(), -1);
        QCOMPARE(copied.m_autoReplyPatternEdit->text(), QStringLiteral("draft"));
        copied.m_autoReplySaveButton->click();
        QCOMPARE(copied.m_autoReplyRules.size(), 3);
        QCOMPARE(copied.m_autoReplyRules.at(2).pattern, QStringLiteral("draft"));
    }

    void allMatchingEnabledRulesReply()
    {
        WorkbenchPage page(nullptr, false, false);
        const QStringList modes = {QStringLiteral("text"), QStringLiteral("regex"), QStringLiteral("hex"),
                                   QStringLiteral("text")};
        const QStringList patterns = {QStringLiteral("PING"), QStringLiteral("^P.NG$"), QStringLiteral("50 49 4E 47"),
                                      QStringLiteral("PING")};
        for (int row = 0; row < modes.size(); ++row) {
            page.m_autoReplyNewButton->click();
            fillRule(page, modes.at(row), patterns.at(row), QStringLiteral("reply%1").arg(row));
            page.m_autoReplyMatchModeCombo->setCurrentIndex(page.m_autoReplyMatchModeCombo->findData(modes.at(row)));
            page.m_autoReplyEnabledCheck->setChecked(row != 3);
            page.m_autoReplySaveButton->click();
        }
        QCOMPARE(page.m_autoReplyRules.size(), 4);

        // The device sits on the other end of the built-in virtual pair, so the
        // request arrives in two reads on every platform.
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController device;
        SerialPortConfig config;
        config.portName = VirtualSerialPair::portAName();
        QVERIFY2(device.openPort(config), qPrintable(device.errorString()));
        config.portName = VirtualSerialPair::portBName();
        QVERIFY2(page.m_serial.openPort(config), qPrintable(page.m_serial.errorString()));
        QSignalSpy replies(&device, &SerialController::dataReceived);
        QVERIFY(device.writeData(QByteArrayLiteral("PI")));
        QTRY_COMPARE(page.m_autoReplyBuffer, QByteArrayLiteral("PI"));
        QVERIFY(device.writeData(QByteArrayLiteral("NG")));

        const auto received = [&replies]() {
            QByteArray bytes;
            for (const QList<QVariant> &arguments : replies) {
                bytes.append(arguments.at(0).toByteArray());
            }
            return bytes;
        };
        QTRY_COMPARE(received(), QByteArrayLiteral("reply0reply1reply2"));
        QVERIFY(page.m_autoReplyBuffer.isEmpty());
        page.m_serial.closePort();
    }

    void unmatchedDataKeepsOnlyRecentBytes()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_autoReplyNewButton->click();
        fillRule(page, QStringLiteral("ping"), QStringLiteral("PING"), QStringLiteral("PONG"));
        page.m_autoReplySaveButton->click();
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController device;
        SerialPortConfig config;
        config.portName = VirtualSerialPair::portAName();
        QVERIFY(device.openPort(config));
        config.portName = VirtualSerialPair::portBName();
        QVERIFY(page.m_serial.openPort(config));
        QSignalSpy replies(&device, &SerialController::dataReceived);

        // Every read rescans the buffer, so unmatched traffic must not pile up.
        const QByteArray noise(1024, 'x');
        for (int read = 0; read < 64; ++read) {
            page.handleReceivedData(noise);
            QVERIFY(page.m_autoReplyBuffer.size() <= MaxAutoReplyBufferBytes);
        }
        page.handleReceivedData(QByteArrayLiteral("PI"));
        page.handleReceivedData(QByteArrayLiteral("NG"));
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first().first().toByteArray(), QByteArrayLiteral("PONG"));
        QVERIFY(page.m_autoReplyBuffer.isEmpty());
        page.m_serial.closePort();
    }

    void englishButtonLabels()
    {
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/app/i18n/fluentserialassistant.en_US.qm")));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        WorkbenchPage page(nullptr, false, false);
        QCOMPARE(page.m_autoReplyNewButton->text(), QStringLiteral("New"));
        QCOMPARE(page.m_autoReplyCopyButton->text(), QStringLiteral("Copy"));
        QCOMPARE(page.m_autoReplySaveButton->text(), QStringLiteral("Add"));
        addRule(page, 1);
        QCOMPARE(page.m_autoReplySaveButton->text(), QStringLiteral("Add"));
        page.m_autoReplyList->setCurrentRow(0);
        QCOMPARE(page.m_autoReplySaveButton->text(), QStringLiteral("Save"));
        page.m_autoReplyNewButton->click();
        QCOMPARE(page.m_autoReplySaveButton->text(), QStringLiteral("Add"));
        QCoreApplication::removeTranslator(&translator);
    }

    void stickyBackToBackCommandsTriggerAllReplies()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_autoReplyNewButton->click();
        fillRule(page, QStringLiteral("ping"), QStringLiteral("PING"), QStringLiteral("PONG"));
        page.m_autoReplySaveButton->click();
        page.m_autoReplyNewButton->click();
        fillRule(page, QStringLiteral("help"), QStringLiteral("HELP"), QStringLiteral("INFO"));
        page.m_autoReplySaveButton->click();

        VirtualSerialPair::instance()->setEnabled(true);
        SerialController device;
        SerialPortConfig config;
        config.portName = VirtualSerialPair::portAName();
        QVERIFY2(device.openPort(config), qPrintable(device.errorString()));
        config.portName = VirtualSerialPair::portBName();
        QVERIFY2(page.m_serial.openPort(config), qPrintable(page.m_serial.errorString()));
        QSignalSpy replies(&device, &SerialController::dataReceived);

        const auto received = [&replies]() {
            QByteArray bytes;
            for (const QList<QVariant> &arguments : replies) {
                bytes.append(arguments.at(0).toByteArray());
            }
            return bytes;
        };

        QVERIFY(device.writeData(QByteArrayLiteral("PING\nHELP\n")));
        QTRY_VERIFY(received().contains("PONG") && received().contains("INFO"));

        replies.clear();
        QVERIFY(device.writeData(QByteArrayLiteral("PING\nPING\n")));
        QTRY_COMPARE(received(), QByteArrayLiteral("PONGPONG"));
        page.m_serial.closePort();
    }
};

QTEST_MAIN(AutoReplyTest)
#include "tst_auto_reply.moc"
