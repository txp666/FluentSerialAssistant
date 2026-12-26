#include "app/view/data_table_model.h"

#include "app/core/app_i18n.h"
#include "app/core/hex_utils.h"

#include <algorithm>

namespace {

QString directionKey(const QString &direction)
{
    const QString trimmed = direction.trimmed().toLower();
    if (trimmed == QStringLiteral("tx") || trimmed == AppI18n::text("发送").toLower()) {
        return QStringLiteral("tx");
    }
    return QStringLiteral("rx");
}

QString compactHexQuery(const QString &filterText)
{
    QString stripped = filterText;
    if (stripped.startsWith(QStringLiteral("0x"))) {
        stripped.remove(0, 2);
    }
    QString compact;
    compact.reserve(stripped.size());
    for (const QChar ch : stripped) {
        if (ch.isSpace() || ch == QLatin1Char(':') || ch == QLatin1Char('-')) {
            continue;
        }
        const ushort code = ch.unicode();
        const bool isHex = (code >= '0' && code <= '9') || (code >= 'a' && code <= 'f');
        if (!isHex) {
            return {};
        }
        compact.append(ch);
    }
    return compact.size() >= 2 ? compact : QString();
}

} // namespace

DataTableModel::Row::Row(const DataTableRecord &value)
    : record(value), timestampMSecs(value.timestamp.toMSecsSinceEpoch()), directionKey(::directionKey(value.direction))
{
}

int DataTableModel::Row::byteLength() const
{
    return (record.length > 0 || record.bytes.isEmpty()) ? record.length : static_cast<int>(record.bytes.size());
}

void DataTableModel::Row::cacheDisplay() const
{
    if (displayCached) {
        return;
    }
    timeText = record.timestamp.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz"));
    sourceText = record.source.trimmed();
    if (sourceText.isEmpty()) {
        sourceText = QStringLiteral("-");
    }
    escapedText = record.text;
    escapedText.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
    escapedText.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    displayCached = true;
}

const QString &DataTableModel::Row::hexDisplay() const
{
    if (!hexCached) {
        hexText = !record.hex.isEmpty() ? record.hex : bytesToHex(record.bytes);
        hexCached = true;
    }
    return hexText;
}

const QString &DataTableModel::Row::checksumDisplay(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder) const
{
    if (!checksumCached) {
        if (!record.checksum.isEmpty()) {
            checksumText = record.checksum;
        } else {
            const AppChecksum::ChecksumResult res = AppChecksum::calculate(record.bytes, algorithmKey, byteOrder);
            checksumText = res.ok ? QStringLiteral("%1: %2").arg(AppChecksum::labelForAlgorithm(algorithmKey),
                                                                 bytesToHex(res.bytes))
                                  : res.errorMessage;
        }
        checksumCached = true;
    }
    return checksumText;
}

QString DataTableModel::Row::displayText(int column, const QString &algorithmKey,
                                         AppChecksum::ByteOrder byteOrder) const
{
    switch (column) {
    case TimeColumn:
        cacheDisplay();
        return timeText;
    case DirectionColumn:
        return record.direction;
    case SourceColumn:
        cacheDisplay();
        return sourceText;
    case LengthColumn:
        return QString::number(byteLength());
    case HexColumn:
        return hexDisplay();
    case TextColumn:
        cacheDisplay();
        return escapedText;
    case ChecksumColumn:
        return checksumDisplay(algorithmKey, byteOrder);
    default:
        return {};
    }
}

DataTableModel::DataTableModel(QObject *parent) : QAbstractTableModel(parent) {}

int DataTableModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

int DataTableModel::columnCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant DataTableModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount() || index.column() < 0 ||
        index.column() >= ColumnCount) {
        return {};
    }

    const Row &row = m_rows.at(static_cast<size_t>(index.row()));
    switch (role) {
    case Qt::DisplayRole:
    case Qt::AccessibleTextRole:
        return row.displayText(index.column(), m_checksumAlgorithmKey, m_checksumByteOrder);
    case Qt::TextAlignmentRole:
        if (index.column() == LengthColumn) {
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        }
        return {};
    case SortRole:
        if (index.column() == TimeColumn) {
            return row.timestampMSecs;
        }
        if (index.column() == LengthColumn) {
            return row.byteLength();
        }
        return row.displayText(index.column(), m_checksumAlgorithmKey, m_checksumByteOrder);
    case RecordIndexRole:
        return row.record.recordIndex;
    case DirectionKeyRole:
        return row.directionKey;
    case RawBytesRole:
        return QVariant::fromValue(row.record.bytes);
    case SearchRole:
        if (!row.searchCached) {
            row.cacheDisplay();
            const QString &hex = row.hexDisplay();
            const QString &checksum = row.checksumDisplay(m_checksumAlgorithmKey, m_checksumByteOrder);
            QString combined = QStringLiteral("%1 %2 %3 %4 %5 %6 %7")
                                   .arg(row.timeText, row.record.direction, row.sourceText,
                                        QString::number(row.byteLength()), hex, row.escapedText, checksum);
            if (hex.contains(QLatin1Char(' '))) {
                QString compactHex = hex;
                compactHex.remove(QLatin1Char(' '));
                combined.append(QLatin1Char(' '));
                combined.append(compactHex);
            }
            row.searchText = combined.toLower();
            row.searchCached = true;
        }
        return row.searchText;
    default:
        return {};
    }
}

