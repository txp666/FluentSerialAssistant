#include "app/view/protocol_analysis_window.h"

#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/core/font_preferences.h"
#include "app/core/hex_utils.h"
#include "app/view/fluent_tooltip_helper.h"
#include "app/view/muted_text.h"
#include "app/view/plot_measurement_overlay.h"

#include <FluentQtWidgets/FluentQtWidgets.h>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QMap>
#include <QtCore/QSignalBlocker>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtGui/QHideEvent>
#include <QtGui/QPixmap>
#include <QtGui/QResizeEvent>
#include <QtGui/QShowEvent>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr int MaximumRows = 256;
constexpr int DefaultPanelWidth = 380;
constexpr auto SelectedTemplatesKey = "protocolAnalysis/templates";
constexpr auto CurveKeysKey = "protocolAnalysis/curves";

enum ValueColumn
{
    CurveColumn,
    SourceColumn,
    FieldColumn,
    ReadingColumn,
    UpdatedColumn,
    ValueColumnCount
};

class AnalysisValuesTable final : public FluentQt::TableWidget
{
  public:
    using TableWidget::TableWidget;

  protected:
    void resizeEvent(QResizeEvent *event) override
    {
        TableWidget::resizeEvent(event);
        setColumnHidden(UpdatedColumn, width() < 490);
    }
};

QString channelKey(const QString &templateName, const QString &address, const QString &fieldName)
{
    return QString::fromUtf8(
        QJsonDocument(QJsonArray{templateName, address, fieldName}).toJson(QJsonDocument::Compact));
}

QString csvEscape(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    if (escaped.contains(QLatin1Char(',')) || escaped.contains(QLatin1Char('"')) ||
        escaped.contains(QLatin1Char('\n')) || escaped.contains(QLatin1Char('\r'))) {
        return QStringLiteral("\"%1\"").arg(escaped);
    }
    return escaped;
}
} // namespace

