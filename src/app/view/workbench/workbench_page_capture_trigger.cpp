#include "app/core/app_i18n.h"
#include "app/view/data_table_window.h"
#include "app/view/muted_text.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/workbench/workbench_page_internal.h"

#include <cmath>

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

namespace {

QWidget *createFormRowWidget(QWidget *parent, const QString &labelText, QWidget *control, QWidget *extra = nullptr)
{
    auto *rowWidget = new QWidget(parent);
    auto *row = new QHBoxLayout(rowWidget);
    // Keep 1px top and 2px bottom margin so Fluent LineEdit's styled bottom
    // border is never clipped inside a toggleable row container.
    row->setContentsMargins(0, 1, 0, 2);
    row->setSpacing(8);

    auto *label = new BodyLabel(labelText, rowWidget);
    setFixedControlWidth(label, FormLabelWidth);
    row->addWidget(label, 0, Qt::AlignVCenter);

    control->setMinimumWidth(0);
    control->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    row->addWidget(control, 1, Qt::AlignVCenter);

    if (extra) {
        row->addWidget(extra, 0, Qt::AlignVCenter);
    }
    return rowWidget;
}

QWidget *createFormRowWidget(QWidget *parent, const QString &labelText, QLayout *controls)
{
    auto *rowWidget = new QWidget(parent);
    auto *row = new QHBoxLayout(rowWidget);
    row->setContentsMargins(0, 1, 0, 2);
    row->setSpacing(8);

    auto *label = new BodyLabel(labelText, rowWidget);
    setFixedControlWidth(label, FormLabelWidth);
    row->addWidget(label, 0, Qt::AlignVCenter);
    row->addLayout(controls, 1);
    return rowWidget;
}

QString formatReplayOffsetSeconds(qint64 offsetMs)
{
    const double seconds = static_cast<double>(qMax<qint64>(0, offsetMs)) / 1000.0;
    return QStringLiteral("%1s").arg(seconds, 0, 'f', 2);
}

QString triggerModeDisplayLabel(AppTrigger::Mode mode)
{
    switch (mode) {
    case AppTrigger::Mode::ProtocolError:
        return AppI18n::text("协议校验/解析错误");
    case AppTrigger::Mode::TextContains:
        return AppI18n::text("文本包含");
    case AppTrigger::Mode::RegexMatch:
        return AppI18n::text("正则匹配");
    case AppTrigger::Mode::HexContains:
        return AppI18n::text("HEX 包含");
    case AppTrigger::Mode::FieldOutOfRange:
        return AppI18n::text("协议字段越限");
    case AppTrigger::Mode::IdleTimeout:
        return AppI18n::text("接收超时断流");
    }
    return AppI18n::text("协议校验/解析错误");
}

} // namespace

QWidget *WorkbenchPage::createTriggerSection()
{
    auto *section = new ExpandSettingCard(FluentIcon::Flag, AppI18n::text("异常触发快照"), QString(), this);
    auto *root = cardBody(section);

    m_triggerModeCombo = new ComboBox(section);
    m_triggerModeCombo->setObjectName(QStringLiteral("triggerModeCombo"));
    makeCompactControl(m_triggerModeCombo);
    m_triggerModeCombo->addItem(AppI18n::text("协议校验/解析错误"), QIcon(), QStringLiteral("protocol_error"));
    m_triggerModeCombo->addItem(AppI18n::text("文本包含"), QIcon(), QStringLiteral("text"));
    m_triggerModeCombo->addItem(AppI18n::text("正则匹配"), QIcon(), QStringLiteral("regex"));
    m_triggerModeCombo->addItem(AppI18n::text("HEX 包含"), QIcon(), QStringLiteral("hex"));
    m_triggerModeCombo->addItem(AppI18n::text("协议字段越限"), QIcon(), QStringLiteral("field_range"));
    m_triggerModeCombo->addItem(AppI18n::text("接收超时断流"), QIcon(), QStringLiteral("timeout"));
    addFormRow(root, AppI18n::text("条件"), m_triggerModeCombo);

    m_triggerPatternEdit = new LineEdit(section);
    m_triggerPatternEdit->setObjectName(QStringLiteral("triggerPatternEdit"));
    m_triggerPatternEdit->setPlaceholderText(AppI18n::text("输入触发匹配内容"));
    makeCompactControl(m_triggerPatternEdit);
    m_triggerPatternRow = createFormRowWidget(section, AppI18n::text("模式"), m_triggerPatternEdit);
    root->addWidget(m_triggerPatternRow);

    m_triggerFieldEdit = new LineEdit(section);
    m_triggerFieldEdit->setObjectName(QStringLiteral("triggerFieldEdit"));
    m_triggerFieldEdit->setPlaceholderText(AppI18n::text("字段名"));
    makeCompactControl(m_triggerFieldEdit);
    m_triggerFieldRow = createFormRowWidget(section, AppI18n::text("字段"), m_triggerFieldEdit);
    root->addWidget(m_triggerFieldRow);

    auto *rangeLayout = new QHBoxLayout;
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    rangeLayout->setSpacing(6);
    m_triggerMinEdit = new LineEdit(section);
    m_triggerMinEdit->setObjectName(QStringLiteral("triggerMinEdit"));
    m_triggerMinEdit->setPlaceholderText(AppI18n::text("下限"));
    makeCompactControl(m_triggerMinEdit);
    m_triggerMaxEdit = new LineEdit(section);
    m_triggerMaxEdit->setObjectName(QStringLiteral("triggerMaxEdit"));
    m_triggerMaxEdit->setPlaceholderText(AppI18n::text("上限"));
    makeCompactControl(m_triggerMaxEdit);
    rangeLayout->addWidget(m_triggerMinEdit, 1);
    rangeLayout->addWidget(m_triggerMaxEdit, 1);
    m_triggerRangeRow = createFormRowWidget(section, AppI18n::text("阈值"), rangeLayout);
    root->addWidget(m_triggerRangeRow);

    m_triggerIdleTimeoutEdit = createNumberEdit(section, 3000, 100, 600000);
    m_triggerIdleTimeoutEdit->setObjectName(QStringLiteral("triggerIdleTimeoutEdit"));
    m_triggerTimeoutRow = createFormRowWidget(section, AppI18n::text("超时"), m_triggerIdleTimeoutEdit,
                                              unitLabel(QStringLiteral("ms"), section));
    root->addWidget(m_triggerTimeoutRow);

    auto *windowLayout = new QHBoxLayout;
    windowLayout->setContentsMargins(0, 0, 0, 0);
    windowLayout->setSpacing(6);
    m_triggerPreWindowEdit = createNumberEdit(section, 3000, 0, 600000);
    m_triggerPreWindowEdit->setObjectName(QStringLiteral("triggerPreWindowEdit"));
    m_triggerPostWindowEdit = createNumberEdit(section, 2000, 0, 600000);
    m_triggerPostWindowEdit->setObjectName(QStringLiteral("triggerPostWindowEdit"));
    const auto windowPartLabel = [section](const QString &text) {
        auto *label = new CaptionLabel(text, section);
        AppUi::setMutedTextColor(label);
        label->setFixedHeight(CompactControlHeight);
        label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        return label;
    };
    windowLayout->addWidget(windowPartLabel(AppI18n::text("前")));
    windowLayout->addWidget(m_triggerPreWindowEdit, 1);
    windowLayout->addWidget(windowPartLabel(AppI18n::text("后")));
    windowLayout->addWidget(m_triggerPostWindowEdit, 1);
    windowLayout->addWidget(unitLabel(QStringLiteral("ms"), section, 24));
    addFormRow(root, AppI18n::text("前后窗口"), windowLayout);

    root->addWidget(createCheckRow({AppI18n::text("命中冻结"), AppI18n::text("保存快照")},
                                   {&m_triggerAutoFreezeCheck, &m_triggerAutoSaveCheck}, section));
    root->addWidget(createCheckRow({AppI18n::text("单次触发")}, {&m_triggerSingleShotCheck}, section));
    m_triggerAutoFreezeCheck->setChecked(true);
    m_triggerAutoSaveCheck->setChecked(true);
    m_triggerSingleShotCheck->setChecked(true);

    m_triggerArmButton = new PrimaryPushButton(icon(FluentIcon::Flag), AppI18n::text("布防触发"), section);
    m_triggerArmButton->setObjectName(QStringLiteral("triggerArmButton"));
    m_triggerArmButton->setFixedHeight(CompactControlHeight);
    m_triggerArmButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    root->addWidget(m_triggerArmButton);

    auto *secondaryRow = new QHBoxLayout;
    secondaryRow->setSpacing(8);
    m_triggerLocateButton = new PushButton(icon(FluentIcon::Search), AppI18n::text("定位触发帧"), section);
    m_triggerLocateButton->setObjectName(QStringLiteral("triggerLocateButton"));
    m_triggerLocateButton->setFixedHeight(CompactControlHeight);
    setButtonRowControlPolicy(m_triggerLocateButton);
    m_triggerReplayButton = new PushButton(icon(FluentIcon::Play), AppI18n::text("回放快照"), section);
    m_triggerReplayButton->setObjectName(QStringLiteral("triggerReplayButton"));
    m_triggerReplayButton->setFixedHeight(CompactControlHeight);
    setButtonRowControlPolicy(m_triggerReplayButton);
    secondaryRow->addWidget(m_triggerLocateButton);
    secondaryRow->addWidget(m_triggerReplayButton);
    root->addLayout(secondaryRow);

    m_triggerStatusLabel = new CaptionLabel(AppI18n::text("未布防"), section);
    m_triggerStatusLabel->setObjectName(QStringLiteral("triggerStatusLabel"));
    AppUi::setMutedTextColor(m_triggerStatusLabel);
    m_triggerStatusLabel->setWordWrap(true);
    root->addWidget(m_triggerStatusLabel);

    connect(m_triggerModeCombo, &ComboBox::currentIndexChanged, this, [this](int) { updateTriggerUi(); });
    connect(m_triggerArmButton, &PrimaryPushButton::clicked, this, [this]() {
        if (m_triggerArmed || m_triggerPostPending) {
            disarmAnomalyTrigger();
        } else {
            armAnomalyTrigger(currentTriggerConfigFromUi());
        }
    });
    connect(m_triggerLocateButton, &PushButton::clicked, this, &WorkbenchPage::locateLastTriggerRecord);
    connect(m_triggerReplayButton, &PushButton::clicked, this, &WorkbenchPage::replayLastTriggerSnapshot);

    updateTriggerUi();
    updateTriggerStatusUi();
    makeCollapsibleCard(section, QStringLiteral("anomalyTrigger"), false);
    return section;
}

