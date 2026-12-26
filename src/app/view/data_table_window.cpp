#include "app/view/data_table_window.h"

#include "app/core/app_i18n.h"
#include "app/core/font_preferences.h"
#include "app/view/muted_text.h"

#include <FluentQtWidgets/FluentQtWidgets.h>

#include <QtCore/QEvent>
#include <QtCore/QItemSelectionModel>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSignalBlocker>
#include <QtGui/QClipboard>
#include <QtGui/QFontMetrics>
#include <QtWidgets/QApplication>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>

#include <limits>
#include <memory>

using Column = DataTableModel;

namespace {

constexpr int MaxHexInspectorBytes = 4096;

class DataTableMonoDelegate final : public FluentQt::TableItemDelegate
{
  public:
    using FluentQt::TableItemDelegate::TableItemDelegate;

    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        FluentQt::TableItemDelegate::initStyleOption(option, index);
        switch (index.column()) {
        case DataTableModel::TimeColumn:
        case DataTableModel::LengthColumn:
        case DataTableModel::HexColumn:
        case DataTableModel::ChecksumColumn: {
            QFont mono = AppFontPreferences::inputMonospaceFont();
            mono.setPixelSize(12);
            option->font = mono;
            option->fontMetrics = QFontMetrics(mono);
            break;
        }
        default:
            break;
        }
    }
};

QString formatByteRange(int offset, int length)
{
    if (length <= 0) {
        return QStringLiteral("—");
    }
    if (length == 1) {
        return QString::number(offset);
    }
    return QStringLiteral("%1–%2").arg(offset).arg(offset + length - 1);
}

QString formatHexByte(int value)
{
    if (value < 0) {
        return QStringLiteral("—");
    }
    return QStringLiteral("%1").arg(value & 0xFF, 2, 16, QLatin1Char('0')).toUpper();
}

QColor inspectorErrorColor()
{
    return FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark ? QColor(255, 150, 126)
                                                                                         : QColor(180, 62, 35);
}

} // namespace