ProtocolAnalysisWindow::ProtocolAnalysisWindow(QWidget *parent) : QWidget(parent, Qt::Window)
{
    using namespace FluentQt;
    setObjectName(QStringLiteral("protocolAnalysisWindow"));
    setWindowTitle(AppI18n::text("协议解析"));
    setMinimumSize(980, 560);
    resize(1280, 720);
    AppSettings settings;
    const auto selected = settings.value(QLatin1String(SelectedTemplatesKey)).toStringList();
    m_selectedTemplates = QSet<QString>(selected.cbegin(), selected.cend());
    const auto curves = settings.value(QLatin1String(CurveKeysKey)).toStringList();
    m_curveKeys = QSet<QString>(curves.cbegin(), curves.cend());

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);
    auto *toolbar = new QHBoxLayout;
    m_enabledCheck = new CheckBox(AppI18n::text("启用协议解析"), this);
    m_enabledCheck->setObjectName(QStringLiteral("protocolAnalysisEnabled"));
    m_cursorButton = new ToggleButton(icon(FluentIcon::Pin), AppI18n::text("游标"), this);
    m_cursorButton->setObjectName(QStringLiteral("protocolAnalysisCursorToggle"));
    m_cursorButton->setFixedHeight(32);
    auto *clearCursors = new TransparentToolButton(icon(FluentIcon::ClearSelection), this);
    clearCursors->setObjectName(QStringLiteral("protocolAnalysisClearCursors"));
    auto *locateFrameButton = new TransparentToolButton(icon(FluentIcon::SearchMirror), this);
    locateFrameButton->setObjectName(QStringLiteral("protocolAnalysisLocateFrame"));
    m_pauseButton = new PushButton(icon(FluentIcon::Pause), AppI18n::text("暂停"), this);
    m_pauseButton->setObjectName(QStringLiteral("protocolAnalysisPause"));
    m_pauseButton->setFixedHeight(32);
    updatePauseButtonMetrics();
    auto *clear = new PushButton(icon(FluentIcon::Broom), AppI18n::text("清空"), this);
    clear->setObjectName(QStringLiteral("protocolAnalysisClear"));
    clear->setFixedHeight(32);
    auto *reset = new PushButton(icon(FluentIcon::FitPage), AppI18n::text("复位视图"), this);
    reset->setFixedHeight(32);
    auto *exportCsvButton = new TransparentToolButton(icon(FluentIcon::SaveAs), this);
    exportCsvButton->setObjectName(QStringLiteral("protocolAnalysisExportCsv"));
    auto *exportPngButton = new TransparentToolButton(icon(FluentIcon::Photo), this);
    exportPngButton->setObjectName(QStringLiteral("protocolAnalysisExportPng"));
    for (const auto &action :
         {qMakePair(clearCursors, AppI18n::text("清除游标")), qMakePair(locateFrameButton, AppI18n::text("定位原始帧")),
          qMakePair(exportCsvButton, AppI18n::text("导出 CSV")),
          qMakePair(exportPngButton, AppI18n::text("导出 PNG"))}) {
        action.first->setFixedSize(32, 32);
        action.first->setIconSize(QSize(16, 16));
        action.first->setAccessibleName(action.second);
        AppUi::setFluentToolTip(action.first, action.second);
    }
    auto *configuration = new ToggleButton(icon(FluentIcon::View), AppI18n::text("数据面板"), this);
    configuration->setObjectName(QStringLiteral("protocolAnalysisConfigurationToggle"));
    configuration->setFixedHeight(32);
    configuration->setChecked(true);
    toolbar->addWidget(configuration);
    toolbar->addWidget(m_enabledCheck);
    toolbar->addStretch();
    toolbar->addWidget(m_cursorButton);
    toolbar->addWidget(clearCursors);
    toolbar->addWidget(locateFrameButton);
    toolbar->addWidget(m_pauseButton);
    toolbar->addWidget(clear);
    toolbar->addWidget(reset);
    toolbar->addWidget(exportCsvButton);
    toolbar->addWidget(exportPngButton);
    root->addLayout(toolbar);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    auto *panel = new SimpleCardWidget(splitter);
    panel->setObjectName(QStringLiteral("protocolAnalysisConfiguration"));
    panel->setMinimumWidth(322);
    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(10, 8, 10, 10);
    panelLayout->setSpacing(6);
    auto *templateBar = new QHBoxLayout;
    auto *templateLabel = new StrongBodyLabel(AppI18n::text("参与解析的模板"), panel);
    auto *edit = new TransparentPushButton(icon(FluentIcon::Edit), AppI18n::text("编辑协议"), panel);
    edit->setObjectName(QStringLiteral("protocolAnalysisEdit"));
    templateBar->addWidget(templateLabel);
    templateBar->addStretch();
    templateBar->addWidget(edit);
    panelLayout->addLayout(templateBar);

    m_templateTable = new TableWidget(panel);
    m_templateTable->setObjectName(QStringLiteral("protocolAnalysisTemplates"));
    m_templateTable->setAccessibleName(templateLabel->text());
    m_templateTable->setColumnCount(1);
    m_templateTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_templateTable->horizontalHeader()->hide();
    m_templateTable->verticalHeader()->hide();
    m_templateTable->verticalHeader()->setDefaultSectionSize(32);
    m_templateTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_templateTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_templateTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_templateTable->setFixedHeight(32);
    panelLayout->addWidget(m_templateTable);

    panelLayout->addSpacing(4);
    m_valueTable = new AnalysisValuesTable(panel);
    m_valueTable->setObjectName(QStringLiteral("protocolAnalysisValues"));
    m_valueTable->setColumnCount(ValueColumnCount);
    m_valueTable->setHorizontalHeaderLabels({AppI18n::text("曲线"), AppI18n::text("来源"), AppI18n::text("字段"),
                                             AppI18n::text("当前值"), AppI18n::text("更新时间")});
    auto *header = m_valueTable->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(SourceColumn, QHeaderView::Stretch);
    header->setSectionResizeMode(FieldColumn, QHeaderView::Stretch);
    m_valueTable->setColumnWidth(CurveColumn, 46);
    m_valueTable->setColumnWidth(ReadingColumn, 102);
    m_valueTable->setColumnWidth(UpdatedColumn, 118);
    m_valueTable->setColumnHidden(UpdatedColumn, true);
    for (int column : {SourceColumn, FieldColumn})
        m_valueTable->horizontalHeaderItem(column)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    const auto cellPadding =
        QStringLiteral("QTableWidget#protocolAnalysisValues::item { padding-left: 12px; padding-right: 10px; }");
    FluentStyleSheet::setCustomStyleSheet(m_valueTable, cellPadding, cellPadding);
    m_valueTable->verticalHeader()->hide();
    m_valueTable->verticalHeader()->setDefaultSectionSize(32);
    m_valueTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_valueTable->setWordWrap(false);
    m_valueTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    panelLayout->addWidget(m_valueTable, 1);

    m_plotStack = new QStackedWidget(splitter);
    m_plot = new RealtimePlotWidget(m_plotStack);
    m_plot->setObjectName(QStringLiteral("protocolAnalysisPlot"));
    m_plot->setCapacity(12000);
    m_plot->setVisibleSpan(10);
    m_plot->setMaximumVisiblePoints(2000);
    m_plot->setLegendVisible(false);
    m_plot->setValueTagsVisible(false);
    m_plot->setFillVisible(false);
    m_plot->setCrosshairVisible(true);
    m_plot->setAutoScroll(true);
    m_plot->setAutoYRange(true);
    m_plot->setSeriesVisible(0, false);
    m_refreshRate = m_plot->refreshRate();
    m_plot->setRefreshRate(0);
    m_plot->setUpdatesEnabled(false);
    m_measurementOverlay = new PlotMeasurementOverlay(m_plot);
    m_measurementOverlay->setXIsSampleIndex(false);
    m_plotStack->addWidget(m_plot);
    auto *emptyPlot = new SimpleCardWidget(m_plotStack);
    auto *emptyLayout = new QVBoxLayout(emptyPlot);
    auto *plotIcon = new IconWidget(FluentIcon::Market, emptyPlot);
    plotIcon->setFixedSize(30, 30);
    m_plotHint = new BodyLabel(emptyPlot);
    m_plotHint->setWordWrap(true);
    m_plotHint->setAlignment(Qt::AlignCenter);
    AppUi::setMutedTextColor(m_plotHint);
    emptyLayout->addStretch();
    emptyLayout->addWidget(plotIcon, 0, Qt::AlignHCenter);
    emptyLayout->addWidget(m_plotHint);
    emptyLayout->addStretch();
    m_plotStack->addWidget(emptyPlot);

    splitter->addWidget(panel);
    splitter->addWidget(m_plotStack);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({DefaultPanelWidth, width() - DefaultPanelWidth});
    root->addWidget(splitter, 1);
    connect(configuration, &PushButton::toggled, this, [this, panel](bool visible) {
        panel->setVisible(visible);
        m_plot->setLegendVisible(!visible);
        m_plot->setValueTagsVisible(!visible);
    });
    m_measurementLabel = new CaptionLabel(this);
    m_measurementLabel->setObjectName(QStringLiteral("protocolAnalysisMeasurementLabel"));
    m_measurementLabel->setWordWrap(true);
    AppUi::setMutedTextColor(m_measurementLabel);
    {
        QFont measurementFont = AppFontPreferences::inputMonospaceFont();
        measurementFont.setPixelSize(12);
        m_measurementLabel->setFont(measurementFont);
    }
    root->addWidget(m_measurementLabel);

    m_status = new CaptionLabel(this);
    m_status->setObjectName(QStringLiteral("protocolAnalysisStatus"));
    m_status->setWordWrap(true);
    AppUi::setMutedTextColor(m_status);
    root->addWidget(m_status);
    m_valueTimer = new QTimer(this);
    m_valueTimer->setSingleShot(true);
    m_valueTimer->setInterval(50);
    connect(m_valueTimer, &QTimer::timeout, this, &ProtocolAnalysisWindow::updateValues);
    connect(m_cursorButton, &ToggleButton::toggled, m_measurementOverlay,
            &PlotMeasurementOverlay::setCursorModeEnabled);
    connect(m_measurementOverlay, &PlotMeasurementOverlay::cursorModeChanged, this, [this](bool enabled) {
        const QSignalBlocker blocker(m_cursorButton);
        m_cursorButton->setChecked(enabled);
    });
    connect(m_measurementOverlay, &PlotMeasurementOverlay::measurementChanged, this,
            [this]() { m_measurementLabel->setText(m_measurementOverlay->formattedSummaryText()); });
    connect(clearCursors, &TransparentToolButton::clicked, m_measurementOverlay, &PlotMeasurementOverlay::clearCursors);
    connect(locateFrameButton, &TransparentToolButton::clicked, this, [this]() {
        qint64 targetId = -1;
        if (m_measurementOverlay && m_measurementOverlay->hasCursorA()) {
            targetId = nearestRecordIdForX(m_measurementOverlay->cursorAX());
        }
        if (targetId < 0 && m_measurementOverlay) {
            const auto markers = m_measurementOverlay->eventMarkers();
            for (qsizetype index = markers.size() - 1; index >= 0; --index) {
                if (markers.at(index).recordId >= 0) {
                    targetId = markers.at(index).recordId;
                    break;
                }
            }
        }
        if (targetId < 0) {
            for (qsizetype index = m_recordTimes.size() - 1; index >= 0; --index) {
                if (m_recordTimes.at(index).recordId >= 0) {
                    targetId = m_recordTimes.at(index).recordId;
                    break;
                }
            }
        }
        if (targetId >= 0) {
            emit locateRecordRequested(targetId);
        }
    });
    connect(m_measurementOverlay, &PlotMeasurementOverlay::doubleClickedAtX, this,
            [this](double dataX, qint64 markerRecordId) {
                const qint64 targetId = markerRecordId >= 0 ? markerRecordId : nearestRecordIdForX(dataX);
                if (targetId >= 0) {
                    emit locateRecordRequested(targetId);
                }
            });
    connect(exportCsvButton, &TransparentToolButton::clicked, this, &ProtocolAnalysisWindow::exportCsv);
    connect(exportPngButton, &TransparentToolButton::clicked, this, &ProtocolAnalysisWindow::exportImage);
    m_measurementLabel->setText(m_measurementOverlay->formattedSummaryText());
    connect(m_enabledCheck, &CheckBox::toggled, this, [this](bool enabled) {
        updateActivity();
        emit parsingEnabledChanged(enabled);
    });
    connect(m_pauseButton, &PushButton::clicked, this, [this]() { setPaused(!m_paused); });
    connect(clear, &PushButton::clicked, this, &ProtocolAnalysisWindow::clearData);
    connect(reset, &PushButton::clicked, m_plot, &RealtimePlotWidget::resetView);
    connect(edit, &PushButton::clicked, this, [this]() {
        const int row = m_templateTable->currentRow();
        emit editTemplateRequested(row >= 0 && row < m_templates.size() ? m_templates.at(row).name : QString());
    });
    connect(m_templateTable, &TableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        const QString name = m_templates.at(item->row()).name;
        if (item->checkState() == Qt::Checked) {
            m_selectedTemplates.insert(name);
        } else {
            m_selectedTemplates.remove(name);
        }
        AppSettings settings;
        settings.setValue(QLatin1String(SelectedTemplatesKey), m_selectedTemplates.values());
        resetChannels();
    });
    connect(m_valueTable, &TableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (item->column() == CurveColumn) {
            setCurveVisible(item->row(), item->checkState() == Qt::Checked);
        }
    });
    connect(m_valueTable, &TableWidget::itemSelectionChanged, this, &ProtocolAnalysisWindow::syncMeasurementSeries);
    updateStatus();
}