QWidget *WorkbenchPage::createSessionCaptureSection()
{
    auto *section = new ExpandSettingCard(FluentIcon::SaveAs, AppI18n::text("会话录制 (.fsacap)"), QString(), this);
    auto *root = cardBody(section);

    m_captureRecordButton = new PrimaryPushButton(icon(FluentIcon::Video), AppI18n::text("开始录制"), section);
    m_captureRecordButton->setObjectName(QStringLiteral("captureRecordButton"));
    m_captureRecordButton->setFixedHeight(CompactControlHeight);
    m_captureRecordButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    root->addWidget(m_captureRecordButton);

    auto *actionRow = new QHBoxLayout;
    actionRow->setSpacing(8);
    m_captureExportButton = new PushButton(icon(FluentIcon::SaveAs), AppI18n::text("导出当前会话"), section);
    m_captureExportButton->setObjectName(QStringLiteral("captureExportButton"));
    m_captureExportButton->setFixedHeight(CompactControlHeight);
    setButtonRowControlPolicy(m_captureExportButton);
    m_captureOpenButton = new PushButton(icon(FluentIcon::Folder), AppI18n::text("加载录包回放…"), section);
    m_captureOpenButton->setObjectName(QStringLiteral("captureOpenButton"));
    m_captureOpenButton->setFixedHeight(CompactControlHeight);
    setButtonRowControlPolicy(m_captureOpenButton);
    actionRow->addWidget(m_captureExportButton);
    actionRow->addWidget(m_captureOpenButton);
    root->addLayout(actionRow);

    m_captureStatusLabel = new CaptionLabel(AppI18n::text("未录制"), section);
    m_captureStatusLabel->setObjectName(QStringLiteral("captureStatusLabel"));
    AppUi::setMutedTextColor(m_captureStatusLabel);
    m_captureStatusLabel->setWordWrap(true);
    root->addWidget(m_captureStatusLabel);

    connect(m_captureRecordButton, &PrimaryPushButton::clicked, this, [this]() {
        if (m_sessionCaptureWriter.isOpen()) {
            stopSessionCapture();
        } else {
            startSessionCapture();
        }
    });
    connect(m_captureExportButton, &PushButton::clicked, this, &WorkbenchPage::exportCurrentSessionCapture);
    connect(m_captureOpenButton, &PushButton::clicked, this, &WorkbenchPage::browseAndLoadCaptureFile);

    updateSessionCaptureUi();
    makeCollapsibleCard(section, QStringLiteral("sessionCapture"), false);
    return section;
}

