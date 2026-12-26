#pragma once

#include "app/core/checksum_utils.h"

#include <QtCore/QAbstractTableModel>
#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QSortFilterProxyModel>
#include <QtCore/QVector>

#include <deque>

struct DataTableRecord
{
    qint64 recordIndex = -1;
    QDateTime timestamp;
    QString direction;
    QString source;
    int length = 0;
    QByteArray bytes;
    QString hex;
    QString text;
    QString checksum;
};

class DataTableModel : public QAbstractTableModel
{
    Q_OBJECT

  public:
    enum Column
    {
        TimeColumn,
        DirectionColumn,
        SourceColumn,
        LengthColumn,
        HexColumn,
        TextColumn,
        ChecksumColumn,
        ColumnCount
    };

    enum Role
    {
        SortRole = Qt::UserRole + 1,
        SearchRole,
        RecordIndexRole,
        DirectionKeyRole,
        RawBytesRole
    };

    explicit DataTableModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    void setRecords(const QVector<DataTableRecord> &records);
    void appendRecords(const QVector<DataTableRecord> &records);
    void removeRecordsBefore(qint64 firstRecordIndex);
    int rowForRecordIndex(qint64 recordIndex) const;
    void setChecksumConfig(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder);
    QString checksumAlgorithmKey() const;
    AppChecksum::ByteOrder checksumByteOrder() const;

  private:
    struct Row
    {
        DataTableRecord record;
        qint64 timestampMSecs;
        QString directionKey;
        mutable QString timeText;
        mutable QString sourceText;
        mutable QString escapedText;
        mutable QString hexText;
        mutable QString checksumText;
        mutable QString searchText;
        mutable bool displayCached = false;
        mutable bool hexCached = false;
        mutable bool checksumCached = false;
        mutable bool searchCached = false;

        explicit Row(const DataTableRecord &value);
        int byteLength() const;
        void cacheDisplay() const;
        const QString &hexDisplay() const;
        const QString &checksumDisplay(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder) const;
        QString displayText(int column, const QString &algorithmKey, AppChecksum::ByteOrder byteOrder) const;
    };

    std::deque<Row> m_rows;
    QString m_checksumAlgorithmKey = AppChecksum::defaultAlgorithmKey();
    AppChecksum::ByteOrder m_checksumByteOrder = AppChecksum::ByteOrder::LittleEndian;
};

class DataTableFilterModel : public QSortFilterProxyModel
{
    Q_OBJECT

  public:
    explicit DataTableFilterModel(QObject *parent = nullptr);
    void setFilters(const QString &text, const QString &direction);

  protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

  private:
    QString m_filterText;
    QString m_compactHexFilter;
    QString m_direction = QStringLiteral("all");
};
