#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/core/font_preferences.h"
#include "app/core/hex_utils.h"
#include "app/view/data_table_window.h"
#include "app/view/plot_measurement_overlay.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/protocol_payload_editor.h"
#include "app/view/protocol_template_window.h"
#include "app/view/workbench_page.h"

#include <FluentQtWidgets/FluentQtWidgets.h>
#include <QtCore/QAbstractItemModel>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTextStream>
#include <QtGui/QImage>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <cmath>
#include <memory>

class ProtocolAnalysisTest : public QObject
{
    Q_OBJECT

    static AppProtocol::ProtocolTemplate motorTemplate()
    {
        auto item = AppProtocol::defaultTemplate();
        item.name = QStringLiteral("Motors");
        item.commandOffset = 4;
        item.payloadOffset = 5;
        item.addressOffset = 3;
        item.addressSize = 1;
        item.payloadFields = {
            {QStringLiteral("Angle"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.01, 0},
            {QStringLiteral("Speed"), 2, AppPlot::BinaryType::UInt16},
            {QStringLiteral("Status"), 4, AppPlot::BinaryType::UInt8}};
        return item;
    }

    static QByteArray motorFrame(int address, qint16 angle = 7033, quint16 speed = 120,
                                 const QByteArray &header = QByteArray::fromHex("AA55"))
    {
        QByteArray frame = header;
        frame.append(char(5));
        frame.append(char(address));
        frame.append(char(0x10));
        frame.append(char(angle & 0xff));
        frame.append(char((quint16(angle) >> 8) & 0xff));
        frame.append(char(speed & 0xff));
        frame.append(char(speed >> 8));
        frame.append(char(1));
        frame +=
            AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian).bytes;
        return frame;
    }

    static FluentQt::TableWidget *values(ProtocolAnalysisWindow &window)
    {
        return window.findChild<FluentQt::TableWidget *>(QStringLiteral("protocolAnalysisValues"));
    }

    static FluentQt::RealtimePlotWidget *plot(ProtocolAnalysisWindow &window)
    {
        return window.findChild<FluentQt::RealtimePlotWidget *>(QStringLiteral("protocolAnalysisPlot"));
    }

    static void start(ProtocolAnalysisWindow &window)
    {
        window.setProtocolTemplates({motorTemplate()}, QStringLiteral("Motors"));
        window.setParsingEnabled(true);
        window.show();
    }