void WorkbenchPage::setupCaptureAndTriggerRuntime()
{
    m_triggerPostTimer.setSingleShot(true);
    connect(&m_triggerPostTimer, &QTimer::timeout, this, &WorkbenchPage::finalizeTriggerCapture);

    m_triggerIdleTimer.setSingleShot(true);
    connect(&m_triggerIdleTimer, &QTimer::timeout, this, &WorkbenchPage::handleTriggerIdleTimeout);

    m_replayTimer.setSingleShot(true);
    connect(&m_replayTimer, &QTimer::timeout, this, [this]() {
        if (!m_replayLoaded || !m_replayPlaying) {
            return;
        }
        {
            const QScopedValueRollback<bool> replayGuard(m_replayingCapture, true);
            bool fedRecord = false;
            while (m_replayEntryCursor < m_replayDoc.entries.size() && !fedRecord) {
                const AppCapture::CaptureEntry &entry = m_replayDoc.entries.at(m_replayEntryCursor++);
                feedReplayEntry(entry);
                if (entry.kind == AppCapture::EntryKind::Record) {
                    fedRecord = true;
                }
            }
        }
        flushPendingLines();
        updateCounters();
        flushDataTableWindow();
        updateReplayUi();
        if (m_replayEntryCursor >= m_replayDoc.entries.size()) {
            pauseReplay();
        } else {
            scheduleNextReplayTick();
        }
    });

    connect(&m_sessionCaptureWriter, &AsyncFileWriter::writeFailed, this, [this](const QString &error) {
        stopSessionCapture();
        showError(AppI18n::text("会话录制失败"), error.isEmpty() ? AppI18n::text("写入不完整") : error);
    });

    connect(&m_serial, &SerialController::opened, this, [this](const QString &portName) {
        recordCaptureLifecycleEvent(QStringLiteral("connected"), portName);
        if (m_triggerArmed && m_triggerConfig.mode == AppTrigger::Mode::IdleTimeout && !m_triggerPostPending) {
            m_triggerIdleTimer.start(qMax(10, m_triggerConfig.idleTimeoutMs));
        }
    });
    connect(&m_serial, &SerialController::closed, this, [this]() {
        recordCaptureLifecycleEvent(QStringLiteral("disconnected"), m_lastConfig.portName);
        m_triggerIdleTimer.stop();
    });

    if (m_protocolEnabledCheck) {
        connect(m_protocolEnabledCheck, &CheckBox::toggled, this, [this](bool) {
            if (m_replayLoaded && m_replayRecordCursor > 0) {
                reparseLoadedCapture();
            }
        });
    }
}

void WorkbenchPage::updateTriggerUi()
{
    if (!m_triggerModeCombo) {
        return;
    }

    static const AppTrigger::Mode modes[] = {AppTrigger::Mode::ProtocolError,   AppTrigger::Mode::TextContains,
                                             AppTrigger::Mode::RegexMatch,      AppTrigger::Mode::HexContains,
                                             AppTrigger::Mode::FieldOutOfRange, AppTrigger::Mode::IdleTimeout};
    for (int i = 0; i < 6 && i < m_triggerModeCombo->count(); ++i) {
        m_triggerModeCombo->setItemText(i, triggerModeDisplayLabel(modes[i]));
    }

    const AppTrigger::Mode mode = AppTrigger::modeFromKey(m_triggerModeCombo->currentData().toString());
    const bool showPattern = mode == AppTrigger::Mode::TextContains || mode == AppTrigger::Mode::RegexMatch ||
                             mode == AppTrigger::Mode::HexContains;
    const bool showField = mode == AppTrigger::Mode::FieldOutOfRange;
    const bool showTimeout = mode == AppTrigger::Mode::IdleTimeout;

    if (m_triggerPatternRow) {
        m_triggerPatternRow->setVisible(showPattern);
    }
    if (m_triggerPatternEdit) {
        if (mode == AppTrigger::Mode::HexContains) {
            m_triggerPatternEdit->setPlaceholderText(AppI18n::text("HEX 字节，如 AA 55 FF"));
        } else if (mode == AppTrigger::Mode::RegexMatch) {
            m_triggerPatternEdit->setPlaceholderText(AppI18n::text("正则表达式，如 ERR|FAULT"));
        } else {
            m_triggerPatternEdit->setPlaceholderText(AppI18n::text("触发文本关键字"));
        }
    }
    if (m_triggerFieldRow) {
        m_triggerFieldRow->setVisible(showField);
    }
    if (m_triggerRangeRow) {
        m_triggerRangeRow->setVisible(showField);
    }
    if (m_triggerTimeoutRow) {
        m_triggerTimeoutRow->setVisible(showTimeout);
    }

    const bool editable = !m_triggerArmed && !m_triggerPostPending;
    m_triggerModeCombo->setEnabled(editable);
    if (m_triggerPatternEdit) {
        m_triggerPatternEdit->setEnabled(editable);
    }
    if (m_triggerFieldEdit) {
        m_triggerFieldEdit->setEnabled(editable);
    }
    if (m_triggerMinEdit) {
        m_triggerMinEdit->setEnabled(editable);
    }
    if (m_triggerMaxEdit) {
        m_triggerMaxEdit->setEnabled(editable);
    }
    if (m_triggerIdleTimeoutEdit) {
        m_triggerIdleTimeoutEdit->setEnabled(editable);
    }
    if (m_triggerPreWindowEdit) {
        m_triggerPreWindowEdit->setEnabled(editable);
    }
    if (m_triggerPostWindowEdit) {
        m_triggerPostWindowEdit->setEnabled(editable);
    }
    if (m_triggerAutoFreezeCheck) {
        m_triggerAutoFreezeCheck->setEnabled(editable);
    }
    if (m_triggerAutoSaveCheck) {
        m_triggerAutoSaveCheck->setEnabled(editable);
    }
    if (m_triggerSingleShotCheck) {
        m_triggerSingleShotCheck->setEnabled(editable);
    }
    if (m_triggerArmButton) {
        const bool active = m_triggerArmed || m_triggerPostPending;
        m_triggerArmButton->setIcon(icon(active ? FluentIcon::Cancel : FluentIcon::Flag));
        m_triggerArmButton->setText(active ? AppI18n::text("停止布防") : AppI18n::text("布防触发"));
    }

    const bool hasEvent = !m_triggerEvents.isEmpty();
    const bool canLocate = hasEvent && m_triggerEvents.last().recordId >= m_firstRecordIndex &&
                           m_triggerEvents.last().recordId < m_firstRecordIndex + m_records.size();
    const bool canReplay = hasEvent && !m_triggerEvents.last().snapshotPath.isEmpty() &&
                           QFileInfo::exists(m_triggerEvents.last().snapshotPath);
    if (m_triggerLocateButton) {
        m_triggerLocateButton->setEnabled(canLocate);
        m_triggerLocateButton->setText(AppI18n::text("定位触发帧"));
    }
    if (m_triggerReplayButton) {
        m_triggerReplayButton->setEnabled(canReplay);
        m_triggerReplayButton->setText(AppI18n::text("回放快照"));
    }
}

void WorkbenchPage::updateTriggerStatusUi()
{
    if (!m_triggerStatusLabel) {
        return;
    }

    if (m_triggerPostPending) {
        m_triggerStatusLabel->setText(AppI18n::text("已命中：%1 · 正在采集后窗 (%2 ms)…")
                                          .arg(m_pendingTriggerReason)
                                          .arg(m_triggerConfig.postWindowMs));
        return;
    }
    if (m_triggerArmed) {
        const QString modeText = triggerModeDisplayLabel(m_triggerConfig.mode);
        if (m_triggerEvents.isEmpty()) {
            m_triggerStatusLabel->setText(AppI18n::text("已布防：%1").arg(modeText));
        } else {
            m_triggerStatusLabel->setText(
                AppI18n::text("已布防：%1 · 累计命中 %2 次").arg(modeText).arg(m_triggerEvents.size()));
        }
        return;
    }
    if (!m_triggerEvents.isEmpty()) {
        const AppTrigger::TriggerEvent &last = m_triggerEvents.last();
        const QString snapName = last.snapshotPath.isEmpty() ? QString() : QFileInfo(last.snapshotPath).fileName();
        if (!snapName.isEmpty()) {
            m_triggerStatusLabel->setText(AppI18n::text("上次命中：%1 · %2 帧 · %3")
                                              .arg(last.reason)
                                              .arg(last.capturedRecordCount)
                                              .arg(snapName));
            m_triggerStatusLabel->setToolTip(last.snapshotPath);
        } else {
            m_triggerStatusLabel->setText(
                AppI18n::text("上次命中：%1 · %2 帧").arg(last.reason).arg(last.capturedRecordCount));
            m_triggerStatusLabel->setToolTip(QString());
        }
        return;
    }
    m_triggerStatusLabel->setText(AppI18n::text("未布防"));
    m_triggerStatusLabel->setToolTip(QString());
}

