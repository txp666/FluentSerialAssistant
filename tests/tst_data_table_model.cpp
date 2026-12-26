#include "app/view/data_table_model.h"

#include "app/core/checksum_utils.h"
#include "app/core/frame_inspector.h"
#include "app/core/hex_utils.h"
#include "app/core/protocol_template.h"

#include <QtCore/QPersistentModelIndex>
#include <QtTest/QAbstractItemModelTester>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

namespace {

DataTableRecord record(qint64 id, int length = 1, const QString &direction = QStringLiteral("rx"))
{
    DataTableRecord result;
    result.recordIndex = id;
    result.timestamp = QDateTime::fromMSecsSinceEpoch(1700000000000 + id);
    result.direction = direction;
    result.length = length;
    result.hex = QStringLiteral("01 AB");
    result.text = QStringLiteral("Line\r\nNext");
    result.checksum = QStringLiteral("CRC16: 34 12");
    return result;
}

class CountingModel : public DataTableModel
{
  public:
    mutable int searchRequests = 0;

    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override
    {
        if (role == SearchRole) {
            ++searchRequests;
        }
        return DataTableModel::data(index, role);
    }
};

} // namespace

class DataTableModelTest : public QObject
{
    Q_OBJECT

  private slots:
    void displayAndReset();
    void appendIsIncremental();
    void trimPreservesRecordIdentity();
    void filterAndNumericSort();
    void localTimestampsKeepNumericSortValues();
    void emptyFilterDoesNotBuildSearchText();
    void lazyBytesFormattingAndChecksumConfigUpdatesInPlace();
    void spaceInsensitiveHexFilterMatchesBytesAndSpacedHex();
    void rawBytesRoleReturnsRecordBytes();
    void frameInspectorBinaryValidBadChecksumAndTruncated();
    void frameInspectorTextWithNmeaChecksumAndFields();
    void frameDiffModifiedAddedAndRemovedBytes();
};

void DataTableModelTest::displayAndReset()
{
    DataTableModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.columnCount(), int(DataTableModel::ColumnCount));
    QVERIFY(!model.data(QModelIndex()).isValid());

    DataTableRecord row = record(3000000000LL, 12, QStringLiteral(" TX "));
    row.source = QStringLiteral("  Serial source  ");
    model.setRecords({row});
    QCOMPARE(resetSpy.count(), 1);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.rowCount(model.index(0, 0)), 0);
    QCOMPARE(model.columnCount(model.index(0, 0)), 0);
    QCOMPARE(model.index(0, DataTableModel::SourceColumn).data().toString(), QStringLiteral("Serial source"));
    QCOMPARE(model.index(0, DataTableModel::TextColumn).data().toString(), QStringLiteral("Line\\r\\nNext"));
    QCOMPARE(model.index(0, DataTableModel::LengthColumn).data().toString(), QStringLiteral("12"));
    QCOMPARE(model.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), row.recordIndex);
    QCOMPARE(model.index(0, 0).data(DataTableModel::DirectionKeyRole).toString(), QStringLiteral("tx"));
    for (int column = 0; column < model.columnCount(); ++column) {
        QVERIFY(!model.index(0, column).data(Qt::ToolTipRole).isValid());
        QCOMPARE(model.index(0, column).data(Qt::AccessibleTextRole), model.index(0, column).data());
        QVERIFY(!model.headerData(column, Qt::Horizontal).toString().isEmpty());
    }
    QVERIFY(model.index(0, 0).data(DataTableModel::SearchRole).toString().contains(QStringLiteral("serial source")));

    model.setRecords({record(0)});
    QCOMPARE(model.index(0, DataTableModel::SourceColumn).data().toString(), QStringLiteral("-"));
    model.setRecords({});
    QCOMPARE(resetSpy.count(), 3);
    QCOMPARE(model.rowCount(), 0);
}