void ProtocolAnalysisWindow::setProtocolTemplates(const QList<AppProtocol::ProtocolTemplate> &templates,
                                                  const QString &selectedTemplate)
{
    const bool changed = m_templates != templates;
    const bool added = !selectedTemplate.isEmpty() && !m_selectedTemplates.contains(selectedTemplate);
    if (!changed && !added) {
        return;
    }

    const auto activeTemplates = [this]() {
        QList<AppProtocol::ProtocolTemplate> active;
        for (const auto &item : m_templates) {
            if (m_selectedTemplates.contains(item.name)) {
                active.append(item);
            }
        }
        return active;
    };

    const QList<AppProtocol::ProtocolTemplate> previousActive = activeTemplates();

    m_templates = templates;
    if (!selectedTemplate.isEmpty()) {
        m_selectedTemplates.insert(selectedTemplate);
    }
    const QSignalBlocker blocker(m_templateTable);
    m_templateTable->setRowCount(0);
    for (int row = 0; row < m_templates.size(); ++row) {
        const auto &item = m_templates.at(row);
        m_templateTable->insertRow(row);
        auto *name = new QTableWidgetItem(item.name);
        name->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        name->setCheckState(m_selectedTemplates.contains(item.name) ? Qt::Checked : Qt::Unchecked);
        name->setToolTip(item.name);
        m_templateTable->setItem(row, 0, name);
        if (item.name == selectedTemplate) {
            m_templateTable->selectRow(row);
        }
    }
    m_templateTable->setFixedHeight(m_templateTable->verticalHeader()->defaultSectionSize() *
                                    qBound(1, int(m_templates.size()), 3));

    const QList<AppProtocol::ProtocolTemplate> currentActive = activeTemplates();

    const auto findByName = [](const QList<AppProtocol::ProtocolTemplate> &list, const QString &name) {
        return std::find_if(list.cbegin(), list.cend(),
                            [&name](const AppProtocol::ProtocolTemplate &item) { return item.name == name; });
    };
    for (auto it = m_streamBuffers.begin(); it != m_streamBuffers.end();) {
        const auto currentIt = findByName(currentActive, it.key());
        const auto previousIt = findByName(previousActive, it.key());
        if (currentIt == currentActive.cend() || previousIt == previousActive.cend() || !(*currentIt == *previousIt)) {
            it = m_streamBuffers.erase(it);
        } else {
            ++it;
        }
    }

    if (previousActive != currentActive || (m_channels.isEmpty() && !currentActive.isEmpty())) {
        resetChannels();
    } else {
        updateStatus();
    }
}