  private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(app);
        Q_INIT_RESOURCE(fluentqtwidgets);
        FluentQt::FluentConfig::instance()->setFileName(
            QDir(AppSettings::directoryPath()).filePath(QStringLiteral("fluent.json")));
        AppI18n::installTranslators(qApp, QStringLiteral("zh_CN"));
        FluentQt::ThemeManager::instance()->setTheme(FluentQt::Theme::Light);
    }

    void init()
    {
        AppSettings settings;
        settings.clear();
    }

    void templatesKeepFieldsAndRemainBackwardCompatible()
    {
        const auto item = motorTemplate();
        const auto restored = AppProtocol::fromJson(AppProtocol::toJson(item));
        QVERIFY(restored == item);
        auto modified = restored;
        modified.payloadFields[0].scale = 0.1;
        QVERIFY(!(modified == item));
        auto oldJson = AppProtocol::toJson(AppProtocol::defaultTemplate());
        oldJson.remove(QStringLiteral("payloadFields"));
        oldJson.remove(QStringLiteral("addressOffset"));
        oldJson.remove(QStringLiteral("addressSize"));
        QVERIFY(AppProtocol::fromJson(oldJson) == AppProtocol::defaultTemplate());
        const auto frame = motorFrame(2, -5904);
        const auto parsed = AppProtocol::parseFrame(frame, restored);
        QVERIFY(parsed.ok && parsed.checksumValid);
        const auto decoded =
            AppPlot::extractSamples(AppProtocol::payloadParserConfig(restored), {}, frame, parsed.payload);
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(decoded.first().size(), 3);
        QCOMPARE(decoded.first().first().value, -59.04);
    }

    void rejectsAmbiguousNamesAndInvalidFieldRanges()
    {
        auto item = motorTemplate();
        QVERIFY(AppProtocol::payloadConfigurationError(item).isEmpty());
        item.payloadFields[1].name = item.payloadFields.first().name;
        QVERIFY(!AppProtocol::payloadConfigurationError(item).isEmpty());
        item.payloadFields[1].name.clear();
        QVERIFY(!AppProtocol::payloadConfigurationError(item).isEmpty());
        item = motorTemplate();
        item.payloadLength = 4;
        QVERIFY(!AppProtocol::payloadConfigurationError(item).isEmpty());
        item.payloadFields.removeLast();
        QVERIFY(AppProtocol::payloadConfigurationError(item).isEmpty());
        item.addressOffset = -1;
        QVERIFY(!AppProtocol::payloadConfigurationError(item).isEmpty());
    }

    void editorSavesAndRestoresFieldDefinitions()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_protocolTemplates = {motorTemplate()};
        page.updateProtocolTemplateCombo(0);
        auto *editor = page.m_protocolPayloadEditor;
        auto *name = editor->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolPayloadFieldName"));
        auto *scale = editor->findChild<FluentQt::DoubleSpinBox *>(QStringLiteral("protocolPayloadFieldScale"));
        QVERIFY(name && scale);
        name->setText(QStringLiteral("Position"));
        scale->setValue(0.02);
        page.saveCurrentProtocolTemplate();
        WorkbenchPage restored(nullptr, false, false);
        restored.loadProtocolTemplates();
        const auto saved = restored.currentProtocolTemplateFromUi();
        QCOMPARE(saved.name, QStringLiteral("Motors"));
        QCOMPARE(saved.payloadFields.size(), 3);
        QCOMPARE(saved.payloadFields.first().name, QStringLiteral("Position"));
        QCOMPARE(saved.payloadFields.first().scale, 0.02);
        QCOMPARE(saved.addressOffset, 3);
        QCOMPARE(saved.addressSize, 1);
    }

    void draggingFieldsReordersPayloadAndPreservesGaps()
    {
        WorkbenchPage page(nullptr, false, false);
        auto definition = motorTemplate();
        definition.payloadFields[0].byteOffset = 1;
        definition.payloadFields[1].byteOffset = 5;
        definition.payloadFields[1].type = AppPlot::BinaryType::UInt32;
        definition.payloadFields[2].byteOffset = 10;
        page.m_protocolTemplates = {definition};
        page.updateProtocolTemplateCombo(0);
        page.showProtocolTemplateWindow();
        auto *window = page.m_protocolTemplateWindow;
        auto *table = window->findChild<FluentQt::TableView *>(QStringLiteral("protocolTemplateResultsTable"));
        auto *model = table->model();
        const auto fieldRow = [model](const QString &name) {
            for (int row = 0; row < model->rowCount(); ++row)
                if (model->index(row, 0).data().toString() == name)
                    return row;
            return -1;
        };
        const int angleRow = fieldRow(QStringLiteral("Angle"));
        const int statusRow = fieldRow(QStringLiteral("Status"));
        QVERIFY(angleRow >= 0 && statusRow >= 0);
        QVERIFY(!(model->flags(model->index(0, 0)) & Qt::ItemIsDragEnabled));
        std::unique_ptr<QMimeData> drag(model->mimeData({model->index(statusRow, 0)}));
        QVERIFY(!model->canDropMimeData(drag.get(), Qt::MoveAction, 0, 0, {}));
        QVERIFY(model->dropMimeData(drag.get(), Qt::MoveAction, angleRow, 0, {}));
        const auto reordered = page.currentProtocolTemplateFromUi();
        QCOMPARE(reordered.payloadFields[0].name, QStringLiteral("Status"));
        QCOMPARE(reordered.payloadFields[0].byteOffset, 1);
        QCOMPARE(reordered.payloadFields[1].name, QStringLiteral("Angle"));
        QCOMPARE(reordered.payloadFields[1].byteOffset, 4);
        QCOMPARE(reordered.payloadFields[1].scale, 0.01);
        QCOMPARE(reordered.payloadFields[2].name, QStringLiteral("Speed"));
        QCOMPARE(reordered.payloadFields[2].byteOffset, 7);
        QCOMPARE(table->currentIndex().siblingAtColumn(0).data().toString(), QStringLiteral("Status"));
        const auto parsed = AppProtocol::parseFrame(parseHexPayload(window->sampleHex()).bytes, reordered);
        QVERIFY(parsed.ok && parsed.checksumValid);
        QCOMPARE(parsed.payload.size(), 11);

        drag.reset(model->mimeData({model->index(fieldRow(QStringLiteral("Status")), 0)}));
        QVERIFY(model->dropMimeData(drag.get(), Qt::MoveAction, fieldRow(QStringLiteral("Speed")) + 1, 0, {}));
        QVERIFY(page.currentProtocolTemplateFromUi() == definition);
        QCOMPARE(table->currentIndex().siblingAtColumn(0).data().toString(), QStringLiteral("Status"));
    }

    void enablingProtocolOpensAnalysisAndUsesSelectedTemplate()
    {
        WorkbenchPage page(nullptr, false, false);
        page.m_protocolTemplates = {motorTemplate()};
        page.updateProtocolTemplateCombo(0);
        page.m_protocolEnabledCheck->setChecked(true);
        auto *window = page.m_protocolAnalysisWindow;
        QVERIFY(window && window->isVisible());
        QVERIFY(!QApplication::activeModalWidget());
        page.appendRecord(WorkbenchPage::RecordDirection::Tx, motorFrame(3), false);
        QCOMPARE(values(*window)->rowCount(), 0);
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, motorFrame(1), false);
        QCOMPARE(values(*window)->rowCount(), 3);
        QTRY_COMPARE(values(*window)->item(0, 3)->text(), QStringLiteral("70.33"));
        page.showProtocolAnalysisWindow();
        QCOMPARE(page.m_protocolAnalysisWindow, window);
        QCOMPARE(values(*window)->rowCount(), 3);
        auto *enabled = window->findChild<FluentQt::CheckBox *>(QStringLiteral("protocolAnalysisEnabled"));
        enabled->setChecked(false);
        QVERIFY(!page.m_protocolEnabledCheck->isChecked());
        page.appendRecord(WorkbenchPage::RecordDirection::Rx, motorFrame(2), false);
        QCOMPARE(values(*window)->rowCount(), 3);
    }

    void separatesAddressesAndPlotsOnOneTimeAxis()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const auto now = QDateTime::currentDateTime();
        window.appendRecord(now, motorFrame(1, 7033));
        window.appendRecord(now.addMSecs(10), motorFrame(2, -5904));
        auto *table = values(window);
        QCOMPARE(table->rowCount(), 6);
        QTRY_COMPARE(table->item(0, 3)->text(), QStringLiteral("70.33"));
        QTRY_COMPARE(table->item(3, 3)->text(), QStringLiteral("-59.04"));
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("01"));
        QCOMPARE(table->item(3, 1)->text(), QStringLiteral("02"));
        table->item(0, 0)->setCheckState(Qt::Checked);
        table->item(3, 0)->setCheckState(Qt::Checked);
        QCOMPARE(plot(window)->seriesCount(), 2);
        QCOMPARE(plot(window)->points(0).first().y(), 70.33);
        QCOMPARE(plot(window)->points(1).first().y(), -59.04);
        window.appendRecord(now.addSecs(1), motorFrame(1, 7100));
        window.appendRecord(now.addMSecs(1010), motorFrame(2, -5800));
        QCOMPARE(plot(window)->points(0).size(), 2);
        QCOMPARE(plot(window)->points(1).size(), 2);
        QCOMPARE(plot(window)->points(0).last(), QPointF(1.0, 71.0));
        QCOMPARE(plot(window)->points(1).last(), QPointF(1.01, -58.0));
        table->item(3, 0)->setCheckState(Qt::Unchecked);
        QVERIFY(!plot(window)->isSeriesVisible(1));
        table->item(3, 0)->setCheckState(Qt::Checked);
        QCOMPARE(plot(window)->points(1).size(), 2);
    }

    void supportsSeveralTemplatesWithoutCrossMatching()
    {
        ProtocolAnalysisWindow window;
        auto second = motorTemplate();
        second.name = QStringLiteral("Sensors");
        second.header = QByteArray::fromHex("BB66");
        window.setProtocolTemplates({motorTemplate(), second}, QStringLiteral("Motors"));
        window.setParsingEnabled(true);
        window.show();
        auto *templates = window.findChild<FluentQt::TableWidget *>(QStringLiteral("protocolAnalysisTemplates"));
        templates->item(1, 0)->setCheckState(Qt::Checked);
        const auto now = QDateTime::currentDateTime();
        window.appendRecord(now, motorFrame(1, 123));
        window.appendRecord(now, motorFrame(1, 456, 120, second.header));
        QCOMPARE(values(window)->rowCount(), 6);
        QTRY_COMPARE(values(window)->item(0, 3)->text(), QStringLiteral("1.23"));
        QTRY_COMPARE(values(window)->item(3, 3)->text(), QStringLiteral("4.56"));
        QCOMPARE(values(window)->item(0, 1)->text(), QStringLiteral("01 · Motors"));
        QCOMPARE(values(window)->item(3, 1)->text(), QStringLiteral("01 · Sensors"));
        templates->item(0, 0)->setCheckState(Qt::Unchecked);
        window.appendRecord(now, motorFrame(1));
        QCOMPARE(values(window)->rowCount(), 0);
        window.appendRecord(now, motorFrame(1, 456, 120, second.header));
        QCOMPARE(values(window)->rowCount(), 3);
    }

    void reassemblesRawReadsAndDiscardsBadChecksums()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const auto now = QDateTime::currentDateTime();
        const auto first = motorFrame(1);
        const auto second = motorFrame(2, -5904);
        window.appendRecord(now, QByteArray::fromHex("0000") + first.left(1), true);
        window.appendRecord(now, first.mid(1, 6), true);
        QCOMPARE(values(window)->rowCount(), 0);
        window.appendRecord(now, first.mid(7) + second, true);
        QCOMPARE(values(window)->rowCount(), 6);
        auto bad = motorFrame(3);
        bad[bad.size() - 1] ^= 0x01;
        window.appendRecord(now, bad + motorFrame(4), true);
        QCOMPARE(values(window)->rowCount(), 9);
        QCOMPARE(values(window)->item(6, 1)->text(), QStringLiteral("04"));
    }

    void endedRecordsRecoverAfterAnIncompleteLengthCandidate()
    {
        auto item = motorTemplate();
        item.lengthSize = 2;
        item.commandOffset = 4;
        item.addressOffset = 5;
        item.payloadOffset = 6;
        const auto good = AppProtocol::exampleFrame(item);
        auto damaged = good;
        damaged[2] = char(0xff);
        damaged[3] = char(0xff);
        const auto bytes = damaged + good + good;
        QByteArray buffer;
        // Without a boundary, this could still be the payload of a longer frame.
        QVERIFY(AppProtocol::takeFrames(buffer, bytes, item, true).isEmpty());
        QCOMPARE(buffer, bytes);
        const auto decoded = AppProtocol::takeFrames(buffer, bytes, item, false);
        QCOMPARE(decoded.size(), 2);
        QCOMPARE(decoded[0].bytes, good);
        QCOMPARE(decoded[1].bytes, good);
        QVERIFY(buffer.isEmpty());
    }

    void partialOuterFrameKeepsAValidFrameInsideItsPayload()
    {
        const auto item = motorTemplate();
        const auto inner = motorFrame(1);
        auto outer = QByteArray::fromHex("AA55000110") + inner + QByteArray::fromHex("1234");
        outer[2] = char(inner.size() + 2);
        outer += AppChecksum::calculate(outer, item.checksumAlgorithm, item.checksumByteOrder).bytes;
        const int split = item.payloadOffset + inner.size();
        QByteArray buffer;
        QVERIFY(AppProtocol::takeFrames(buffer, outer.left(split), item, true).isEmpty());
        const auto decoded = AppProtocol::takeFrames(buffer, outer.mid(split), item, true);
        QCOMPARE(decoded.size(), 1);
        QCOMPARE(decoded.first().bytes, outer);
        const auto ended = AppProtocol::takeFrames(buffer, outer, item, false);
        QCOMPARE(ended.size(), 1);
        QCOMPARE(ended.first().bytes, outer);
    }

    void pausesHiddenWindowsAndClearsPartialReads()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const auto now = QDateTime::currentDateTime();
        const auto first = motorFrame(1);
        window.appendRecord(now, first.left(6), true);
        auto *pause = window.findChild<FluentQt::PushButton *>(QStringLiteral("protocolAnalysisPause"));
        pause->click();
        window.appendRecord(now, first, true);
        QCOMPARE(values(window)->rowCount(), 0);
        QCOMPARE(plot(window)->refreshRate(), 0);
        pause->click();
        window.appendRecord(now, first.mid(6), true);
        QCOMPARE(values(window)->rowCount(), 0);
        window.hide();
        window.appendRecord(now, first);
        QCOMPARE(values(window)->rowCount(), 0);
        window.show();
        window.appendRecord(now, first);
        QCOMPARE(values(window)->rowCount(), 3);
        values(window)->item(0, 0)->setCheckState(Qt::Checked);
        window.clearData();
        QCOMPARE(values(window)->item(0, 3)->text(), QStringLiteral("—"));
        QCOMPARE(values(window)->item(0, 0)->checkState(), Qt::Checked);
        QCOMPARE(plot(window)->points(0).size(), 0);
    }

    void reloadsCurveChoicesAndSavedTemplateChanges()
    {
        ProtocolAnalysisWindow first;
        start(first);
        const auto now = QDateTime::currentDateTime();
        first.appendRecord(now, motorFrame(1));
        values(first)->item(0, 0)->setCheckState(Qt::Checked);
        first.close();
        ProtocolAnalysisWindow second;
        start(second);
        second.appendRecord(now, motorFrame(1));
        QCOMPARE(values(second)->item(0, 0)->checkState(), Qt::Checked);
        QCOMPARE(plot(second)->points(0).size(), 1);
        auto changed = motorTemplate();
        changed.payloadFields[0].scale = 0.02;
        second.setProtocolTemplates({changed});
        QCOMPARE(values(second)->rowCount(), 0);
        second.appendRecord(now, motorFrame(1));
        QTRY_COMPARE(values(second)->item(0, 3)->text(), QStringLiteral("140.66"));
        QCOMPARE(plot(second)->points(0).size(), 1);
    }

    void missingPayloadFieldsDoNotKeepOldMeasurements()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const auto now = QDateTime::currentDateTime();
        window.appendRecord(now, motorFrame(1));
        auto shortFrame = motorFrame(1).left(7);
        shortFrame[2] = char(2);
        shortFrame +=
            AppChecksum::calculate(shortFrame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian)
                .bytes;
        window.appendRecord(now, shortFrame);
        QTRY_COMPARE(values(window)->item(1, 3)->text(), QStringLiteral("—"));
        QTRY_COMPARE(values(window)->item(2, 3)->text(), QStringLiteral("—"));
        QTRY_COMPARE(values(window)->item(0, 3)->text(), QStringLiteral("70.33"));
    }

    void boundsDeviceRowsAndSimultaneousCurves()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const auto now = QDateTime::currentDateTime();
        for (int address = 0; address < 90; ++address) {
            window.appendRecord(now, motorFrame(address));
        }
        QCOMPARE(values(window)->rowCount(), 256);
        for (int row = 0; row <= AppPlot::MaximumChannels; ++row) {
            values(window)->item(row, 0)->setCheckState(Qt::Checked);
        }
        QCOMPARE(values(window)->item(AppPlot::MaximumChannels, 0)->checkState(), Qt::Unchecked);
        QCOMPARE(plot(window)->seriesCount(), AppPlot::MaximumChannels);
    }

    void editorReportsMissingBytesAndUpdatesSelectedField()
    {
        WorkbenchPage page(nullptr, false, false);
        auto definition = motorTemplate();
        definition.name = QStringLiteral("虚拟总线");
        definition.commandSize = 0;
        definition.payloadOffset = 4;
        definition.payloadFields[0].name = QStringLiteral("角度");
        definition.payloadFields[1].name = QStringLiteral("转速");
        definition.payloadFields[2].name = QStringLiteral("状态");
        page.m_protocolTemplates = {definition};
        page.updateProtocolTemplateCombo(0);
        auto *window = page.m_protocolTemplateWindow;
        window->resize(1100, 760);
        page.showProtocolTemplateWindow();
        window->setSampleHex(QStringLiteral("AA 55 03 10 01 02 03 4D 6E"));
        auto *validation =
            window->findChild<FluentQt::FluentLabelBase *>(QStringLiteral("protocolTemplateValidationLabel"));
        auto *table = window->findChild<FluentQt::TableView *>(QStringLiteral("protocolTemplateResultsTable"));
        auto *name = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolPayloadFieldName"));
        auto *scale = window->findChild<FluentQt::DoubleSpinBox *>(QStringLiteral("protocolPayloadFieldScale"));
        auto *type = window->findChild<FluentQt::ComboBox *>(QStringLiteral("protocolPayloadFieldType"));
        QVERIFY(validation && table && name && scale && type);
        QCOMPARE(validation->text(), AppI18n::text("样例载荷不足：当前 %1 B，数据字段至少需要 %2 B。").arg(3).arg(5));
        QCOMPARE(table->model()->rowCount(), 7);
        const auto fieldRow = [table](int field) {
            for (int row = 0; row < table->model()->rowCount(); ++row) {
                const auto index = table->model()->index(row, 0);
                if (index.data(Qt::UserRole).toString() == QStringLiteral("field") &&
                    index.data(Qt::UserRole + 1).toInt() == field)
                    return row;
            }
            return -1;
        };
        const int speedRow = fieldRow(1);
        QVERIFY(speedRow >= 0);
        QCOMPARE(table->model()->index(speedRow, 4).data().toString(), AppI18n::text("无法解析"));
        QCOMPARE(table->model()->index(speedRow, 5).data().toString(), AppI18n::text("缺少 %1 B").arg(1));
        table->selectRow(speedRow);
        QCOMPARE(name->text(), QStringLiteral("转速"));
        QVERIFY(type->isVisible() && scale->isVisible());
        QVERIFY(window->rect().contains(scale->mapTo(window, scale->rect().bottomRight())));
        table->selectRow(fieldRow(0));
        QCOMPARE(name->text(), QStringLiteral("角度"));
        QCOMPARE(scale->value(), 0.01);
        const QString capturedSample = window->sampleHex();
        name->setText(QStringLiteral("角度改名"));
        QCOMPARE(window->sampleHex(), capturedSample);
        name->setText(QStringLiteral("角度"));
        scale->setValue(0.02);
        QCOMPARE(table->model()->index(fieldRow(0), 4).data().toString(), QStringLiteral("10.26"));
        QCOMPARE(window->sampleHex(), capturedSample);
        window->findChild<FluentQt::PlainTextEdit *>(QStringLiteral("protocolTemplateSampleEdit"))->clear();
        scale->setValue(0.01);
        const auto frame = parseHexPayload(window->sampleHex());
        const auto parsed = AppProtocol::parseFrame(frame.bytes, definition);
        QVERIFY(frame.ok && parsed.ok && parsed.checksumValid);
        QCOMPARE(parsed.payload.size(), 5);
        QCOMPARE(table->model()->index(fieldRow(0), 4).data().toString(), QStringLiteral("12.34"));
        QCOMPARE(table->model()->index(fieldRow(1), 4).data().toString(), QStringLiteral("200"));
        QCOMPARE(table->model()->index(fieldRow(2), 4).data().toString(), QStringLiteral("1"));
        QCOMPARE(table->model()->index(2, 4).data().toString(), QStringLiteral("01"));
        auto *templateName = window->findChild<FluentQt::LineEdit *>(QStringLiteral("protocolTemplateNameEdit"));
        QVERIFY(templateName && templateName->isVisible());
        templateName->setText(QStringLiteral("临时名称"));
        QVERIFY(templateName->isVisible());
        templateName->setText(definition.name);
        table->selectRow(fieldRow(0));
        auto *add = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolPayloadAdd-u16"));
        auto *remove = window->findChild<FluentQt::PushButton *>(QStringLiteral("protocolPayloadRemoveField"));
        QVERIFY(add && remove);
        add->click();
        QCOMPARE(page.currentProtocolTemplateFromUi().payloadFields.last().type, AppPlot::BinaryType::UInt16);
        QCOMPARE(page.currentProtocolTemplateFromUi().payloadFields.last().byteOffset, 5);
        QCOMPARE(
            AppProtocol::parseFrame(parseHexPayload(window->sampleHex()).bytes, page.currentProtocolTemplateFromUi())
                .payload.size(),
            7);
        remove->click();
        QCOMPARE(page.currentProtocolTemplateFromUi().payloadFields.size(), 3);
        QCOMPARE(
            AppProtocol::parseFrame(parseHexPayload(window->sampleHex()).bytes, page.currentProtocolTemplateFromUi())
                .payload.size(),
            5);
    }

    void generatedSampleIncludesBigEndianFloatAfterAGap()
    {
        auto definition = motorTemplate();
        definition.payloadFields = {
            {QStringLiteral("value"), 8, AppPlot::BinaryType::Float32, AppPlot::ByteOrder::BigEndian}};
        const auto frame = AppProtocol::exampleFrame(definition);
        const auto parsed = AppProtocol::parseFrame(frame, definition);
        QVERIFY(parsed.ok && parsed.checksumValid);
        QCOMPARE(parsed.payload.size(), 12);
        QCOMPARE(parsed.payload.mid(8), QByteArray::fromHex("41480000"));
        const auto samples =
            AppPlot::extractSamples(AppProtocol::payloadParserConfig(definition), {}, frame, parsed.payload);
        QCOMPARE(samples.size(), 1);
        QCOMPARE(samples.first().size(), 1);
        QCOMPARE(samples.first().first().value, 12.5);
    }

    void updatingUnselectedTemplatesPreservesActiveChannelsAndPlot()
    {
        ProtocolAnalysisWindow window;
        auto active = motorTemplate();
        auto other = motorTemplate();
        other.name = QStringLiteral("Sensors");
        other.header = QByteArray::fromHex("BB66");

        window.setProtocolTemplates({active}, active.name);
        window.setParsingEnabled(true);
        window.show();

        const auto now = QDateTime::currentDateTime();
        window.appendRecord(now, motorFrame(1, 7033));
        values(window)->item(0, 0)->setCheckState(Qt::Checked);
        window.appendRecord(now.addSecs(1), motorFrame(1, 7100));
        QCOMPARE(values(window)->rowCount(), 3);
        QCOMPARE(plot(window)->points(0).size(), 2);
        QTRY_COMPARE(values(window)->item(0, 3)->text(), QStringLiteral("71"));

        // Adding an unselected template preserves active rows and plot history.
        window.setProtocolTemplates({active, other});
        QCOMPARE(values(window)->rowCount(), 3);
        QCOMPARE(plot(window)->points(0).size(), 2);
        QCOMPARE(values(window)->item(0, 3)->text(), QStringLiteral("71"));

        // Editing an unselected template also preserves active rows and plot history.
        other.payloadFields[0].scale = 0.05;
        window.setProtocolTemplates({active, other});
        QCOMPARE(values(window)->rowCount(), 3);
        QCOMPARE(plot(window)->points(0).size(), 2);
        QCOMPARE(values(window)->item(0, 3)->text(), QStringLiteral("71"));

        // Active template continues appending onto the existing curve.
        window.appendRecord(now.addSecs(2), motorFrame(1, 7200));
        QCOMPARE(plot(window)->points(0).size(), 3);

        // Editing the active template resets its channels and plot.
        active.payloadFields[0].scale = 0.02;
        window.setProtocolTemplates({active, other});
        QCOMPARE(values(window)->rowCount(), 0);
        QCOMPARE(plot(window)->points(0).size(), 0);
    }

    void textFrameProtocolSeparatesDevicesAndPlotsValues()
    {
        AppProtocol::ProtocolTemplate item = AppProtocol::defaultTextTemplate();
        item.name = QStringLiteral("TextMotors");
        item.format = AppProtocol::FrameFormat::Text;
        item.textPrefix = QStringLiteral("$MOTOR,");
        item.textDelimiter = QStringLiteral(",");
        item.textTerminator = QStringLiteral("\r\n");
        item.textAddressColumn = 0;
        item.textChecksumMode = QStringLiteral("nmea-xor");
        item.textFields = {{QStringLiteral("Speed"), 1, 0.1, 0.0}, {QStringLiteral("Current"), 2, 1.0, 0.0}};

        const auto nmeaFrame = [](const QByteArray &body) {
            quint8 cs = 0;
            const qsizetype start = body.startsWith('$') ? 1 : 0;
            for (qsizetype i = start; i < body.size(); ++i) {
                cs ^= static_cast<quint8>(body.at(i));
            }
            return body + '*' + QStringLiteral("%1").arg(cs, 2, 16, QLatin1Char('0')).toUpper().toLatin1() + "\r\n";
        };

        const QByteArray motor1 = nmeaFrame("$MOTOR,01,1500,12.5");
        const QByteArray motor2 = nmeaFrame("$MOTOR,02,1800,14.0");
        QByteArray corrupt = motor1;
        corrupt[corrupt.size() - 3] = (corrupt.at(corrupt.size() - 3) == '0') ? '1' : '0';

        ProtocolAnalysisWindow window;
        window.setProtocolTemplates({item}, item.name);
        window.setParsingEnabled(true);
        window.show();

        const auto now = QDateTime::currentDateTime();
        window.appendRecord(now, motor1.left(8), true);
        QCOMPARE(values(window)->rowCount(), 0);
        window.appendRecord(now, motor1.mid(8) + corrupt, true);
        window.appendRecord(now.addMSecs(500), motor2, true);

        auto *table = values(window);
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(0, 1)->text(), QStringLiteral("01"));
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Speed"));
        QCOMPARE(table->item(2, 1)->text(), QStringLiteral("02"));
        QCOMPARE(table->item(2, 2)->text(), QStringLiteral("Speed"));
        QTRY_COMPARE(table->item(0, 3)->text(), QStringLiteral("150"));
        QTRY_COMPARE(table->item(1, 3)->text(), QStringLiteral("12.5"));
        QTRY_COMPARE(table->item(2, 3)->text(), QStringLiteral("180"));
        QTRY_COMPARE(table->item(3, 3)->text(), QStringLiteral("14"));

        table->item(0, 0)->setCheckState(Qt::Checked);
        table->item(2, 0)->setCheckState(Qt::Checked);
        QCOMPARE(plot(window)->seriesCount(), 2);
        QCOMPARE(plot(window)->points(0).first().y(), 150.0);
        QCOMPARE(plot(window)->points(1).first().y(), 180.0);
    }

    void dualCursorsCsvExportPngExportAndLatestValuesSnapshot()
    {
        ProtocolAnalysisWindow window;
        start(window);
        window.resize(1280, 720);
        QApplication::processEvents();

        auto *overlay = window.measurementOverlay();
        QVERIFY(overlay);
        QVERIFY(!overlay->xIsSampleIndex());
        auto *measurementLabel = window.findChild<QLabel *>(QStringLiteral("protocolAnalysisMeasurementLabel"));
        QVERIFY(measurementLabel);
        QCOMPARE(measurementLabel->font().family(), AppFontPreferences::inputMonospaceFont().family());
        QCOMPARE(measurementLabel->font().pixelSize(), 12);

        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-01T12:00:00.000Z"), Qt::ISODateWithMs);
        // Motor 01 Angle: 10.0, 30.0, 50.0, 20.0, 40.0 at t = 0.00, 0.25, 0.50, 0.75, 1.00 s.
        window.appendRecord(t0, motorFrame(1, 1000, 100));
        window.appendRecord(t0.addMSecs(100), motorFrame(2, -1000, 200));
        window.appendRecord(t0.addMSecs(250), motorFrame(1, 3000, 110));
        window.appendRecord(t0.addMSecs(500), motorFrame(1, 5000, 120));
        window.appendRecord(t0.addMSecs(600), motorFrame(2, -2000, 210));
        window.appendRecord(t0.addMSecs(750), motorFrame(1, 2000, 130));
        window.appendRecord(t0.addMSecs(1000), motorFrame(1, 4000, 140));

        QCOMPARE(window.validFrameCount(), qint64(7));
        const auto latest = window.latestValues();
        QCOMPARE(latest.size(), 6);
        QCOMPARE(latest.at(0).templateName, QStringLiteral("Motors"));
        QCOMPARE(latest.at(0).address, QStringLiteral("01"));
        QCOMPARE(latest.at(0).fieldName, QStringLiteral("Angle"));
        QVERIFY(qAbs(latest.at(0).value - 40.0) < 1e-6);
        QCOMPARE(latest.at(0).timestamp, t0.addMSecs(1000));
        QCOMPARE(latest.at(3).templateName, QStringLiteral("Motors"));
        QCOMPARE(latest.at(3).address, QStringLiteral("02"));
        QCOMPARE(latest.at(3).fieldName, QStringLiteral("Angle"));
        QVERIFY(qAbs(latest.at(3).value - (-20.0)) < 1e-6);
        QCOMPARE(latest.at(3).timestamp, t0.addMSecs(600));

        // Before enabling curves, writeCsv() exports the decoded snapshot table.
        {
            QString snapshotCsv;
            QTextStream out(&snapshotCsv);
            window.writeCsv(out);
            out.flush();
            const QStringList lines = snapshotCsv.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            QCOMPARE(lines.first(),
                     QString(QChar(0xFEFF)) + QStringLiteral("template,address,field,value,time_s,timestamp"));
            QVERIFY(snapshotCsv.contains(QStringLiteral("Motors,01,Angle,40,1,")));
            QVERIFY(snapshotCsv.contains(QStringLiteral("Motors,02,Angle,-20,0.6,")));
        }

        // Now enable curves on both Motor 01 Angle (row 0) and Motor 02 Angle (row 3) and append fresh time-series
        // data.
        auto *table = values(window);
        window.clearData();
        table->item(0, 0)->setCheckState(Qt::Checked);
        table->item(3, 0)->setCheckState(Qt::Checked);
        window.appendRecord(t0, motorFrame(1, 1000, 100));
        window.appendRecord(t0.addMSecs(100), motorFrame(2, -1000, 200));
        window.appendRecord(t0.addMSecs(250), motorFrame(1, 3000, 110));
        window.appendRecord(t0.addMSecs(500), motorFrame(1, 5000, 120));
        window.appendRecord(t0.addMSecs(600), motorFrame(2, -2000, 210));
        window.appendRecord(t0.addMSecs(750), motorFrame(1, 2000, 130));
        window.appendRecord(t0.addMSecs(1000), motorFrame(1, 4000, 140));
        QTRY_VERIFY(plot(window)->isVisible());
        QApplication::processEvents();

        // Select Motor 01 Angle and measure interval [0.25s, 0.75s].
        table->selectRow(0);
        QCOMPARE(overlay->activeSeriesIndex(), 0);
        overlay->setCursorA(0.25);
        overlay->setCursorB(0.75);
        const auto m1 = overlay->summary();
        QVERIFY(m1.hasStats);
        QCOMPARE(m1.seriesName, QStringLiteral("01 · Motors / Angle"));
        QCOMPARE(m1.sampleCount, 3);
        QVERIFY(qAbs(m1.deltaX - 0.5) < 1e-6);
        QVERIFY(qAbs(m1.deltaTimeSec - 0.5) < 1e-6);
        QVERIFY(qAbs(m1.frequencyHz - 2.0) < 1e-6);
        QVERIFY(qAbs(m1.cursorAY - 30.0) < 1e-6);
        QVERIFY(qAbs(m1.cursorBY - 20.0) < 1e-6);
        QVERIFY(qAbs(m1.deltaY - (-10.0)) < 1e-6);
        QVERIFY(qAbs(m1.min - 20.0) < 1e-6);
        QVERIFY(qAbs(m1.max - 50.0) < 1e-6);
        QVERIFY(qAbs(m1.avg - (100.0 / 3.0)) < 1e-6);
        QVERIFY(qAbs(m1.peakToPeak - 30.0) < 1e-6);
        QVERIFY(measurementLabel->text().contains(QStringLiteral("A/B:")));
        QVERIFY(measurementLabel->text().contains(QStringLiteral("2.00 Hz")));

        // Selecting Motor 02 Angle switches the active measured curve.
        table->selectRow(3);
        QCOMPARE(overlay->activeSeriesIndex(), 1);
        overlay->setCursorA(0.1);
        overlay->setCursorB(0.6);
        const auto m2 = overlay->summary();
        QVERIFY(m2.hasStats);
        QCOMPARE(m2.seriesName, QStringLiteral("02 · Motors / Angle"));
        QCOMPARE(m2.sampleCount, 2);
        QVERIFY(qAbs(m2.deltaTimeSec - 0.5) < 1e-6);
        QVERIFY(qAbs(m2.deltaY - (-10.0)) < 1e-6);
        QVERIFY(qAbs(m2.min - (-20.0)) < 1e-6);
        QVERIFY(qAbs(m2.max - (-10.0)) < 1e-6);
        QVERIFY(qAbs(m2.peakToPeak - 10.0) < 1e-6);

        // Test toolbar controls and Shift/Alt mouse clicks.
        auto *cursorToggle = window.findChild<FluentQt::ToggleButton *>(QStringLiteral("protocolAnalysisCursorToggle"));
        auto *clearCursors = window.findChild<QToolButton *>(QStringLiteral("protocolAnalysisClearCursors"));
        QVERIFY(cursorToggle && clearCursors);
        clearCursors->click();
        QVERIFY(!overlay->hasCursorA() && !overlay->hasCursorB());
        cursorToggle->click();
        QVERIFY(overlay->isCursorModeEnabled());

        const QRectF pr = overlay->plotRect();
        QVERIFY(pr.width() > 50.0 && pr.height() > 50.0);
        const QPoint clickA(qRound(pr.left() + pr.width() * 0.2), qRound(pr.center().y()));
        const QPoint clickB(qRound(pr.left() + pr.width() * 0.8), qRound(pr.center().y()));
        // Plain left clicks place A then B when cursor mode is enabled.
        QTest::mouseClick(plot(window), Qt::LeftButton, Qt::NoModifier, clickA);
        QVERIFY(overlay->hasCursorA() && !overlay->hasCursorB());
        QTest::mouseClick(plot(window), Qt::LeftButton, Qt::NoModifier, clickB);
        QVERIFY(overlay->hasCursorA() && overlay->hasCursorB());
        QVERIFY(overlay->cursorBX() > overlay->cursorAX());

        // Turn off cursor mode and verify Shift/Alt clicks still place A and B.
        cursorToggle->click();
        QVERIFY(!overlay->isCursorModeEnabled());
        clearCursors->click();
        QTest::mouseClick(plot(window), Qt::LeftButton, Qt::ShiftModifier, clickA);
        QTest::mouseClick(plot(window), Qt::LeftButton, Qt::AltModifier, clickB);
        QVERIFY(overlay->hasCursorA() && overlay->hasCursorB());
        QVERIFY(overlay->cursorBX() > overlay->cursorAX());

        // With curves plotted, writeCsv() exports merged time-series rows.
        {
            QString curveCsv;
            QTextStream out(&curveCsv);
            window.writeCsv(out);
            out.flush();
            const QStringList lines = curveCsv.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            QCOMPARE(lines.first(),
                     QString(QChar(0xFEFF)) + QStringLiteral("time_s,01 · Motors / Angle,02 · Motors / Angle"));
            QVERIFY(lines.contains(QStringLiteral("0,10,")));
            QVERIFY(lines.contains(QStringLiteral("0.1,,-10")));
            QVERIFY(lines.contains(QStringLiteral("0.25,30,")));
            QVERIFY(lines.contains(QStringLiteral("0.5,50,")));
            QVERIFY(lines.contains(QStringLiteral("0.6,,-20")));
            QVERIFY(lines.contains(QStringLiteral("0.75,20,")));
            QVERIFY(lines.contains(QStringLiteral("1,40,")));
        }

        // savePlotImage() produces a valid non-empty PNG.
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString pngPath = tempDir.filePath(QStringLiteral("protocol_analysis.png"));
        QVERIFY(window.savePlotImage(pngPath));
        QVERIFY(QFileInfo(pngPath).size() > 0);
        const QImage exported(pngPath);
        QVERIFY(!exported.isNull());
        QVERIFY(exported.width() > 0 && exported.height() > 0);
    }

    void triggerMarkersRenderAndClearWithData()
    {
        ProtocolAnalysisWindow window;
        start(window);
        window.resize(1280, 720);
        QApplication::processEvents();

        auto *overlay = window.measurementOverlay();
        QVERIFY(overlay);
        QVERIFY(overlay->eventMarkers().isEmpty());

        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-26T12:00:00.000Z"), Qt::ISODateWithMs);
        window.appendRecord(t0, motorFrame(1, 1000, 100));
        auto *table = values(window);
        table->item(0, 0)->setCheckState(Qt::Checked);
        window.appendRecord(t0.addMSecs(500), motorFrame(1, 5000, 250));
        QTRY_VERIFY(plot(window)->isVisible());
        QApplication::processEvents();

        window.addTriggerMarker(QStringLiteral("CRC 错误"));
        QCOMPARE(overlay->eventMarkers().size(), 1);
        QVERIFY(qAbs(overlay->eventMarkers().first().x - 0.5) < 1e-6);
        QCOMPARE(overlay->eventMarkers().first().label, QStringLiteral("CRC 错误"));

        // Exercise cursor-vs-marker badge collision and headless paint.
        overlay->setCursorA(0.5);
        overlay->addEventMarker(0.5, QStringLiteral("Angle = 50 越限"));
        QCOMPARE(overlay->eventMarkers().size(), 2);

        const QPixmap pixmap = plot(window)->grab();
        QVERIFY(!pixmap.isNull());
        QVERIFY(pixmap.width() > 0 && pixmap.height() > 0);

        window.clearData();
        QVERIFY(overlay->eventMarkers().isEmpty());
    }

    void minimizedWindowContinuesCapturingWithoutDroppingHalfFrames()
    {
        ProtocolAnalysisWindow window;
        start(window);
        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-26T12:00:00.000Z"), Qt::ISODateWithMs);
        window.appendRecord(t0, motorFrame(1, 1000, 100));
        auto *table = values(window);
        QCOMPARE(table->rowCount(), 3);
        table->item(0, 0)->setCheckState(Qt::Checked);
        QCOMPARE(plot(window)->points(0).size(), 1);

        // Start a split stream frame before minimizing, then finish it while minimized.
        const QByteArray second = motorFrame(1, 2500, 150);
        const QByteArray third = motorFrame(1, 4000, 200);
        window.appendRecord(t0.addMSecs(100), second.left(5), true);

        window.showMinimized();
        QVERIFY(window.isMinimized());
        QVERIFY(window.isVisible());
        QCOMPARE(plot(window)->refreshRate(), 0);
        QVERIFY(!plot(window)->updatesEnabled());

        window.appendRecord(t0.addMSecs(200), second.mid(5), true);
        window.appendRecord(t0.addMSecs(400), third, true);

        QCOMPARE(window.validFrameCount(), qint64(3));
        QCOMPARE(plot(window)->points(0).size(), 3);
        QVERIFY(qAbs(plot(window)->points(0).at(1).y() - 25.0) < 1e-6);
        QVERIFY(qAbs(plot(window)->points(0).at(2).y() - 40.0) < 1e-6);
        QVERIFY(!window.m_valueTimer->isActive());

        window.showNormal();
        QVERIFY(plot(window)->refreshRate() > 0);
        QVERIFY(plot(window)->updatesEnabled());
        QCOMPARE(table->item(0, 3)->text(), QStringLiteral("40"));
    }

    void hardwareTimestampFieldDrivesXAxisAndHandlesMcuReboot()
    {
        auto item = AppProtocol::defaultTemplate();
        item.name = QStringLiteral("HwClock");
        item.commandOffset = 3;
        item.commandSize = 1;
        item.payloadOffset = 4;
        item.payloadFields = {
            {QStringLiteral("ts"), 0, AppPlot::BinaryType::UInt32, AppPlot::ByteOrder::LittleEndian, 1.0, 0.0},
            {QStringLiteral("val"), 4, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.1, 0.0}};
        item.timestampField = QStringLiteral("ts");
        item.timestampUnitSeconds = 0.001;

        const auto makeFrame = [](quint32 tsMs, qint16 val) {
            QByteArray frame = QByteArray::fromHex("AA550610");
            frame.append(char(tsMs & 0xff));
            frame.append(char((tsMs >> 8) & 0xff));
            frame.append(char((tsMs >> 16) & 0xff));
            frame.append(char((tsMs >> 24) & 0xff));
            frame.append(char(val & 0xff));
            frame.append(char((quint16(val) >> 8) & 0xff));
            frame += AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian)
                         .bytes;
            return frame;
        };

        ProtocolAnalysisWindow window;
        window.setProtocolTemplates({item}, item.name);
        window.setParsingEnabled(true);
        window.show();
        values(window)->item(1, 0)->setCheckState(Qt::Checked); // "val"

        // All frames arrive in a single host timestamp burst; X spacing must come from hardware ts.
        const QDateTime burstTime =
            QDateTime::fromString(QStringLiteral("2026-12-26T12:00:00.000Z"), Qt::ISODateWithMs);
        window.appendRecord(burstTime, makeFrame(1000, 100));
        window.appendRecord(burstTime, makeFrame(1250, 200));
        window.appendRecord(burstTime, makeFrame(1500, 300));
        // MCU reboot: device timestamp wraps backward to 50 ms, then 150 ms.
        window.appendRecord(burstTime, makeFrame(50, 400));
        window.appendRecord(burstTime, makeFrame(150, 500));

        const QVector<QPointF> pts = plot(window)->points(0);
        QCOMPARE(pts.size(), 5);
        QVERIFY(qAbs(pts.at(0).x() - 0.0) < 1e-6);
        QVERIFY(qAbs(pts.at(1).x() - 0.25) < 1e-6);
        QVERIFY(qAbs(pts.at(2).x() - 0.50) < 1e-6);
        QVERIFY(qAbs(pts.at(3).x() - 0.0) < 1e-6);
        QVERIFY(qAbs(pts.at(4).x() - 0.10) < 1e-6);
        QVERIFY(qAbs(pts.at(2).y() - 30.0) < 1e-6);
    }

    void locateRecordRequestedEmitsFromToolbarAndDoubleClickAndSelectsInDataTable()
    {
        ProtocolAnalysisWindow window;
        start(window);
        window.resize(1280, 720);
        QApplication::processEvents();

        const QDateTime t0 = QDateTime::fromString(QStringLiteral("2026-12-26T12:00:00.000Z"), Qt::ISODateWithMs);
        window.appendRecord(t0, motorFrame(1, 1000, 100), false, 101);
        values(window)->item(0, 0)->setCheckState(Qt::Checked);
        window.appendRecord(t0.addMSecs(500), motorFrame(1, 3000, 150), false, 102);
        window.appendRecord(t0.addMSecs(1000), motorFrame(1, 5000, 200), false, 103);
        QTRY_VERIFY(plot(window)->isVisible());
        QApplication::processEvents();

        auto *overlay = window.measurementOverlay();
        auto *locateBtn = window.findChild<QToolButton *>(QStringLiteral("protocolAnalysisLocateFrame"));
        QVERIFY(overlay && locateBtn);

        QSignalSpy locateSpy(&window, &ProtocolAnalysisWindow::locateRecordRequested);

        // 1. Cursor A takes priority.
        overlay->setCursorA(0.48);
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 1);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(102));

        // 2. Without Cursor A, latest trigger marker with recordId takes priority.
        overlay->clearCursors();
        window.addTriggerMarker(QStringLiteral("Fault"), 101);
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 2);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(101));

        // 3. Without Cursor A or markers, falls back to latest record.
        overlay->clearEventMarkers();
        locateBtn->click();
        QCOMPARE(locateSpy.count(), 3);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(103));

        // 4. Double-click on plot near a marker emits marker's recordId; away from marker emits nearest X recordId.
        overlay->addEventMarker(0.5, QStringLiteral("Peak"), QColor(), 102);
        const QRectF pr = overlay->plotRect();
        const double xMin = overlay->viewXMinimum();
        const double xMax = overlay->viewXMaximum();
        const int rawMarkerPx = qRound(pr.left() + (0.5 - xMin) / qMax(1e-6, xMax - xMin) * pr.width());
        const int markerPx = qBound(int(std::ceil(pr.left())) + 1, rawMarkerPx, int(std::floor(pr.right())) - 1);
        QTest::mouseDClick(plot(window), Qt::LeftButton, Qt::NoModifier, QPoint(markerPx, qRound(pr.center().y())));
        QCOMPARE(locateSpy.count(), 4);
        QCOMPARE(locateSpy.last().at(0).toLongLong(), qint64(102));

        // 5. DataTableWindow::selectRecordById clears active filters if needed and selects the record.
        DataTableWindow dataTable;
        QVector<DataTableRecord> records;
        for (qint64 id : {101, 102, 103}) {
            DataTableRecord rec;
            rec.recordIndex = id;
            rec.timestamp = t0.addMSecs((id - 101) * 500);
            rec.direction = id == 102 ? QStringLiteral("TX") : QStringLiteral("RX");
            rec.bytes = motorFrame(1, qint16((id - 100) * 1000));
            rec.length = int(rec.bytes.size());
            rec.hex = bytesToHex(rec.bytes);
            records.append(rec);
        }
        dataTable.setRecords(records);
        auto *filterEdit = dataTable.findChild<FluentQt::SearchLineEdit *>();
        QVERIFY(filterEdit);
        filterEdit->setText(QStringLiteral("NOMATCH_FILTER_STRING"));
        QVERIFY(dataTable.selectRecordById(102));
        QVERIFY(filterEdit->text().isEmpty());
        QVERIFY(!dataTable.selectRecordById(9999));
    }
};

QTEST_MAIN(ProtocolAnalysisTest)
#include "tst_protocol_analysis.moc"