DataTableWindow::DataTableWindow(QWidget *parent) : QWidget(parent, Qt::Window)
{
    using namespace FluentQt;

    setWindowTitle(AppI18n::text("数据表格"));
    setMinimumSize(920, 540);
    resize(1180, 740);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(8);

    m_filterEdit = new SearchLineEdit(this);
    m_filterEdit->setPlaceholderText(AppI18n::text("过滤时间、HEX、文本或来源"));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setFixedHeight(32);
    m_filterEdit->setMinimumWidth(200);
    m_filterEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    m_directionCombo = new ComboBox(this);
    m_directionCombo->addItem(AppI18n::text("全部"), QIcon(), QStringLiteral("all"));
    m_directionCombo->addItem(AppI18n::text("仅接收"), QIcon(), QStringLiteral("rx"));
    m_directionCombo->addItem(AppI18n::text("仅发送"), QIcon(), QStringLiteral("tx"));
    m_directionCombo->setFixedSize(112, 32);

    m_pauseButton = new PushButton(icon(FluentIcon::Pause), AppI18n::text("暂停"), this);
    m_pauseButton->setObjectName(QStringLiteral("dataTablePauseButton"));
    m_pauseButton->setFixedHeight(32);
    auto *refreshButton = new PushButton(icon(FluentIcon::Sync), AppI18n::text("刷新"), this);
    refreshButton->setFixedHeight(32);
    m_copyButton = new PushButton(icon(FluentIcon::Copy), AppI18n::text("复制帧"), this);
    m_copyButton->setFixedHeight(32);
    m_copyHexButton = new PushButton(icon(FluentIcon::Code), AppI18n::text("复制 HEX"), this);
    m_copyHexButton->setFixedHeight(32);
    m_locateButton = new PushButton(icon(FluentIcon::SearchMirror), AppI18n::text("定位终端"), this);
    m_locateButton->setFixedHeight(32);
    m_inspectorButton = new ToggleButton(icon(FluentIcon::DeveloperTools), AppI18n::text("帧检查器"), this);
    m_inspectorButton->setObjectName(QStringLiteral("dataTableInspectorToggle"));
    m_inspectorButton->setFixedHeight(32);
    m_inspectorButton->setChecked(false);

    m_statusLabel = new CaptionLabel(QString(), this);
    AppUi::setMutedTextColor(m_statusLabel);
    QFont statusFont = AppFontPreferences::inputMonospaceFont();
    statusFont.setPixelSize(12);
    m_statusLabel->setFont(statusFont);
    m_statusLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_statusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

    toolbar->addWidget(m_filterEdit, 1);
    toolbar->addWidget(m_directionCombo);
    toolbar->addWidget(m_pauseButton);
    toolbar->addWidget(refreshButton);
    toolbar->addSpacing(4);
    toolbar->addWidget(m_copyButton);
    toolbar->addWidget(m_copyHexButton);
    toolbar->addWidget(m_locateButton);
    toolbar->addWidget(m_inspectorButton);
    root->addLayout(toolbar);

    m_splitter = new QSplitter(Qt::Vertical, this);
    m_splitter->setChildrenCollapsible(false);

    m_model = new DataTableModel(this);
    m_proxy = new DataTableFilterModel(this);
    m_proxy->setSourceModel(m_model);
    m_table = new TableView(m_splitter);
    m_table->setModel(m_proxy);
    m_table->setItemDelegate(new DataTableMonoDelegate(m_table));
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    if (auto *delegate = m_table->scrollDelegate()) {
        delegate->setSmoothMode(SmoothMode::NoSmooth);
    }
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setSortingEnabled(true);
    m_table->setWordWrap(false);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->setBorderRadius(8);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_table->verticalHeader()->setDefaultSectionSize(32);
    m_table->horizontalHeader()->setStretchLastSection(false);
    m_table->horizontalHeader()->setSectionsClickable(true);
    QFont monoFont = AppFontPreferences::inputMonospaceFont();
    monoFont.setPixelSize(12);
    const QFontMetrics monoMetrics(monoFont);

    // Content-based sizing scans historical rows whenever new data arrives.
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    const int timeWidth = qMax(232, monoMetrics.horizontalAdvance(QStringLiteral("2026-12-26 00:00:00.000")) + 44);
    m_table->setColumnWidth(Column::TimeColumn, timeWidth);
    m_table->setColumnWidth(Column::DirectionColumn, 70);
    m_table->setColumnWidth(Column::SourceColumn, 100);
    m_table->setColumnWidth(Column::LengthColumn, 70);
    updateChecksumColumnWidth();
    m_table->horizontalHeader()->setSectionResizeMode(Column::HexColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(Column::TextColumn, QHeaderView::Stretch);
    m_table->sortByColumn(Column::TimeColumn, Qt::AscendingOrder);

    m_inspectorPanel = new SimpleCardWidget(m_splitter);
    m_inspectorPanel->setObjectName(QStringLiteral("dataTableInspectorPanel"));
    m_inspectorPanel->setMinimumHeight(190);
    m_inspectorPanel->setVisible(false);

    auto *inspectorLayout = new QVBoxLayout(m_inspectorPanel);
    inspectorLayout->setContentsMargins(10, 8, 10, 10);
    inspectorLayout->setSpacing(6);

    auto *summaryRow = new QHBoxLayout;
    summaryRow->setSpacing(8);

    m_inspectorSummaryLabel = new CaptionLabel(AppI18n::text("选择一条数据帧以查看字节结构与差异"), m_inspectorPanel);
    m_inspectorSummaryLabel->setObjectName(QStringLiteral("dataTableInspectorSummary"));
    m_inspectorSummaryLabel->setFont(monoFont);
    m_inspectorSummaryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

    m_inspectorTemplateCombo = new ComboBox(m_inspectorPanel);
    m_inspectorTemplateCombo->setObjectName(QStringLiteral("dataTableInspectorTemplateCombo"));
    m_inspectorTemplateCombo->addItem(AppI18n::text("跟随当前模板"), QIcon(), QString());
    m_inspectorTemplateCombo->addItem(AppI18n::text("不使用模板"), QIcon(), QStringLiteral("__none__"));
    m_inspectorTemplateCombo->setFixedHeight(32);
    m_inspectorTemplateCombo->setMinimumWidth(160);

    summaryRow->addWidget(m_inspectorSummaryLabel, 1, Qt::AlignVCenter);
    summaryRow->addWidget(m_inspectorTemplateCombo, 0, Qt::AlignVCenter);
    inspectorLayout->addLayout(summaryRow);

    auto *diffBar = new QHBoxLayout;
    diffBar->setSpacing(8);

    m_diffModeCombo = new ComboBox(m_inspectorPanel);
    m_diffModeCombo->setObjectName(QStringLiteral("dataTableDiffModeCombo"));
    m_diffModeCombo->addItem(AppI18n::text("对比上一帧"), QIcon(), QStringLiteral("prev"));
    m_diffModeCombo->addItem(AppI18n::text("对比基准帧"), QIcon(), QStringLiteral("pinned"));
    m_diffModeCombo->setFixedHeight(32);
    m_diffModeCombo->setMinimumWidth(124);

    m_pinBaselineButton = new PushButton(icon(FluentIcon::Pin), AppI18n::text("设为基准"), m_inspectorPanel);
    m_pinBaselineButton->setObjectName(QStringLiteral("dataTablePinBaselineButton"));
    m_pinBaselineButton->setFixedHeight(32);
    m_pinBaselineButton->setEnabled(false);

    m_clearBaselineButton = new PushButton(icon(FluentIcon::Unpin), AppI18n::text("清除基准"), m_inspectorPanel);
    m_clearBaselineButton->setObjectName(QStringLiteral("dataTableClearBaselineButton"));
    m_clearBaselineButton->setFixedHeight(32);
    m_clearBaselineButton->setEnabled(false);

    m_diffSummaryLabel = new CaptionLabel(QString(), m_inspectorPanel);
    m_diffSummaryLabel->setObjectName(QStringLiteral("dataTableDiffSummary"));
    m_diffSummaryLabel->setFont(monoFont);
    AppUi::setMutedTextColor(m_diffSummaryLabel);
    m_diffSummaryLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);

    diffBar->addWidget(m_diffModeCombo, 0, Qt::AlignVCenter);
    diffBar->addWidget(m_pinBaselineButton, 0, Qt::AlignVCenter);
    diffBar->addWidget(m_clearBaselineButton, 0, Qt::AlignVCenter);
    diffBar->addWidget(m_diffSummaryLabel, 1, Qt::AlignVCenter);
    inspectorLayout->addLayout(diffBar);

    m_inspectorSplitter = new QSplitter(Qt::Horizontal, m_inspectorPanel);
    m_inspectorSplitter->setChildrenCollapsible(false);

    m_hexInspectorView = new TextBrowser(m_inspectorSplitter);
    m_hexInspectorView->setObjectName(QStringLiteral("dataTableInspectorHexView"));
    m_hexInspectorView->setFont(monoFont);
    m_hexInspectorView->document()->setDocumentMargin(6);
    m_hexInspectorView->setOpenLinks(false);
    m_hexInspectorView->setOpenExternalLinks(false);
    m_hexInspectorView->setLineWrapMode(QTextEdit::NoWrap);
    m_hexInspectorView->setMinimumWidth(340);

    auto *rightPane = new QWidget(m_inspectorSplitter);
    auto *rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(4);

    m_inspectorSegment = new SegmentedWidget(rightPane);
    m_inspectorSegment->setObjectName(QStringLiteral("dataTableInspectorSegment"));
    m_inspectorSegment->addItem(QStringLiteral("fields"), AppI18n::text("协议字段"));
    m_inspectorSegment->addItem(QStringLiteral("diff"), AppI18n::text("字节/位差异"));
    m_inspectorSegment->setCurrentItem(QStringLiteral("fields"));
    rightLayout->addWidget(m_inspectorSegment);

    m_inspectorStack = new QStackedWidget(rightPane);

    m_fieldStack = new QStackedWidget(m_inspectorStack);
    m_fieldTable = new TableWidget(m_fieldStack);
    m_fieldTable->setObjectName(QStringLiteral("dataTableFieldTable"));
    m_fieldTable->setColumnCount(4);
    m_fieldTable->setHorizontalHeaderLabels(
        {AppI18n::text("分段/字段"), AppI18n::text("偏移"), AppI18n::text("原始值"), AppI18n::text("解析值")});
    m_fieldTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_fieldTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fieldTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_fieldTable->setAlternatingRowColors(true);
    m_fieldTable->setWordWrap(false);
    m_fieldTable->setBorderVisible(true);
    m_fieldTable->setBorderRadius(6);
    if (auto *delegate = m_fieldTable->scrollDelegate()) {
        delegate->setSmoothMode(SmoothMode::NoSmooth);
    }
    m_fieldTable->verticalHeader()->hide();
    m_fieldTable->verticalHeader()->setDefaultSectionSize(28);
    m_fieldTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_fieldTable->setColumnWidth(0, 128);
    m_fieldTable->setColumnWidth(1, 68);
    m_fieldTable->setColumnWidth(2, 120);
    m_fieldTable->horizontalHeader()->setStretchLastSection(true);
    m_fieldEmptyLabel = new CaptionLabel(AppI18n::text("未启用协议模板，可在右上角选择模板解析"), m_fieldStack);
    m_fieldEmptyLabel->setObjectName(QStringLiteral("dataTableFieldEmptyLabel"));
    m_fieldEmptyLabel->setAlignment(Qt::AlignCenter);
    m_fieldEmptyLabel->setWordWrap(true);
    AppUi::setMutedTextColor(m_fieldEmptyLabel);
    m_fieldStack->addWidget(m_fieldTable);
    m_fieldStack->addWidget(m_fieldEmptyLabel);
    m_fieldStack->setCurrentIndex(1);
    m_inspectorStack->addWidget(m_fieldStack);

    m_diffStack = new QStackedWidget(m_inspectorStack);
    m_diffTable = new TableWidget(m_diffStack);
    m_diffTable->setObjectName(QStringLiteral("dataTableDiffTable"));
    m_diffTable->setColumnCount(4);
    m_diffTable->setHorizontalHeaderLabels(
        {AppI18n::text("偏移"), AppI18n::text("基准 → 当前"), QStringLiteral("XOR"), AppI18n::text("位变化")});
    m_diffTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_diffTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_diffTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_diffTable->setAlternatingRowColors(true);
    m_diffTable->setWordWrap(false);
    m_diffTable->setBorderVisible(true);
    m_diffTable->setBorderRadius(6);
    if (auto *delegate = m_diffTable->scrollDelegate()) {
        delegate->setSmoothMode(SmoothMode::NoSmooth);
    }
    m_diffTable->verticalHeader()->hide();
    m_diffTable->verticalHeader()->setDefaultSectionSize(28);
    m_diffTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_diffTable->setColumnWidth(0, 56);
    m_diffTable->setColumnWidth(1, 96);
    m_diffTable->setColumnWidth(2, 64);
    m_diffTable->horizontalHeader()->setStretchLastSection(true);
    m_diffEmptyLabel = new CaptionLabel(QString(), m_diffStack);
    m_diffEmptyLabel->setObjectName(QStringLiteral("dataTableDiffEmptyLabel"));
    m_diffEmptyLabel->setAlignment(Qt::AlignCenter);
    m_diffEmptyLabel->setWordWrap(true);
    AppUi::setMutedTextColor(m_diffEmptyLabel);
    m_diffStack->addWidget(m_diffTable);
    m_diffStack->addWidget(m_diffEmptyLabel);
    m_diffStack->setCurrentIndex(1);
    m_inspectorStack->addWidget(m_diffStack);

    rightLayout->addWidget(m_inspectorStack, 1);

    m_inspectorSplitter->addWidget(m_hexInspectorView);
    m_inspectorSplitter->addWidget(rightPane);
    m_inspectorSplitter->setStretchFactor(0, 1);
    m_inspectorSplitter->setStretchFactor(1, 1);
    const int hexWidth = monoMetrics.horizontalAdvance(QString(73, QLatin1Char('0'))) + 36;
    m_inspectorSplitter->setSizes({hexWidth, qMax(480, 1140 - hexWidth)});
    inspectorLayout->addWidget(m_inspectorSplitter, 1);

    m_splitter->addWidget(m_table);
    m_splitter->addWidget(m_inspectorPanel);
    m_splitter->setStretchFactor(0, 1);
    m_splitter->setStretchFactor(1, 0);

    root->addWidget(m_splitter, 1);
    root->addWidget(m_statusLabel);

    m_filterTimer.setSingleShot(true);
    m_filterTimer.setInterval(150);
    connect(&m_filterTimer, &QTimer::timeout, this, &DataTableWindow::applyFilter);
    connect(m_filterEdit, &SearchLineEdit::textChanged, this, [this]() { m_filterTimer.start(); });
    connect(m_filterEdit, &SearchLineEdit::clearSignal, this, [this]() { applyFilter(); });
    connect(m_directionCombo, &ComboBox::currentIndexChanged, this, [this](int) { applyFilter(); });
    connect(m_pauseButton, &PushButton::clicked, this, [this]() { setPaused(!m_paused); });
    connect(refreshButton, &PushButton::clicked, this, &DataTableWindow::refreshRequested);
    connect(m_copyButton, &PushButton::clicked, this, &DataTableWindow::copySelectedFrame);
    connect(m_copyHexButton, &PushButton::clicked, this, &DataTableWindow::copySelectedHex);
    connect(m_locateButton, &PushButton::clicked, this, &DataTableWindow::locateSelectedFrame);
    connect(m_inspectorButton, &ToggleButton::toggled, this, [this](bool checked) {
        m_inspectorPanel->setVisible(checked);
        if (checked) {
            if (m_splitter && m_splitter->sizes().value(1) < 260) {
                const int total = qMax(height(), 540);
                const int inspectorHeight = qMax(260, total * 45 / 100);
                m_splitter->setSizes({qMax(200, total - inspectorHeight), inspectorHeight});
            }
            updateInspector(true);
        }
    });
    connect(m_inspectorTemplateCombo, &ComboBox::currentIndexChanged, this, [this](int) { updateInspector(true); });
    connect(m_diffModeCombo, &ComboBox::currentIndexChanged, this, [this](int) { updateInspector(true); });
    connect(m_pinBaselineButton, &PushButton::clicked, this, &DataTableWindow::pinCurrentFrameAsBaseline);
    connect(m_clearBaselineButton, &PushButton::clicked, this, &DataTableWindow::clearPinnedBaseline);
    connect(m_inspectorSegment, &SegmentedWidget::currentItemChanged, this, [this](const QString &key) {
        m_inspectorStack->setCurrentIndex(key == QLatin1String("diff") ? 1 : 0);
        syncHighlightFromActiveTable();
    });
    connect(m_fieldTable, &QTableWidget::itemSelectionChanged, this, &DataTableWindow::syncHighlightFromActiveTable);
    connect(m_fieldTable, &QTableWidget::cellClicked, this, [this](int, int) { syncHighlightFromActiveTable(); });
    connect(m_diffTable, &QTableWidget::itemSelectionChanged, this, &DataTableWindow::syncHighlightFromActiveTable);
    connect(m_diffTable, &QTableWidget::cellClicked, this, [this](int, int) { syncHighlightFromActiveTable(); });
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &DataTableWindow::updateActionState);
    connect(m_table->selectionModel(), &QItemSelectionModel::currentChanged, this, &DataTableWindow::updateActionState);
    if (QScrollBar *vbar = m_table->verticalScrollBar()) {
        connect(vbar, &QScrollBar::valueChanged, this, [this, vbar](int value) {
            if (!m_updatingScroll) {
                m_followingBottom = value >= vbar->maximum() - 4;
            }
        });
    }
    connect(m_table, &TableView::doubleClicked, this, [this](const QModelIndex &) { locateSelectedFrame(); });
    connect(m_table, &TableView::customContextMenuRequested, this, &DataTableWindow::showContextMenu);
    connect(m_proxy, &QAbstractItemModel::layoutChanged, this, [this]() { updateInspector(false); });

    connect(ThemeManager::instance(), &ThemeManager::effectiveThemeChanged, this, [this](Theme) {
        if (m_inspectorButton && m_inspectorButton->isChecked()) {
            const QColor errColor = inspectorErrorColor();
            if (m_fieldTable) {
                const QSignalBlocker blocker(m_fieldTable);
                const int count = qMin(m_fieldTable->rowCount(), static_cast<int>(m_currentInspection.fields.size()));
                for (int row = 0; row < count; ++row) {
                    if (!m_currentInspection.fields.at(row).ok) {
                        if (QTableWidgetItem *item = m_fieldTable->item(row, 3)) {
                            item->setForeground(errColor);
                        }
                    }
                }
            }
            renderInspectorHex();
        }
    });
    connect(ThemeManager::instance(), &ThemeManager::accentColorChanged, this, [this](const QColor &) {
        if (m_inspectorButton && m_inspectorButton->isChecked()) {
            renderInspectorHex();
        }
    });

    updatePauseButtonMetrics();
    updateStatus();
    updateActionState();
}

void DataTableWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        updatePauseButtonMetrics();
        retranslateInspectorUi();
        updateStatus();
        updateInspector(true);
    } else if (event->type() == QEvent::FontChange) {
        updatePauseButtonMetrics();
        updateChecksumColumnWidth();
    }
}

void DataTableWindow::retranslateInspectorUi()
{
    if (m_inspectorButton) {
        m_inspectorButton->setText(AppI18n::text("帧检查器"));
    }
    if (m_inspectorTemplateCombo && m_inspectorTemplateCombo->count() > 0) {
        const QSignalBlocker blocker(m_inspectorTemplateCombo);
        m_inspectorTemplateCombo->setItemText(0, AppI18n::text("跟随当前模板"));
        if (m_inspectorTemplateCombo->count() > 1) {
            m_inspectorTemplateCombo->setItemText(1, AppI18n::text("不使用模板"));
        }
    }
    if (m_diffModeCombo && m_diffModeCombo->count() >= 2) {
        const QSignalBlocker blocker(m_diffModeCombo);
        m_diffModeCombo->setItemText(0, AppI18n::text("对比上一帧"));
        m_diffModeCombo->setItemText(1, AppI18n::text("对比基准帧"));
    }
    if (m_pinBaselineButton) {
        m_pinBaselineButton->setText(AppI18n::text("设为基准"));
    }
    if (m_clearBaselineButton) {
        m_clearBaselineButton->setText(AppI18n::text("清除基准"));
    }
    if (m_inspectorSegment) {
        if (auto *fieldsItem = m_inspectorSegment->item(QStringLiteral("fields"))) {
            fieldsItem->setText(AppI18n::text("协议字段"));
        }
        if (auto *diffItem = m_inspectorSegment->item(QStringLiteral("diff"))) {
            diffItem->setText(AppI18n::text("字节/位差异"));
        }
    }
    if (m_fieldTable) {
        m_fieldTable->setHorizontalHeaderLabels(
            {AppI18n::text("分段/字段"), AppI18n::text("偏移"), AppI18n::text("原始值"), AppI18n::text("解析值")});
    }
    if (m_fieldEmptyLabel) {
        m_fieldEmptyLabel->setText(AppI18n::text("未启用协议模板，可在右上角选择模板解析"));
    }
    if (m_diffTable) {
        m_diffTable->setHorizontalHeaderLabels(
            {AppI18n::text("偏移"), AppI18n::text("基准 → 当前"), QStringLiteral("XOR"), AppI18n::text("位变化")});
    }
}