void ProtocolAnalysisWindow::setParsingEnabled(bool enabled)
{
    const QSignalBlocker blocker(m_enabledCheck);
    m_enabledCheck->setChecked(enabled);
    updateActivity();
}

void ProtocolAnalysisWindow::setPaused(bool paused)
{
    if (m_paused == paused) {
        return;
    }
    m_paused = paused;
    if (m_pauseButton) {
        m_pauseButton->setText(m_paused ? AppI18n::text("继续") : AppI18n::text("暂停"));
        m_pauseButton->setIcon(FluentQt::icon(m_paused ? FluentQt::FluentIcon::Play : FluentQt::FluentIcon::Pause));
    }
    updateActivity();
}

bool ProtocolAnalysisWindow::isPaused() const { return m_paused; }

bool ProtocolAnalysisWindow::isCapturing() const { return isVisible() && !m_paused && m_enabledCheck->isChecked(); }

void ProtocolAnalysisWindow::updateActivity()
{
    const bool capturing = isCapturing();
    const bool renderUi = capturing && !isMinimized();
    if (!renderUi) {
        m_plotRenderingActive = false;
        if (m_plot->refreshRate() > 0) {
            m_refreshRate = m_plot->refreshRate();
        }
        m_plot->setRefreshRate(0);
        m_plot->setUpdatesEnabled(false);
        m_valueTimer->stop();
    } else {
        const bool becameActive = !m_plotRenderingActive;
        m_plotRenderingActive = true;
        m_plot->setRefreshRate(m_refreshRate);
        m_plot->setUpdatesEnabled(true);
        if (becameActive) {
            updateValues();
            m_plot->update();
            if (m_measurementOverlay) {
                m_measurementOverlay->refresh();
            }
        }
    }
    if (!capturing) {
        m_streamBuffers.clear();
    }
    if (!renderUi && !isMinimized()) {
        updateValues();
    }
}

void ProtocolAnalysisWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateActivity();
}

void ProtocolAnalysisWindow::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updateActivity();
}

void ProtocolAnalysisWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        updateActivity();
    } else if (event->type() == QEvent::LanguageChange || event->type() == QEvent::FontChange) {
        updatePauseButtonMetrics();
        if (m_measurementLabel && m_measurementOverlay) {
            QFont measurementFont = AppFontPreferences::inputMonospaceFont();
            measurementFont.setPixelSize(12);
            m_measurementLabel->setFont(measurementFont);
            m_measurementLabel->setText(m_measurementOverlay->formattedSummaryText());
        }
    }
}

void ProtocolAnalysisWindow::updatePauseButtonMetrics()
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