void DataTableModelTest::appendIsIncremental()
{
    DataTableModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    model.setRecords({record(0)});
    const QPersistentModelIndex selected(model.index(0, DataTableModel::HexColumn));
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy insertedSpy(&model, &QAbstractItemModel::rowsInserted);
    model.appendRecords({record(1), record(3), record(4)});
    QCOMPARE(model.rowCount(), 4);
    QCOMPARE(resetSpy.count(), 0);
    QCOMPARE(insertedSpy.count(), 1);
    QCOMPARE(insertedSpy.first().at(1).toInt(), 1);
    QCOMPARE(insertedSpy.first().at(2).toInt(), 3);
    QVERIFY(selected.isValid());
    QCOMPARE(selected.data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);
    model.appendRecords({});
    QCOMPARE(insertedSpy.count(), 1);
}

void DataTableModelTest::trimPreservesRecordIdentity()
{
    DataTableModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    // Gaps represent terminal frame separators, which have no table row.
    model.setRecords({record(1), record(3), record(7), record(8)});
    const QPersistentModelIndex removed(model.index(0, 0));
    const QPersistentModelIndex retained(model.index(2, 0));
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy removedSpy(&model, &QAbstractItemModel::rowsRemoved);

    model.removeRecordsBefore(4);
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(removedSpy.first().at(1).toInt(), 0);
    QCOMPARE(removedSpy.first().at(2).toInt(), 1);
    QVERIFY(!removed.isValid());
    QVERIFY(retained.isValid());
    QCOMPARE(retained.row(), 0);
    QCOMPARE(retained.data(DataTableModel::RecordIndexRole).toLongLong(), 7LL);
    QCOMPARE(model.rowForRecordIndex(7), 0);
    QCOMPARE(model.rowForRecordIndex(8), 1);
    QCOMPARE(model.rowForRecordIndex(6), -1);
    QCOMPARE(model.rowForRecordIndex(3), -1);

    model.removeRecordsBefore(7);
    QCOMPARE(removedSpy.count(), 1);
    model.appendRecords({record(10)});
    model.removeRecordsBefore(10);
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 10LL);
    QVERIFY(!retained.isValid());
    model.removeRecordsBefore(11);
    QCOMPARE(model.rowCount(), 0);
    QCOMPARE(model.rowForRecordIndex(10), -1);
    model.removeRecordsBefore(12);
    QCOMPARE(removedSpy.count(), 3);
    QCOMPARE(resetSpy.count(), 0);
}

