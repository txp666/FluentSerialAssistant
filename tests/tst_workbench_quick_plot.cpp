#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/core/font_preferences.h"
#include "app/view/data_table_window.h"
#include "app/view/plot_measurement_overlay.h"
#include "app/view/plot_parser_dialog.h"
#include "app/view/protocol_template_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/workbench_page.h"

#include <FluentQtWidgets/FluentQtWidgets.h>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>

#include <cmath>
#include <limits>

class WorkbenchQuickPlotTest : public QObject
{
    Q_OBJECT

    struct DialogResult
    {
        bool seen = false;
        bool requiresChoice = false;
        bool chosen = false;
        bool accepted = false;
    };

    QuickPlotWindow *openFromToolbar(WorkbenchPage &page, AppPlot::Protocol protocol, const QString &fields,
                                     bool cancel, DialogResult *result)
    {
        QTimer::singleShot(0, &page, [protocol, fields, cancel, result]() {
            auto *dialog = qobject_cast<PlotParserDialog *>(QApplication::activeModalWidget());
            if (!dialog) {
                return;
            }
            result->seen = true;
            auto *combo = dialog->findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
            auto *apply = dialog->findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
            auto *fieldEdit = dialog->findChild<FluentQt::LineEdit *>(QStringLiteral("plotFieldsEdit"));
            result->requiresChoice = combo && combo->currentData().toString().isEmpty() && apply && !apply->isEnabled();
            if (cancel || !combo || !apply || !fieldEdit) {
                dialog->reject();
                return;
            }
            combo->setCurrentIndex(combo->findData(AppPlot::protocolKey(protocol)));
            fieldEdit->setText(fields);
            result->chosen = combo->currentData().toString() == AppPlot::protocolKey(protocol);
            apply->click();
            result->accepted = dialog->result() == QDialog::Accepted;
            // Fail an invalid configuration without leaving the modal event loop blocked.
            if (!result->accepted) {
                dialog->reject();
            }
        });
        page.showQuickPlotWindow();
        return page.m_quickPlotWindow;
    }

    static AppPlot::ParserConfig keyValueParser(const QString &field)
    {
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        parser.fields = {field};
        return parser;
    }