void ProtocolAnalysisWindow::resetChannels()
{
    const auto isSelected = [this](const auto &item) { return m_selectedTemplates.contains(item.name); };
    const auto hasAddress = [](const AppProtocol::ProtocolTemplate &item) {
        return item.format == AppProtocol::FrameFormat::Text ? item.textAddressColumn >= 0 : item.addressSize > 0;
    };
    const auto first = std::find_if(m_templates.cbegin(), m_templates.cend(), isSelected);
    const bool singleTemplate = first != m_templates.cend() && std::none_of(first + 1, m_templates.cend(), isSelected);
    m_addressOnly = singleTemplate && hasAddress(*first);
    m_valueTable->horizontalHeaderItem(SourceColumn)->setText(AppI18n::text(m_addressOnly ? "地址" : "来源"));
    auto *header = m_valueTable->horizontalHeader();
    header->setSectionResizeMode(SourceColumn, m_addressOnly ? QHeaderView::Fixed : QHeaderView::Stretch);
    if (m_addressOnly) {
        const int width = first->format == AppProtocol::FrameFormat::Text ? 92 : qMax(68, 36 + 21 * first->addressSize);
        m_valueTable->setColumnWidth(SourceColumn, width);
    }

    m_channels.clear();
    m_channelIndexes.clear();
    m_valueTable->setRowCount(0);
    m_plot->clearSeries();
    m_plot->setSeriesVisible(0, false);
    m_allocatedSeries = 0;
    m_limited = false;
    clearData();
    for (const auto &item : m_templates) {
        if (isSelected(item) && !hasAddress(item)) {
            if (item.format == AppProtocol::FrameFormat::Text) {
                for (const auto &field : item.textFields) {
                    channelFor(item.name, {}, field.name);
                }
            } else {
                for (const auto &field : item.payloadFields) {
                    channelFor(item.name, {}, field.name);
                }
            }
        }
    }
    updateValues();
}

void ProtocolAnalysisWindow::resetStream() { m_streamBuffers.clear(); }

void ProtocolAnalysisWindow::clearData()
{
    m_streamBuffers.clear();
    m_deviceTimeOrigins.clear();
    m_recordTimes.clear();
    m_plot->clear();
    m_startTime = {};
    m_lastX = 0;
    m_frameCount = 0;
    for (auto &channel : m_channels) {
        channel.value = std::numeric_limits<double>::quiet_NaN();
        channel.timestamp = {};
        channel.x = 0;
    }
    if (m_measurementOverlay) {
        m_measurementOverlay->clearCursors();
        m_measurementOverlay->clearEventMarkers();
        m_measurementOverlay->refresh();
    }
    updateValues();
}

int ProtocolAnalysisWindow::channelFor(const QString &templateName, const QString &address, const QString &fieldName)
{
    const QString key = channelKey(templateName, address, fieldName);
    const auto existing = m_channelIndexes.constFind(key);
    if (existing != m_channelIndexes.cend()) {
        return existing.value();
    }
    if (m_channels.size() >= MaximumRows) {
        m_limited = true;
        return -1;
    }
    const int row = m_channels.size();
    const QString source = address.isEmpty() ? templateName : address + QStringLiteral(" · ") + templateName;
    Channel channel;
    channel.key = key;
    channel.templateName = templateName;
    channel.address = address;
    channel.fieldName = fieldName;
    channel.label = source + QStringLiteral(" / ") + fieldName;
    channel.value = std::numeric_limits<double>::quiet_NaN();
    m_channels.append(channel);
    m_channelIndexes.insert(key, row);
    {
        const QSignalBlocker blocker(m_valueTable);
        m_valueTable->insertRow(row);
        for (int column = 0; column < m_valueTable->columnCount(); ++column) {
            m_valueTable->setItem(row, column, new QTableWidgetItem);
        }
        auto *check = m_valueTable->item(row, CurveColumn);
        check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        check->setCheckState(m_curveKeys.contains(key) ? Qt::Checked : Qt::Unchecked);
        m_valueTable->item(row, SourceColumn)->setText(m_addressOnly ? address : source);
        m_valueTable->item(row, SourceColumn)->setToolTip(source);
        m_valueTable->item(row, FieldColumn)->setText(fieldName);
        m_valueTable->item(row, FieldColumn)->setToolTip(fieldName);
        QFont numberFont = AppFontPreferences::inputMonospaceFont();
        numberFont.setPixelSize(13);
        for (int column : {ReadingColumn, UpdatedColumn}) {
            m_valueTable->item(row, column)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            m_valueTable->item(row, column)->setFont(numberFont);
        }
    }
    if (m_curveKeys.contains(key)) {
        setCurveVisible(row, true);
    }
    return row;
}

void ProtocolAnalysisWindow::setCurveVisible(int row, bool visible)
{
    auto &channel = m_channels[row];
    const QSignalBlocker blocker(m_valueTable);
    int checked = 0;
    for (int index = 0; index < m_valueTable->rowCount(); ++index) {
        checked += m_valueTable->item(index, CurveColumn)->checkState() == Qt::Checked;
    }
    if (visible && checked > AppPlot::MaximumChannels) {
        m_valueTable->item(row, CurveColumn)->setCheckState(Qt::Unchecked);
        m_limited = true;
        updateStatus();
        return;
    }
    if (visible && channel.series < 0) {
        channel.series = m_allocatedSeries++;
        if (channel.series >= m_plot->seriesCount()) {
            m_plot->addSeries(channel.label);
        } else {
            m_plot->setSeriesName(channel.series, channel.label);
        }
        if (channel.timestamp.isValid()) {
            m_plot->appendPoint(channel.series, channel.x, channel.value);
        }
        QPixmap swatch(10, 10);
        swatch.fill(m_plot->seriesColor(channel.series));
        m_valueTable->item(row, FieldColumn)->setIcon(QIcon(swatch));
    }
    if (channel.series >= 0) {
        m_plot->setSeriesVisible(channel.series, visible);
    }
    if (visible) {
        m_curveKeys.insert(channel.key);
    } else {
        m_curveKeys.remove(channel.key);
    }
    AppSettings settings;
    settings.setValue(QLatin1String(CurveKeysKey), m_curveKeys.values());
    syncMeasurementSeries();
    updateStatus();
}