QVariant DataTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return QAbstractTableModel::headerData(section, orientation, role);
    }
    switch (section) {
    case TimeColumn:
        return AppI18n::text("时间");
    case DirectionColumn:
        return AppI18n::text("方向");
    case SourceColumn:
        return AppI18n::text("来源");
    case LengthColumn:
        return AppI18n::text("长度");
    case HexColumn:
        return QStringLiteral("HEX");
    case TextColumn:
        return AppI18n::text("文本");
    case ChecksumColumn:
        return AppI18n::text("校验");
    default:
        return {};
    }
}

void DataTableModel::setRecords(const QVector<DataTableRecord> &records)
{
    beginResetModel();
    m_rows.clear();
    for (const DataTableRecord &record : records) {
        m_rows.emplace_back(record);
    }
    endResetModel();
}

void DataTableModel::appendRecords(const QVector<DataTableRecord> &records)
{
    if (records.isEmpty()) {
        return;
    }
    const int first = rowCount();
    beginInsertRows(QModelIndex(), first, first + static_cast<int>(records.size()) - 1);
    for (const DataTableRecord &record : records) {
        m_rows.emplace_back(record);
    }
    endInsertRows();
}

void DataTableModel::removeRecordsBefore(qint64 firstRecordIndex)
{
    const auto firstRetained =
        std::lower_bound(m_rows.cbegin(), m_rows.cend(), firstRecordIndex,
                         [](const Row &row, qint64 recordIndex) { return row.record.recordIndex < recordIndex; });
    const int removed = static_cast<int>(std::distance(m_rows.cbegin(), firstRetained));
    if (removed == 0) {
        return;
    }
    beginRemoveRows(QModelIndex(), 0, removed - 1);
    m_rows.erase(m_rows.begin(), m_rows.begin() + removed);
    endRemoveRows();
}

int DataTableModel::rowForRecordIndex(qint64 recordIndex) const
{
    const auto found = std::lower_bound(m_rows.cbegin(), m_rows.cend(), recordIndex,
                                        [](const Row &row, qint64 value) { return row.record.recordIndex < value; });
    return found != m_rows.cend() && found->record.recordIndex == recordIndex
               ? static_cast<int>(std::distance(m_rows.cbegin(), found))
               : -1;
}

void DataTableModel::setChecksumConfig(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder)
{
    if (m_checksumAlgorithmKey == algorithmKey && m_checksumByteOrder == byteOrder) {
        return;
    }
    m_checksumAlgorithmKey = algorithmKey;
    m_checksumByteOrder = byteOrder;
    for (Row &row : m_rows) {
        if (row.record.checksum.isEmpty()) {
            row.checksumCached = false;
            row.searchCached = false;
        }
    }
    if (!m_rows.empty()) {
        emit dataChanged(index(0, ChecksumColumn), index(rowCount() - 1, ChecksumColumn),
                         {Qt::DisplayRole, Qt::AccessibleTextRole, SortRole, SearchRole});
    }
}

QString DataTableModel::checksumAlgorithmKey() const { return m_checksumAlgorithmKey; }

AppChecksum::ByteOrder DataTableModel::checksumByteOrder() const { return m_checksumByteOrder; }

DataTableFilterModel::DataTableFilterModel(QObject *parent) : QSortFilterProxyModel(parent)
{
    setSortRole(DataTableModel::SortRole);
    setSortLocaleAware(true);
    setDynamicSortFilter(true);
}

void DataTableFilterModel::setFilters(const QString &text, const QString &direction)
{
    const QString filterText = text.trimmed().toLower();
    const QString directionFilter =
        direction.trimmed().isEmpty() ? QStringLiteral("all") : direction.trimmed().toLower();
    if (m_filterText == filterText && m_direction == directionFilter) {
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
#endif
    m_filterText = filterText;
    m_compactHexFilter = compactHexQuery(m_filterText);
    m_direction = directionFilter;
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    endFilterChange(Direction::Rows);
#else
    invalidateFilter();
#endif
}

bool DataTableFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    const QModelIndex index = sourceModel()->index(sourceRow, DataTableModel::TimeColumn, sourceParent);
    if (m_direction != QStringLiteral("all") &&
        index.data(DataTableModel::DirectionKeyRole).toString() != m_direction) {
        return false;
    }
    if (m_filterText.isEmpty()) {
        return true;
    }
    const QString haystack = index.data(DataTableModel::SearchRole).toString();
    return haystack.contains(m_filterText) || (!m_compactHexFilter.isEmpty() && haystack.contains(m_compactHexFilter));
}