void DataTableWindow::updateChecksumColumnWidth()
{
    if (!m_table || !m_model) {
        return;
    }
    QFont monoFont = AppFontPreferences::inputMonospaceFont();
    monoFont.setPixelSize(12);
    const QFontMetrics monoMetrics(monoFont);
    const QString alg = m_model->checksumAlgorithmKey();
    const int sampleBytes = qMax(2, AppChecksum::widthForAlgorithm(alg));
    const QString sample = QStringLiteral("%1: %2").arg(
        AppChecksum::labelForAlgorithm(alg), QStringList(sampleBytes, QStringLiteral("FF")).join(QLatin1Char(' ')));
    const int minWidth = qMax(208, monoMetrics.horizontalAdvance(sample) + 44);
    m_table->setColumnWidth(Column::ChecksumColumn, qMax(m_table->columnWidth(Column::ChecksumColumn), minWidth));
}

void DataTableWindow::updatePauseButtonMetrics()
{
    if (!m_pauseButton) {
        return;
    }
    const QString originalText = m_pauseButton->text();
    m_pauseButton->setMinimumWidth(0);
    m_pauseButton->setText(AppI18n::text("暂停"));
    const int pauseWidth = m_pauseButton->sizeHint().width();
    m_pauseButton->setText(AppI18n::text("继续"));
    const int resumeWidth = m_pauseButton->sizeHint().width();
    m_pauseButton->setText(originalText);
    m_pauseButton->setMinimumWidth(qMax(pauseWidth, resumeWidth));
}

void DataTableWindow::setRecords(const QVector<DataTableRecord> &records)
{
    const qint64 previousRecordIndex = selectedRecordIndex();
    {
        QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_model->setRecords(records);
        if (previousRecordIndex >= 0) {
            const int row = m_model->rowForRecordIndex(previousRecordIndex);
            const QModelIndex index = m_proxy->mapFromSource(m_model->index(row, 0));
            if (index.isValid()) {
                m_table->selectRow(index.row());
            }
        }
    }
    updateStatus();
    updateActionState();
    updateInspector(true);
}

void DataTableWindow::appendRecords(const QVector<DataTableRecord> &records, qint64 firstRecordIndex)
{
    const bool shouldScroll = !m_paused && m_followingBottom && m_proxy->sortColumn() == DataTableModel::TimeColumn &&
                              m_proxy->sortOrder() == Qt::AscendingOrder;
    {
        QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_model->removeRecordsBefore(firstRecordIndex);
        m_model->appendRecords(records);
        if (shouldScroll && m_proxy->rowCount() > 0) {
            m_table->scrollToBottom();
        }
    }
    updateStatus();
    updateActionState();
}

void DataTableWindow::setChecksumConfig(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder)
{
    if (m_model) {
        m_model->setChecksumConfig(algorithmKey, byteOrder);
    }
    updateChecksumColumnWidth();
    updateInspector(true);
}

void DataTableWindow::setProtocolTemplates(const QList<AppProtocol::ProtocolTemplate> &templates,
                                           const QString &activeTemplateName, bool protocolEnabled)
{
    const bool changed = m_protocolTemplates != templates || m_activeTemplateName != activeTemplateName ||
                         m_protocolEnabled != protocolEnabled;
    if (!changed) {
        return;
    }

    const QString previousSelection =
        m_inspectorTemplateCombo ? m_inspectorTemplateCombo->currentData().toString() : QString();
    m_protocolTemplates = templates;
    m_activeTemplateName = activeTemplateName;
    m_protocolEnabled = protocolEnabled;

    if (m_inspectorTemplateCombo) {
        const QSignalBlocker blocker(m_inspectorTemplateCombo);
        m_inspectorTemplateCombo->clear();
        m_inspectorTemplateCombo->addItem(AppI18n::text("跟随当前模板"), QIcon(), QString());
        m_inspectorTemplateCombo->addItem(AppI18n::text("不使用模板"), QIcon(), QStringLiteral("__none__"));
        for (const AppProtocol::ProtocolTemplate &tpl : m_protocolTemplates) {
            m_inspectorTemplateCombo->addItem(tpl.name, QIcon(), tpl.name);
        }
        const int restored = previousSelection.isEmpty() ? 0 : m_inspectorTemplateCombo->findData(previousSelection);
        m_inspectorTemplateCombo->setCurrentIndex(restored >= 0 ? restored : 0);
    }

    updateInspector(true);
}