void ProtocolAnalysisWindow::appendRecord(const QDateTime &timestamp, const QByteArray &bytes, bool stream,
                                          qint64 recordId)
{
    if (!isCapturing() || bytes.isEmpty()) {
        return;
    }
    for (const auto &item : m_templates) {
        if (!m_selectedTemplates.contains(item.name) || !AppProtocol::payloadConfigurationError(item).isEmpty()) {
            continue;
        }
        for (const auto &frame : AppProtocol::takeFrames(m_streamBuffers[item.name], bytes, item, stream)) {
            appendFrame(timestamp, frame.bytes, item, frame.parsed, recordId);
        }
    }
    if (!isMinimized() && !m_valueTimer->isActive()) {
        m_valueTimer->start();
    }
}

void ProtocolAnalysisWindow::appendFrame(const QDateTime &timestamp, const QByteArray &frame,
                                         const AppProtocol::ProtocolTemplate &item,
                                         const AppProtocol::ParseResult &parsed, qint64 recordId)
{
    QString address;
    AppPlot::PlotSample values;
    QStringList names;
    if (item.format == AppProtocol::FrameFormat::Text) {
        address = AppProtocol::extractTextAddress(frame, item);
        if (item.textAddressColumn >= 0 && address.isEmpty()) {
            return;
        }
        values = AppProtocol::extractTextFieldSamples(item, parsed.payload);
        if (item.textFields.isEmpty()) {
            for (const auto &value : values) {
                names.append(value.name);
            }
        } else {
            for (const auto &field : item.textFields) {
                names.append(field.name);
            }
        }
    } else {
        if (item.addressSize > 0 && item.addressOffset > frame.size() - item.addressSize) {
            return;
        }
        address = item.addressSize > 0 ? bytesToHex(frame.mid(item.addressOffset, item.addressSize)) : QString();
        const auto samples = AppPlot::extractSamples(AppProtocol::payloadParserConfig(item), {}, frame, parsed.payload);
        values = samples.isEmpty() ? AppPlot::PlotSample() : samples.first();
        if (item.payloadFields.isEmpty()) {
            for (const auto &value : values) {
                names.append(value.name);
            }
        } else {
            for (const auto &field : item.payloadFields) {
                names.append(field.name);
            }
        }
    }

    double frameX = 0.0;
    bool usedDeviceTime = false;
    const QString tsField = item.timestampField.trimmed();
    if (!tsField.isEmpty()) {
        const auto tsIt = std::find_if(values.cbegin(), values.cend(), [&tsField](const AppPlot::PlotValue &v) {
            return v.name.compare(tsField, Qt::CaseInsensitive) == 0 && std::isfinite(v.value);
        });
        if (tsIt != values.cend()) {
            const double deviceTs = tsIt->value;
            const double unitSec = (std::isfinite(item.timestampUnitSeconds) && item.timestampUnitSeconds > 0.0)
                                       ? item.timestampUnitSeconds
                                       : 0.001;
            auto &origin = m_deviceTimeOrigins[item.name];
            if (!origin.initialized || deviceTs < origin.lastRaw) {
                origin.baseline = deviceTs;
                origin.initialized = true;
            }
            origin.lastRaw = deviceTs;
            frameX = (deviceTs - origin.baseline) * unitSec;
            usedDeviceTime = true;
        }
    }
    if (!usedDeviceTime) {
        if (!m_startTime.isValid()) {
            m_startTime = timestamp;
        }
        frameX = qMax(m_lastX, m_startTime.msecsTo(timestamp) / 1000.0);
    }
    m_lastX = frameX;
    ++m_frameCount;
    if (recordId >= 0) {
        m_recordTimes.append(RecordTimeEntry{frameX, recordId});
        constexpr int MaximumRecordTimes = 12000;
        if (m_recordTimes.size() > MaximumRecordTimes) {
            m_recordTimes.remove(0, m_recordTimes.size() - MaximumRecordTimes);
        }
    }
    // Clear absent fields in shorter frames instead of leaving an older value
    // looking like a measurement from this frame.
    for (const auto &name : names) {
        const int row = channelFor(item.name, address, name);
        if (row < 0) {
            continue;
        }
        auto &channel = m_channels[row];
        const auto value =
            std::find_if(values.cbegin(), values.cend(), [&name](const auto &v) { return v.name == name; });
        channel.value = value == values.cend() ? std::numeric_limits<double>::quiet_NaN() : value->value;
        channel.timestamp = timestamp;
        channel.x = frameX;
        if (channel.series >= 0) {
            m_plot->appendPoint(channel.series, channel.x, channel.value);
        }
    }
}

qint64 ProtocolAnalysisWindow::nearestRecordIdForX(double dataX) const
{
    if (m_recordTimes.isEmpty() || !std::isfinite(dataX)) {
        return -1;
    }
    qint64 bestId = -1;
    double bestDist = std::numeric_limits<double>::max();
    for (const RecordTimeEntry &entry : m_recordTimes) {
        if (entry.recordId < 0 || !std::isfinite(entry.x)) {
            continue;
        }
        const double dist = std::abs(entry.x - dataX);
        if (dist < bestDist) {
            bestDist = dist;
            bestId = entry.recordId;
        }
    }
    return bestId;
}