    static QByteArray checkedFrame()
    {
        QByteArray frame = QByteArray::fromHex("AA550310010203");
        frame +=
            AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian).bytes;
        return frame;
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
        AppSettings settings;
        settings.clear();
        settings.setValue(QStringLiteral("terminal/maxRecords"), 1000);
    }

    void canceledCreationDoesNotPlotOrReplayReceivedHistory()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_pauseCheck->setChecked(true);
        for (int index = 0; index < 1200; ++index) {
            page.handleReceivedData(QByteArray::number(index));
        }
        QCOMPARE(page.m_records.size(), 1000);
        DialogResult canceled;
        QVERIFY(!openFromToolbar(page, AppPlot::Protocol::Numbers, {}, true, &canceled));
        QVERIFY(canceled.seen);
        QVERIFY(canceled.requiresChoice);
        QVERIFY(page.m_quickPlotWindows.isEmpty());
        page.handleReceivedData(QByteArray("9"));

        DialogResult selected;
        auto *window = openFromToolbar(page, AppPlot::Protocol::Numbers, {}, false, &selected);
        QVERIFY(selected.seen && selected.requiresChoice && selected.chosen && selected.accepted);
        QVERIFY(window);
        QVERIFY(window->isPlottingActive());
        QCOMPARE(window->m_rows.size(), 0);
        QCOMPARE(window->m_plot->sampleCount(), 0);
        page.handleReceivedData(QByteArray("1"));
        page.appendRecord(WorkbenchPage::RecordDirection::Tx, QByteArray("99"));
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 1)}));
    }

    void everyToolbarClickRequiresChoiceAndCreatesANewWindow()
    {
        WorkbenchPage page(nullptr, false, false);
        DialogResult firstChoice;
        auto *first =
            openFromToolbar(page, AppPlot::Protocol::KeyValue, QStringLiteral("temperature"), false, &firstChoice);
        QVERIFY(firstChoice.seen && firstChoice.requiresChoice && firstChoice.accepted);
        QVERIFY(first);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        QCOMPARE(first->m_rows.size(), 1);

        DialogResult secondChoice;
        auto *second =
            openFromToolbar(page, AppPlot::Protocol::KeyValue, QStringLiteral("pressure"), false, &secondChoice);
        QVERIFY(secondChoice.seen && secondChoice.requiresChoice && secondChoice.accepted);
        QVERIFY(second);
        QVERIFY(second != first);
        QVERIFY(second->windowTitle() != first->windowTitle());
        QCOMPARE(page.m_quickPlotWindows.size(), 2);
        QCOMPARE(second->m_rows.size(), 0);
        page.handleReceivedData(QByteArray("temperature=21 pressure=8"));
        QCOMPARE(first->m_plot->points(), QVector<QPointF>({QPointF(0, 20), QPointF(1, 21)}));
        QCOMPARE(second->m_plot->points(), QVector<QPointF>({QPointF(0, 8)}));
        QCOMPARE(first->m_channelNames, QVector<QString>({QStringLiteral("temperature")}));
        QCOMPARE(second->m_channelNames, QVector<QString>({QStringLiteral("pressure")}));

        first->showMinimized();
        DialogResult thirdChoice;
        auto *third = openFromToolbar(page, AppPlot::Protocol::Numbers, {}, false, &thirdChoice);
        QVERIFY(thirdChoice.requiresChoice && thirdChoice.accepted);
        QVERIFY(third && third != first && third != second);
        QVERIFY(first->isMinimized());
        QCOMPARE(page.m_quickPlotWindows.size(), 3);
        DialogResult canceled;
        QCOMPARE(openFromToolbar(page, AppPlot::Protocol::Json, {}, true, &canceled), third);
        QVERIFY(canceled.requiresChoice);
        QCOMPARE(page.m_quickPlotWindows.size(), 3);
    }

    void independentWindowsSupportAllParserTypes_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::addColumn<QByteArray>("frame");
        QTest::addColumn<double>("firstValue");
        QTest::newRow("numbers") << int(AppPlot::Protocol::Numbers) << QByteArray("20 7") << 20.0;
        QTest::newRow("delimited") << int(AppPlot::Protocol::Delimited) << QByteArray("20,7") << 20.0;
        QTest::newRow("key-value") << int(AppPlot::Protocol::KeyValue) << QByteArray("temperature=20") << 20.0;
        QTest::newRow("json") << int(AppPlot::Protocol::Json) << QByteArray("{\"temperature\":20}") << 20.0;
        QTest::newRow("binary") << int(AppPlot::Protocol::Binary) << QByteArray::fromHex("1407") << 20.0;
    }

    void independentWindowsSupportAllParserTypes()
    {
        QFETCH(int, protocol);
        QFETCH(QByteArray, frame);
        QFETCH(double, firstValue);
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = static_cast<AppPlot::Protocol>(protocol);
        auto *first = page.createQuickPlotWindow(parser);
        auto *second = page.createQuickPlotWindow(parser);
        QVERIFY(first && second && first != second);
        page.handleReceivedData(frame);
        QCOMPARE(first->m_rows.size(), 1);
        QCOMPARE(second->m_rows.size(), 1);
        QCOMPARE(first->m_rows.first().values.first(), firstValue);
        QCOMPARE(second->m_rows.first().values.first(), firstValue);
        QCOMPARE(first->m_channelTable->rowCount(), first->m_channelCount);
        QCOMPARE(first->m_channelTable->item(0, 0)->text(), first->m_channelNames.first());
        QTRY_COMPARE(first->m_channelTable->item(0, 1)->text(), QString::number(firstValue));
        first->clearData();
        QCOMPARE(first->m_rows.size(), 0);
        QCOMPARE(second->m_rows.size(), 1);
    }

    void hidingMinimizingAndClosingAWindowDoesNotStopOtherWindows()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_pauseCheck->setChecked(true);
        QPointer<QuickPlotWindow> first = page.createQuickPlotWindow({});
        auto *second = page.createQuickPlotWindow({});
        QVERIFY(first && second);
        page.handleReceivedData(QByteArray("1"));
        QVERIFY(first->m_channelValueTimer->isActive());
        first->hide();
        QVERIFY(!first->m_channelValueTimer->isActive());
        QVERIFY(!first->isPlottingActive());
        QVERIFY(!first->m_plot->updatesEnabled());
        page.handleReceivedData(QByteArray("2"));
        QCOMPARE(first->m_rows.size(), 1);
        QCOMPARE(second->m_rows.size(), 2);
        first->show();
        QCOMPARE(first->m_rows.size(), 1);
        page.handleReceivedData(QByteArray("3"));
        first->showMinimized();
        QVERIFY(first->isMinimized());
        QVERIFY(first->isVisible());
        QVERIFY(first->isPlottingActive());
        QVERIFY(!first->m_plot->updatesEnabled());
        QCOMPARE(first->m_plot->refreshRate(), 0);
        QVERIFY(!first->m_channelValueTimer->isActive());
        page.handleReceivedData(QByteArray("4"));
        QCOMPARE(first->m_rows.size(), 3);
        QVERIFY(!first->m_channelValueTimer->isActive());
        first->showNormal();
        QVERIFY(first->m_plot->updatesEnabled());
        QVERIFY(first->m_plot->refreshRate() > 0);
        QCOMPARE(first->m_rows.size(), 3);
        page.handleReceivedData(QByteArray("5"));
        QCOMPARE(first->m_plot->points(),
                 QVector<QPointF>({QPointF(0, 1), QPointF(1, 3), QPointF(2, 4), QPointF(3, 5)}));
        QCOMPARE(second->m_rows.size(), 5);

        QVERIFY(first->testAttribute(Qt::WA_DeleteOnClose));
        first->close();
        QVERIFY(!first->isPlottingActive());
        page.handleReceivedData(QByteArray("6"));
        QCOMPARE(first->m_rows.size(), 4);
        QCOMPARE(second->m_rows.size(), 6);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!first);
        QCOMPARE(page.m_quickPlotWindows, QList<QuickPlotWindow *>({second}));
        QCOMPARE(page.m_quickPlotWindow, second);
        QPointer<QuickPlotWindow> last = second;
        second->close();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!last);
        QVERIFY(page.m_quickPlotWindows.isEmpty());
        QVERIFY(!page.m_quickPlotWindow);
        page.handleReceivedData(QByteArray("7"));
        QCOMPARE(page.m_rxCount, qint64(7));
    }

    void plotsShowAtMostTheChannelLimit()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig binary;
        binary.protocol = AppPlot::Protocol::Binary;
        AppPlot::ParserConfig keyValue;
        keyValue.protocol = AppPlot::Protocol::KeyValue;
        auto *bytes = page.createQuickPlotWindow(binary);
        auto *named = page.createQuickPlotWindow(keyValue);
        QVERIFY(bytes && named);
        QStringList pairs;
        for (int index = 0; index < 40; ++index) {
            pairs.append(QStringLiteral("k%1=%1").arg(index));
        }
        page.handleReceivedData(pairs.join(QLatin1Char(' ')).toUtf8());
        const QString notice = AppI18n::text(" · 最多显示 %1 个通道").arg(AppPlot::MaximumChannels);
        for (QuickPlotWindow *window : {bytes, named}) {
            QCOMPARE(window->m_channelCount, AppPlot::MaximumChannels);
            QCOMPARE(window->m_rows.last().values.size(), AppPlot::MaximumChannels);
            QVERIFY(window->m_statusLabel->text().contains(notice));
        }
        QCOMPARE(named->m_rows.last().values.last(), 31.0);
        QCOMPARE(named->m_channelTable->rowCount(), AppPlot::MaximumChannels);
        named->clearData();
        QCOMPARE(named->m_channelTable->rowCount(), 0);
        QVERIFY(!named->m_statusLabel->text().contains(notice));
    }

    void parserChangesAndPauseOnlyAffectTheSelectedWindow()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *first = page.createQuickPlotWindow(keyValueParser(QStringLiteral("temperature")));
        auto *second = page.createQuickPlotWindow(keyValueParser(QStringLiteral("pressure")));
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        first->setPaused(true);
        page.handleReceivedData(QByteArray("temperature=21 pressure=8"));
        QCOMPARE(first->m_rows.size(), 1);
        QCOMPARE(second->m_rows.size(), 2);
        first->hide();
        first->show();
        QVERIFY(first->m_paused);
        first->setPaused(false);
        QVERIFY(first->configureParser(keyValueParser(QStringLiteral("pressure"))));
        QCOMPARE(first->m_rows.size(), 0);
        QCOMPARE(second->m_rows.size(), 2);
        page.handleReceivedData(QByteArray("temperature=22 pressure=9"));
        QCOMPARE(first->m_plot->points(), QVector<QPointF>({QPointF(0, 9)}));
        QCOMPARE(second->m_plot->points(), QVector<QPointF>({QPointF(0, 7), QPointF(1, 8), QPointF(2, 9)}));
        QVERIFY(first->configureParser(keyValueParser(QStringLiteral("pressure"))));
        QCOMPARE(first->m_rows.size(), 1);
        first->clearData();
        first->m_plot->setAutoScroll(false);
        first->m_plot->setAutoYRange(false);
        first->hide();
        page.handleReceivedData(QByteArray("temperature=23 pressure=10"));
        first->show();
        QCOMPARE(first->m_rows.size(), 0);
        QVERIFY(!first->m_plot->autoScroll());
        QVERIFY(!first->m_plot->autoYRange());
        page.handleReceivedData(QByteArray("temperature=24 pressure=11"));
        QCOMPARE(first->m_plot->points(), QVector<QPointF>({QPointF(0, 11)}));
    }

    void channelTransformsReplotHistoryAndStayIndependent()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        auto *other = page.createQuickPlotWindow(parser);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        page.handleReceivedData(QByteArray("pressure=8 temperature=21"));
        window->setPaused(true);
        window->m_plot->setXRange(0, 10);
        window->m_plot->setYRange(-20, 30);
        window->m_channelTable->item(1, 0)->setCheckState(Qt::Unchecked);
        QVERIFY(!window->m_plot->isSeriesVisible(1));

        window->m_channelScaleSpin->setValue(-0.5);
        window->m_channelOffsetSpin->setValue(10);
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(0, 0), QPointF(1, -0.5)}));
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(0, 7), QPointF(1, 8)}));
        QCOMPARE(window->m_channelTable->item(0, 1)->text(), QStringLiteral("-0.5"));
        QCOMPARE(window->m_rows.last().values.first(), 21.0);
        QCOMPARE(other->m_plot->points(0), QVector<QPointF>({QPointF(0, 20), QPointF(1, 21)}));
        QVERIFY(!window->m_plot->autoScroll());
        QVERIFY(!window->m_plot->autoYRange());
        QCOMPARE(window->m_plot->xMaximum(), 10.0);
        QCOMPARE(window->m_plot->yMinimum(), -20.0);
        QVERIFY(!window->m_plot->isSeriesVisible(1));

        window->m_channelTable->selectRow(1);
        QCOMPARE(window->m_channelScaleSpin->value(), 1.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), 0.0);
        window->m_channelScaleSpin->setValue(0);
        window->m_channelOffsetSpin->setValue(-3);
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(0, -3), QPointF(1, -3)}));
        window->setPaused(false);
        page.handleReceivedData(QByteArray("temperature=24 pressure=9"));
        QCOMPARE(window->m_plot->points(0).last(), QPointF(2, -2));
        QCOMPARE(window->m_plot->points(1).last(), QPointF(2, -3));

        auto *reset = window->findChild<FluentQt::PushButton *>(QStringLiteral("quickPlotResetChannel"));
        QVERIFY(reset);
        reset->click();
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(0, 7), QPointF(1, 8), QPointF(2, 9)}));
        QCOMPARE(window->m_channelTable->item(1, 1)->text(), QStringLiteral("9"));
        window->m_plot->setSeriesVisible(1, true);
        QCOMPARE(window->m_channelTable->item(1, 0)->checkState(), Qt::Checked);
    }

    void channelPanelCanHideAndExpandWithoutInterruptingPlotting()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        auto *other = page.createQuickPlotWindow(parser);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        window->m_channelSettingsToggleButton->click();
        window->m_channelScaleSpin->setValue(2);
        window->m_channelOffsetSpin->setValue(1);
        QVERIFY(window->m_channelPanel->isVisible());
        QVERIFY(window->m_channelToggleButton->isChecked());
        const int plotWidth = window->m_plot->width();
        const int panelWidth = window->m_channelPanel->width();

        window->m_channelToggleButton->click();
        QVERIFY(window->m_channelPanel->isHidden());
        QVERIFY(!window->m_channelValueTimer->isActive());
        QTRY_VERIFY(window->m_plot->width() > plotWidth);
        QVERIFY(other->m_channelPanel->isVisible());
        QVERIFY(window->isPlottingActive());
        page.handleReceivedData(QByteArray("temperature=22 pressure=8 voltage=3"));
        QCOMPARE(window->m_plot->points(0).last(), QPointF(1, 45));
        QCOMPARE(window->m_rows.size(), 2);
        QVERIFY(!window->m_channelValueTimer->isActive());

        window->m_channelToggleButton->click();
        QVERIFY(window->m_channelPanel->isVisible());
        QTRY_COMPARE(window->m_channelPanel->width(), panelWidth);
        QCOMPARE(window->m_channelTable->item(0, 1)->text(), QStringLiteral("45"));
        QCOMPARE(window->m_channelTable->item(2, 1)->text(), QStringLiteral("3"));
        QCOMPARE(window->m_channelScaleSpin->value(), 2.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), 1.0);

        window->m_channelToggleButton->click();
        window->clearData();
        page.handleReceivedData(QByteArray("temperature=23"));
        QVERIFY(window->m_channelPanel->isHidden());
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(0, 47)}));
        window->m_channelToggleButton->click();
        QCOMPARE(window->m_channelTable->item(0, 1)->text(), QStringLiteral("47"));
    }

    void channelSettingsFoldIndependentlyAndKeepTheirValues()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        QVERIFY(window->m_channelSettings->isHidden());
        QVERIFY(!window->m_channelSettingsToggleButton->isChecked());
        const int listHeight = window->m_channelTable->height();
        window->m_channelSettingsToggleButton->click();
        QVERIFY(window->m_channelSettings->isVisible());
        QTRY_VERIFY(window->m_channelTable->height() < listHeight);
        window->m_channelScaleSpin->setValue(2);
        window->m_channelOffsetSpin->setValue(1);
        window->m_channelSettingsToggleButton->click();
        QVERIFY(window->m_channelSettings->isHidden());
        QVERIFY(window->m_channelPanel->isVisible());
        page.handleReceivedData(QByteArray("temperature=22 pressure=8"));
        QTRY_COMPARE(window->m_channelTable->item(0, 1)->text(), QStringLiteral("45"));

        window->m_channelToggleButton->click();
        window->m_channelToggleButton->click();
        QVERIFY(window->m_channelSettings->isHidden());
        window->m_channelSettingsToggleButton->click();
        QCOMPARE(window->m_channelScaleSpin->value(), 2.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), 1.0);
        window->m_channelTable->selectRow(1);
        QCOMPARE(window->m_channelScaleSpin->value(), 1.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), 0.0);
        window->m_channelToggleButton->click();
        window->m_channelToggleButton->click();
        QVERIFY(window->m_channelSettings->isVisible());
        QCOMPARE(window->m_channelTable->currentRow(), 1);
    }

    void channelTransformsPreserveMissingSamplesAndExportDisplayedValues()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.createQuickPlotWindow({});
        const QDateTime timestamp = QDateTime::fromString(QStringLiteral("2026-11-15T08:00:00Z"), Qt::ISODate);
        const QString channel = QStringLiteral("sensor,\"A\"");
        window->appendValues(timestamp, {{channel, 2}});
        window->appendValues(timestamp, {{QStringLiteral("other"), 17}});
        window->appendValues(timestamp, {{channel, 4}});
        window->m_channelScaleSpin->setValue(3);
        window->m_channelOffsetSpin->setValue(1);
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(0, 7), QPointF(2, 13)}));
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(1, 17)}));
        QCOMPARE(window->m_channelTable->item(1, 1)->text(), QStringLiteral("17"));
        QVERIFY(std::isnan(window->m_rows.at(1).values.at(0)));

        QString csv;
        QTextStream out(&csv);
        window->writeCsv(out);
        out.flush();
        const QStringList lines = csv.split(QLatin1Char('\n'));
        QCOMPARE(lines.at(0), QString(QChar(0xFEFF)) + QStringLiteral("timestamp,sample,\"sensor,\"\"A\"\"\",other"));
        QVERIFY(lines.at(1).endsWith(QStringLiteral(",0,7,")));
        QVERIFY(lines.at(2).endsWith(QStringLiteral(",1,,17")));
        QVERIFY(lines.at(3).endsWith(QStringLiteral(",2,13,")));
    }

    void overflowingTransformsCanRecoverTheOriginalSamples()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.createQuickPlotWindow({});
        window->appendValues(QDateTime::currentDateTime(), {{QStringLiteral("large"), 1e308}});
        window->m_channelScaleSpin->setValue(10);
        QVERIFY(window->m_plot->points().isEmpty());
        QCOMPARE(window->m_channelTable->item(0, 1)->text(), QStringLiteral("—"));
        QString csv;
        QTextStream out(&csv);
        window->writeCsv(out);
        out.flush();
        QVERIFY(csv.split(QLatin1Char('\n')).at(1).endsWith(QStringLiteral(",0,")));
        window->m_channelScaleSpin->setValue(1);
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 1e308)}));
        window->m_channelScaleSpin->setValue(0);
        window->m_channelOffsetSpin->setValue(5);
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 5)}));
    }

    void channelTransformsKeepSparseHistoryAndRespectCapacity()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        window->m_plot->setCapacity(3);
        page.handleReceivedData(QByteArray("temperature=1 pressure=7"));
        for (int value = 8; value <= 10; ++value) {
            page.handleReceivedData(QByteArray("pressure=") + QByteArray::number(value));
        }
        QCOMPARE(window->m_rows.first().sample, qint64(1));
        window->m_channelScaleSpin->setValue(2);
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(0, 2)}));
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(1, 8), QPointF(2, 9), QPointF(3, 10)}));
        for (int value = 2; value <= 4; ++value) {
            page.handleReceivedData(QByteArray("temperature=") + QByteArray::number(value));
        }
        window->m_plot->setCapacity(2);
        window->m_channelOffsetSpin->setValue(1);
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(5, 7), QPointF(6, 9)}));
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(2, 9), QPointF(3, 10)}));
        auto *reset = window->findChild<FluentQt::PushButton *>(QStringLiteral("quickPlotResetChannel"));
        reset->click();
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(5, 3), QPointF(6, 4)}));
        QVERIFY(window->m_channelTransforms.isEmpty());
    }

    void clearingKeepsTransformsByNameAndChangingTheParserResetsThem()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        window->m_channelScaleSpin->setValue(2);
        window->m_channelOffsetSpin->setValue(-1);
        window->clearData();
        QVERIFY(!window->m_channelSettings->isEnabled());
        QVERIFY(!window->m_channelValueTimer->isActive());
        page.handleReceivedData(QByteArray("pressure=8 temperature=21"));
        QCOMPARE(window->m_plot->points(0), QVector<QPointF>({QPointF(0, 8)}));
        QCOMPARE(window->m_plot->points(1), QVector<QPointF>({QPointF(0, 41)}));
        window->m_channelTable->selectRow(1);
        QCOMPARE(window->m_channelScaleSpin->value(), 2.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), -1.0);

        parser.fields = {QStringLiteral("temperature")};
        QVERIFY(window->configureParser(parser));
        page.handleReceivedData(QByteArray("temperature=22 pressure=9"));
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 22)}));
        QCOMPARE(window->m_channelScaleSpin->value(), 1.0);
        QCOMPARE(window->m_channelOffsetSpin->value(), 0.0);
    }

    void binaryPayloadWindowsKeepTheirOwnTemplateSnapshots()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::Binary;
        parser.binarySource = AppPlot::BinarySource::Payload;
        AppPlot::BinaryField field;
        field.name = QStringLiteral("value");
        parser.binaryFields = {field};
        auto firstTemplate = AppProtocol::defaultTemplate();
        auto secondTemplate = firstTemplate;
        secondTemplate.name = QStringLiteral("second payload");
        secondTemplate.lengthSize = 0;
        secondTemplate.payloadOffset = 5;
        secondTemplate.payloadLength = 2;
        auto *first = page.createQuickPlotWindow(parser, &firstTemplate);
        auto *second = page.createQuickPlotWindow(parser, &secondTemplate);
        // Windows with equal templates decode the same values independently.
        auto *sameAsFirst = page.createQuickPlotWindow(parser, &firstTemplate);
        QVERIFY(first && second && sameAsFirst);
        const QByteArray frame = checkedFrame();
        QVERIFY(AppProtocol::parseFrame(frame, firstTemplate).checksumValid);
        QVERIFY(AppProtocol::parseFrame(frame, secondTemplate).checksumValid);
        page.handleReceivedData(frame);
        QCOMPARE(first->m_plot->points(), QVector<QPointF>({QPointF(0, 1)}));
        QCOMPARE(second->m_plot->points(), QVector<QPointF>({QPointF(0, 2)}));
        QCOMPARE(sameAsFirst->m_plot->points(), QVector<QPointF>({QPointF(0, 1)}));

        // Editing or disabling the workbench template must not alter existing windows.
        auto editedTemplate = firstTemplate;
        editedTemplate.header = QByteArray::fromHex("FFFF");
        page.m_protocolTemplates = {editedTemplate};
        page.updateProtocolTemplateCombo(0);
        page.m_protocolEnabledCheck->setChecked(false);
        page.handleReceivedData(frame);
        QCOMPARE(first->m_rows.size(), 2);
        QCOMPARE(second->m_rows.size(), 2);
        QCOMPARE(first->m_rows.last().values.first(), 1.0);
        QCOMPARE(second->m_rows.last().values.first(), 2.0);

        QByteArray corrupt = frame;
        corrupt[corrupt.size() - 1] = char(corrupt.at(corrupt.size() - 1) ^ 0x01);
        page.handleReceivedData(corrupt);
        page.handleReceivedData(QByteArray::fromHex("FFFF0310010203"));
        QCOMPARE(first->m_rows.size(), 2);
        QCOMPARE(second->m_rows.size(), 2);
        QCOMPARE(page.m_records.size(), 4);
        first->hide();
        page.handleReceivedData(frame);
        QCOMPARE(first->m_rows.size(), 2);
        QCOMPARE(second->m_rows.size(), 3);
    }

    void protocolEditorCreatesPlotsFromItsFieldsAndSample()
    {
        WorkbenchPage page(nullptr, false, false);
        auto item = AppProtocol::defaultTemplate();
        item.payloadFields = {
            {QStringLiteral("angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0}};
        page.m_protocolTemplates = {item};
        page.updateProtocolTemplateCombo(0);
        page.showProtocolTemplateWindow();
        const QString sample = page.m_protocolTemplateWindow->sampleHex();
        bool previewMatched = false;
        QTimer::singleShot(0, &page, [&]() {
            auto *dialog = qobject_cast<PlotParserDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *preview = dialog->findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
            auto *input = dialog->findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
            previewMatched = dialog->usesProtocolTemplate() && preview->rowCount() == 1 &&
                             preview->item(0, 1)->text() == QStringLiteral("angle") && input->toPlainText() == sample;
            auto *create = dialog->findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
            previewMatched = previewMatched && create->text() == AppI18n::text("创建曲线");
            create->click();
            if (dialog->result() != QDialog::Accepted)
                dialog->reject();
        });
        page.m_protocolTemplateWindow
            ->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateCreatePlotButton"))
            ->click();
        QVERIFY(previewMatched);
        QVERIFY(page.m_quickPlotWindow);
        QCOMPARE(page.m_quickPlotWindow->m_parserConfig.binaryFields, item.payloadFields);
        page.handleReceivedData(AppProtocol::exampleFrame(item));
        QCOMPARE(page.m_quickPlotWindow->m_plot->points(), QVector<QPointF>({QPointF(0, 12.34)}));
    }

    void templatePlotsSeparateDevicesReassembleFramesAndFollowSavedFields()
    {
        WorkbenchPage page(nullptr, false, false);
        auto item = AppProtocol::defaultTemplate();
        item.commandSize = 0;
        item.addressOffset = 3;
        item.addressSize = 1;
        item.payloadFields = {
            {QStringLiteral("angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0}};
        page.m_protocolTemplates = {item};
        page.updateProtocolTemplateCombo(0);
        auto config = AppProtocol::payloadParserConfig(item);
        config.binaryFields.clear();
        config.fields = {QStringLiteral("angle")};
        auto *plot = page.createQuickPlotWindow(config, &item);
        QVERIFY(plot);
        const auto frameFor = [](int address, int value) {
            QByteArray frame = QByteArray::fromHex("AA5502");
            frame += char(address);
            frame += char(value & 0xff);
            frame += char(value >> 8);
            frame += AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian)
                         .bytes;
            return frame;
        };
        const auto first = frameFor(1, 1234);
        const auto second = frameFor(2, 567);
        auto corrupt = first;
        corrupt[corrupt.size() - 1] ^= 1;
        page.handleReceivedData(first.left(2));
        QVERIFY(plot->m_rows.isEmpty());
        page.handleReceivedData(first.mid(2) + second + corrupt + first);
        QCOMPARE(plot->m_rows.size(), 3);
        QCOMPARE(plot->m_channelNames, QVector<QString>({QStringLiteral("01 / angle"), QStringLiteral("02 / angle")}));
        QCOMPARE(plot->m_plot->points(0), QVector<QPointF>({QPointF(0, 12.34), QPointF(2, 12.34)}));
        QCOMPARE(plot->m_plot->points(1), QVector<QPointF>({QPointF(1, 5.67)}));

        item.payloadFields = {
            {QStringLiteral("level"), 1, AppPlot::BinaryType::UInt8, AppPlot::ByteOrder::LittleEndian, 2, 1}};
        page.fillProtocolTemplateEditor(item);
        page.saveCurrentProtocolTemplate();
        QVERIFY(plot->m_rows.isEmpty());
        page.handleReceivedData(first);
        QCOMPARE(plot->m_channelNames, QVector<QString>({QStringLiteral("01 / level")}));
        QCOMPARE(plot->m_plot->points(), QVector<QPointF>({QPointF(0, 9)}));
    }

    void unrelatedTemplateSavesKeepDraftPlotConfigurationAndHistory()
    {
        WorkbenchPage page(nullptr, false, false);
        auto saved = AppProtocol::defaultTemplate();
        saved.name = QStringLiteral("A");
        saved.payloadFields = {
            {QStringLiteral("angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0}};
        auto other = saved;
        other.name = QStringLiteral("B");
        page.m_protocolTemplates = {saved, other};
        page.updateProtocolTemplateCombo(0);
        auto draft = saved;
        draft.payloadFields[0].scale = 0.02;
        auto *plot = page.createQuickPlotWindow(AppProtocol::payloadParserConfig(draft), &draft);
        const auto frame = AppProtocol::exampleFrame(saved);
        page.handleReceivedData(frame);
        const auto history = plot->m_plot->points();
        QCOMPARE(history.size(), 1);
        page.fillProtocolTemplateEditor(other);
        page.saveCurrentProtocolTemplate();
        QCOMPARE(plot->m_parserConfig.binaryFields, draft.payloadFields);
        QCOMPARE(plot->m_plot->points(), history);

        // A real save of the associated template still updates the draft plot.
        saved.payloadFields[0].scale = 0.03;
        page.fillProtocolTemplateEditor(saved);
        page.saveCurrentProtocolTemplate();
        QCOMPARE(plot->m_parserConfig.binaryFields, saved.payloadFields);
        QVERIFY(plot->m_rows.isEmpty());
        page.handleReceivedData(frame);
        QCOMPARE(plot->m_plot->points().first().y(), 37.02);
    }

    void exportRowsFollowThePlotCapacity()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.createQuickPlotWindow({});
        QVERIFY(window);
        window->m_plot->setCapacity(50);
        for (int value = 0; value < 80; ++value) {
            page.handleReceivedData(QByteArray::number(value));
        }
        QCOMPARE(window->m_rows.size(), 50);
        QCOMPARE(window->m_rows.first().sample, qint64(30));
        QCOMPARE(window->m_rows.last().values.first(), 79.0);

        // A capacity of 0 keeps every sample in the plot, so the export keeps them too.
        window->m_plot->setCapacity(0);
        for (int value = 80; value < 100; ++value) {
            page.handleReceivedData(QByteArray::number(value));
        }
        QCOMPARE(window->m_rows.size(), 70);
    }

    void copiedSessionClearsAllPlotsAndSkipsHiddenRecords()
    {
        WorkbenchPage page(nullptr, false, false);
        WorkbenchPage source(nullptr, false, false);
        auto *first = page.createQuickPlotWindow({});
        auto *second = page.createQuickPlotWindow({});
        page.handleReceivedData(QByteArray("1"));
        first->hide();
        page.copySessionConfigFrom(source);
        QCOMPARE(first->m_rows.size(), 0);
        QCOMPARE(second->m_rows.size(), 0);
        page.handleReceivedData(QByteArray("2"));
        first->show();
        QCOMPARE(first->m_rows.size(), 0);
        QCOMPARE(second->m_rows.size(), 1);
        page.handleReceivedData(QByteArray("3"));
        QCOMPARE(first->m_plot->points(), QVector<QPointF>({QPointF(0, 3)}));
        QCOMPARE(second->m_plot->points(), QVector<QPointF>({QPointF(0, 2), QPointF(1, 3)}));
    }

    void destroyingTheWorkbenchDestroysAllActivePlotWindows()
    {
        auto *page = new WorkbenchPage(nullptr, false, false);
        QPointer<QuickPlotWindow> first = page->createQuickPlotWindow({});
        QPointer<QuickPlotWindow> second = page->createQuickPlotWindow({});
        QVERIFY(first && second);
        QVERIFY(first->isPlottingActive() && second->isPlottingActive());
        page->handleReceivedData(QByteArray("1"));
        QCOMPARE(first->m_rows.size(), 1);
        QCOMPARE(second->m_rows.size(), 1);
        delete page;
        QVERIFY(!first);
        QVERIFY(!second);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void controlShowPlotUsesExplicitConfigWithoutPromptAndKeepsExistingSamples()
    {
        WorkbenchPage page(nullptr, false, false);
        bool unexpectedDialog = false;
        QTimer modalWatchdog;
        connect(&modalWatchdog, &QTimer::timeout, this, [&unexpectedDialog]() {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                unexpectedDialog = true;
                dialog->reject();
            }
        });
        modalWatchdog.start(1);
        const auto parser = keyValueParser(QStringLiteral("temperature"));
        QString error;
        QVERIFY2(page.controlShowPlot(parser, false, &error), qPrintable(error));
        modalWatchdog.stop();
        QVERIFY(!unexpectedDialog);
        auto *window = page.m_quickPlotWindow;
        QVERIFY(window);
        QCOMPARE(page.m_quickPlotWindows.size(), 1);
        QCOMPARE(window->m_parserConfig.protocol, parser.protocol);
        QCOMPARE(window->m_parserConfig.fields, parser.fields);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        modalWatchdog.start(1);
        QVERIFY2(page.controlShowPlot(parser, false, &error), qPrintable(error));
        modalWatchdog.stop();
        QVERIFY(!unexpectedDialog);
        QCOMPARE(page.m_quickPlotWindow, window);
        QCOMPARE(page.m_quickPlotWindows.size(), 1);
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 20)}));
        QVERIFY2(page.controlShowPlot(parser, true, &error), qPrintable(error));
        QCOMPARE(page.m_quickPlotWindow, window);
        QCOMPARE(page.m_quickPlotWindows.size(), 1);
        QCOMPARE(window->m_rows.size(), 0);
        page.handleReceivedData(QByteArray("temperature=21 pressure=8"));
        QCOMPARE(window->m_plot->points(), QVector<QPointF>({QPointF(0, 21)}));
    }

    void newPlotStartsFromTheLastAppliedConfiguration()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig binary;
        binary.protocol = AppPlot::Protocol::Binary;
        AppPlot::BinaryField field;
        field.name = QStringLiteral("temperature");
        field.byteOffset = 1;
        field.type = AppPlot::BinaryType::Int16;
        binary.binaryFields = {field};
        QVERIFY(page.createQuickPlotWindow(binary));

        int seededRows = -1;
        QString seededName;
        bool requiresChoice = false;
        QTimer::singleShot(0, &page, [&]() {
            auto *dialog = qobject_cast<PlotParserDialog *>(QApplication::activeModalWidget());
            if (!dialog) {
                return;
            }
            auto *combo = dialog->findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
            auto *fields = dialog->findChild<FluentQt::TableWidget *>(QStringLiteral("plotBinaryFieldsTable"));
            requiresChoice = combo && combo->currentData().toString().isEmpty();
            if (fields) {
                seededRows = fields->rowCount();
                seededName = seededRows > 0 ? fields->item(0, 0)->text() : QString();
            }
            dialog->reject();
        });
        page.showQuickPlotWindow();
        // The protocol must still be chosen, but the binary fields carry over.
        QVERIFY(requiresChoice);
        QCOMPARE(seededRows, 1);
        QCOMPARE(seededName, QStringLiteral("temperature"));
    }

    void controlPlotsLeaveUserWindowsAlone()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *userWindow = page.createQuickPlotWindow(keyValueParser(QStringLiteral("temperature")));
        QVERIFY(userWindow);
        page.handleReceivedData(QByteArray("temperature=20 pressure=7"));
        QCOMPARE(userWindow->m_rows.size(), 1);

        QString error;
        QVERIFY2(page.controlShowPlot(keyValueParser(QStringLiteral("pressure")), false, &error), qPrintable(error));
        QCOMPARE(page.m_quickPlotWindows.size(), 2);
        QCOMPARE(userWindow->m_parserConfig.fields, QStringList{QStringLiteral("temperature")});
        QCOMPARE(userWindow->m_rows.size(), 1);
        auto *controlWindow = page.m_controlPlotWindow.data();
        QVERIFY(controlWindow && controlWindow != userWindow);

        // Later control requests reuse the window they opened.
        QVERIFY2(page.controlShowPlot(keyValueParser(QStringLiteral("pressure")), true, &error), qPrintable(error));
        QCOMPARE(page.m_quickPlotWindows.size(), 2);
        QCOMPARE(page.m_controlPlotWindow.data(), controlWindow);
    }

    void cancelsPendingRefreshWhenHiddenMinimizedOrClosed()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_pauseCheck->setChecked(true);
        QPointer<QuickPlotWindow> window = page.createQuickPlotWindow({});
        auto *refreshTimer = window->m_plot->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(refreshTimer);
        QVERIFY(refreshTimer->isSingleShot());
        window->m_plot->setRefreshRate(47);
        // The widget batches repaint work only above its visible-sample threshold.
        // Keep enough points visible to exercise an actual pending refresh at any window width.
        const int initialSamples = qMax(5000, window->m_plot->width() * 4 + 10);
        window->m_plot->setVisibleSpan(initialSamples + 20);
        for (int index = 0; index < initialSamples; ++index) {
            page.handleReceivedData(QByteArray::number(index));
        }
        QVERIFY(refreshTimer->isActive());
        window->hide();
        QVERIFY(!refreshTimer->isActive());
        QVERIFY(!window->m_plot->updatesEnabled());
        page.handleReceivedData(QByteArray::number(initialSamples));
        QCOMPARE(window->m_rows.size(), initialSamples);
        window->show();
        QCOMPARE(window->m_rows.size(), initialSamples);
        QCOMPARE(window->m_plot->refreshRate(), 47);
        QVERIFY(!refreshTimer->isActive());
        page.handleReceivedData(QByteArray::number(initialSamples + 1));
        QVERIFY(refreshTimer->isActive());
        window->showMinimized();
        QVERIFY(!refreshTimer->isActive());
        QVERIFY(window->isPlottingActive());
        QVERIFY(!window->m_plot->updatesEnabled());
        page.handleReceivedData(QByteArray::number(initialSamples + 2));
        QCOMPARE(window->m_rows.size(), initialSamples + 2);
        QVERIFY(!refreshTimer->isActive());
        window->showNormal();
        QCOMPARE(window->m_plot->refreshRate(), 47);
        QVERIFY(window->m_plot->updatesEnabled());
        QCOMPARE(window->m_rows.size(), initialSamples + 2);
        page.handleReceivedData(QByteArray::number(initialSamples + 3));
        QVERIFY(refreshTimer->isActive());
        window->close();
        QVERIFY(!refreshTimer->isActive());
        QVERIFY(!window->isPlottingActive());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(!window);
        QVERIFY(page.m_quickPlotWindows.isEmpty());
    }

    void statusUpdateThrottlesRapidSamplesAndSupports64BitSampleIndex()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.createQuickPlotWindow({});
        QVERIFY(window);
        QVERIFY(window->m_statusTimer);

        // First sample updates status immediately (leading edge) and starts the 50 ms cooldown.
        page.handleReceivedData(QByteArray("1"));
        const QString firstStatus = AppI18n::text("%1 · %2 点 · %3 通道").arg(AppI18n::text("实时")).arg(1).arg(1);
        QCOMPARE(window->m_statusLabel->text(), firstStatus);
        QVERIFY(window->m_statusTimer->isActive());
        QVERIFY(!window->m_statusDirty);

        // Rapid follow-up samples coalesce until the trailing timer tick fires.
        for (int value = 2; value <= 10; ++value) {
            page.handleReceivedData(QByteArray::number(value));
        }
        QCOMPARE(window->m_rows.size(), 10);
        QVERIFY(window->m_statusDirty);
        QCOMPARE(window->m_statusLabel->text(), firstStatus);

        const QString tenthStatus = AppI18n::text("%1 · %2 点 · %3 通道").arg(AppI18n::text("实时")).arg(10).arg(1);
        QTRY_COMPARE(window->m_statusLabel->text(), tenthStatus);
        QVERIFY(!window->m_statusDirty);

        // Sample counter uses 64-bit integers and does not overflow past INT_MAX.
        const qint64 largeSample = static_cast<qint64>(std::numeric_limits<int>::max()) + 5;
        window->m_nextSample = largeSample;
        page.handleReceivedData(QByteArray("42"));
        QCOMPARE(window->m_rows.last().sample, largeSample);
        QCOMPARE(window->m_nextSample, largeSample + 1);
        QCOMPARE(window->m_plot->points().last().x(), static_cast<double>(largeSample));

        QString csv;
        QTextStream out(&csv);
        window->writeCsv(out);
        out.flush();
        QVERIFY(csv.contains(QStringLiteral(",%1,42").arg(largeSample)));
    }

    void justFloatStreamsAcrossSplitChunks()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::JustFloat;
        auto *window = page.createQuickPlotWindow(parser);
        QVERIFY(window);

        const QByteArray frame = QByteArray::fromHex("6666C641000048420000A03F") + AppPlot::justFloatTail();
        const QDateTime now = QDateTime::currentDateTime();
        window->appendRecord(now, {}, frame.left(7), true);
        QVERIFY(window->m_rows.isEmpty());
        window->appendRecord(now, {}, frame.mid(7), true);
        QCOMPARE(window->m_rows.size(), 1);
        QCOMPARE(window->m_channelCount, 3);
        QVERIFY(qAbs(window->m_rows.first().values.at(0) - 24.8) < 1e-4);
        QVERIFY(qAbs(window->m_rows.first().values.at(1) - 50.0) < 1e-4);
        QVERIFY(qAbs(window->m_rows.first().values.at(2) - 1.25) < 1e-4);
    }

    void lineBufferedReassemblesSplitTextLines()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        parser.lineBuffered = true;
        auto *window = page.createQuickPlotWindow(parser);
        QVERIFY(window);

        const QDateTime now = QDateTime::currentDateTime();
        window->appendRecord(now, QStringLiteral("temperature=25."), QByteArray("temperature=25."), true);
        QVERIFY(window->m_rows.isEmpty());
        window->appendRecord(now, QStringLiteral("68\r\n"), QByteArray("68\r\n"), true);
        QCOMPARE(window->m_rows.size(), 1);
        QCOMPARE(window->m_channelNames, QVector<QString>({QStringLiteral("temperature")}));
        QVERIFY(qAbs(window->m_rows.first().values.first() - 25.68) < 1e-9);
    }

    void channelTableValueColumnUsesMonospaceFont()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.createQuickPlotWindow({});
        QVERIFY(window);
        page.handleReceivedData(QByteArray("42.5"));
        QCOMPARE(window->m_channelTable->rowCount(), 1);
        auto *valueItem = window->m_channelTable->item(0, 1);
        QVERIFY(valueItem);
        QCOMPARE(valueItem->font().family(), AppFontPreferences::inputMonospaceFont().family());
        QCOMPARE(valueItem->font().pixelSize(), 13);
    }

    void dualCursorsIntervalStatsChannelStatsAndPngExport()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        QVERIFY(window);
        window->resize(1120, 620);
        QApplication::processEvents();

        auto *overlay = window->measurementOverlay();
        QVERIFY(overlay);
        auto *measurementLabel = window->findChild<QLabel *>(QStringLiteral("quickPlotMeasurementLabel"));
        QVERIFY(measurementLabel);
        QCOMPARE(measurementLabel->font().family(), AppFontPreferences::inputMonospaceFont().family());
        QCOMPARE(measurementLabel->font().pixelSize(), 12);

        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-01T10:00:00.000Z"), Qt::ISODateWithMs);
        const QVector<double> tempValues{10.0, 20.0, 50.0, 30.0, 40.0};
        const QVector<double> voltValues{1.0, 2.0, 3.0, 4.0, 5.0};
        for (int i = 0; i < tempValues.size(); ++i) {
            window->appendValues(t0.addMSecs(i * 100), {{QStringLiteral("temp"), tempValues.at(i)},
                                                        {QStringLiteral("volt"), voltValues.at(i)}});
        }

        // Programmatic A/B cursor placement and interval statistics on active channel (temp).
        overlay->setCursorA(1.0);
        overlay->setCursorB(3.0);
        QVERIFY(overlay->hasCursorA() && overlay->hasCursorB());
        const auto interval = overlay->summary();
        QVERIFY(interval.hasStats);
        QCOMPARE(interval.seriesName, QStringLiteral("temp"));
        QCOMPARE(interval.sampleCount, 3);
        QVERIFY(qAbs(interval.deltaX - 2.0) < 1e-6);
        QVERIFY(qAbs(interval.deltaTimeSec - 0.2) < 1e-6);
        QVERIFY(qAbs(interval.frequencyHz - 5.0) < 1e-6);
        QVERIFY(qAbs(interval.cursorAY - 20.0) < 1e-6);
        QVERIFY(qAbs(interval.cursorBY - 30.0) < 1e-6);
        QVERIFY(qAbs(interval.deltaY - 10.0) < 1e-6);
        QVERIFY(qAbs(interval.min - 20.0) < 1e-6);
        QVERIFY(qAbs(interval.max - 50.0) < 1e-6);
        QVERIFY(qAbs(interval.avg - (100.0 / 3.0)) < 1e-6);
        QVERIFY(qAbs(interval.peakToPeak - 30.0) < 1e-6);
        QVERIFY(qAbs(interval.rateHz - 10.0) < 1e-6);
        QVERIFY(measurementLabel->text().contains(QStringLiteral("A/B:")));
        QVERIFY(measurementLabel->text().contains(QStringLiteral("Pk-Pk")));

        // Selecting channel 1 switches measurement active series to volt.
        window->m_channelTable->selectRow(1);
        QCOMPARE(overlay->activeSeriesIndex(), 1);
        const auto voltSummary = overlay->summary();
        QCOMPARE(voltSummary.seriesName, QStringLiteral("volt"));
        QVERIFY(qAbs(voltSummary.min - 2.0) < 1e-6);
        QVERIFY(qAbs(voltSummary.max - 4.0) < 1e-6);
        QVERIFY(qAbs(voltSummary.deltaY - 2.0) < 1e-6);

        // Clearing cursors falls back to full visible window stats.
        window->m_channelTable->selectRow(0);
        overlay->clearCursors();
        QVERIFY(!overlay->hasCursorA() && !overlay->hasCursorB());
        const auto visible = overlay->summary();
        QVERIFY(visible.hasStats);
        QCOMPARE(visible.sampleCount, 5);
        QVERIFY(qAbs(visible.min - 10.0) < 1e-6);
        QVERIFY(qAbs(visible.max - 50.0) < 1e-6);
        QVERIFY(qAbs(visible.avg - 30.0) < 1e-6);
        QVERIFY(qAbs(visible.peakToPeak - 40.0) < 1e-6);

        // Shift+LeftClick places Cursor A and Alt+LeftClick places Cursor B even when cursor mode is off.
        QVERIFY(!overlay->isCursorModeEnabled());
        const QRectF plotRect = overlay->plotRect();
        QVERIFY(plotRect.width() > 50.0 && plotRect.height() > 50.0);
        const QPoint clickA(qRound(plotRect.left() + plotRect.width() * 0.25), qRound(plotRect.center().y()));
        const QPoint clickB(qRound(plotRect.left() + plotRect.width() * 0.75), qRound(plotRect.center().y()));
        QTest::mouseClick(window->m_plot, Qt::LeftButton, Qt::ShiftModifier, clickA);
        QTest::mouseClick(window->m_plot, Qt::LeftButton, Qt::AltModifier, clickB);
        QVERIFY(overlay->hasCursorA() && overlay->hasCursorB());
        QVERIFY(overlay->cursorBX() > overlay->cursorAX());
        const double xMin = overlay->viewXMinimum();
        const double xMax = overlay->viewXMaximum();
        const double expectedA = xMin + (clickA.x() - plotRect.left()) / plotRect.width() * (xMax - xMin);
        const double expectedB = xMin + (clickB.x() - plotRect.left()) / plotRect.width() * (xMax - xMin);
        QVERIFY(qAbs(overlay->cursorAX() - expectedA) < 1e-6);
        QVERIFY(qAbs(overlay->cursorBX() - expectedB) < 1e-6);

        // Toolbar cursor mode toggle and clear button stay wired to overlay.
        auto *cursorToggle = window->findChild<FluentQt::ToggleButton *>(QStringLiteral("quickPlotCursorToggle"));
        auto *clearCursors = window->findChild<QToolButton *>(QStringLiteral("quickPlotClearCursors"));
        QVERIFY(cursorToggle && clearCursors);
        cursorToggle->click();
        QVERIFY(overlay->isCursorModeEnabled());
        clearCursors->click();
        QVERIFY(!overlay->hasCursorA() && !overlay->hasCursorB());

        // channelStats() reflects transformed points.
        window->m_channelScaleSpin->setValue(2.0);
        window->m_channelOffsetSpin->setValue(5.0);
        const auto stats = window->channelStats();
        QCOMPARE(stats.size(), 2);
        QCOMPARE(stats.at(0).name, QStringLiteral("temp"));
        QCOMPARE(stats.at(0).count, 5);
        QVERIFY(qAbs(stats.at(0).latest - 85.0) < 1e-6);
        QVERIFY(qAbs(stats.at(0).min - 25.0) < 1e-6);
        QVERIFY(qAbs(stats.at(0).max - 105.0) < 1e-6);
        QVERIFY(qAbs(stats.at(0).avg - 65.0) < 1e-6);
        QVERIFY(qAbs(stats.at(0).peakToPeak - 80.0) < 1e-6);
        QCOMPARE(stats.at(1).name, QStringLiteral("volt"));
        QCOMPARE(stats.at(1).count, 5);
        QVERIFY(qAbs(stats.at(1).latest - 5.0) < 1e-6);

        // savePlotImage() produces a valid non-empty PNG.
        overlay->setCursorA(1.0);
        overlay->setCursorB(3.0);
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString pngPath = tempDir.filePath(QStringLiteral("quick_plot.png"));
        QVERIFY(window->savePlotImage(pngPath));
        QVERIFY(QFileInfo(pngPath).size() > 0);
        const QImage exported(pngPath);
        QVERIFY(!exported.isNull());
        QVERIFY(exported.width() > 0 && exported.height() > 0);
    }

    void triggerMarkersRenderAndClearWithData()
    {
        WorkbenchPage page(nullptr, false, false);
        AppPlot::ParserConfig parser;
        parser.protocol = AppPlot::Protocol::KeyValue;
        auto *window = page.createQuickPlotWindow(parser);
        QVERIFY(window);
        window->resize(1120, 620);
        QApplication::processEvents();

        auto *overlay = window->measurementOverlay();
        QVERIFY(overlay);
        QVERIFY(overlay->eventMarkers().isEmpty());

        // Before any samples exist, addTriggerMarker() places marker at x = 0.
        window->addTriggerMarker(QStringLiteral("Init"));
        QCOMPARE(overlay->eventMarkers().size(), 1);
        QCOMPARE(overlay->eventMarkers().first().x, 0.0);
        QCOMPARE(overlay->eventMarkers().first().label, QStringLiteral("Init"));
        window->clearData();
        QVERIFY(overlay->eventMarkers().isEmpty());

        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-26T10:00:00.000Z"), Qt::ISODateWithMs);
        window->appendValues(t0, {{QStringLiteral("temp"), 20.0}});
        window->appendValues(t0.addMSecs(100), {{QStringLiteral("temp"), 25.0}});
        window->appendValues(t0.addMSecs(200), {{QStringLiteral("temp"), 95.0}});

        window->addTriggerMarker(QStringLiteral("temp = 95 越限 (very long trigger reason label)"));
        QCOMPARE(overlay->eventMarkers().size(), 1);
        QCOMPARE(overlay->eventMarkers().first().x, 2.0);
        QCOMPARE(overlay->eventMarkers().first().label,
                 QStringLiteral("temp = 95 越限 (very long trigger reason label)"));

        // Exercise cursor-vs-marker badge collision and headless paint in both Light and Dark themes.
        overlay->setCursorA(2.0);
        overlay->addEventMarker(2.0, QStringLiteral("Second Marker"), QColor(245, 158, 11));
        QCOMPARE(overlay->eventMarkers().size(), 2);

        const QPixmap lightPixmap = window->m_plot->grab();
        QVERIFY(!lightPixmap.isNull());
        QVERIFY(lightPixmap.width() > 0 && lightPixmap.height() > 0);

        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Dark);
        QApplication::processEvents();
        const QPixmap darkPixmap = window->m_plot->grab();
        QVERIFY(!darkPixmap.isNull());
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Light);

        window->clearData();
        QVERIFY(overlay->eventMarkers().isEmpty());
    }

    void locateRecordRequestedAndHardwareTimestampElapsedSeconds()
    {
        WorkbenchPage page(nullptr, false, false);
        AppProtocol::ProtocolTemplate tpl = AppProtocol::defaultTemplate();
        tpl.name = QStringLiteral("DeviceClockPlot");
        tpl.payloadFields = {
            {QStringLiteral("ts"), 0, AppPlot::BinaryType::UInt32, AppPlot::ByteOrder::LittleEndian, 1.0, 0.0},
            {QStringLiteral("temp"), 4, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.1, 0.0}};
        tpl.timestampField = QStringLiteral("ts");
        tpl.timestampUnitSeconds = 0.001;

        auto *window = page.createQuickPlotWindow(AppProtocol::payloadParserConfig(tpl), &tpl);
        QVERIFY(window);
        window->resize(1120, 620);
        QApplication::processEvents();

        auto *overlay = window->measurementOverlay();
        auto *locateBtn = window->findChild<QToolButton *>(QStringLiteral("quickPlotLocateFrame"));
        QVERIFY(overlay && locateBtn);

        const auto makeFrame = [](quint32 tsMs, qint16 tempRaw) {
            QByteArray frame = QByteArray::fromHex("AA550610");
            frame.append(char(tsMs & 0xff));
            frame.append(char((tsMs >> 8) & 0xff));
            frame.append(char((tsMs >> 16) & 0xff));
            frame.append(char((tsMs >> 24) & 0xff));
            frame.append(char(tempRaw & 0xff));
            frame.append(char((quint16(tempRaw) >> 8) & 0xff));
            frame += AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian)
                         .bytes;
            return frame;
        };

        // All 3 frames arrive at the exact same host timestamp; hardware ts provides 0.0 s, 0.2 s, 0.4 s.
        const QDateTime burstTime =
            QDateTime::fromString(QStringLiteral("2026-12-26T10:00:00.000Z"), Qt::ISODateWithMs);
        window->appendRecord(burstTime, {}, makeFrame(2000, 210), false, 11);
        window->appendRecord(burstTime, {}, makeFrame(2200, 250), false, 22);
        window->appendRecord(burstTime, {}, makeFrame(2400, 310), false, 33);

        QCOMPARE(window->m_rows.size(), 3);
        QVERIFY(window->m_rows.at(0).hasDeviceTimeSec);
        QVERIFY(qAbs(window->m_rows.at(0).deviceTimeSec - 0.0) < 1e-6);
        QVERIFY(qAbs(window->m_rows.at(1).deviceTimeSec - 0.2) < 1e-6);
        QVERIFY(qAbs(window->m_rows.at(2).deviceTimeSec - 0.4) < 1e-6);

        overlay->setCursorA(0.0);
        overlay->setCursorB(2.0);
        const auto meas = overlay->summary();
        QVERIFY(qAbs(meas.deltaTimeSec - 0.4) < 1e-6);
        QVERIFY(qAbs(meas.frequencyHz - 2.5) < 1e-6);

        // Locate frame via Cursor A -> record 22.
        QSignalSpy locateSpy(window, &QuickPlotWindow::locateRecordRequested);
        overlay->setCursorA(1.1);
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 1);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(22));

        // Clear cursors, add trigger marker for record 11 -> locate button emits 11.
        overlay->clearCursors();
        window->addTriggerMarker(QStringLiteral("Spike"), 11);
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 2);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(11));

        // Double-click near marker at x=2 -> emits marker's recordId (11).
        const QRectF pr = overlay->plotRect();
        const double xMin = overlay->viewXMinimum();
        const double xMax = overlay->viewXMaximum();
        const int rawMarkerPx = qRound(pr.left() + (2.0 - xMin) / qMax(1e-6, xMax - xMin) * pr.width());
        const int markerPx = qBound(int(std::ceil(pr.left())) + 1, rawMarkerPx, int(std::floor(pr.right())) - 1);
        QTest::mouseDClick(window->m_plot, Qt::LeftButton, Qt::NoModifier, QPoint(markerPx, qRound(pr.center().y())));
        QCOMPARE(locateSpy.count(), 3);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(11));

        // Clear markers -> locate button falls back to latest row record 33.
        overlay->clearEventMarkers();
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 4);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(33));
    }

    void threeWayPlotJumpSelectsTerminalAndVisibleDataTable()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showDataTableWindow();
        QVERIFY(page.m_dataTableWindow && page.m_dataTableWindow->isVisible());

        auto *plotWindow = page.createQuickPlotWindow(keyValueParser(QStringLiteral("temp")));
        QVERIFY(plotWindow);
        plotWindow->resize(1120, 620);
        QApplication::processEvents();

        page.appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArrayLiteral("temp=10.5\n"));
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArrayLiteral("temp=25.0\n"));
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, QByteArrayLiteral("temp=42.5\n"));
        page.flushPendingLines();
        page.flushDataTableWindow();

        QCOMPARE(plotWindow->m_rows.size(), 3);
        const qint64 targetRecordId = plotWindow->m_rows.at(1).recordId;
        QCOMPARE(targetRecordId, qint64(1));

        auto *overlay = plotWindow->measurementOverlay();
        auto *locateBtn = plotWindow->findChild<QToolButton *>(QStringLiteral("quickPlotLocateFrame"));
        QVERIFY(overlay && locateBtn);

        overlay->setCursorA(1.0);
        locateBtn->click();

        QVERIFY(page.m_terminalView->textCursor().selectedText().contains(QStringLiteral("temp=25.0")));

        auto *tableView = page.m_dataTableWindow->findChild<FluentQt::TableView *>();
        QVERIFY(tableView);
        QVERIFY(tableView->currentIndex().isValid());
        QCOMPARE(tableView->currentIndex().data(DataTableModel::RecordIndexRole).toLongLong(), targetRecordId);
    }
};

QTEST_MAIN(WorkbenchQuickPlotTest)
#include "tst_workbench_quick_plot.moc"