AppTrigger::Config WorkbenchPage::currentTriggerConfigFromUi() const
{
    AppTrigger::Config config;
    config.mode = m_triggerModeCombo ? AppTrigger::modeFromKey(m_triggerModeCombo->currentData().toString())
                                     : AppTrigger::Mode::ProtocolError;
    config.pattern = m_triggerPatternEdit ? m_triggerPatternEdit->text() : QString();
    config.caseSensitive = m_triggerConfig.caseSensitive;
    config.fieldName = m_triggerFieldEdit ? m_triggerFieldEdit->text().trimmed() : QString();
    if (m_triggerMinEdit) {
        const QString text = m_triggerMinEdit->text().trimmed();
        if (!text.isEmpty()) {
            bool ok = false;
            const double value = text.toDouble(&ok);
            if (ok && std::isfinite(value)) {
                config.minValue = value;
            }
        }
    }
    if (m_triggerMaxEdit) {
        const QString text = m_triggerMaxEdit->text().trimmed();
        if (!text.isEmpty()) {
            bool ok = false;
            const double value = text.toDouble(&ok);
            if (ok && std::isfinite(value)) {
                config.maxValue = value;
            }
        }
    }
    config.idleTimeoutMs = numberEditValue(m_triggerIdleTimeoutEdit, 3000, 100, 600000);
    config.preWindowMs = numberEditValue(m_triggerPreWindowEdit, 3000, 0, 600000);
    config.postWindowMs = numberEditValue(m_triggerPostWindowEdit, 2000, 0, 600000);
    config.singleShot = !m_triggerSingleShotCheck || m_triggerSingleShotCheck->isChecked();
    config.autoFreeze = !m_triggerAutoFreezeCheck || m_triggerAutoFreezeCheck->isChecked();
    config.autoSaveSnapshot = !m_triggerAutoSaveCheck || m_triggerAutoSaveCheck->isChecked();
    return config;
}

void WorkbenchPage::applyTriggerConfigToUi(const AppTrigger::Config &config)
{
    if (m_triggerModeCombo) {
        const QSignalBlocker blocker(m_triggerModeCombo);
        const int idx = m_triggerModeCombo->findData(AppTrigger::modeKey(config.mode));
        if (idx >= 0) {
            m_triggerModeCombo->setCurrentIndex(idx);
        }
    }
    if (m_triggerPatternEdit) {
        m_triggerPatternEdit->setText(config.pattern);
    }
    if (m_triggerFieldEdit) {
        m_triggerFieldEdit->setText(config.fieldName);
    }
    if (m_triggerMinEdit) {
        m_triggerMinEdit->setText(config.minValue.has_value() ? QString::number(*config.minValue) : QString());
    }
    if (m_triggerMaxEdit) {
        m_triggerMaxEdit->setText(config.maxValue.has_value() ? QString::number(*config.maxValue) : QString());
    }
    setNumberEditValue(m_triggerIdleTimeoutEdit, config.idleTimeoutMs, 100, 600000);
    setNumberEditValue(m_triggerPreWindowEdit, config.preWindowMs, 0, 600000);
    setNumberEditValue(m_triggerPostWindowEdit, config.postWindowMs, 0, 600000);
    if (m_triggerSingleShotCheck) {
        m_triggerSingleShotCheck->setChecked(config.singleShot);
    }
    if (m_triggerAutoFreezeCheck) {
        m_triggerAutoFreezeCheck->setChecked(config.autoFreeze);
    }
    if (m_triggerAutoSaveCheck) {
        m_triggerAutoSaveCheck->setChecked(config.autoSaveSnapshot);
    }
}

bool WorkbenchPage::armAnomalyTrigger(const AppTrigger::Config &config, QString *error)
{
    if (error) {
        error->clear();
    }
    const bool protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked() &&
                                 m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0;
    QString validationError;
    if (!AppTrigger::validateConfig(config, protocolEnabled, &validationError)) {
        if (error) {
            *error = validationError;
        } else {
            showWarning(AppI18n::text("无法布防触发"), validationError);
        }
        return false;
    }

    m_triggerPostTimer.stop();
    m_triggerPostPending = false;
    m_triggerConfig = config;
    m_triggerArmed = true;
    applyTriggerConfigToUi(config);

    if (config.mode == AppTrigger::Mode::IdleTimeout && m_serial.isOpen()) {
        m_triggerIdleTimer.start(qMax(10, config.idleTimeoutMs));
    } else {
        m_triggerIdleTimer.stop();
    }

    updateTriggerUi();
    updateTriggerStatusUi();
    return true;
}

void WorkbenchPage::disarmAnomalyTrigger()
{
    m_triggerArmed = false;
    m_triggerPostPending = false;
    m_triggerPostTimer.stop();
    m_triggerIdleTimer.stop();
    updateTriggerUi();
    updateTriggerStatusUi();
}

void WorkbenchPage::evaluateTriggerOnRecord(qint64 recordId, const SessionRecord &record)
{
    if (!m_triggerArmed || m_triggerPostPending) {
        return;
    }

    if (m_triggerConfig.mode == AppTrigger::Mode::IdleTimeout) {
        m_triggerIdleTimer.start(qMax(10, m_triggerConfig.idleTimeoutMs));
        return;
    }

    const bool protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked() &&
                                 m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0;
    AppProtocol::ProtocolTemplate activeTemplate;
    const AppProtocol::ProtocolTemplate *tplPtr = nullptr;
    if (protocolEnabled) {
        activeTemplate = selectedProtocolTemplate();
        tplPtr = &activeTemplate;
    }

    const AppTrigger::MatchResult match =
        AppTrigger::evaluateRecord(m_triggerConfig, record.bytes, record.displayText, tplPtr);
    if (!match.matched) {
        return;
    }

    const QString reason = match.reason.isEmpty() ? triggerModeDisplayLabel(m_triggerConfig.mode) : match.reason;
    onTriggerMatched(recordId, record.timestamp, reason);
}

void WorkbenchPage::handleTriggerIdleTimeout()
{
    if (!m_triggerArmed || m_triggerPostPending || m_triggerConfig.mode != AppTrigger::Mode::IdleTimeout) {
        return;
    }
    const qint64 lastRecordId = m_records.isEmpty() ? -1 : (m_firstRecordIndex + m_records.size() - 1);
    onTriggerMatched(lastRecordId, QDateTime::currentDateTime(),
                     AppI18n::text("接收超时 %1 ms").arg(m_triggerConfig.idleTimeoutMs));
}