void ProtocolAnalysisWindow::updateValues()
{
    const QSignalBlocker blocker(m_valueTable);
    const QString updatedLabel = AppI18n::text("更新时间");
    for (int row = 0; row < m_channels.size(); ++row) {
        const auto &channel = m_channels.at(row);
        const bool hasValue = std::isfinite(channel.value);
        const bool hasTime = channel.timestamp.isValid();
        const auto time = hasTime ? channel.timestamp.toString(QStringLiteral("HH:mm:ss.zzz")) : QStringLiteral("—");
        auto *reading = m_valueTable->item(row, ReadingColumn);
        reading->setText(hasValue ? QString::number(channel.value, 'g', 12) : QStringLiteral("—"));
        reading->setToolTip(
            hasTime ? QStringLiteral("%1\n%2 %3")
                          .arg(hasValue ? QString::number(channel.value, 'g', 16) : reading->text(), updatedLabel, time)
                    : QString());
        m_valueTable->item(row, UpdatedColumn)->setText(time);
    }
    updateStatus();
}

void ProtocolAnalysisWindow::updateStatus()
{
    QString state = !m_enabledCheck->isChecked() ? AppI18n::text("协议模板未启用")
                    : m_paused                   ? AppI18n::text("已暂停")
                                                 : AppI18n::text("实时");
    QString text =
        AppI18n::text("%1 · %2 帧 · %3 个数据字段 · 横轴为秒").arg(state).arg(m_frameCount).arg(m_channels.size());
    if (m_limited) {
        text += QStringLiteral(" · ") +
                AppI18n::text("最多显示 %1 个字段，同时绘制 %2 条曲线").arg(MaximumRows).arg(AppPlot::MaximumChannels);
    }
    m_status->setText(text);

    const bool plotting = m_plot->sampleCount() > 0 &&
                          std::any_of(m_channels.cbegin(), m_channels.cend(),
                                      [this](const Channel &channel) { return m_curveKeys.contains(channel.key); });
    if (plotting) {
        m_plotStack->setCurrentWidget(m_plot);
        return;
    }
    const bool templateSelected = std::any_of(m_templates.cbegin(), m_templates.cend(), [this](const auto &item) {
        return m_selectedTemplates.contains(item.name);
    });
    if (!m_enabledCheck->isChecked()) {
        m_plotHint->setText(AppI18n::text("启用协议解析以接收数据"));
    } else if (m_paused) {
        m_plotHint->setText(AppI18n::text("点击“继续”恢复采集"));
    } else if (!templateSelected) {
        m_plotHint->setText(AppI18n::text("在数据面板中勾选要解析的模板"));
    } else if (m_frameCount == 0 || m_channels.isEmpty()) {
        m_plotHint->setText(AppI18n::text("等待接收所选协议的数据"));
    } else {
        m_plotHint->setText(AppI18n::text("在数据面板中勾选要绘制的字段"));
    }
    m_plotStack->setCurrentWidget(m_plotHint->parentWidget());
}

void ProtocolAnalysisWindow::syncMeasurementSeries()
{
    if (!m_measurementOverlay) {
        return;
    }
    const int row = m_valueTable ? m_valueTable->currentRow() : -1;
    if (row >= 0 && row < m_channels.size() && m_channels.at(row).series >= 0) {
        m_measurementOverlay->setActiveSeriesIndex(m_channels.at(row).series);
    } else {
        m_measurementOverlay->setActiveSeriesIndex(-1);
    }
}

void ProtocolAnalysisWindow::writeCsv(QTextStream &out) const
{
    out << QChar(0xFEFF);

    QVector<int> plottedChannels;
    QVector<QVector<QPointF>> seriesPoints;
    if (m_plot) {
        for (int index = 0; index < m_channels.size(); ++index) {
            const Channel &channel = m_channels.at(index);
            if (channel.series < 0) {
                continue;
            }
            const QVector<QPointF> pts = m_plot->points(channel.series);
            if (pts.isEmpty()) {
                continue;
            }
            plottedChannels.append(index);
            seriesPoints.append(pts);
        }
    }

    if (!plottedChannels.isEmpty()) {
        out << "time_s";
        for (int channelIndex : plottedChannels) {
            out << ',' << csvEscape(m_channels.at(channelIndex).label);
        }
        out << '\n';

        QMap<double, QVector<QVector<double>>> rowsByTime;
        const int columnCount = plottedChannels.size();
        for (int col = 0; col < columnCount; ++col) {
            for (const QPointF &pt : seriesPoints.at(col)) {
                if (!std::isfinite(pt.x())) {
                    continue;
                }
                auto &columns = rowsByTime[pt.x()];
                if (columns.size() < columnCount) {
                    columns.resize(columnCount);
                }
                columns[col].append(pt.y());
            }
        }

        for (auto it = rowsByTime.cbegin(); it != rowsByTime.cend(); ++it) {
            const auto &columns = it.value();
            qsizetype rowCount = 0;
            for (const auto &values : columns) {
                rowCount = qMax(rowCount, values.size());
            }
            for (qsizetype row = 0; row < rowCount; ++row) {
                out << QString::number(it.key(), 'g', 16);
                for (int col = 0; col < columnCount; ++col) {
                    out << ',';
                    if (col < columns.size() && row < columns.at(col).size()) {
                        const double value = columns.at(col).at(row);
                        if (std::isfinite(value)) {
                            out << QString::number(value, 'g', 16);
                        }
                    }
                }
                out << '\n';
            }
        }
        return;
    }

    out << "template,address,field,value,time_s,timestamp\n";
    for (const Channel &channel : m_channels) {
        out << csvEscape(channel.templateName) << ',' << csvEscape(channel.address) << ','
            << csvEscape(channel.fieldName) << ',';
        if (std::isfinite(channel.value)) {
            out << QString::number(channel.value, 'g', 16);
        }
        out << ',';
        if (channel.timestamp.isValid()) {
            out << QString::number(channel.x, 'g', 16) << ','
                << csvEscape(channel.timestamp.toString(Qt::ISODateWithMs));
        } else {
            out << ',';
        }
        out << '\n';
    }
}