void DataTableModelTest::filterAndNumericSort()
{
    DataTableModel model;
    DataTableFilterModel proxy;
    proxy.setSourceModel(&model);
    QAbstractItemModelTester tester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);
    DataTableRecord first = record(0, 100, QStringLiteral("TX"));
    first.source = QStringLiteral("Alpha");
    first.timestamp = QDateTime::fromMSecsSinceEpoch(1700000003000);
    DataTableRecord second = record(2, 2);
    second.source = QStringLiteral("Beta");
    second.timestamp = QDateTime::fromMSecsSinceEpoch(1700000001000);
    DataTableRecord third = record(3, 10);
    third.source = QStringLiteral("ALPHA");
    third.timestamp = QDateTime::fromMSecsSinceEpoch(1700000002000);
    model.setRecords({first, second, third});

    proxy.sort(DataTableModel::LengthColumn, Qt::AscendingOrder);
    QCOMPARE(proxy.index(0, DataTableModel::LengthColumn).data().toString(), QStringLiteral("2"));
    QCOMPARE(proxy.index(1, DataTableModel::LengthColumn).data().toString(), QStringLiteral("10"));
    QCOMPARE(proxy.index(2, DataTableModel::LengthColumn).data().toString(), QStringLiteral("100"));
    proxy.sort(DataTableModel::TimeColumn, Qt::DescendingOrder);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);
    QCOMPARE(proxy.index(1, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 3LL);
    QCOMPARE(proxy.index(2, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 2LL);
    QVERIFY(proxy.isSortLocaleAware());

    proxy.setFilters(QStringLiteral("  aLpHa  "), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 2);
    proxy.setFilters(QStringLiteral("alpha"), QStringLiteral("rx"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 3LL);
    proxy.setFilters(QStringLiteral("34 12"), QStringLiteral("tx"));
    QCOMPARE(proxy.rowCount(), 1);
    proxy.setFilters(QStringLiteral("\\r\\n"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 3);
    proxy.setFilters(QStringLiteral("absent"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 0);
    proxy.setFilters({}, {});
    QCOMPARE(proxy.rowCount(), 3);

    proxy.setFilters({}, QStringLiteral("rx"));
    proxy.sort(DataTableModel::LengthColumn, Qt::AscendingOrder);
    const QPersistentModelIndex selected(proxy.index(1, 0));
    model.appendRecords({record(5, 1), record(6, 5, QStringLiteral("tx"))});
    QCOMPARE(proxy.rowCount(), 3);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 5LL);
    QCOMPARE(selected.data(DataTableModel::RecordIndexRole).toLongLong(), 3LL);
    model.removeRecordsBefore(3);
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(selected.data(DataTableModel::RecordIndexRole).toLongLong(), 3LL);
}

void DataTableModelTest::localTimestampsKeepNumericSortValues()
{
    constexpr qint64 localMSecs = 1700000000123;
    constexpr qint64 utcMSecs = localMSecs + 30000;
    constexpr qint64 earlyMSecs = -1234567890123;
    DataTableRecord local = record(0);
    local.timestamp = QDateTime::fromMSecsSinceEpoch(localMSecs).toLocalTime();
    DataTableRecord utc = record(1);
    utc.timestamp = QDateTime::fromMSecsSinceEpoch(utcMSecs).toUTC();
    DataTableRecord early = record(2);
    early.timestamp = QDateTime::fromMSecsSinceEpoch(earlyMSecs).toLocalTime();
    QCOMPARE(local.timestamp.timeSpec(), Qt::LocalTime);
    QCOMPARE(early.timestamp.timeSpec(), Qt::LocalTime);
    QCOMPARE(utc.timestamp.timeSpec(), Qt::UTC);

    DataTableModel model;
    DataTableFilterModel proxy;
    proxy.setSourceModel(&model);
    proxy.sort(DataTableModel::TimeColumn, Qt::AscendingOrder);
    model.setRecords({local, utc});
    model.appendRecords({early});
    QCOMPARE(model.index(0, 0).data(DataTableModel::SortRole).toLongLong(), localMSecs);
    QCOMPARE(model.index(1, 0).data(DataTableModel::SortRole).toLongLong(), utcMSecs);
    QCOMPARE(model.index(2, 0).data(DataTableModel::SortRole).toLongLong(), earlyMSecs);
    QCOMPARE(model.index(0, 0).data().toString(), local.timestamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")));
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 2LL);
    QCOMPARE(proxy.index(1, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);
    QCOMPARE(proxy.index(2, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 1LL);
    proxy.sort(DataTableModel::TimeColumn, Qt::DescendingOrder);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 1LL);
    QCOMPARE(proxy.index(2, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 2LL);
}

void DataTableModelTest::emptyFilterDoesNotBuildSearchText()
{
    CountingModel model;
    DataTableFilterModel proxy;
    proxy.setSourceModel(&model);
    model.setRecords({record(0), record(1, 2, QStringLiteral("tx"))});
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(model.searchRequests, 0);
    proxy.setFilters({}, QStringLiteral("rx"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(model.searchRequests, 0);
    proxy.setFilters(QStringLiteral("   "), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(model.searchRequests, 0);

    proxy.setFilters(QStringLiteral("line"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 2);
    QVERIFY(model.searchRequests > 0);
    const int previousRequests = model.searchRequests;
    proxy.setFilters(QStringLiteral(" LINE "), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 2);
    QCOMPARE(model.searchRequests, previousRequests);
}

void DataTableModelTest::lazyBytesFormattingAndChecksumConfigUpdatesInPlace()
{
    DataTableModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::QtTest);
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy changedSpy(&model, &QAbstractItemModel::dataChanged);

    DataTableRecord lazyRow;
    lazyRow.recordIndex = 10;
    lazyRow.timestamp = QDateTime::fromMSecsSinceEpoch(1700000000100);
    lazyRow.direction = QStringLiteral("RX");
    lazyRow.bytes = QByteArray::fromHex("01ab0304");
    lazyRow.text = QStringLiteral("lazy");

    DataTableRecord explicitRow = record(11, 2, QStringLiteral("TX"));
    explicitRow.bytes = QByteArray::fromHex("5566");

    model.setRecords({lazyRow, explicitRow});
    QCOMPARE(resetSpy.count(), 1);
    QCOMPARE(model.checksumAlgorithmKey(), AppChecksum::defaultAlgorithmKey());
    QCOMPARE(model.checksumByteOrder(), AppChecksum::ByteOrder::LittleEndian);

    QCOMPARE(model.index(0, DataTableModel::LengthColumn).data().toString(), QStringLiteral("4"));
    QCOMPARE(model.index(0, DataTableModel::LengthColumn).data(DataTableModel::SortRole).toInt(), 4);
    QCOMPARE(model.index(0, DataTableModel::HexColumn).data().toString(), QStringLiteral("01 AB 03 04"));

    const auto leResult =
        AppChecksum::calculate(lazyRow.bytes, AppChecksum::defaultAlgorithmKey(), AppChecksum::ByteOrder::LittleEndian);
    const QString expectedLe = QStringLiteral("%1: %2").arg(
        AppChecksum::labelForAlgorithm(AppChecksum::defaultAlgorithmKey()), bytesToHex(leResult.bytes));
    QCOMPARE(model.index(0, DataTableModel::ChecksumColumn).data().toString(), expectedLe);
    QCOMPARE(model.index(1, DataTableModel::ChecksumColumn).data().toString(), QStringLiteral("CRC16: 34 12"));

    // Updating byte order must emit dataChanged on ChecksumColumn without resetting the model.
    const QPersistentModelIndex persistent(model.index(0, DataTableModel::ChecksumColumn));
    model.setChecksumConfig(AppChecksum::defaultAlgorithmKey(), AppChecksum::ByteOrder::BigEndian);
    QCOMPARE(resetSpy.count(), 1);
    QCOMPARE(changedSpy.count(), 1);
    QVERIFY(persistent.isValid());
    QCOMPARE(changedSpy.last().at(0).toModelIndex(), model.index(0, DataTableModel::ChecksumColumn));
    QCOMPARE(changedSpy.last().at(1).toModelIndex(), model.index(1, DataTableModel::ChecksumColumn));
    QCOMPARE(model.checksumByteOrder(), AppChecksum::ByteOrder::BigEndian);

    const auto beResult =
        AppChecksum::calculate(lazyRow.bytes, AppChecksum::defaultAlgorithmKey(), AppChecksum::ByteOrder::BigEndian);
    const QString expectedBe = QStringLiteral("%1: %2").arg(
        AppChecksum::labelForAlgorithm(AppChecksum::defaultAlgorithmKey()), bytesToHex(beResult.bytes));
    QVERIFY(expectedBe != expectedLe);
    QCOMPARE(model.index(0, DataTableModel::ChecksumColumn).data().toString(), expectedBe);
    QCOMPARE(model.index(1, DataTableModel::ChecksumColumn).data().toString(), QStringLiteral("CRC16: 34 12"));
    QVERIFY(
        model.index(0, 0).data(DataTableModel::SearchRole).toString().contains(bytesToHex(beResult.bytes).toLower()));

    // No-op config change does not emit dataChanged.
    model.setChecksumConfig(AppChecksum::defaultAlgorithmKey(), AppChecksum::ByteOrder::BigEndian);
    QCOMPARE(changedSpy.count(), 1);

    // Switching algorithm updates lazy rows in place.
    model.setChecksumConfig(QStringLiteral("sum8"), AppChecksum::ByteOrder::LittleEndian);
    QCOMPARE(resetSpy.count(), 1);
    QCOMPARE(changedSpy.count(), 2);
    QCOMPARE(model.checksumAlgorithmKey(), QStringLiteral("sum8"));
    const auto sumResult =
        AppChecksum::calculate(lazyRow.bytes, QStringLiteral("sum8"), AppChecksum::ByteOrder::LittleEndian);
    const QString expectedSum = QStringLiteral("%1: %2").arg(AppChecksum::labelForAlgorithm(QStringLiteral("sum8")),
                                                             bytesToHex(sumResult.bytes));
    QCOMPARE(model.index(0, DataTableModel::ChecksumColumn).data().toString(), expectedSum);
}

void DataTableModelTest::spaceInsensitiveHexFilterMatchesBytesAndSpacedHex()
{
    DataTableModel model;
    DataTableFilterModel proxy;
    proxy.setSourceModel(&model);
    QAbstractItemModelTester tester(&proxy, QAbstractItemModelTester::FailureReportingMode::QtTest);

    DataTableRecord lazyRow;
    lazyRow.recordIndex = 0;
    lazyRow.timestamp = QDateTime::fromMSecsSinceEpoch(1700000001000);
    lazyRow.direction = QStringLiteral("RX");
    lazyRow.bytes = QByteArray::fromHex("01ab03");
    lazyRow.text = QStringLiteral("first");

    DataTableRecord spacedRow = record(1, 4, QStringLiteral("TX"));
    spacedRow.hex = QStringLiteral("DE AD BE EF");
    spacedRow.text = QStringLiteral("second");

    model.setRecords({lazyRow, spacedRow});

    proxy.setFilters(QStringLiteral("01ab"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);

    proxy.setFilters(QStringLiteral("0x01AB"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);

    proxy.setFilters(QStringLiteral("01:ab-03"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 0LL);

    proxy.setFilters(QStringLiteral("0xDEADBEEF"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 1LL);

    proxy.setFilters(QStringLiteral("dead beef"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RecordIndexRole).toLongLong(), 1LL);

    proxy.setFilters(QStringLiteral("cafe"), QStringLiteral("all"));
    QCOMPARE(proxy.rowCount(), 0);
}

void DataTableModelTest::rawBytesRoleReturnsRecordBytes()
{
    DataTableModel model;
    DataTableFilterModel proxy;
    proxy.setSourceModel(&model);

    DataTableRecord row;
    row.recordIndex = 7;
    row.timestamp = QDateTime::fromMSecsSinceEpoch(1700000001000);
    row.direction = QStringLiteral("RX");
    row.bytes = QByteArray::fromHex("AA550102");
    model.setRecords({row});

    QCOMPARE(model.index(0, 0).data(DataTableModel::RawBytesRole).toByteArray(), row.bytes);
    QCOMPARE(proxy.index(0, 0).data(DataTableModel::RawBytesRole).toByteArray(), row.bytes);
}

void DataTableModelTest::frameInspectorBinaryValidBadChecksumAndTruncated()
{
    AppProtocol::ProtocolTemplate tpl;
    tpl.name = QStringLiteral("SensorBin");
    tpl.format = AppProtocol::FrameFormat::Binary;
    tpl.header = QByteArray::fromHex("AA55");
    tpl.addressOffset = 2;
    tpl.addressSize = 1;
    tpl.lengthOffset = 3;
    tpl.lengthSize = 1;
    tpl.lengthMode = AppProtocol::LengthMode::PayloadLength;
    tpl.lengthByteOrder = AppChecksum::ByteOrder::BigEndian;
    tpl.commandOffset = 4;
    tpl.commandSize = 1;
    tpl.payloadOffset = 5;
    tpl.payloadLength = 0;
    tpl.checksumAlgorithm = QStringLiteral("crc16-modbus");
    tpl.checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
    tpl.checksumStart = 0;
    tpl.trailer = QByteArray::fromHex("0D0A");
    tpl.payloadFields = {
        {QStringLiteral("Temp"), 0, AppPlot::BinaryType::Int16, AppPlot::ByteOrder::LittleEndian, 0.1, -5.0},
        {QStringLiteral("Flag"), 2, AppPlot::BinaryType::UInt8, AppPlot::ByteOrder::LittleEndian, 1.0, 0.0},
    };

    // Header(AA55) Addr(07) Len(03) Cmd(10) Payload(04 01 => 260*0.1-5=21, 2A => 42)
    QByteArray body = QByteArray::fromHex("AA5507031004012A");
    const AppChecksum::ChecksumResult crc = AppChecksum::calculate(body, tpl.checksumAlgorithm, tpl.checksumByteOrder);
    QVERIFY(crc.ok);
    const QByteArray validFrame = body + crc.bytes + tpl.trailer;

    const AppInspector::FrameInspection none = AppInspector::inspectFrame(validFrame, nullptr);
    QVERIFY(!none.hasTemplate);
    QVERIFY(none.fields.isEmpty());

    const AppInspector::FrameInspection valid = AppInspector::inspectFrame(validFrame, &tpl);
    QVERIFY(valid.hasTemplate);
    QCOMPARE(valid.templateName, tpl.name);
    QVERIFY(valid.frameValid);
    QVERIFY(valid.checksumChecked);
    QVERIFY(valid.checksumValid);
    QCOMPARE(valid.fields.size(), 9);

    auto findByName = [](const AppInspector::FrameInspection &inspection, const QString &name) {
        for (const AppInspector::InspectedField &field : inspection.fields) {
            if (field.name == name) {
                return field;
            }
        }
        return AppInspector::InspectedField{};
    };

    const AppInspector::InspectedField tempField = findByName(valid, QStringLiteral("Temp"));
    QCOMPARE(tempField.byteOffset, 5);
    QCOMPARE(tempField.byteLength, 2);
    QCOMPARE(tempField.rawText, QStringLiteral("04 01"));
    QCOMPARE(tempField.decodedText, QStringLiteral("21"));
    QVERIFY(tempField.ok);

    const AppInspector::InspectedField flagField = findByName(valid, QStringLiteral("Flag"));
    QCOMPARE(flagField.byteOffset, 7);
    QCOMPARE(flagField.byteLength, 1);
    QCOMPARE(flagField.decodedText, QStringLiteral("42"));
    QVERIFY(flagField.ok);

    const AppInspector::InspectedField checksumField = valid.fields.at(7);
    QCOMPARE(checksumField.byteOffset, 8);
    QCOMPARE(checksumField.byteLength, 2);
    QVERIFY(checksumField.ok);
    QCOMPARE(checksumField.decodedText, QStringLiteral("OK"));

    const AppInspector::InspectedField trailerField = valid.fields.at(8);
    QCOMPARE(trailerField.byteOffset, 10);
    QCOMPARE(trailerField.byteLength, 2);
    QVERIFY(trailerField.ok);

    // Bad checksum frame
    QByteArray badFrame = validFrame;
    badFrame[8] = static_cast<char>(badFrame.at(8) ^ 0xFF);
    const AppInspector::FrameInspection bad = AppInspector::inspectFrame(badFrame, &tpl);
    QVERIFY(bad.hasTemplate);
    QVERIFY(!bad.frameValid);
    QVERIFY(bad.checksumChecked);
    QVERIFY(!bad.checksumValid);
    const AppInspector::InspectedField badChecksum = bad.fields.at(7);
    QVERIFY(!badChecksum.ok);
    QVERIFY(badChecksum.decodedText.contains(QStringLiteral("ERR")));
    QVERIFY(badChecksum.decodedText.contains(bytesToHex(crc.bytes)));

    // Truncated frame must clamp every span safely within [0, frame.size()]
    const QByteArray truncated = validFrame.left(6);
    const AppInspector::FrameInspection trunc = AppInspector::inspectFrame(truncated, &tpl);
    QVERIFY(trunc.hasTemplate);
    QVERIFY(!trunc.frameValid);
    for (const AppInspector::InspectedField &field : trunc.fields) {
        QVERIFY(field.byteOffset >= 0);
        QVERIFY(field.byteLength >= 0);
        QVERIFY(field.byteOffset + field.byteLength <= truncated.size());
    }
    QVERIFY(!findByName(trunc, QStringLiteral("Temp")).ok);
    QVERIFY(!findByName(trunc, QStringLiteral("Flag")).ok);
    QVERIFY(!trunc.fields.at(7).ok);
    QVERIFY(!trunc.fields.at(8).ok);
}

void DataTableModelTest::frameInspectorTextWithNmeaChecksumAndFields()
{
    AppProtocol::ProtocolTemplate tpl;
    tpl.name = QStringLiteral("MotorText");
    tpl.format = AppProtocol::FrameFormat::Text;
    tpl.textPrefix = QStringLiteral("$MOTOR,");
    tpl.textDelimiter = QStringLiteral(",");
    tpl.textTerminator = QStringLiteral("\n");
    tpl.textAddressColumn = 0;
    tpl.textChecksumMode = QStringLiteral("nmea-xor");
    tpl.textFields = {
        {QStringLiteral("Speed"), 1, 0.5, 10.0},
        {QStringLiteral("Temp"), 2, 1.0, 0.0},
    };

    const QByteArray content = QByteArrayLiteral("$MOTOR,02,100,36.5");
    quint8 xorVal = 0;
    for (qsizetype i = 1; i < content.size(); ++i) {
        xorVal ^= static_cast<quint8>(content.at(i));
    }
    const QString expectedHex = QStringLiteral("%1").arg(xorVal, 2, 16, QLatin1Char('0')).toUpper();
    const QByteArray validFrame = content + QByteArrayLiteral("*") + expectedHex.toLatin1() + QByteArrayLiteral("\n");

    const AppInspector::FrameInspection valid = AppInspector::inspectFrame(validFrame, &tpl);
    QVERIFY(valid.hasTemplate);
    QVERIFY(valid.frameValid);
    QVERIFY(valid.checksumChecked);
    QVERIFY(valid.checksumValid);

    // Prefix "$MOTOR," at [0, 7)
    QCOMPARE(valid.fields.at(0).byteOffset, 0);
    QCOMPARE(valid.fields.at(0).byteLength, 7);
    QVERIFY(valid.fields.at(0).ok);

    // Address "02" at [7, 2)
    QCOMPARE(valid.fields.at(1).byteOffset, 7);
    QCOMPARE(valid.fields.at(1).byteLength, 2);
    QCOMPARE(valid.fields.at(1).decodedText, QStringLiteral("02"));
    QVERIFY(valid.fields.at(1).ok);

    // Speed "100" at [10, 3) -> 100 * 0.5 + 10 = 60
    QCOMPARE(valid.fields.at(2).name, QStringLiteral("Speed"));
    QCOMPARE(valid.fields.at(2).byteOffset, 10);
    QCOMPARE(valid.fields.at(2).byteLength, 3);
    QCOMPARE(valid.fields.at(2).decodedText, QStringLiteral("60"));
    QVERIFY(valid.fields.at(2).ok);

    // Temp "36.5" at [14, 4)
    QCOMPARE(valid.fields.at(3).name, QStringLiteral("Temp"));
    QCOMPARE(valid.fields.at(3).byteOffset, 14);
    QCOMPARE(valid.fields.at(3).byteLength, 4);
    QCOMPARE(valid.fields.at(3).decodedText, QStringLiteral("36.5"));
    QVERIFY(valid.fields.at(3).ok);

    // NMEA checksum "*XX" at [18, 3)
    QCOMPARE(valid.fields.at(4).byteOffset, 18);
    QCOMPARE(valid.fields.at(4).byteLength, 3);
    QCOMPARE(valid.fields.at(4).decodedText, QStringLiteral("OK"));
    QVERIFY(valid.fields.at(4).ok);

    // Bad NMEA checksum
    const QString wrongHex = QStringLiteral("%1").arg(xorVal ^ 0xFF, 2, 16, QLatin1Char('0')).toUpper();
    const QByteArray badFrame = content + QByteArrayLiteral("*") + wrongHex.toLatin1() + QByteArrayLiteral("\n");
    const AppInspector::FrameInspection bad = AppInspector::inspectFrame(badFrame, &tpl);
    QVERIFY(!bad.frameValid);
    QVERIFY(bad.checksumChecked);
    QVERIFY(!bad.checksumValid);
    QVERIFY(!bad.fields.at(4).ok);
    QVERIFY(bad.fields.at(4).decodedText.contains(QStringLiteral("ERR")));
    QVERIFY(bad.fields.at(4).decodedText.contains(expectedHex));
}

void DataTableModelTest::frameDiffModifiedAddedAndRemovedBytes()
{
    const QByteArray same = QByteArray::fromHex("010203");
    const AppInspector::FrameDiff noDiff = AppInspector::diffFrames(same, same);
    QCOMPARE(noDiff.changedBytes, 0);
    QCOMPARE(noDiff.changedBits, 0);
    QCOMPARE(noDiff.lengthDelta, 0);
    QCOMPARE(noDiff.currentByteKinds.size(), 3);
    QVERIFY(noDiff.changes.isEmpty());

    // Modified byte with MSB->LSB bit transitions: 0x04 -> 0x80 => XOR 0x84 => b7:0→1, b2:1→0
    const QByteArray baseMod = QByteArray::fromHex("01040F");
    const QByteArray curMod = QByteArray::fromHex("01800F");
    const AppInspector::FrameDiff modDiff = AppInspector::diffFrames(curMod, baseMod);
    QCOMPARE(modDiff.changedBytes, 1);
    QCOMPARE(modDiff.changedBits, 2);
    QCOMPARE(modDiff.lengthDelta, 0);
    QCOMPARE(modDiff.currentByteKinds.at(0), AppInspector::ByteDiffKind::Unchanged);
    QCOMPARE(modDiff.currentByteKinds.at(1), AppInspector::ByteDiffKind::Modified);
    QCOMPARE(modDiff.currentByteKinds.at(2), AppInspector::ByteDiffKind::Unchanged);
    QCOMPARE(modDiff.changes.size(), 1);
    QCOMPARE(modDiff.changes.first().offset, 1);
    QCOMPARE(modDiff.changes.first().kind, AppInspector::ByteDiffKind::Modified);
    QCOMPARE(modDiff.changes.first().baselineByte, 0x04);
    QCOMPARE(modDiff.changes.first().currentByte, 0x80);
    QCOMPARE(modDiff.changes.first().xorMask, quint8(0x84));
    QCOMPARE(modDiff.changes.first().changedBitCount, 2);
    QCOMPARE(modDiff.changes.first().bitTransitions, QStringLiteral("b7:0→1, b2:1→0"));

    // Added bytes
    const QByteArray baseShort = QByteArray::fromHex("AA55");
    const QByteArray curLong = QByteArray::fromHex("AA550102");
    const AppInspector::FrameDiff addDiff = AppInspector::diffFrames(curLong, baseShort);
    QCOMPARE(addDiff.changedBytes, 2);
    QCOMPARE(addDiff.changedBits, 0);
    QCOMPARE(addDiff.lengthDelta, 2);
    QCOMPARE(addDiff.currentByteKinds.size(), 4);
    QCOMPARE(addDiff.currentByteKinds.at(2), AppInspector::ByteDiffKind::Added);
    QCOMPARE(addDiff.currentByteKinds.at(3), AppInspector::ByteDiffKind::Added);
    QCOMPARE(addDiff.changes.size(), 2);
    QCOMPARE(addDiff.changes.at(0).offset, 2);
    QCOMPARE(addDiff.changes.at(0).kind, AppInspector::ByteDiffKind::Added);
    QCOMPARE(addDiff.changes.at(0).baselineByte, -1);
    QCOMPARE(addDiff.changes.at(0).currentByte, 0x01);

    // Removed bytes
    const AppInspector::FrameDiff remDiff = AppInspector::diffFrames(baseShort, curLong);
    QCOMPARE(remDiff.changedBytes, 2);
    QCOMPARE(remDiff.changedBits, 0);
    QCOMPARE(remDiff.lengthDelta, -2);
    QCOMPARE(remDiff.currentByteKinds.size(), 2);
    QCOMPARE(remDiff.changes.size(), 2);
    QCOMPARE(remDiff.changes.at(0).offset, 2);
    QCOMPARE(remDiff.changes.at(0).kind, AppInspector::ByteDiffKind::Removed);
    QCOMPARE(remDiff.changes.at(0).baselineByte, 0x01);
    QCOMPARE(remDiff.changes.at(0).currentByte, -1);
}

QTEST_GUILESS_MAIN(DataTableModelTest)
#include "tst_data_table_model.moc"