void DataTableWindow::setPaused(bool paused)
{
    if (m_paused == paused) {
        return;
    }
    m_paused = paused;
    if (m_pauseButton) {
        m_pauseButton->setIcon(FluentQt::icon(m_paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
        m_pauseButton->setText(m_paused ? AppI18n::text("继续") : AppI18n::text("暂停"));
    }
    updateStatus();
    emit pausedChanged(m_paused);
}

bool DataTableWindow::isPaused() const { return m_paused; }

bool DataTableWindow::selectRecordById(qint64 recordId)
{
    if (!m_model || !m_proxy || !m_table || recordId < 0) {
        return false;
    }
    if (m_filterTimer.isActive()) {
        applyFilter();
    }
    const int sourceRow = m_model->rowForRecordIndex(recordId);
    if (sourceRow < 0) {
        return false;
    }
    QModelIndex proxyIndex = m_proxy->mapFromSource(m_model->index(sourceRow, 0));
    if (!proxyIndex.isValid()) {
        if (m_filterEdit) {
            const QSignalBlocker blocker(m_filterEdit);
            m_filterEdit->clear();
        }
        if (m_directionCombo) {
            const QSignalBlocker blocker(m_directionCombo);
            const int allIdx = m_directionCombo->findData(QStringLiteral("all"));
            if (allIdx >= 0) {
                m_directionCombo->setCurrentIndex(allIdx);
            }
        }
        applyFilter();
        proxyIndex = m_proxy->mapFromSource(m_model->index(sourceRow, 0));
        if (!proxyIndex.isValid()) {
            return false;
        }
    }
    {
        QScopedValueRollback<bool> guard(m_updatingScroll, true);
        m_followingBottom = false;
        m_table->selectRow(proxyIndex.row());
        m_table->setCurrentIndex(proxyIndex);
        m_table->scrollTo(proxyIndex, QAbstractItemView::PositionAtCenter);
    }
    updateActionState();
    updateInspector(true);
    return true;
}

void DataTableWindow::applyFilter()
{
    m_filterTimer.stop();
    m_proxy->setFilters(m_filterEdit->text(), m_directionCombo->currentData().toString());
    updateStatus();
    updateActionState();
    updateInspector(true);
}

void DataTableWindow::updateStatus()
{
    bool hasDelta = false;
    qint64 deltaMs = 0;
    if (m_table && m_table->selectionModel()) {
        const QModelIndexList selectedRows = m_table->selectionModel()->selectedRows();
        if (selectedRows.size() >= 2) {
            qint64 minMs = std::numeric_limits<qint64>::max();
            qint64 maxMs = std::numeric_limits<qint64>::min();
            for (const QModelIndex &rowIndex : selectedRows) {
                const qint64 ms =
                    m_proxy->index(rowIndex.row(), Column::TimeColumn).data(DataTableModel::SortRole).toLongLong();
                minMs = qMin(minMs, ms);
                maxMs = qMax(maxMs, ms);
            }
            deltaMs = maxMs - minMs;
            hasDelta = true;
        }
    }

    const int visibleCount = m_proxy->rowCount();
    const int totalCount = m_model->rowCount();
    if (m_paused) {
        m_statusLabel->setText(
            hasDelta ? AppI18n::text("已暂停 · 显示 %1/%2 条 · Δt %3 ms").arg(visibleCount).arg(totalCount).arg(deltaMs)
                     : AppI18n::text("已暂停 · 显示 %1/%2 条").arg(visibleCount).arg(totalCount));
    } else {
        m_statusLabel->setText(
            hasDelta ? AppI18n::text("显示 %1/%2 条 · Δt %3 ms").arg(visibleCount).arg(totalCount).arg(deltaMs)
                     : AppI18n::text("显示 %1/%2 条").arg(visibleCount).arg(totalCount));
    }
}

void DataTableWindow::updateActionState()
{
    const bool hasSelection = selectedRow() >= 0;
    if (m_copyButton) {
        m_copyButton->setEnabled(hasSelection);
    }
    if (m_copyHexButton) {
        m_copyHexButton->setEnabled(hasSelection);
    }
    if (m_locateButton) {
        m_locateButton->setEnabled(hasSelection);
    }
    if (m_pinBaselineButton) {
        m_pinBaselineButton->setEnabled(hasSelection);
    }
    if (m_clearBaselineButton) {
        m_clearBaselineButton->setEnabled(m_hasPinnedBaseline);
    }
    updateStatus();
    updateInspector(false);
}

const AppProtocol::ProtocolTemplate *DataTableWindow::effectiveInspectorTemplate() const
{
    const QString overrideName =
        m_inspectorTemplateCombo ? m_inspectorTemplateCombo->currentData().toString() : QString();
    if (overrideName == QLatin1String("__none__")) {
        return nullptr;
    }
    const QString targetName =
        !overrideName.isEmpty() ? overrideName : (m_protocolEnabled ? m_activeTemplateName : QString());
    if (targetName.isEmpty()) {
        return nullptr;
    }
    for (const AppProtocol::ProtocolTemplate &tpl : m_protocolTemplates) {
        if (tpl.name == targetName) {
            return &tpl;
        }
    }
    return nullptr;
}

void DataTableWindow::updateInspector(bool force)
{
    if (!m_inspectorButton || !m_inspectorButton->isChecked()) {
        return;
    }

    const int row = selectedRow();
    if (row < 0) {
        if (!force && m_lastInspectedRecordIndex == -1) {
            return;
        }
        m_lastInspectedRecordIndex = -1;
        m_lastBaselineRecordIndex = -1;
        m_inspectedBytes.clear();
        m_currentInspection = {};
        m_currentDiff = {};
        m_highlightByteOffset = -1;
        m_highlightByteLength = 0;

        const QString prompt = AppI18n::text("选择一条数据帧以查看字节结构与差异");
        m_inspectorSummaryLabel->setText(prompt);
        m_inspectorSummaryLabel->setToolTip(prompt);
        m_diffSummaryLabel->clear();
        m_diffSummaryLabel->setToolTip(QString());
        populateFieldTable();
        populateDiffTable();
        renderInspectorHex();
        return;
    }

    const qint64 recordId = m_proxy->index(row, 0).data(DataTableModel::RecordIndexRole).toLongLong();
    const QString direction = m_proxy->index(row, Column::DirectionColumn).data().toString();
    const QString wholeChecksum = m_proxy->index(row, Column::ChecksumColumn).data().toString();
    const QByteArray currentBytes = m_proxy->index(row, 0).data(DataTableModel::RawBytesRole).toByteArray();

    const QString diffMode = m_diffModeCombo ? m_diffModeCombo->currentData().toString() : QStringLiteral("prev");
    bool hasBaseline = false;
    qint64 baselineRecordId = -1;
    QByteArray baselineBytes;
    if (diffMode == QLatin1String("pinned")) {
        if (m_hasPinnedBaseline) {
            hasBaseline = true;
            baselineRecordId = m_pinnedRecordIndex;
            baselineBytes = m_pinnedBytes;
        }
    } else if (row > 0) {
        hasBaseline = true;
        baselineRecordId = m_proxy->index(row - 1, 0).data(DataTableModel::RecordIndexRole).toLongLong();
        baselineBytes = m_proxy->index(row - 1, 0).data(DataTableModel::RawBytesRole).toByteArray();
    }

    if (!force && recordId == m_lastInspectedRecordIndex && baselineRecordId == m_lastBaselineRecordIndex &&
        diffMode == m_lastDiffMode && wholeChecksum == m_lastWholeChecksum && currentBytes == m_inspectedBytes) {
        return;
    }

    m_lastInspectedRecordIndex = recordId;
    m_lastBaselineRecordIndex = baselineRecordId;
    m_lastDiffMode = diffMode;
    m_lastWholeChecksum = wholeChecksum;
    m_inspectedBytes = currentBytes;
    m_highlightByteOffset = -1;
    m_highlightByteLength = 0;

    const AppProtocol::ProtocolTemplate *tpl = effectiveInspectorTemplate();
    m_currentInspection = AppInspector::inspectFrame(currentBytes, tpl);

    QString protocolChecksumText;
    if (!tpl) {
        protocolChecksumText = AppI18n::text("未启用");
    } else if (!AppProtocol::hasChecksum(*tpl)) {
        protocolChecksumText = AppI18n::text("无校验");
    } else if (m_currentInspection.checksumChecked && m_currentInspection.checksumValid) {
        protocolChecksumText = QStringLiteral("OK");
    } else {
        protocolChecksumText = QStringLiteral("ERR");
    }

    const QString summaryText = AppI18n::text("#%1 · %2 · %3 B · 整帧校验 %4 · 协议校验 %5")
                                    .arg(recordId)
                                    .arg(direction)
                                    .arg(currentBytes.size())
                                    .arg(wholeChecksum, protocolChecksumText);
    m_inspectorSummaryLabel->setText(summaryText);
    m_inspectorSummaryLabel->setToolTip(summaryText);

    if (hasBaseline) {
        m_currentDiff = AppInspector::diffFrames(currentBytes, baselineBytes);
        QString diffSummary;
        if (m_currentDiff.changedBytes == 0) {
            diffSummary = AppI18n::text("对比 #%1：无差异").arg(baselineRecordId);
        } else {
            const QString deltaText = m_currentDiff.lengthDelta > 0
                                          ? QStringLiteral("+%1").arg(m_currentDiff.lengthDelta)
                                          : QString::number(m_currentDiff.lengthDelta);
            diffSummary = AppI18n::text("对比 #%1：%2 B / %3 bit 变化 (Δlen %4)")
                              .arg(baselineRecordId)
                              .arg(m_currentDiff.changedBytes)
                              .arg(m_currentDiff.changedBits)
                              .arg(deltaText);
        }
        m_diffSummaryLabel->setText(diffSummary);
        m_diffSummaryLabel->setToolTip(diffSummary);
    } else {
        m_currentDiff = {};
        const QString emptyDiffText =
            diffMode == QLatin1String("pinned") ? AppI18n::text("未设置基准帧") : AppI18n::text("无上一帧可对比");
        m_diffSummaryLabel->setText(emptyDiffText);
        m_diffSummaryLabel->setToolTip(emptyDiffText);
    }

    populateFieldTable();
    populateDiffTable();
    renderInspectorHex();
}

void DataTableWindow::populateFieldTable()
{
    if (!m_fieldTable) {
        return;
    }
    const QSignalBlocker blocker(m_fieldTable);
    m_fieldTable->clearSelection();
    m_fieldTable->setRowCount(0);

    if (!m_currentInspection.hasTemplate) {
        if (m_fieldStack) {
            m_fieldStack->setCurrentIndex(1);
        }
        return;
    }
    if (m_fieldStack) {
        m_fieldStack->setCurrentIndex(0);
    }

    QFont monoFont = AppFontPreferences::inputMonospaceFont();
    monoFont.setPixelSize(12);
    const QColor errorColor = inspectorErrorColor();

    m_fieldTable->setRowCount(m_currentInspection.fields.size());
    for (int row = 0; row < m_currentInspection.fields.size(); ++row) {
        const AppInspector::InspectedField &field = m_currentInspection.fields.at(row);
        const QString title =
            field.section == field.name ? field.name : QStringLiteral("%1 · %2").arg(field.section, field.name);

        auto *nameItem = new QTableWidgetItem(title);
        nameItem->setData(Qt::UserRole, field.byteOffset);
        nameItem->setData(Qt::UserRole + 1, field.byteLength);
        nameItem->setToolTip(title);

        auto *offsetItem = new QTableWidgetItem(formatByteRange(field.byteOffset, field.byteLength));
        offsetItem->setFont(monoFont);
        offsetItem->setToolTip(offsetItem->text());

        auto *rawItem = new QTableWidgetItem(field.rawText);
        rawItem->setFont(monoFont);
        rawItem->setToolTip(field.rawText);

        auto *decodedItem = new QTableWidgetItem(field.decodedText);
        decodedItem->setToolTip(field.decodedText);
        if (!field.ok) {
            decodedItem->setForeground(errorColor);
        }

        m_fieldTable->setItem(row, 0, nameItem);
        m_fieldTable->setItem(row, 1, offsetItem);
        m_fieldTable->setItem(row, 2, rawItem);
        m_fieldTable->setItem(row, 3, decodedItem);
    }
}

void DataTableWindow::populateDiffTable()
{
    if (!m_diffTable) {
        return;
    }
    const QSignalBlocker blocker(m_diffTable);
    m_diffTable->clearSelection();
    m_diffTable->setRowCount(0);

    if (m_currentDiff.changes.isEmpty()) {
        if (m_diffEmptyLabel) {
            const QString hint = m_diffSummaryLabel && !m_diffSummaryLabel->text().isEmpty()
                                     ? m_diffSummaryLabel->text()
                                     : AppI18n::text("选择一条数据帧以查看字节结构与差异");
            m_diffEmptyLabel->setText(hint);
        }
        if (m_diffStack) {
            m_diffStack->setCurrentIndex(1);
        }
        return;
    }
    if (m_diffStack) {
        m_diffStack->setCurrentIndex(0);
    }

    QFont monoFont = AppFontPreferences::inputMonospaceFont();
    monoFont.setPixelSize(12);

    m_diffTable->setRowCount(m_currentDiff.changes.size());
    for (int row = 0; row < m_currentDiff.changes.size(); ++row) {
        const AppInspector::ChangedByteDetail &detail = m_currentDiff.changes.at(row);

        auto *offsetItem = new QTableWidgetItem(QString::number(detail.offset));
        offsetItem->setFont(monoFont);
        offsetItem->setData(Qt::UserRole, detail.offset);
        offsetItem->setData(Qt::UserRole + 1, detail.kind == AppInspector::ByteDiffKind::Removed ? 0 : 1);

        const QString changeText =
            QStringLiteral("%1 → %2").arg(formatHexByte(detail.baselineByte), formatHexByte(detail.currentByte));
        auto *changeItem = new QTableWidgetItem(changeText);
        changeItem->setFont(monoFont);
        changeItem->setToolTip(changeText);

        const QString xorText =
            detail.kind == AppInspector::ByteDiffKind::Modified
                ? QStringLiteral("0x%1").arg(
                      QString::number(detail.xorMask, 16).rightJustified(2, QLatin1Char('0')).toUpper())
                : QStringLiteral("—");
        auto *xorItem = new QTableWidgetItem(xorText);
        xorItem->setFont(monoFont);

        auto *bitsItem = new QTableWidgetItem(detail.bitTransitions);
        bitsItem->setFont(monoFont);
        bitsItem->setToolTip(detail.bitTransitions);

        m_diffTable->setItem(row, 0, offsetItem);
        m_diffTable->setItem(row, 1, changeItem);
        m_diffTable->setItem(row, 2, xorItem);
        m_diffTable->setItem(row, 3, bitsItem);
    }
}

void DataTableWindow::renderInspectorHex()
{
    if (!m_hexInspectorView) {
        return;
    }

    const bool dark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;
    const QString textColor = dark ? QStringLiteral("#E6EDF3") : QStringLiteral("#1F2328");
    const QString mutedColor = dark ? QStringLiteral("#8B949E") : QStringLiteral("#6E7781");
    const QString modBg = dark ? QStringLiteral("#5A3E00") : QStringLiteral("#FFF1B8");
    const QString modFg = dark ? QStringLiteral("#FFD866") : QStringLiteral("#7A4F01");
    const QString addBg = dark ? QStringLiteral("#164228") : QStringLiteral("#DCFCE7");
    const QString addFg = dark ? QStringLiteral("#7CE39E") : QStringLiteral("#14532D");
    QColor accent = FluentQt::ThemeManager::instance()->accentColor();
    if (!accent.isValid()) {
        accent = QColor(QStringLiteral("#009FAA"));
    }
    const QString accentBg = accent.name();
    const QString accentFg = QStringLiteral("#FFFFFF");

    const QString family = AppFontPreferences::inputMonospaceFont().family().toHtmlEscaped();
    if (m_inspectedBytes.isEmpty()) {
        m_hexInspectorView->setHtml(
            QStringLiteral("<pre style=\"margin:0;font-family:'%1';font-size:12px;color:%2;\">%3</pre>")
                .arg(family, mutedColor, AppI18n::text("无字节数据").toHtmlEscaped()));
        return;
    }

    const int totalBytes = static_cast<int>(m_inspectedBytes.size());
    const int visibleBytes = qMin(totalBytes, MaxHexInspectorBytes);
    const int highlightEnd = m_highlightByteLength > 0 ? m_highlightByteOffset + m_highlightByteLength : -1;

    auto wrapSpan = [&](int byteIndex, const QString &content) -> QString {
        const bool highlighted =
            m_highlightByteLength > 0 && byteIndex >= m_highlightByteOffset && byteIndex < highlightEnd;
        if (highlighted) {
            return QStringLiteral("<span style=\"background-color:%1;color:%2;font-weight:bold;\">%3</span>")
                .arg(accentBg, accentFg, content);
        }
        const AppInspector::ByteDiffKind kind = byteIndex < m_currentDiff.currentByteKinds.size()
                                                    ? m_currentDiff.currentByteKinds.at(byteIndex)
                                                    : AppInspector::ByteDiffKind::Unchanged;
        if (kind == AppInspector::ByteDiffKind::Modified) {
            return QStringLiteral("<span style=\"background-color:%1;color:%2;font-weight:bold;\">%3</span>")
                .arg(modBg, modFg, content);
        }
        if (kind == AppInspector::ByteDiffKind::Added) {
            return QStringLiteral("<span style=\"background-color:%1;color:%2;font-weight:bold;\">%3</span>")
                .arg(addBg, addFg, content);
        }
        return content;
    };

    QString html;
    html.reserve(visibleBytes * 24 + 256);
    html += QStringLiteral("<pre style=\"margin:0;font-family:'%1';font-size:12px;line-height:1.45;color:%2;\">")
                .arg(family, textColor);

    for (int rowStart = 0; rowStart < visibleBytes; rowStart += 16) {
        const int rowEnd = qMin(rowStart + 16, visibleBytes);
        const QString offsetText = QStringLiteral("%1").arg(rowStart, 4, 16, QLatin1Char('0')).toUpper();
        html += QStringLiteral("<span style=\"color:%1;\">%2</span>  ").arg(mutedColor, offsetText);

        QString asciiPart;
        asciiPart.reserve(128);
        for (int col = 0; col < 16; ++col) {
            if (col == 8) {
                html += QLatin1Char(' ');
            }
            const int idx = rowStart + col;
            if (idx < rowEnd) {
                const quint8 byteVal = static_cast<quint8>(m_inspectedBytes.at(idx));
                const QString hexByte = QStringLiteral("%1").arg(byteVal, 2, 16, QLatin1Char('0')).toUpper();
                html += wrapSpan(idx, hexByte);
                if (col < 15) {
                    html += QLatin1Char(' ');
                }
                const QString asciiChar = (byteVal >= 0x20 && byteVal <= 0x7E)
                                              ? QString(QLatin1Char(static_cast<char>(byteVal))).toHtmlEscaped()
                                              : QStringLiteral(".");
                asciiPart += wrapSpan(idx, asciiChar);
            } else {
                html += QStringLiteral("  ");
                if (col < 15) {
                    html += QLatin1Char(' ');
                }
            }
        }
        html += QStringLiteral("  <span style=\"color:%1;\">|</span>").arg(mutedColor);
        html += asciiPart;
        html += QStringLiteral("<span style=\"color:%1;\">|</span>").arg(mutedColor);
        if (rowStart + 16 < visibleBytes) {
            html += QLatin1Char('\n');
        }
    }

    if (totalBytes > visibleBytes) {
        html += QStringLiteral("\n<span style=\"color:%1;\">%2</span>")
                    .arg(mutedColor,
                         AppI18n::text("… 已截断显示前 %1 / %2 B").arg(visibleBytes).arg(totalBytes).toHtmlEscaped());
    }
    html += QStringLiteral("</pre>");
    m_hexInspectorView->setHtml(html);
}

void DataTableWindow::syncHighlightFromActiveTable()
{
    int offset = -1;
    int length = 0;
    const bool showingDiff = m_inspectorStack && m_inspectorStack->currentIndex() == 1;
    FluentQt::TableWidget *activeTable = showingDiff ? m_diffTable : m_fieldTable;
    if (activeTable) {
        int row = -1;
        const QModelIndexList selectedRows =
            activeTable->selectionModel() ? activeTable->selectionModel()->selectedRows() : QModelIndexList();
        if (!selectedRows.isEmpty()) {
            row = selectedRows.first().row();
        } else if (activeTable->currentRow() >= 0) {
            row = activeTable->currentRow();
        }
        if (row >= 0) {
            if (QTableWidgetItem *item = activeTable->item(row, 0)) {
                offset = item->data(Qt::UserRole).toInt();
                length = item->data(Qt::UserRole + 1).toInt();
            }
        }
    }

    if (m_highlightByteOffset == offset && m_highlightByteLength == length) {
        return;
    }
    m_highlightByteOffset = offset;
    m_highlightByteLength = length;
    renderInspectorHex();
}

void DataTableWindow::pinCurrentFrameAsBaseline()
{
    const int row = selectedRow();
    if (row < 0) {
        return;
    }
    m_hasPinnedBaseline = true;
    m_pinnedRecordIndex = m_proxy->index(row, 0).data(DataTableModel::RecordIndexRole).toLongLong();
    m_pinnedBytes = m_proxy->index(row, 0).data(DataTableModel::RawBytesRole).toByteArray();
    if (m_clearBaselineButton) {
        m_clearBaselineButton->setEnabled(true);
    }
    if (m_diffModeCombo) {
        const int pinnedIdx = m_diffModeCombo->findData(QStringLiteral("pinned"));
        if (pinnedIdx >= 0) {
            const QSignalBlocker blocker(m_diffModeCombo);
            m_diffModeCombo->setCurrentIndex(pinnedIdx);
        }
    }
    updateInspector(true);
}

void DataTableWindow::clearPinnedBaseline()
{
    m_hasPinnedBaseline = false;
    m_pinnedRecordIndex = -1;
    m_pinnedBytes.clear();
    if (m_clearBaselineButton) {
        m_clearBaselineButton->setEnabled(false);
    }
    if (m_diffModeCombo) {
        const int prevIdx = m_diffModeCombo->findData(QStringLiteral("prev"));
        if (prevIdx >= 0) {
            const QSignalBlocker blocker(m_diffModeCombo);
            m_diffModeCombo->setCurrentIndex(prevIdx);
        }
    }
    updateInspector(true);
}

qint64 DataTableWindow::selectedRecordIndex() const
{
    const int row = selectedRow();
    return row >= 0 ? m_proxy->index(row, 0).data(DataTableModel::RecordIndexRole).toLongLong() : -1;
}

int DataTableWindow::selectedRow() const
{
    const auto rows = m_table->selectionModel()->selectedRows();
    if (!rows.isEmpty()) {
        return rows.first().row();
    }
    return m_table->currentIndex().isValid() ? m_table->currentIndex().row() : -1;
}

QByteArray DataTableWindow::selectedRawBytes() const
{
    const int row = selectedRow();
    return row >= 0 ? m_proxy->index(row, 0).data(DataTableModel::RawBytesRole).toByteArray() : QByteArray();
}

QString DataTableWindow::selectedFrameText() const
{
    const int row = selectedRow();
    if (row < 0 || !m_table) {
        return {};
    }

    QStringList lines;
    for (int column = 0; column < Column::ColumnCount; ++column) {
        const QString header = m_proxy->headerData(column, Qt::Horizontal).toString();
        const QString value = m_proxy->index(row, column).data().toString();
        lines.append(QStringLiteral("%1: %2").arg(header, value));
    }
    return lines.join(QLatin1Char('\n'));
}

QString DataTableWindow::selectedHexText() const
{
    const int row = selectedRow();
    if (row < 0) {
        return {};
    }
    return m_proxy->index(row, Column::HexColumn).data().toString();
}

void DataTableWindow::copySelectedFrame()
{
    const QString text = selectedFrameText();
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text);
    }
}