void ProtocolAnalysisWindow::exportCsv()
{
    if (m_frameCount == 0 && (!m_plot || m_plot->sampleCount() == 0)) {
        FluentQt::InfoBar::warning(AppI18n::text("暂无解析数据"), AppI18n::text("当前还没有可导出的协议数据"),
                                   Qt::Horizontal, true, 2200, FluentQt::InfoBarPosition::TopRight, this);
        return;
    }

    AppSettings settings;
    const QString initialFolder =
        settings.value(QStringLiteral("protocolAnalysis/exportFolder"), QDir::homePath()).toString();
    const QString initialName =
        QDir(initialFolder)
            .filePath(QStringLiteral("protocol_analysis_%1.csv")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    const QString path = QFileDialog::getSaveFileName(this, AppI18n::text("导出协议数据 CSV"), initialName,
                                                      AppI18n::text("CSV 文件 (*.csv)"));
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        FluentQt::InfoBar::error(AppI18n::text("导出失败"), file.errorString(), Qt::Horizontal, true, 3500,
                                 FluentQt::InfoBarPosition::TopRight, this);
        return;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    writeCsv(out);
    out.flush();
    if (file.error() != QFile::NoError) {
        FluentQt::InfoBar::error(AppI18n::text("导出失败"), file.errorString(), Qt::Horizontal, true, 3500,
                                 FluentQt::InfoBarPosition::TopRight, this);
        return;
    }

    settings.setValue(QStringLiteral("protocolAnalysis/exportFolder"), QFileInfo(path).absolutePath());
    FluentQt::InfoBar::success(AppI18n::text("导出完成"), path, Qt::Horizontal, true, 2200,
                               FluentQt::InfoBarPosition::TopRight, this);
}

bool ProtocolAnalysisWindow::savePlotImage(const QString &path) const
{
    if (!m_plot || path.isEmpty()) {
        return false;
    }
    return m_plot->grab().save(path, "PNG");
}

void ProtocolAnalysisWindow::addTriggerMarker(const QString &label, qint64 recordId)
{
    if (!m_measurementOverlay) {
        return;
    }
    const qint64 resolvedId = recordId >= 0 ? recordId : (m_recordTimes.isEmpty() ? -1 : m_recordTimes.last().recordId);
    m_measurementOverlay->addEventMarker(m_lastX, label, QColor(), resolvedId);
}

void ProtocolAnalysisWindow::exportImage()
{
    if (!m_plot || m_plot->sampleCount() == 0) {
        FluentQt::InfoBar::warning(AppI18n::text("暂无波形数据"), AppI18n::text("当前还没有可导出的波形图像"),
                                   Qt::Horizontal, true, 2200, FluentQt::InfoBarPosition::TopRight, this);
        return;
    }

    AppSettings settings;
    const QString initialFolder =
        settings.value(QStringLiteral("protocolAnalysis/exportFolder"), QDir::homePath()).toString();
    const QString initialName =
        QDir(initialFolder)
            .filePath(QStringLiteral("protocol_analysis_%1.png")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    QString path = QFileDialog::getSaveFileName(this, AppI18n::text("导出波形图像"), initialName,
                                                AppI18n::text("PNG 图像 (*.png)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".png");
    }

    if (!savePlotImage(path)) {
        FluentQt::InfoBar::error(AppI18n::text("导出失败"), AppI18n::text("保存图像失败"), Qt::Horizontal, true, 3500,
                                 FluentQt::InfoBarPosition::TopRight, this);
        return;
    }

    settings.setValue(QStringLiteral("protocolAnalysis/exportFolder"), QFileInfo(path).absolutePath());
    FluentQt::InfoBar::success(AppI18n::text("导出完成"), path, Qt::Horizontal, true, 2200,
                               FluentQt::InfoBarPosition::TopRight, this);
}

QVector<ProtocolAnalysisWindow::DecodedValueSnapshot> ProtocolAnalysisWindow::latestValues() const
{
    QVector<DecodedValueSnapshot> result;
    result.reserve(m_channels.size());
    for (const Channel &channel : m_channels) {
        DecodedValueSnapshot snapshot;
        snapshot.templateName = channel.templateName;
        snapshot.address = channel.address;
        snapshot.fieldName = channel.fieldName;
        snapshot.value = channel.value;
        snapshot.timestamp = channel.timestamp;
        result.append(snapshot);
    }
    return result;
}

qint64 ProtocolAnalysisWindow::validFrameCount() const { return m_frameCount; }

PlotMeasurementOverlay *ProtocolAnalysisWindow::measurementOverlay() const { return m_measurementOverlay; }