void WorkbenchPage::onTriggerMatched(qint64 recordId, const QDateTime &timestamp, const QString &reason)
{
    m_triggerPostPending = true;
    m_triggerIdleTimer.stop();
    m_pendingTriggerTimestamp = timestamp.isValid() ? timestamp : QDateTime::currentDateTime();
    m_pendingTriggerRecordId = recordId;
    m_pendingTriggerReason = reason;

    const QString markerLabel = QStringLiteral("⚡ ") + reason;
    for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
        if (plotWindow) {
            plotWindow->addTriggerMarker(markerLabel, m_pendingTriggerRecordId);
        }
    }
    if (m_protocolAnalysisWindow) {
        m_protocolAnalysisWindow->addTriggerMarker(markerLabel, m_pendingTriggerRecordId);
    }

    recordCaptureTriggerEvent(reason, m_pendingTriggerTimestamp);
    updateTriggerUi();
    updateTriggerStatusUi();

    if (m_triggerConfig.postWindowMs > 0) {
        m_triggerPostTimer.start(m_triggerConfig.postWindowMs);
    } else {
        finalizeTriggerCapture();
    }
}

void WorkbenchPage::finalizeTriggerCapture()
{
    if (!m_triggerPostPending) {
        return;
    }
    m_triggerPostPending = false;
    m_triggerPostTimer.stop();

    const QDateTime windowStart = m_pendingTriggerTimestamp.addMSecs(-qMax(0, m_triggerConfig.preWindowMs));
    const QDateTime windowEnd = m_pendingTriggerTimestamp.addMSecs(qMax(0, m_triggerConfig.postWindowMs));

    QVector<int> selectedIndices;
    selectedIndices.reserve(m_records.size());
    for (int i = 0; i < m_records.size(); ++i) {
        const qint64 recId = m_firstRecordIndex + i;
        const QDateTime &ts = m_records.at(i).timestamp;
        if ((ts >= windowStart && ts <= windowEnd) ||
            (m_pendingTriggerRecordId >= 0 && recId == m_pendingTriggerRecordId)) {
            selectedIndices.append(i);
        }
    }

    const QDateTime baseTime =
        !selectedIndices.isEmpty() ? m_records.at(selectedIndices.first()).timestamp : m_pendingTriggerTimestamp;

    QVector<AppCapture::CaptureEntry> entries;
    entries.reserve(selectedIndices.size() + 1);
    bool insertedTriggerEvent = false;
    const auto makeTriggerEventEntry = [this, &baseTime]() {
        AppCapture::CaptureEntry ev;
        ev.kind = AppCapture::EntryKind::Event;
        ev.timestamp = m_pendingTriggerTimestamp;
        ev.offsetMs = qMax<qint64>(0, baseTime.msecsTo(m_pendingTriggerTimestamp));
        ev.eventType = QStringLiteral("trigger");
        ev.detail = m_pendingTriggerReason;
        return ev;
    };

    for (int idx : selectedIndices) {
        const SessionRecord &rec = m_records.at(idx);
        const qint64 recId = m_firstRecordIndex + idx;
        if (!insertedTriggerEvent && rec.timestamp > m_pendingTriggerTimestamp) {
            entries.append(makeTriggerEventEntry());
            insertedTriggerEvent = true;
        }
        entries.append(recordToCaptureEntry(rec, baseTime));
        if (!insertedTriggerEvent && m_pendingTriggerRecordId >= 0 && recId == m_pendingTriggerRecordId) {
            entries.append(makeTriggerEventEntry());
            insertedTriggerEvent = true;
        }
    }
    if (!insertedTriggerEvent) {
        entries.append(makeTriggerEventEntry());
    }

    QString snapshotPath;
    if (m_triggerConfig.autoSaveSnapshot) {
        const QString dirPath =
            !m_triggerSnapshotDir.trimmed().isEmpty()
                ? m_triggerSnapshotDir.trimmed()
                : AppSettings().value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
        QDir dir(dirPath);
        if (dir.exists() || dir.mkpath(QStringLiteral("."))) {
            const QString stamp = m_pendingTriggerTimestamp.toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
            const QString modeSlug = safeFileNamePart(AppTrigger::modeKey(m_triggerConfig.mode));
            QString candidate = dir.filePath(QStringLiteral("trigger_snapshot_%1_%2.fsacap").arg(stamp, modeSlug));
            for (int suffix = 2; QFileInfo::exists(candidate); ++suffix) {
                candidate =
                    dir.filePath(QStringLiteral("trigger_snapshot_%1_%2_%3.fsacap").arg(stamp, modeSlug).arg(suffix));
            }
            AppCapture::CaptureHeader header = buildCaptureHeader();
            header.createdAt = baseTime;
            QString saveError;
            if (AppCapture::saveToFile(candidate, header, entries, &saveError)) {
                snapshotPath = candidate;
            } else {
                showError(AppI18n::text("触发快照保存失败"), saveError);
            }
        }
    }

    if (m_triggerConfig.autoFreeze) {
        if (m_pauseCheck && !m_pauseCheck->isChecked()) {
            m_pauseCheck->setChecked(true);
        }
        if (m_dataTableWindow) {
            m_dataTableWindow->setPaused(true);
        }
        for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
            if (plotWindow) {
                plotWindow->setPaused(true);
            }
        }
        if (m_protocolAnalysisWindow) {
            m_protocolAnalysisWindow->setPaused(true);
        }
    }

    AppTrigger::TriggerEvent event;
    event.eventId = m_nextTriggerEventId++;
    event.timestamp = m_pendingTriggerTimestamp;
    event.recordId = m_pendingTriggerRecordId;
    event.mode = m_triggerConfig.mode;
    event.reason = m_pendingTriggerReason;
    event.snapshotPath = snapshotPath;
    event.capturedRecordCount = selectedIndices.size();
    m_triggerEvents.append(event);

    if (m_triggerConfig.singleShot) {
        m_triggerArmed = false;
        m_triggerIdleTimer.stop();
    } else if (m_triggerArmed && m_triggerConfig.mode == AppTrigger::Mode::IdleTimeout && m_serial.isOpen()) {
        m_triggerIdleTimer.start(qMax(10, m_triggerConfig.idleTimeoutMs));
    }

    updateTriggerUi();
    updateTriggerStatusUi();
    showWarning(AppI18n::text("触发异常捕获"),
                snapshotPath.isEmpty()
                    ? m_pendingTriggerReason
                    : AppI18n::text("%1 · 快照：%2").arg(m_pendingTriggerReason, QFileInfo(snapshotPath).fileName()));
}

void WorkbenchPage::locateLastTriggerRecord()
{
    if (m_triggerEvents.isEmpty()) {
        return;
    }
    const qint64 recordId = m_triggerEvents.last().recordId;
    if (recordId >= 0) {
        locateRecordInTerminal(recordId);
    }
}

void WorkbenchPage::replayLastTriggerSnapshot()
{
    if (m_triggerEvents.isEmpty()) {
        return;
    }
    const QString path = m_triggerEvents.last().snapshotPath;
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        showWarning(AppI18n::text("快照不可用"), AppI18n::text("未找到已保存的触发快照文件"));
        return;
    }
    loadCaptureFile(path, nullptr, true);
}