void DataTableWindow::copySelectedHex()
{
    const QString text = selectedHexText();
    if (!text.isEmpty()) {
        QApplication::clipboard()->setText(text);
    }
}

void DataTableWindow::locateSelectedFrame()
{
    const qint64 recordIndex = selectedRecordIndex();
    if (recordIndex >= 0) {
        emit locateRequested(recordIndex);
    }
}

void DataTableWindow::prepareContextMenuSelection(const QPoint &position)
{
    if (!m_table) {
        return;
    }

    const QModelIndex index = m_table->indexAt(position);
    if (index.isValid() &&
        (!m_table->selectionModel() || !m_table->selectionModel()->isRowSelected(index.row(), QModelIndex()))) {
        m_table->selectRow(index.row());
    }
}

FluentQt::RoundMenu *DataTableWindow::createContextMenu(QWidget *parent)
{
    using namespace FluentQt;

    auto *menu = new RoundMenu(parent ? parent : this);
    const bool enabled = selectedRow() >= 0;
    const bool inspectorOpen = m_inspectorButton && m_inspectorButton->isChecked();

    QAction *copyAction = menu->addAction(FluentIcon::Copy, AppI18n::text("复制帧"));
    copyAction->setObjectName(QStringLiteral("dataTableMenuCopyFrame"));
    copyAction->setEnabled(enabled);
    connect(copyAction, &QAction::triggered, this, &DataTableWindow::copySelectedFrame);

    QAction *copyHexAction = menu->addAction(FluentIcon::Code, AppI18n::text("复制 HEX"));
    copyHexAction->setObjectName(QStringLiteral("dataTableMenuCopyHex"));
    copyHexAction->setEnabled(enabled);
    connect(copyHexAction, &QAction::triggered, this, &DataTableWindow::copySelectedHex);

    menu->addSeparator();

    QAction *locateAction = menu->addAction(FluentIcon::SearchMirror, AppI18n::text("定位终端"));
    locateAction->setObjectName(QStringLiteral("dataTableMenuLocate"));
    locateAction->setEnabled(enabled);
    connect(locateAction, &QAction::triggered, this, &DataTableWindow::locateSelectedFrame);

    menu->addSeparator();

    QAction *pinBaselineAction = menu->addAction(FluentIcon::Pin, AppI18n::text("设为对比基准帧"));
    pinBaselineAction->setObjectName(QStringLiteral("dataTableMenuPinBaseline"));
    pinBaselineAction->setEnabled(enabled);
    connect(pinBaselineAction, &QAction::triggered, this, [this]() {
        pinCurrentFrameAsBaseline();
        if (m_inspectorButton && !m_inspectorButton->isChecked()) {
            m_inspectorButton->setChecked(true);
        }
    });

    QAction *inspectorAction =
        menu->addAction(inspectorOpen ? FluentIcon::Hide : FluentIcon::DeveloperTools,
                        inspectorOpen ? AppI18n::text("隐藏帧检查器") : AppI18n::text("显示帧检查器"));
    inspectorAction->setObjectName(QStringLiteral("dataTableMenuToggleInspector"));
    connect(inspectorAction, &QAction::triggered, this, [this]() {
        if (m_inspectorButton) {
            m_inspectorButton->setChecked(!m_inspectorButton->isChecked());
        }
    });

    return menu;
}

void DataTableWindow::showContextMenu(const QPoint &position)
{
    if (!m_table) {
        return;
    }

    prepareContextMenuSelection(position);
    std::unique_ptr<FluentQt::RoundMenu> menu(createContextMenu(this));
    menu->execAndWait(m_table->viewport()->mapToGlobal(position));
}
