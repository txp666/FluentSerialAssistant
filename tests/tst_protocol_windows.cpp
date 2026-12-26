#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/core/font_preferences.h"
#include "app/core/hex_utils.h"
#include "app/view/plot_parser_dialog.h"
#include "app/view/protocol_template_window.h"
#include "app/view/workbench_page.h"

#include <FluentQtWidgets/FluentQtWidgets.h>

#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QRegularExpression>
#include <QtCore/QVariantAnimation>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>

class ProtocolWindowsTest : public QObject
{
    Q_OBJECT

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
    }

    void sidebarExpansionKeepsHeadersAnchored_data()
    {
        QTest::addColumn<QString>("targetTitle");
        QTest::addColumn<bool>("scrolled");
        QTest::newRow("protocol-at-top") << AppI18n::text("协议模板") << false;
        QTest::newRow("protocol-scrolled") << AppI18n::text("协议模板") << true;
        QTest::newRow("send-at-top") << AppI18n::text("发送设置") << false;
        QTest::newRow("send-scrolled") << AppI18n::text("发送设置") << true;
    }

    void sidebarExpansionKeepsHeadersAnchored()
    {
        QFETCH(QString, targetTitle);
        QFETCH(bool, scrolled);

        WorkbenchPage page(nullptr, false, false);
        page.resize(1120, 840);
        page.show();
        QVERIFY(page.m_sidePanel && page.m_sideScroll);
        auto *sideLayout = qobject_cast<QVBoxLayout *>(page.m_sidePanel->layout());
        QVERIFY(sideLayout);

        QList<FluentQt::ExpandSettingCard *> cards;
        FluentQt::ExpandSettingCard *protocolCard = nullptr;
        FluentQt::ExpandSettingCard *target = nullptr;
        for (int index = 0; index < sideLayout->count(); ++index) {
            auto *card = qobject_cast<FluentQt::ExpandSettingCard *>(sideLayout->itemAt(index)->widget());
            if (!card) {
                continue;
            }
            cards.append(card);
            if (card->titleLabel()->text() == AppI18n::text("协议模板")) {
                protocolCard = card;
            }
            if (card->titleLabel()->text() == targetTitle) {
                target = card;
            }
        }
        QVERIFY(protocolCard && target);
        QVERIFY(!cards.isEmpty());
        QVERIFY(cards.first()->isExpanded());
        auto *connectionAnimation =
            cards.first()->findChild<QVariantAnimation *>(QStringLiteral("expandSettingCardAnimation"));
        auto *protocolAnimation =
            protocolCard->findChild<QVariantAnimation *>(QStringLiteral("expandSettingCardAnimation"));
        QVERIFY(connectionAnimation && protocolAnimation);
        QTRY_COMPARE(connectionAnimation->state(), QAbstractAnimation::Stopped);
        if (target != protocolCard) {
            protocolCard->setExpanded(true);
            QTRY_COMPARE(protocolAnimation->state(), QAbstractAnimation::Stopped);
        }
        QCoreApplication::processEvents();

        auto *scrollBar = page.m_sideScroll->verticalScrollBar();
        QTRY_VERIFY(scrollBar->maximum() > 0);
        const int scrollOffset = scrolled ? qMax(1, scrollBar->maximum() / 2) : 0;
        scrollBar->setValue(scrollOffset);
        QCoreApplication::processEvents();
        QCOMPARE(scrollBar->value(), scrollOffset);

        const int targetIndex = cards.indexOf(target);
        QVERIFY(targetIndex > 0 && targetIndex < cards.size() - 1);
        QList<QPoint> previousCardPositions;
        for (int index = 0; index < targetIndex; ++index) {
            previousCardPositions.append(cards.at(index)->pos());
        }
        const QPoint headerPosition = target->card()->mapTo(page.m_sidePanel, QPoint());
        const QPoint viewportHeaderPosition = target->card()->mapTo(page.m_sideScroll->viewport(), QPoint());

        auto *animation = target->findChild<QVariantAnimation *>(QStringLiteral("expandSettingCardAnimation"));
        QVERIFY(animation);
        QVERIFY(!target->isExpanded());
        target->setExpanded(true);
        QCOMPARE(animation->state(), QAbstractAnimation::Running);
        animation->pause();

        // Inspect each size change before queued layout events can repair a
        // compressed scroll panel and conceal a transient overlapping frame.
        for (const int time : {16, 32, 48, 80, 128, 176, 200}) {
            animation->setCurrentTime(qMin(time, animation->duration()));
            QCOMPARE(scrollBar->value(), scrollOffset);
            for (int index = 0; index < targetIndex; ++index) {
                QCOMPARE(cards.at(index)->pos(), previousCardPositions.at(index));
            }
            QCOMPARE(target->card()->mapTo(page.m_sidePanel, QPoint()), headerPosition);
            QCOMPARE(target->card()->mapTo(page.m_sideScroll->viewport(), QPoint()), viewportHeaderPosition);
            for (int index = 0; index + 1 < cards.size(); ++index) {
                const auto *upper = cards.at(index);
                const auto *lower = cards.at(index + 1);
                QVERIFY(lower->y() >= upper->y() + upper->height() + sideLayout->spacing());
            }
            QVERIFY(page.m_sidePanel->rect().contains(cards.last()->geometry()));
        }
    }

    void newPlotRequiresExplicitProtocolSelection()
    {
        AppPlot::ParserConfig previous;
        previous.protocol = AppPlot::Protocol::KeyValue;
        previous.fields = {QStringLiteral("temperature")};
        PlotParserDialog dialog(previous, nullptr, true);
        dialog.show();
        auto *combo = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(combo && apply);
        QCOMPARE(combo->currentData().toString(), QString());
        QVERIFY(!apply->isEnabled());
        QSignalSpy accepted(&dialog, &QDialog::accepted);
        apply->click();
        QCOMPARE(accepted.size(), 0);
        QVERIFY(dialog.isVisible());

        combo->setCurrentIndex(combo->findData(QStringLiteral("keyValue")));
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(accepted.size(), 1);
        QCOMPARE(dialog.parserConfig().protocol, AppPlot::Protocol::KeyValue);
        QCOMPARE(dialog.parserConfig().fields, previous.fields);
    }

    void visualPreviewSupportsEveryParserType_data()
    {
        QTest::addColumn<int>("protocol");
        QTest::addColumn<double>("expectedValue");
        QTest::newRow("numbers") << int(AppPlot::Protocol::Numbers) << 24.8;
        QTest::newRow("delimited") << int(AppPlot::Protocol::Delimited) << 24.8;
        QTest::newRow("key-value") << int(AppPlot::Protocol::KeyValue) << 24.8;
        QTest::newRow("json") << int(AppPlot::Protocol::Json) << 24.8;
        QTest::newRow("binary") << int(AppPlot::Protocol::Binary) << 100.0;
        QTest::newRow("just-float") << int(AppPlot::Protocol::JustFloat) << 24.8;
    }

    void visualPreviewSupportsEveryParserType()
    {
        QFETCH(int, protocol);
        QFETCH(double, expectedValue);
        AppPlot::ParserConfig config;
        config.protocol = static_cast<AppPlot::Protocol>(protocol);
        PlotParserDialog dialog(config);
        dialog.show();
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *example = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotLoadExampleButton"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(sample && example && preview && apply);
        example->click();
        QVERIFY(!sample->toPlainText().isEmpty());
        QVERIFY(preview->rowCount() > 0);
        bool foundExpectedValue = false;
        for (int row = 0; row < preview->rowCount(); ++row) {
            bool validNumber = false;
            const double value = preview->item(row, 2)->text().toDouble(&validNumber);
            QVERIFY(validNumber);
            QVERIFY(!preview->item(row, 1)->text().isEmpty());
            foundExpectedValue |= qAbs(value - expectedValue) < 0.00001;
        }
        QVERIFY(foundExpectedValue);
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.parserConfig().protocol, config.protocol);
    }

    void fieldSelectionAndSampleEditsUpdatePreview()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::KeyValue;
        PlotParserDialog dialog(config);
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *fields = dialog.findChild<FluentQt::LineEdit *>(QStringLiteral("plotFieldsEdit"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *useFields = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotUseFieldsButton"));
        QVERIFY(sample && fields && preview && useFields);
        sample->setPlainText(QStringLiteral("temperature=20 pressure=7"));
        QCOMPARE(preview->rowCount(), 2);
        int pressureRow = -1;
        for (int row = 0; row < preview->rowCount(); ++row) {
            if (preview->item(row, 1)->text() == QStringLiteral("pressure")) {
                pressureRow = row;
            }
        }
        QVERIFY(pressureRow >= 0);
        preview->selectRow(pressureRow);
        useFields->click();
        QCOMPARE(fields->text(), QStringLiteral("pressure"));
        QCOMPARE(preview->rowCount(), 1);
        QCOMPARE(preview->item(0, 1)->text(), QStringLiteral("pressure"));
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("7"));
        sample->setPlainText(QStringLiteral("temperature=21 pressure=8"));
        QCOMPARE(preview->rowCount(), 1);
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("8"));
    }

    void longSamplesArePreviewedInPart()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::KeyValue;
        PlotParserDialog dialog(config);
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *status = dialog.findChild<FluentQt::FluentLabelBase *>(QStringLiteral("plotPreviewStatus"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(sample && preview && status && apply);
        QStringList lines;
        for (int index = 0; index < 20000; ++index) {
            lines.append(QStringLiteral("value=%1").arg(index));
        }
        sample->setPlainText(lines.join(QLatin1Char('\n')));
        QVERIFY(apply->isEnabled());
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("0"));
        // Only whole lines from the start are previewed, and the status says so.
        const QRegularExpressionMatch match = QRegularExpression(QStringLiteral("^(\\d+) ")).match(status->text());
        QVERIFY(match.hasMatch());
        const int previewed = match.captured(1).toInt();
        QVERIFY(previewed > 0 && previewed < lines.size());
        QVERIFY(status->text().contains(AppI18n::text(" · 样例较长，仅预览前 %1 行").arg(previewed)));
    }

    void binaryPayloadPreviewRequiresTemplateAndRejectsBadFrames()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::Binary;
        config.binarySource = AppPlot::BinarySource::Payload;
        AppPlot::BinaryField field;
        field.name = QStringLiteral("value");
        config.binaryFields = {field};
        PlotParserDialog dialog(config);
        dialog.setProtocolTemplates(AppProtocol::defaultTemplates());
        dialog.show();
        auto *templates = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotFrameTemplateCombo"));
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        auto *status = dialog.findChild<FluentQt::FluentLabelBase *>(QStringLiteral("plotPreviewStatus"));
        QVERIFY(templates && sample && preview && apply && status);
        QVERIFY(!apply->isEnabled());
        templates->setCurrentIndex(templates->findData(0));
        sample->setPlainText(QStringLiteral("AA 55 03 10 01 02 03 4D 6E"));
        QVERIFY(apply->isEnabled());
        QVERIFY(dialog.usesProtocolTemplate());
        QCOMPARE(dialog.protocolTemplate().name, AppProtocol::defaultTemplate().name);
        QCOMPARE(preview->rowCount(), 1);
        QCOMPARE(preview->item(0, 1)->text(), QStringLiteral("value"));
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("1"));

        sample->setPlainText(QStringLiteral("AA 55 03 10 01 02 03 4D 6F"));
        QVERIFY(!apply->isEnabled());
        QCOMPARE(preview->rowCount(), 0);
        QVERIFY(status->text().contains(AppI18n::text("帧校验错误，请检查样例或模板。")));
        sample->setPlainText(QStringLiteral("AA 55 03 10 01"));
        QVERIFY(!apply->isEnabled());
        QCOMPARE(preview->rowCount(), 0);
        sample->setPlainText(QStringLiteral("AA ZZ"));
        QVERIFY(!apply->isEnabled());
        QVERIFY(status->text().contains(QStringLiteral("HEX")));
        sample->setPlainText(QStringLiteral("AA 55 03 10 01 02 03 4D 6E"));
        QVERIFY(apply->isEnabled());
        apply->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.parserConfig().binarySource, AppPlot::BinarySource::Payload);
    }

    void templateFieldsDrivePlotPreviewAndTemplateSwitching()
    {
        auto first = AppProtocol::defaultTemplate();
        first.payloadFields = {
            {QStringLiteral("angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, -1}};
        auto second = first;
        second.name = QStringLiteral("second");
        second.header = QByteArray::fromHex("BB66");
        second.payloadFields = {
            {QStringLiteral("speed"), 1, AppPlot::BinaryType::UInt16, AppPlot::ByteOrder::BigEndian, 2, 3}};
        auto config = AppProtocol::payloadParserConfig(first);
        config.binaryFields[0].name = QStringLiteral("stale field");
        PlotParserDialog dialog(config);
        dialog.setProtocolTemplates({first, second});
        dialog.setProtocolTemplate(first);
        dialog.show();
        auto *fields = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotBinaryFieldsTable"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *templates = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotFrameTemplateCombo"));
        auto *filter = dialog.findChild<FluentQt::LineEdit *>(QStringLiteral("plotFieldsEdit"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(!fields->isVisible());
        QCOMPARE(preview->item(0, 1)->text(), QStringLiteral("angle"));
        QCOMPARE(preview->item(0, 2)->text().toDouble(), 11.34);
        filter->setText(QStringLiteral("angle"));
        templates->setCurrentIndex(templates->findData(1));
        QVERIFY(filter->text().isEmpty());
        QVERIFY(apply->isEnabled());
        QCOMPARE(preview->item(0, 1)->text(), QStringLiteral("speed"));
        QCOMPARE(preview->item(0, 2)->text().toDouble(), 203.0);
        apply->click();
        QCOMPARE(dialog.parserConfig().binaryFields, second.payloadFields);

        PlotParserDialog edit(config);
        edit.setProtocolTemplate(first);
        edit.findChild<FluentQt::PushButton *>(QStringLiteral("plotEditTemplateButton"))->click();
        QCOMPARE(edit.result(), PlotParserDialog::EditTemplate);
        QCOMPARE(edit.protocolTemplate(), first);
    }

    void invalidBinaryFieldPreventsConfirmation()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::Binary;
        config.binaryFields = {AppPlot::BinaryField{QStringLiteral("temperature"), 0, AppPlot::BinaryType::UInt16}};
        PlotParserDialog dialog(config);
        auto *fields = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotBinaryFieldsTable"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(fields && apply);
        QVERIFY(apply->isEnabled());
        fields->item(0, 1)->setText(QStringLiteral("-1"));
        QVERIFY(!apply->isEnabled());
        fields->item(0, 1)->setText(QStringLiteral("2"));
        QVERIFY(apply->isEnabled());
        fields->item(0, 4)->setText(QStringLiteral("not a number"));
        QVERIFY(!apply->isEnabled());
    }

    // FluentQtWidgets no longer replaces a font set on an input with its style sheet's, so the bare system fixed font
    // (11 pt Menlo on macOS) made the HEX samples and the byte view smaller than the inputs around them.
    void hexInputsUseTheTerminalFamilyAtTheInputSize()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window);
        PlotParserDialog dialog(AppPlot::ParserConfig{});
        const QList<QWidget *> inputs{
            window->findChild<QPlainTextEdit *>(QStringLiteral("protocolTemplateSampleEdit")),
            window->findChild<FluentQt::TextBrowser *>(QStringLiteral("protocolTemplateStructureView")),
            dialog.findChild<QPlainTextEdit *>(QStringLiteral("plotSampleEdit"))};
        const QString family = AppFontPreferences::terminalFont().family();
        for (QWidget *input : inputs) {
            QVERIFY(input);
            QCOMPARE(input->font().pixelSize(), 14);
            QCOMPARE(input->font().family(), family);
        }
    }

    void frameWindowVisualizesProtocolAndReportsMalformedSamples()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window && window->isWindow() && window->isVisible());
        window->setSampleHex(QStringLiteral("AA 55 03 10 01 02 03 4D 6E"));
        auto *structure = window->findChild<FluentQt::TextBrowser *>(QStringLiteral("protocolTemplateStructureView"));
        auto *table = window->findChild<FluentQt::TableView *>(QStringLiteral("protocolTemplateResultsTable"));
        auto *status =
            window->findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateParseStatusLabel"));
        auto *sample = window->findChild<QPlainTextEdit *>(QStringLiteral("protocolTemplateSampleEdit"));
        QVERIFY(structure && table && status && sample);
        QCOMPARE(table->model()->rowCount(), 5);
        QCOMPARE(table->model()->data(table->model()->index(0, 3)).toString(), QStringLiteral("AA 55"));
        QCOMPARE(table->model()->data(table->model()->index(2, 3)).toString(), QStringLiteral("10"));
        QCOMPARE(table->model()->data(table->model()->index(3, 3)).toString(), QStringLiteral("01 02 03"));
        QVERIFY(status->text().contains(AppI18n::text("校验正确")));
        QVERIFY(structure->toPlainText().contains(QStringLiteral("AA")));
        QVERIFY(structure->toPlainText().contains(QStringLiteral("55")));

        sample->setPlainText(QStringLiteral("AA 55 03 10 01 02 03 4D 6F"));
        QVERIFY(status->text().contains(AppI18n::text("校验错误")));
        sample->setPlainText(QStringLiteral("AA ZZ"));
        QCOMPARE(table->model()->rowCount(), 0);
        QVERIFY(status->text().contains(QStringLiteral("HEX")));
        QVERIFY(structure->toPlainText().isEmpty());
        sample->setPlainText(QStringLiteral("AA 55 03 10 01"));
        QCOMPARE(
            status->text(),
            AppProtocol::parseFrame(QByteArray::fromHex("AA55031001"), AppProtocol::defaultTemplate()).errorMessage);
    }

    void frameWindowEditsSavesAndRestoresTemplateAndSample()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window);
        auto *newButton = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateNewButton"));
        auto *name = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateNameEdit"));
        auto *header = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateHeaderEdit"));
        auto *offset = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplatePayloadOffsetEdit"));
        auto *length = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplatePayloadLengthEdit"));
        auto *save = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateSaveButton"));
        QVERIFY(newButton && name && header && offset && length && save);
        const int oldCount = page.m_protocolTemplates.size();
        newButton->click();
        QCOMPARE(page.m_protocolTemplates.size(), oldCount);
        name->setText(QStringLiteral("Saved visual protocol"));
        header->setText(QStringLiteral("AA BB"));
        offset->setText(QStringLiteral("2"));
        length->setText(QStringLiteral("2"));
        window->setSampleHex(QStringLiteral("AA BB 01 02"));
        QVERIFY(save->isEnabled());
        save->click();
        QCOMPARE(page.m_protocolTemplates.size(), oldCount + 1);
        QCOMPARE(page.m_protocolTemplates.last().name, QStringLiteral("Saved visual protocol"));
        QCOMPARE(page.m_protocolTemplates.last().header, QByteArray::fromHex("AABB"));
        QCOMPARE(page.m_protocolTemplates.last().payloadOffset, 2);
        QCOMPARE(page.m_protocolTemplates.last().payloadLength, 2);
        const int selected = page.m_protocolTemplateCombo->currentIndex();
        page.m_protocolTemplateCombo->setCurrentIndex(0);
        page.m_protocolTemplateCombo->setCurrentIndex(selected);
        QCOMPARE(window->sampleHex(), QStringLiteral("AA BB 01 02"));
        AppSettings settings;
        const QJsonDocument templates =
            QJsonDocument::fromJson(settings.value(QStringLiteral("protocolTemplate/templates")).toString().toUtf8());
        QCOMPARE(AppProtocol::listFromJson(templates.array()).last().name, QStringLiteral("Saved visual protocol"));
        const QJsonDocument examples = QJsonDocument::fromJson(
            settings.value(QStringLiteral("protocolTemplate/exampleFrames")).toString().toUtf8());
        QCOMPARE(examples.object().value(QStringLiteral("Saved visual protocol")).toString(),
                 QStringLiteral("AA BB 01 02"));
        WorkbenchPage restored(nullptr, false, false);
        restored.showProtocolTemplateWindow();
        QCOMPARE(restored.m_protocolNameEdit->text(), QStringLiteral("Saved visual protocol"));
        QCOMPARE(restored.m_protocolTemplateWindow->sampleHex(), QStringLiteral("AA BB 01 02"));
    }

    void invalidFrameDefinitionCannotBeSaved()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window);
        const QJsonArray before = AppProtocol::listToJson(page.m_protocolTemplates);
        page.m_protocolHeaderEdit->setText(QStringLiteral("AA ZZ"));
        QVERIFY(!page.m_protocolSaveButton->isEnabled());
        page.saveCurrentProtocolTemplate();
        QCOMPARE(AppProtocol::listToJson(page.m_protocolTemplates), before);
        page.m_protocolHeaderEdit->setText(QStringLiteral("AA 55"));
        page.m_protocolPayloadOffsetEdit->setText(QStringLiteral("-1"));
        QVERIFY(!page.m_protocolSaveButton->isEnabled());
        page.saveCurrentProtocolTemplate();
        QCOMPARE(AppProtocol::listToJson(page.m_protocolTemplates), before);
        page.m_protocolPayloadOffsetEdit->setText(QStringLiteral("4"));
        QVERIFY(page.m_protocolSaveButton->isEnabled());
        page.m_protocolTrailerEdit->setText(QStringLiteral("0D ZZ"));
        QVERIFY(!page.m_protocolSaveButton->isEnabled());
        page.m_protocolTrailerEdit->setText(QStringLiteral("0D 0A"));
        QVERIFY(page.m_protocolSaveButton->isEnabled());
    }

    void frameWindowShowsTrailerAndChecksumRange()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        auto *table = window->findChild<FluentQt::TableView *>(QStringLiteral("protocolTemplateResultsTable"));
        auto *status =
            window->findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateParseStatusLabel"));
        auto *trailer = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateTrailerEdit"));
        auto *start = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateChecksumStartEdit"));
        QVERIFY(table && status && trailer && start);
        QVERIFY(start->isEnabled());
        trailer->setText(QStringLiteral("0D 0A"));
        start->setText(QStringLiteral("2"));
        const AppProtocol::ProtocolTemplate protocol = page.currentProtocolTemplateFromUi();
        QCOMPARE(protocol.trailer, QByteArray::fromHex("0D0A"));
        QCOMPARE(protocol.checksumStart, 2);

        const QByteArray frame = AppProtocol::exampleFrame(protocol);
        window->setSampleHex(bytesToHex(frame));
        QVERIFY2(status->text().contains(AppI18n::text("校验正确")), qPrintable(status->text()));
        const auto cell = [table](int row, int column) {
            return table->model()->data(table->model()->index(row, column)).toString();
        };
        QCOMPARE(cell(5, 0), AppI18n::text("帧尾"));
        QCOMPARE(cell(5, 3), QStringLiteral("0D 0A"));
        const int checksumOffset = int(frame.size()) - 4;
        QVERIFY(table->model()
                    ->index(4, 4)
                    .data(Qt::ToolTipRole)
                    .toString()
                    .contains(AppI18n::text("覆盖 %1").arg(QStringLiteral("2–%1").arg(checksumOffset - 1))));

        page.m_protocolChecksumAlgorithmCombo->setCurrentIndex(
            page.m_protocolChecksumAlgorithmCombo->findData(AppProtocol::checksumNoneKey()));
        QVERIFY(!start->isEnabled());
    }

    void excessiveFourByteLengthIsRejectedByBothProtocolPreviews_data()
    {
        QTest::addColumn<QByteArray>("frame");
        QTest::newRow("signed-boundary") << QByteArray::fromHex("AA557FFFFFFF");
        QTest::newRow("unsigned-boundary") << QByteArray::fromHex("AA55FFFFFFFF");
    }

    void excessiveFourByteLengthIsRejectedByBothProtocolPreviews()
    {
        QFETCH(QByteArray, frame);
        auto protocol = AppProtocol::defaultTemplate();
        protocol.lengthOffset = 2;
        protocol.lengthSize = 4;
        protocol.lengthByteOrder = AppChecksum::ByteOrder::BigEndian;
        protocol.payloadOffset = 6;
        protocol.commandSize = 0;
        protocol.checksumAlgorithm = QStringLiteral("none");
        const auto parsed = AppProtocol::parseFrame(frame, protocol);
        QVERIFY(!parsed.ok);
        QCOMPARE(parsed.errorMessage, AppI18n::text("解析出的帧长度无效"));

        ProtocolTemplateWindow window(new QWidget);
        window.setProtocolTemplate(protocol);
        window.setSampleHex(bytesToHex(frame));
        window.show();
        auto *status =
            window.findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateParseStatusLabel"));
        QVERIFY(status);
        QCOMPARE(status->text(), parsed.errorMessage);

        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::Binary;
        config.binarySource = AppPlot::BinarySource::Payload;
        PlotParserDialog dialog(config);
        dialog.setProtocolTemplate(protocol);
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        auto *plotStatus = dialog.findChild<FluentQt::FluentLabelBase *>(QStringLiteral("plotPreviewStatus"));
        QVERIFY(sample && apply && plotStatus);
        sample->setPlainText(bytesToHex(frame));
        QVERIFY(!apply->isEnabled());
        QCOMPARE(plotStatus->text(), parsed.errorMessage);
    }

    void switchingToBinaryKeepsTheSampleBytes()
    {
        PlotParserDialog dialog(AppPlot::ParserConfig{}, nullptr, true);
        auto *combo = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
        auto *mode = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotSampleModeCombo"));
        auto *sample = dialog.findChild<FluentQt::PlainTextEdit *>(QStringLiteral("plotSampleEdit"));
        auto *example = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotLoadExampleButton"));
        auto *preview = dialog.findChild<FluentQt::TableWidget *>(QStringLiteral("plotPreviewTable"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(combo && mode && sample && example && preview && apply);
        combo->setCurrentIndex(combo->findData(QStringLiteral("delimited")));
        example->click();
        const QString text = sample->toPlainText();
        QVERIFY(!text.isEmpty());

        // A text sample left from the previous protocol must not block binary.
        combo->setCurrentIndex(combo->findData(QStringLiteral("binary")));
        QCOMPARE(mode->currentData().toString(), QStringLiteral("hex"));
        QCOMPARE(sample->toPlainText(), bytesToHex(text.toUtf8()));
        QVERIFY(apply->isEnabled());
        QVERIFY(preview->rowCount() > 0);

        combo->setCurrentIndex(combo->findData(QStringLiteral("delimited")));
        QCOMPARE(mode->currentData().toString(), QStringLiteral("text"));
        QCOMPARE(sample->toPlainText(), text);
        QVERIFY(apply->isEnabled());
        QCOMPARE(preview->item(0, 2)->text(), QStringLiteral("24.8"));
    }

    void fieldFiltersStayWithTheirProtocol()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::KeyValue;
        config.fields = {QStringLiteral("temperature")};
        PlotParserDialog dialog(config);
        auto *combo = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
        auto *fields = dialog.findChild<FluentQt::LineEdit *>(QStringLiteral("plotFieldsEdit"));
        QVERIFY(combo && fields);
        QCOMPARE(fields->text(), QStringLiteral("temperature"));
        // Key-value names mean nothing to delimited values, whose channels are CH1, CH2 and so on.
        combo->setCurrentIndex(combo->findData(QStringLiteral("delimited")));
        QVERIFY(fields->text().isEmpty());
        fields->setText(QStringLiteral("CH2"));
        combo->setCurrentIndex(combo->findData(QStringLiteral("keyValue")));
        QVERIFY(fields->text().isEmpty());
    }

    void templateWithoutSavedSampleShowsAValidFrame()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        auto first = AppProtocol::defaultTemplate();
        auto second = first;
        second.name = QStringLiteral("Other header");
        second.header = QByteArray::fromHex("BB66");
        auto sameLayout = first;
        sameLayout.name = QStringLiteral("Same layout");
        page.m_protocolTemplates = {first, second, sameLayout};
        page.updateProtocolTemplateCombo(0);
        const QString firstSample = window->sampleHex();
        QVERIFY(AppProtocol::parseFrame(parseHexPayload(firstSample).bytes, first).checksumValid);

        page.m_protocolTemplateCombo->setCurrentIndex(1);
        const auto parsed = AppProtocol::parseFrame(parseHexPayload(window->sampleHex()).bytes, second);
        QVERIFY2(parsed.ok && parsed.checksumValid, qPrintable(parsed.errorMessage));
        page.saveCurrentProtocolTemplate();
        const QJsonObject examples =
            QJsonDocument::fromJson(
                AppSettings().value(QStringLiteral("protocolTemplate/exampleFrames")).toString().toUtf8())
                .object();
        QCOMPARE(examples.value(second.name).toString(), window->sampleHex());
        QVERIFY(examples.value(second.name).toString() != firstSample);

        // Templates with the same layout generate the same sample.
        page.m_protocolTemplateCombo->setCurrentIndex(0);
        const QString validSample = window->sampleHex();
        QVERIFY(AppProtocol::parseFrame(parseHexPayload(validSample).bytes, first).checksumValid);
        page.m_protocolTemplateCombo->setCurrentIndex(2);
        QCOMPARE(window->sampleHex(), validSample);
    }

    void sampleFollowsProtocolEditsAutomatically()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        page.m_protocolHeaderEdit->setText(QStringLiteral("BB 66"));
        page.m_protocolChecksumAlgorithmCombo->setCurrentIndex(
            page.m_protocolChecksumAlgorithmCombo->findData(QStringLiteral("crc32")));
        page.saveCurrentProtocolTemplate();
        page.m_protocolHeaderEdit->setText(QStringLiteral("BB 67"));
        const auto protocol = page.currentProtocolTemplateFromUi();
        const auto frame = parseHexPayload(page.m_protocolTemplateWindow->sampleHex()).bytes;
        QVERIFY(frame.startsWith(QByteArray::fromHex("BB67")));
        const auto parsed = AppProtocol::parseFrame(frame, protocol);
        QVERIFY2(parsed.ok && parsed.checksumValid, qPrintable(parsed.errorMessage));
    }

    void newTemplateResetsEveryOption()
    {
        WorkbenchPage page(nullptr, false, false);
        auto selected = AppProtocol::defaultTemplate();
        selected.lengthMode = AppProtocol::LengthMode::FrameLength;
        selected.lengthByteOrder = AppChecksum::ByteOrder::LittleEndian;
        selected.checksumByteOrder = AppChecksum::ByteOrder::BigEndian;
        page.m_protocolTemplates = {selected};
        page.updateProtocolTemplateCombo(0);
        QCOMPARE(page.currentProtocolTemplateFromUi().lengthMode, AppProtocol::LengthMode::FrameLength);

        page.showProtocolTemplateWindow();
        auto *newButton = page.m_protocolTemplateWindow->findChild<FluentQt::PushButton *>(
            QStringLiteral("protocolTemplateNewButton"));
        QVERIFY(newButton);
        newButton->click();
        const AppProtocol::ProtocolTemplate draft = page.currentProtocolTemplateFromUi();
        const AppProtocol::ProtocolTemplate defaults;
        QCOMPARE(draft.lengthMode, defaults.lengthMode);
        QCOMPARE(draft.lengthByteOrder, defaults.lengthByteOrder);
        QCOMPARE(draft.checksumByteOrder, defaults.checksumByteOrder);
        QCOMPARE(draft.checksumAlgorithm, AppProtocol::checksumNoneKey());
        QVERIFY(draft.header.isEmpty());
    }

    void unsavedTemplateDraftDoesNotChangeLiveParsing()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_protocolEnabledCheck->setChecked(true);
        page.showProtocolTemplateWindow();
        auto *newButton = page.m_protocolTemplateWindow->findChild<FluentQt::PushButton *>(
            QStringLiteral("protocolTemplateNewButton"));
        QVERIFY(newButton);
        newButton->click();
        page.m_protocolHeaderEdit->setText(QStringLiteral("CC DD"));

        page.handleReceivedData(QByteArray::fromHex("AA5503100102034D6E"));
        QCOMPARE(page.m_records.size(), 1);
        // The saved default template still parses received frames.
        QVERIFY2(page.m_records.first().sourceLabel.contains(QStringLiteral("CMD 10")),
                 qPrintable(page.m_records.first().sourceLabel));
    }

    void latestFrameIsKeptWhileTheEditorIsClosed()
    {
        WorkbenchPage page(nullptr, false, false);
        auto *window = page.m_protocolTemplateWindow;
        auto *latest = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateLastFrameButton"));
        QVERIFY(latest);
        QVERIFY(!window->isVisible());
        const QByteArray frame = QByteArray::fromHex("AA5503100102034D6E");
        page.handleReceivedData(frame);

        page.showProtocolTemplateWindow();
        QVERIFY(latest->isEnabled());
        latest->click();
        QCOMPARE(window->sampleHex(), bytesToHex(frame));
        page.m_protocolNameEdit->setText(QStringLiteral("Renamed captured sample"));
        QCOMPARE(window->sampleHex(), bytesToHex(frame));
    }

    void restoringTheEditorRefreshesItsPreview()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        auto *validation =
            window->findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateValidationLabel"));
        QVERIFY(validation);
        window->showMinimized();
        QVERIFY(window->isMinimized());
        window->setConfigurationError(QStringLiteral("changed while minimized"));
        window->showNormal();
        QTRY_COMPARE(validation->text(), QStringLiteral("changed while minimized"));
    }

    void plotParserDialogLineBufferedCheckboxPersistsConfig()
    {
        AppPlot::ParserConfig config;
        config.protocol = AppPlot::Protocol::KeyValue;
        config.lineBuffered = false;
        PlotParserDialog dialog(config);
        dialog.show();
        auto *combo = dialog.findChild<FluentQt::ComboBox *>(QStringLiteral("plotProtocolCombo"));
        auto *lineBuffered = dialog.findChild<FluentQt::CheckBox *>(QStringLiteral("plotLineBufferedCheck"));
        auto *apply = dialog.findChild<FluentQt::PushButton *>(QStringLiteral("plotApplyButton"));
        QVERIFY(combo && lineBuffered && apply);
        QVERIFY(lineBuffered->isVisible());
        QVERIFY(!lineBuffered->isChecked());
        lineBuffered->setChecked(true);
        combo->setCurrentIndex(combo->findData(QStringLiteral("justFloat")));
        QVERIFY(!lineBuffered->isVisible());
        combo->setCurrentIndex(combo->findData(QStringLiteral("keyValue")));
        QVERIFY(lineBuffered->isVisible());
        apply->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        QVERIFY(dialog.parserConfig().lineBuffered);
    }

    void textFrameTemplateEditorPreviewAndSaveRestore()
    {
        WorkbenchPage page(nullptr, false, false);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window);

        auto *newButton = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateNewButton"));
        auto *nameEdit = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateNameEdit"));
        auto *formatSegment =
            window->findChild<FluentQt::SegmentedWidget *>(QStringLiteral("protocolTemplateFormatSegment"));
        auto *prefixEdit = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTextPrefixEdit"));
        auto *delimEdit = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTextDelimiterEdit"));
        auto *termCombo = window->findChild<FluentQt::ComboBox *>(QStringLiteral("protocolTextTerminatorCombo"));
        auto *addrEdit = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTextAddressColumnEdit"));
        auto *checksumCombo = window->findChild<FluentQt::ComboBox *>(QStringLiteral("protocolTextChecksumCombo"));
        auto *fieldsTable = window->findChild<FluentQt::TableWidget *>(QStringLiteral("protocolTextFieldsTable"));
        auto *addFieldBtn = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTextAddFieldButton"));
        auto *saveButton = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateSaveButton"));
        auto *validation =
            window->findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateValidationLabel"));
        auto *resultsTable = window->findChild<FluentQt::TableView *>(QStringLiteral("protocolTemplateResultsTable"));
        QVERIFY(newButton && nameEdit && formatSegment && prefixEdit && delimEdit && termCombo && addrEdit &&
                checksumCombo && fieldsTable && addFieldBtn && saveButton && validation && resultsTable);

        newButton->click();
        nameEdit->setText(QStringLiteral("Text Motor Protocol"));
        formatSegment->setCurrentItem(QStringLiteral("text"));
        prefixEdit->setText(QStringLiteral("$MOTOR,"));
        delimEdit->setText(QStringLiteral(","));
        termCombo->setCurrentIndex(termCombo->findData(QStringLiteral("\r\n")));
        addrEdit->setText(QStringLiteral("0"));
        checksumCombo->setCurrentIndex(checksumCombo->findData(QStringLiteral("nmea-xor")));

        addFieldBtn->click();
        addFieldBtn->click();
        QCOMPARE(fieldsTable->rowCount(), 2);
        fieldsTable->item(0, 0)->setText(QStringLiteral("Speed"));
        fieldsTable->item(1, 0)->setText(QStringLiteral("Current"));

        QVERIFY2(validation->text().contains(AppI18n::text("样例解析通过")), qPrintable(validation->text()));
        QVERIFY(resultsTable->model()->rowCount() >= 4);
        QVERIFY(saveButton->isEnabled());
        saveButton->click();

        const auto saved = page.m_protocolTemplates.last();
        QCOMPARE(saved.name, QStringLiteral("Text Motor Protocol"));
        QCOMPARE(saved.format, AppProtocol::FrameFormat::Text);
        QCOMPARE(saved.textPrefix, QStringLiteral("$MOTOR,"));
        QCOMPARE(saved.textDelimiter, QStringLiteral(","));
        QCOMPARE(saved.textTerminator, QStringLiteral("\r\n"));
        QCOMPARE(saved.textAddressColumn, 0);
        QCOMPARE(saved.textChecksumMode, QStringLiteral("nmea-xor"));
        QCOMPARE(saved.textFields.size(), 2);
        QCOMPARE(saved.textFields.at(0).name, QStringLiteral("Speed"));
        QCOMPARE(saved.textFields.at(1).name, QStringLiteral("Current"));

        WorkbenchPage restored(nullptr, false, false);
        restored.showProtocolTemplateWindow();
        const auto restoredTemplate = restored.currentProtocolTemplateFromUi();
        QCOMPARE(restoredTemplate.name, QStringLiteral("Text Motor Protocol"));
        QCOMPARE(restoredTemplate.format, AppProtocol::FrameFormat::Text);
        QCOMPARE(restoredTemplate.textPrefix, QStringLiteral("$MOTOR,"));
        QCOMPARE(restoredTemplate.textAddressColumn, 0);
        QCOMPARE(restoredTemplate.textChecksumMode, QStringLiteral("nmea-xor"));
        QCOMPARE(restoredTemplate.textFields.size(), 2);
        auto *restoredSegment = restored.m_protocolTemplateWindow->findChild<FluentQt::SegmentedWidget *>(
            QStringLiteral("protocolTemplateFormatSegment"));
        QVERIFY(restoredSegment);
        QCOMPARE(restoredSegment->currentItem(), QStringLiteral("text"));
    }

    void timestampFieldJsonRoundTripAndTemplateWindowPersistence()
    {
        // 1. JSON round-trip and operator== with qFuzzyCompare for timestampField & timestampUnitSeconds.
        AppProtocol::ProtocolTemplate tpl = AppProtocol::defaultTemplate();
        tpl.name = QStringLiteral("Timestamped Binary");
        tpl.payloadFields = {
            {QStringLiteral("ts"), 0, AppPlot::BinaryType::UInt32, AppPlot::ByteOrder::LittleEndian, 1.0, 0.0},
            {QStringLiteral("angle"), 4, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0.0}};
        tpl.timestampField = QStringLiteral("ts");
        tpl.timestampUnitSeconds = 0.000001;

        const QJsonObject json = AppProtocol::toJson(tpl);
        QCOMPARE(json.value(QStringLiteral("timestampField")).toString(), QStringLiteral("ts"));
        QVERIFY(qFuzzyCompare(json.value(QStringLiteral("timestampUnitSeconds")).toDouble(), 0.000001));
        const AppProtocol::ProtocolTemplate restored = AppProtocol::fromJson(json);
        QVERIFY(restored == tpl);

        AppProtocol::ProtocolTemplate differentUnit = restored;
        differentUnit.timestampUnitSeconds = 0.001;
        QVERIFY(!(differentUnit == tpl));

        AppProtocol::ProtocolTemplate emptyTs = AppProtocol::defaultTemplate();
        const QJsonObject emptyJson = AppProtocol::toJson(emptyTs);
        QVERIFY(!emptyJson.contains(QStringLiteral("timestampField")));
        QJsonObject legacyJson = emptyJson;
        legacyJson.remove(QStringLiteral("timestampUnitSeconds"));
        QVERIFY(AppProtocol::fromJson(legacyJson) == emptyTs);

        // 2. ProtocolTemplateWindow timestamp combo options, enablement, applyTo, and persistence via WorkbenchPage.
        WorkbenchPage page(nullptr, false, false);
        page.m_protocolTemplates = {tpl};
        page.updateProtocolTemplateCombo(0);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        QVERIFY(window);

        auto *fieldCombo = window->findChild<FluentQt::ComboBox *>(QStringLiteral("protocolTimestampFieldCombo"));
        auto *unitCombo = window->findChild<FluentQt::ComboBox *>(QStringLiteral("protocolTimestampUnitCombo"));
        auto *saveButton = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolTemplateSaveButton"));
        QVERIFY(fieldCombo && unitCombo && saveButton);

        QCOMPARE(fieldCombo->count(), 3);
        QCOMPARE(fieldCombo->itemData(0).toString(), QString());
        QCOMPARE(fieldCombo->currentData().toString(), QStringLiteral("ts"));
        QVERIFY(unitCombo->isEnabled());
        QCOMPARE(unitCombo->currentData().toString(), QStringLiteral("us"));

        QSignalSpy changedSpy(window, &ProtocolTemplateWindow::changed);
        unitCombo->setCurrentIndex(unitCombo->findData(QStringLiteral("sample")));
        QVERIFY(changedSpy.count() >= 1);

        AppProtocol::ProtocolTemplate applied;
        window->applyTo(applied);
        QCOMPARE(applied.timestampField, QStringLiteral("ts"));
        QVERIFY(qFuzzyCompare(applied.timestampUnitSeconds, 1.0));
        // Selecting "采样序号" stays on the sample index item across template updates.
        QCOMPARE(unitCombo->currentData().toString(), QStringLiteral("sample"));

        // Switch to ms, select "angle", save, and verify restoration in a fresh WorkbenchPage.
        fieldCombo->setCurrentIndex(fieldCombo->findData(QStringLiteral("angle")));
        unitCombo->setCurrentIndex(unitCombo->findData(QStringLiteral("ms")));
        QVERIFY(saveButton->isEnabled());
        saveButton->click();

        WorkbenchPage persisted(nullptr, false, false);
        persisted.showProtocolTemplateWindow();
        const AppProtocol::ProtocolTemplate loaded = persisted.currentProtocolTemplateFromUi();
        QCOMPARE(loaded.timestampField, QStringLiteral("angle"));
        QVERIFY(qFuzzyCompare(loaded.timestampUnitSeconds, 0.001));
        auto *loadedFieldCombo = persisted.m_protocolTemplateWindow->findChild<FluentQt::ComboBox *>(
            QStringLiteral("protocolTimestampFieldCombo"));
        auto *loadedUnitCombo = persisted.m_protocolTemplateWindow->findChild<FluentQt::ComboBox *>(
            QStringLiteral("protocolTimestampUnitCombo"));
        QVERIFY(loadedFieldCombo && loadedUnitCombo);
        QCOMPARE(loadedFieldCombo->currentData().toString(), QStringLiteral("angle"));
        QVERIFY(loadedUnitCombo->isEnabled());
        QCOMPARE(loadedUnitCombo->currentData().toString(), QStringLiteral("ms"));

        // Clearing timestampField back to system receive time disables the unit combo.
        loadedFieldCombo->setCurrentIndex(0);
        QCOMPARE(loadedFieldCombo->currentData().toString(), QString());
        QVERIFY(!loadedUnitCombo->isEnabled());
    }
};

QTEST_MAIN(ProtocolWindowsTest)
#include "tst_protocol_windows.moc"