AppCapture::CaptureHeader WorkbenchPage::buildCaptureHeader() const
{
    AppCapture::CaptureHeader header;
    header.version = 1;
    header.createdAt = QDateTime::currentDateTime();
    header.sessionAlias = !m_customAlias.isEmpty() ? m_customAlias : objectName();
    header.serialConfig = currentSerialConfig();
    header.protocolEnabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();
    if (m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0) {
        header.protocolTemplateName = m_protocolTemplateCombo->currentText();
    }
    return header;
}

AppCapture::CaptureEntry WorkbenchPage::recordToCaptureEntry(const SessionRecord &record,
                                                             const QDateTime &baseTime) const
{
    AppCapture::CaptureEntry entry;
    entry.kind = AppCapture::EntryKind::Record;
    entry.timestamp = record.timestamp;
    entry.offsetMs =
        baseTime.isValid() && record.timestamp.isValid() ? qMax<qint64>(0, baseTime.msecsTo(record.timestamp)) : 0;
    entry.direction = record.direction == RecordDirection::Tx ? QStringLiteral("tx") : QStringLiteral("rx");
    entry.source = record.sourceLabel;
    entry.stream = record.receivedAsStream;
    entry.bytes = record.bytes;
    return entry;
}

void WorkbenchPage::startSessionCapture()
{
    if (m_sessionCaptureWriter.isOpen()) {
        return;
    }

    AppSettings settings;
    const QString folderPath = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    QDir folder(folderPath);
    if (!folder.exists() && !folder.mkpath(QStringLiteral("."))) {
        showError(AppI18n::text("会话录制失败"), AppI18n::text("无法创建目录：%1").arg(folderPath));
        return;
    }

    QString portName = m_serial.isOpen() ? m_serial.portName() : currentSerialConfig().portName;
    if (portName.isEmpty()) {
        portName = QStringLiteral("session");
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QString stamp = now.toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
    QString path =
        folder.filePath(QStringLiteral("session_capture_%1_%2.fsacap").arg(safeFileNamePart(portName), stamp));
    for (int suffix = 2; QFileInfo::exists(path); ++suffix) {
        path = folder.filePath(
            QStringLiteral("session_capture_%1_%2_%3.fsacap").arg(safeFileNamePart(portName), stamp).arg(suffix));
    }

    QString error;
    if (!m_sessionCaptureWriter.open(path, QIODevice::WriteOnly | QIODevice::Truncate, &error)) {
        showError(AppI18n::text("会话录制失败"), error);
        return;
    }

    m_sessionCaptureStartTime = now;
    m_sessionCaptureFilePath = path;
    m_sessionCaptureRecordCount = 0;

    AppCapture::CaptureHeader header = buildCaptureHeader();
    header.createdAt = now;
    m_sessionCaptureWriter.append(AppCapture::serializeHeaderLine(header));
    updateSessionCaptureUi();
    showSuccess(AppI18n::text("开始会话录制"), QFileInfo(path).fileName());
}

void WorkbenchPage::stopSessionCapture()
{
    if (!m_sessionCaptureWriter.isOpen()) {
        return;
    }
    m_sessionCaptureWriter.flushAndClose();
    updateSessionCaptureUi();
}

void WorkbenchPage::recordCaptureLifecycleEvent(const QString &eventType, const QString &detail)
{
    if (!m_sessionCaptureWriter.isOpen()) {
        return;
    }
    const QDateTime now = QDateTime::currentDateTime();
    AppCapture::CaptureEntry entry;
    entry.kind = AppCapture::EntryKind::Event;
    entry.timestamp = now;
    entry.offsetMs = m_sessionCaptureStartTime.isValid() ? qMax<qint64>(0, m_sessionCaptureStartTime.msecsTo(now)) : 0;
    entry.eventType = eventType;
    entry.detail = detail;
    m_sessionCaptureWriter.append(AppCapture::serializeEntryLine(entry));
}

void WorkbenchPage::recordCaptureTriggerEvent(const QString &detail, const QDateTime &timestamp)
{
    if (!m_sessionCaptureWriter.isOpen()) {
        return;
    }
    const QDateTime ts = timestamp.isValid() ? timestamp : QDateTime::currentDateTime();
    AppCapture::CaptureEntry entry;
    entry.kind = AppCapture::EntryKind::Event;
    entry.timestamp = ts;
    entry.offsetMs = m_sessionCaptureStartTime.isValid() ? qMax<qint64>(0, m_sessionCaptureStartTime.msecsTo(ts)) : 0;
    entry.eventType = QStringLiteral("trigger");
    entry.detail = detail;
    m_sessionCaptureWriter.append(AppCapture::serializeEntryLine(entry));
}

bool WorkbenchPage::saveCurrentSessionCaptureToPath(const QString &path, int *recordCountOut, qint64 *bytesWrittenOut,
                                                    QString *error) const
{
    if (error) {
        error->clear();
    }
    const QString cleanedPath = path.trimmed();
    if (cleanedPath.isEmpty()) {
        if (error) {
            *error = QStringLiteral("Capture path is required");
        }
        return false;
    }

    QFileInfo info(cleanedPath);
    QDir parentDir = info.dir();
    if (!parentDir.exists() && !parentDir.mkpath(QStringLiteral("."))) {
        if (error) {
            *error = QStringLiteral("Failed to create directory: %1").arg(parentDir.absolutePath());
        }
        return false;
    }

    AppCapture::CaptureHeader header = buildCaptureHeader();
    const QDateTime baseTime = !m_records.isEmpty() ? m_records.first().timestamp : header.createdAt;
    header.createdAt = baseTime;

    QVector<AppCapture::CaptureEntry> entries;
    entries.reserve(m_records.size() + m_triggerEvents.size());
    for (const SessionRecord &rec : m_records) {
        entries.append(recordToCaptureEntry(rec, baseTime));
    }
    for (const AppTrigger::TriggerEvent &ev : m_triggerEvents) {
        if (ev.timestamp.isValid() && (m_records.isEmpty() || ev.timestamp >= baseTime)) {
            AppCapture::CaptureEntry eventEntry;
            eventEntry.kind = AppCapture::EntryKind::Event;
            eventEntry.timestamp = ev.timestamp;
            eventEntry.offsetMs = qMax<qint64>(0, baseTime.msecsTo(ev.timestamp));
            eventEntry.eventType = QStringLiteral("trigger");
            eventEntry.detail = ev.reason;
            entries.append(eventEntry);
        }
    }

    if (!AppCapture::saveToFile(cleanedPath, header, entries, error)) {
        return false;
    }
    if (recordCountOut) {
        *recordCountOut = m_records.size();
    }
    if (bytesWrittenOut) {
        *bytesWrittenOut = QFileInfo(cleanedPath).size();
    }
    return true;
}

void WorkbenchPage::exportCurrentSessionCapture()
{
    if (m_records.isEmpty()) {
        showWarning(AppI18n::text("没有可导出的记录"), AppI18n::text("当前会话还没有收发数据"));
        return;
    }

    AppSettings settings;
    const QString initialFolder = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    const QString suggested =
        QDir(initialFolder)
            .filePath(QStringLiteral("serial_session_%1.fsacap")
                          .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    QString path = QFileDialog::getSaveFileName(window(), AppI18n::text("导出会话录包"), suggested,
                                                AppI18n::text("Fluent 会话录包 (*.fsacap)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QStringLiteral(".fsacap"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".fsacap");
    }
    settings.setValue(QStringLiteral("export/folder"), QFileInfo(path).absolutePath());

    QString error;
    if (!saveCurrentSessionCaptureToPath(path, nullptr, nullptr, &error)) {
        showError(AppI18n::text("导出失败"), error);
        return;
    }
    showSuccess(AppI18n::text("导出完成"), path);
}

void WorkbenchPage::browseAndLoadCaptureFile()
{
    AppSettings settings;
    const QString initialFolder = settings.value(QStringLiteral("export/folder"), defaultExportFolder()).toString();
    const QString path = QFileDialog::getOpenFileName(window(), AppI18n::text("加载会话录包"), initialFolder,
                                                      AppI18n::text("Fluent 会话录包 (*.fsacap);;所有文件 (*)"));
    if (path.isEmpty()) {
        return;
    }
    settings.setValue(QStringLiteral("export/folder"), QFileInfo(path).absolutePath());
    loadCaptureFile(path, nullptr, false);
}

void WorkbenchPage::clearSessionForReplay()
{
    const qint64 nextId = m_firstRecordIndex + m_records.size();
    m_records.clear();
    m_retainedRecordBytes = 0;
    m_firstRecordIndex = nextId;
    m_terminalStartRecord = 0;
    m_dataTableNextRecordIndex = nextId;
    if (m_pauseCheck && m_pauseCheck->isChecked()) {
        m_pauseCheck->setChecked(false);
    }
    clearTerminal();
    resetCounters();
    resetProtocolStreams();
    for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
        if (plotWindow) {
            plotWindow->clearData();
        }
    }
    if (m_protocolAnalysisWindow) {
        m_protocolAnalysisWindow->clearData();
    }
    if (m_dataTableWindow) {
        refreshDataTableWindow();
    }
}

bool WorkbenchPage::loadCaptureFile(const QString &path, QString *error, bool instantReplay)
{
    if (error) {
        error->clear();
    }
    AppCapture::CaptureDocument doc;
    QString loadError;
    if (!AppCapture::loadFromFile(path, &doc, &loadError)) {
        if (error) {
            *error = loadError;
        } else {
            showError(AppI18n::text("加载录包失败"), loadError);
        }
        return false;
    }

    if (m_serial.isOpen()) {
        controlDisconnect();
    }
    pauseReplay();

    m_replayDoc = doc;
    m_replayFilePath = path;
    m_replayLoaded = true;
    m_replayRecordEntryIndices.clear();
    for (int i = 0; i < m_replayDoc.entries.size(); ++i) {
        if (m_replayDoc.entries.at(i).kind == AppCapture::EntryKind::Record) {
            m_replayRecordEntryIndices.append(i);
        }
    }
    m_replayEntryCursor = 0;
    m_replayRecordCursor = 0;

    if (m_replayDoc.header.protocolEnabled && !m_replayDoc.header.protocolTemplateName.trimmed().isEmpty()) {
        for (int i = 0; i < m_protocolTemplates.size(); ++i) {
            if (m_protocolTemplates.at(i).name.compare(m_replayDoc.header.protocolTemplateName.trimmed(),
                                                       Qt::CaseInsensitive) == 0) {
                if (m_protocolTemplateCombo) {
                    const QSignalBlocker blocker(m_protocolTemplateCombo);
                    m_protocolTemplateCombo->setCurrentIndex(i);
                }
                applyProtocolTemplate(i);
                if (m_protocolEnabledCheck) {
                    const QSignalBlocker blocker(m_protocolEnabledCheck);
                    m_protocolEnabledCheck->setChecked(true);
                }
                updateProtocolTemplateActionState();
                break;
            }
        }
    }

    clearSessionForReplay();

    if (m_replayBar) {
        m_replayBar->setVisible(true);
    }
    if (m_replaySlider) {
        const QSignalBlocker blocker(m_replaySlider);
        m_replaySlider->setRange(0, m_replayRecordEntryIndices.size());
        m_replaySlider->setValue(0);
    }

    if (instantReplay) {
        seekReplay(m_replayRecordEntryIndices.size());
    } else {
        updateReplayUi();
    }
    return true;
}

void WorkbenchPage::feedReplayEntry(const AppCapture::CaptureEntry &entry)
{
    if (entry.kind == AppCapture::EntryKind::Event) {
        if (entry.eventType == QStringLiteral("trigger")) {
            const qint64 latestRecordId = m_records.isEmpty() ? -1 : (m_firstRecordIndex + m_records.size() - 1);
            const QString label =
                QStringLiteral("⚡ ") + (entry.detail.isEmpty() ? AppI18n::text("触发") : entry.detail);
            for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
                if (plotWindow) {
                    plotWindow->addTriggerMarker(label, latestRecordId);
                }
            }
            if (m_protocolAnalysisWindow) {
                m_protocolAnalysisWindow->addTriggerMarker(label, latestRecordId);
            }
        }
        return;
    }

    const RecordDirection direction = entry.direction.compare(QStringLiteral("tx"), Qt::CaseInsensitive) == 0
                                          ? RecordDirection::Tx
                                          : RecordDirection::Rx;
    appendRecord(direction, entry.bytes, true, entry.source, entry.stream, entry.timestamp);
    ++m_replayRecordCursor;
}

void WorkbenchPage::startReplay()
{
    if (!m_replayLoaded) {
        return;
    }
    const int totalRecords = m_replayRecordEntryIndices.size();
    if (totalRecords == 0 && m_replayDoc.entries.isEmpty()) {
        return;
    }
    if (m_replayEntryCursor >= m_replayDoc.entries.size()) {
        seekReplay(0);
    }
    const double speed = m_replaySpeedCombo ? m_replaySpeedCombo->currentData().toDouble() : 1.0;
    if (speed <= 0.0) {
        seekReplay(totalRecords);
        return;
    }

    m_replayPlaying = true;
    updateReplayUi();
    scheduleNextReplayTick();
}

void WorkbenchPage::pauseReplay()
{
    m_replayTimer.stop();
    if (m_replayPlaying) {
        m_replayPlaying = false;
        updateReplayUi();
    }
}

void WorkbenchPage::stepReplay()
{
    if (!m_replayLoaded) {
        return;
    }
    pauseReplay();
    if (m_replayEntryCursor >= m_replayDoc.entries.size()) {
        return;
    }

    {
        const QScopedValueRollback<bool> replayGuard(m_replayingCapture, true);
        bool fedRecord = false;
        while (m_replayEntryCursor < m_replayDoc.entries.size() && !fedRecord) {
            const AppCapture::CaptureEntry &entry = m_replayDoc.entries.at(m_replayEntryCursor++);
            feedReplayEntry(entry);
            if (entry.kind == AppCapture::EntryKind::Record) {
                fedRecord = true;
            }
        }
    }
    flushPendingLines();
    updateCounters();
    flushDataTableWindow();
    updateReplayUi();
}

void WorkbenchPage::seekReplay(int targetRecords)
{
    if (!m_replayLoaded) {
        return;
    }
    const int totalRecords = m_replayRecordEntryIndices.size();
    const int clamped = qBound(0, targetRecords, totalRecords);

    pauseReplay();
    clearSessionForReplay();
    m_replayEntryCursor = 0;
    m_replayRecordCursor = 0;

    int targetEntryEnd = 0;
    if (clamped == 0) {
        targetEntryEnd = 0;
    } else if (clamped >= totalRecords) {
        targetEntryEnd = m_replayDoc.entries.size();
    } else {
        targetEntryEnd = m_replayRecordEntryIndices.at(clamped - 1) + 1;
        const qint64 anchorOffset = m_replayDoc.entries.at(targetEntryEnd - 1).offsetMs;
        while (targetEntryEnd < m_replayDoc.entries.size() &&
               m_replayDoc.entries.at(targetEntryEnd).kind == AppCapture::EntryKind::Event &&
               m_replayDoc.entries.at(targetEntryEnd).offsetMs <= anchorOffset) {
            ++targetEntryEnd;
        }
    }

    {
        const QScopedValueRollback<bool> replayGuard(m_replayingCapture, true);
        while (m_replayEntryCursor < targetEntryEnd) {
            feedReplayEntry(m_replayDoc.entries.at(m_replayEntryCursor++));
        }
    }
    flushPendingLines();
    updateCounters();
    refreshDataTableWindow();
    updateReplayUi();
}

void WorkbenchPage::reparseLoadedCapture()
{
    if (!m_replayLoaded) {
        return;
    }
    const int totalRecords = m_replayRecordEntryIndices.size();
    const int target = m_replayRecordCursor > 0 ? m_replayRecordCursor : totalRecords;
    seekReplay(target);
}

void WorkbenchPage::closeReplay()
{
    pauseReplay();
    m_replayLoaded = false;
    m_replayDoc = AppCapture::CaptureDocument();
    m_replayFilePath.clear();
    m_replayRecordEntryIndices.clear();
    m_replayEntryCursor = 0;
    m_replayRecordCursor = 0;
    if (m_replayBar) {
        m_replayBar->setVisible(false);
    }
    updateReplayUi();
}

void WorkbenchPage::scheduleNextReplayTick()
{
    if (!m_replayLoaded || !m_replayPlaying) {
        return;
    }
    if (m_replayEntryCursor >= m_replayDoc.entries.size()) {
        pauseReplay();
        return;
    }

    const double speed = m_replaySpeedCombo ? m_replaySpeedCombo->currentData().toDouble() : 1.0;
    if (speed <= 0.0) {
        seekReplay(m_replayRecordEntryIndices.size());
        return;
    }

    int delayMs = 1;
    if (m_replayEntryCursor > 0) {
        const qint64 deltaMs = qMax<qint64>(0, m_replayDoc.entries.at(m_replayEntryCursor).offsetMs -
                                                   m_replayDoc.entries.at(m_replayEntryCursor - 1).offsetMs);
        delayMs = qBound(1, static_cast<int>(qRound(static_cast<double>(deltaMs) / speed)), 30000);
    }
    m_replayTimer.start(delayMs);
}

void WorkbenchPage::updateReplayUi()
{
    if (!m_replayBar) {
        return;
    }

    const int totalRecords = m_replayRecordEntryIndices.size();
    if (m_replayFileLabel) {
        const QString fileName = QFileInfo(m_replayFilePath).fileName();
        const QString elided = m_replayFileLabel->fontMetrics().elidedText(fileName, Qt::ElideMiddle, 172);
        m_replayFileLabel->setText(elided);
        m_replayFileLabel->setToolTip(m_replayFilePath);
    }
    if (m_replayPlayButton) {
        m_replayPlayButton->setIcon(icon(m_replayPlaying ? FluentIcon::Pause : FluentIcon::Play));
        const QString tip = m_replayPlaying ? AppI18n::text("暂停回放") : AppI18n::text("开始回放");
        m_replayPlayButton->setAccessibleName(tip);
        m_replayPlayButton->setToolTip(tip);
        m_replayPlayButton->setEnabled(m_replayLoaded && totalRecords > 0);
    }
    if (m_replayStepButton) {
        m_replayStepButton->setText(AppI18n::text("单步"));
        m_replayStepButton->setEnabled(m_replayLoaded && m_replayEntryCursor < m_replayDoc.entries.size());
    }
    if (m_replayResetButton) {
        m_replayResetButton->setEnabled(m_replayLoaded && (m_replayRecordCursor > 0 || m_replayEntryCursor > 0));
    }
    if (m_replaySpeedCombo && m_replaySpeedCombo->count() > 5) {
        m_replaySpeedCombo->setItemText(5, AppI18n::text("瞬时"));
    }
    if (m_replayReparseButton) {
        m_replayReparseButton->setText(AppI18n::text("离线重解析"));
        m_replayReparseButton->setEnabled(m_replayLoaded && totalRecords > 0);
    }
    if (m_replaySlider) {
        const QSignalBlocker blocker(m_replaySlider);
        m_replaySlider->setRange(0, totalRecords);
        m_replaySlider->setValue(qBound(0, m_replayRecordCursor, totalRecords));
    }
    if (m_replayProgressLabel) {
        qint64 currentOffsetMs = 0;
        if (m_replayRecordCursor > 0 && m_replayRecordCursor <= totalRecords) {
            currentOffsetMs = m_replayDoc.entries.at(m_replayRecordEntryIndices.at(m_replayRecordCursor - 1)).offsetMs;
        }
        m_replayProgressLabel->setText(QStringLiteral("%1 / %2 · %3")
                                           .arg(m_replayRecordCursor)
                                           .arg(totalRecords)
                                           .arg(formatReplayOffsetSeconds(currentOffsetMs)));
    }
}

void WorkbenchPage::updateSessionCaptureUi()
{
    const bool recording = m_sessionCaptureWriter.isOpen();
    if (m_captureRecordButton) {
        m_captureRecordButton->setIcon(icon(recording ? FluentIcon::Pause : FluentIcon::Video));
        m_captureRecordButton->setText(recording ? AppI18n::text("停止录制") : AppI18n::text("开始录制"));
    }
    if (m_captureExportButton) {
        m_captureExportButton->setText(AppI18n::text("导出当前会话"));
    }
    if (m_captureOpenButton) {
        m_captureOpenButton->setText(AppI18n::text("加载录包回放…"));
    }
    if (m_captureStatusLabel) {
        if (recording) {
            const QString fileName = QFileInfo(m_sessionCaptureFilePath).fileName();
            m_captureStatusLabel->setText(
                AppI18n::text("录制中：%1 · %2 条").arg(fileName).arg(m_sessionCaptureRecordCount));
            m_captureStatusLabel->setToolTip(m_sessionCaptureFilePath);
        } else if (!m_sessionCaptureFilePath.isEmpty()) {
            const QString fileName = QFileInfo(m_sessionCaptureFilePath).fileName();
            m_captureStatusLabel->setText(
                AppI18n::text("已停止：%1 · %2 条").arg(fileName).arg(m_sessionCaptureRecordCount));
            m_captureStatusLabel->setToolTip(m_sessionCaptureFilePath);
        } else {
            m_captureStatusLabel->setText(AppI18n::text("未录制"));
            m_captureStatusLabel->setToolTip(QString());
        }
    }
}
