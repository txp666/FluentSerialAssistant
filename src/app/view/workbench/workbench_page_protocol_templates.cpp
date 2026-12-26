#include "app/view/data_table_window.h"
#include "app/view/protocol_analysis_window.h"
#include "app/view/protocol_payload_editor.h"
#include "app/view/protocol_template_window.h"
#include "app/view/quick_plot_window.h"
#include "app/view/workbench/workbench_page_internal.h"

#include <QtCore/QStringList>

using namespace FluentQt;
using namespace WorkbenchPagePrivate;

namespace {

constexpr const char *ProtocolTemplateSettingsKey = "protocolTemplate/templates";
constexpr const char *ProtocolTemplateExamplesSettingsKey = "protocolTemplate/exampleFrames";

QString protocolInputError(const LineEdit *nameEdit, const LineEdit *headerEdit, const LineEdit *trailerEdit,
                           const QList<QPair<QString, const LineEdit *>> &numberEdits)
{
    if (!nameEdit || nameEdit->text().trimmed().isEmpty()) {
        return AppI18n::text("模板名称为空");
    }
    if (headerEdit) {
        const HexParseResult header = parseHexPayload(headerEdit->text());
        if (!header.ok) {
            return AppI18n::text("帧头无效：%1，位置 %2").arg(header.errorMessage).arg(header.errorOffset + 1);
        }
    }
    if (trailerEdit) {
        const HexParseResult trailer = parseHexPayload(trailerEdit->text());
        if (!trailer.ok) {
            return AppI18n::text("帧尾无效：%1，位置 %2").arg(trailer.errorMessage).arg(trailer.errorOffset + 1);
        }
    }
    for (const auto &number : numberEdits) {
        bool ok = false;
        if (number.second) {
            number.second->text().trimmed().toInt(&ok);
        }
        if (!ok || !number.second->hasAcceptableInput()) {
            return AppI18n::text("%1需要输入有效的非负整数").arg(number.first);
        }
    }
    return {};
}

bool setComboCurrentData(ComboBox *combo, const QVariant &data)
{
    if (!combo) {
        return false;
    }
    const int index = combo->findData(data);
    if (index < 0) {
        return false;
    }
    combo->setCurrentIndex(index);
    return true;
}

QString uniqueProtocolTemplateName(const QList<AppProtocol::ProtocolTemplate> &templates, const QString &baseName)
{
    QString name = baseName.trimmed().isEmpty() ? AppI18n::text("示例模板") : baseName.trimmed();
    bool exists = false;
    for (const AppProtocol::ProtocolTemplate &item : templates) {
        if (item.name == name) {
            exists = true;
            break;
        }
    }
    if (!exists) {
        return name;
    }

    for (int suffix = 2; suffix < 10000; ++suffix) {
        const QString candidate = QStringLiteral("%1 %2").arg(name).arg(suffix);
        bool used = false;
        for (const AppProtocol::ProtocolTemplate &item : templates) {
            if (item.name == candidate) {
                used = true;
                break;
            }
        }
        if (!used) {
            return candidate;
        }
    }
    return name;
}

int intFromEdit(const LineEdit *edit, int fallback = 0)
{
    if (!edit) {
        return fallback;
    }

    bool ok = false;
    const int value = edit->text().trimmed().toInt(&ok);
    return ok ? qMax(0, value) : fallback;
}

void setEditValue(LineEdit *edit, int value)
{
    if (edit) {
        edit->setText(QString::number(qMax(0, value)));
    }
}

} // namespace

void WorkbenchPage::loadProtocolTemplates(bool restoreSavedSelection)
{
    const int previousIndex = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
    const bool hadSelection = previousIndex >= 0 && previousIndex < m_protocolTemplates.size();
    const AppProtocol::ProtocolTemplate previous =
        hadSelection ? m_protocolTemplates.at(previousIndex) : AppProtocol::ProtocolTemplate();
    const bool editorUnchanged = !restoreSavedSelection && hadSelection && currentProtocolTemplateFromUi() == previous;
    AppSettings settings;
    const QByteArray json = settings.value(QLatin1String(ProtocolTemplateSettingsKey)).toString().toUtf8();
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (!json.isEmpty() && parseError.error == QJsonParseError::NoError && document.isArray()) {
        m_protocolTemplates = AppProtocol::listFromJson(document.array());
    } else {
        m_protocolTemplates = AppProtocol::defaultTemplates();
    }

    if (!restoreSavedSelection) {
        // Another session saved the list. Keep this session's selection and
        // enabled state. The editor follows the saved template unless it holds
        // unsaved changes; a removed selection falls back to the first template.
        int selectedIndex = -1;
        for (int i = 0; hadSelection && i < m_protocolTemplates.size(); ++i) {
            if (m_protocolTemplates.at(i).name == previous.name) {
                selectedIndex = i;
                break;
            }
        }
        const bool applyToEditor =
            selectedIndex < 0 || (editorUnchanged && AppProtocol::toJson(m_protocolTemplates.at(selectedIndex)) !=
                                                         AppProtocol::toJson(previous));
        updateProtocolTemplateCombo(qMax(0, selectedIndex), applyToEditor);
        for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
            plotWindow->setProtocolTemplates(m_protocolTemplates);
        }
        if (m_protocolAnalysisWindow) {
            m_protocolAnalysisWindow->setProtocolTemplates(m_protocolTemplates);
        }
        if (m_dataTableWindow && m_dataTableWindow->isVisible()) {
            m_dataTableWindow->setProtocolTemplates(m_protocolTemplates, selectedProtocolTemplate().name,
                                                    m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked());
        }
        return;
    }

    const QString currentName = settings.value(QStringLiteral("protocolTemplate/current")).toString();
    int selectedIndex = -1;
    for (int i = 0; i < m_protocolTemplates.size(); ++i) {
        if (m_protocolTemplates.at(i).name == currentName) {
            selectedIndex = i;
            break;
        }
    }
    updateProtocolTemplateCombo(selectedIndex);
    if (m_protocolEnabledCheck) {
        const QSignalBlocker blocker(m_protocolEnabledCheck);
        m_protocolEnabledCheck->setChecked(settings.value(QStringLiteral("protocolTemplate/enabled"), false).toBool());
    }
    updateProtocolTemplateActionState();
}

void WorkbenchPage::saveProtocolTemplates() const
{
    AppSettings settings;
    const QJsonDocument document(AppProtocol::listToJson(m_protocolTemplates));
    settings.setValue(QLatin1String(ProtocolTemplateSettingsKey),
                      QString::fromUtf8(document.toJson(QJsonDocument::Compact)));
    if (m_protocolTemplateCombo && m_protocolTemplateCombo->currentIndex() >= 0) {
        settings.setValue(QStringLiteral("protocolTemplate/current"), m_protocolTemplateCombo->currentText());
    }
    if (m_protocolEnabledCheck) {
        settings.setValue(QStringLiteral("protocolTemplate/enabled"), m_protocolEnabledCheck->isChecked());
    }
    for (QuickPlotWindow *plotWindow : m_quickPlotWindows) {
        if (plotWindow) {
            plotWindow->setProtocolTemplates(m_protocolTemplates);
        }
    }
    if (m_protocolAnalysisWindow) {
        m_protocolAnalysisWindow->setProtocolTemplates(m_protocolTemplates);
    }
    if (m_dataTableWindow && m_dataTableWindow->isVisible()) {
        m_dataTableWindow->setProtocolTemplates(m_protocolTemplates, selectedProtocolTemplate().name,
                                                m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked());
    }
    publishSharedList(SharedList::ProtocolTemplates);
}

void WorkbenchPage::updateProtocolTemplateCombo(int selectedIndex, bool applyToEditor)
{
    if (!m_protocolTemplateCombo) {
        return;
    }
    if (m_protocolTemplates.isEmpty()) {
        m_protocolTemplates = AppProtocol::defaultTemplates();
    }

    const int previousIndex = m_protocolTemplateCombo->currentIndex();
    const int targetIndex =
        qBound(0, selectedIndex >= 0 ? selectedIndex : previousIndex, m_protocolTemplates.size() - 1);

    const QSignalBlocker blocker(m_protocolTemplateCombo);
    m_protocolTemplateCombo->clear();
    for (int i = 0; i < m_protocolTemplates.size(); ++i) {
        m_protocolTemplateCombo->addItem(m_protocolTemplates.at(i).name, QIcon(), i);
    }
    m_protocolTemplateCombo->setCurrentIndex(targetIndex);
    if (applyToEditor) {
        applyProtocolTemplate(targetIndex);
    } else {
        updateProtocolTemplateActionState();
    }
}

void WorkbenchPage::updateProtocolTemplateUi()
{
    applyProtocolTemplate(m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1);
}

void WorkbenchPage::updateProtocolTemplateActionState()
{
    const bool hasUi = m_protocolNameEdit && m_protocolHeaderEdit;
    const bool hasName = hasUi && !m_protocolNameEdit->text().trimmed().isEmpty();
    const bool enabled = m_protocolEnabledCheck && m_protocolEnabledCheck->isChecked();
    const int lengthSize = m_protocolLengthSizeCombo ? m_protocolLengthSizeCombo->currentData().toInt() : 0;
    const bool checksumEnabled =
        m_protocolChecksumAlgorithmCombo &&
        m_protocolChecksumAlgorithmCombo->currentData().toString() != AppProtocol::checksumNoneKey();

    if (m_protocolSaveButton) {
        m_protocolSaveButton->setEnabled(protocolTemplateInputError().isEmpty());
    }
    if (m_protocolDeleteButton) {
        const int selectedIndex = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
        const bool selectedTemplate =
            selectedIndex >= 0 && selectedIndex < m_protocolTemplates.size() && hasName &&
            m_protocolTemplates.at(selectedIndex).name == m_protocolNameEdit->text().trimmed();
        m_protocolDeleteButton->setEnabled(m_protocolTemplates.size() > 1 && selectedTemplate);
    }
    if (m_protocolLengthModeCombo) {
        m_protocolLengthModeCombo->setEnabled(lengthSize > 0);
    }
    if (m_protocolLengthByteOrderCombo) {
        m_protocolLengthByteOrderCombo->setEnabled(lengthSize > 1);
    }
    if (m_protocolChecksumByteOrderCombo) {
        m_protocolChecksumByteOrderCombo->setEnabled(checksumEnabled);
    }
    if (m_protocolChecksumStartEdit) {
        m_protocolChecksumStartEdit->setEnabled(checksumEnabled);
    }
    if (m_protocolStatusLabel && !m_updatingProtocolTemplateUi) {
        const AppProtocol::ProtocolTemplate item = selectedProtocolTemplate();
        if (!enabled) {
            setProtocolStatusText(AppI18n::text("协议模板未启用") + QStringLiteral(" · ") + item.name, true);
        } else if (item.format == AppProtocol::FrameFormat::Text) {
            setProtocolStatusText(QStringLiteral("%1 · %2").arg(item.name, AppI18n::text("文本帧")), true);
        } else {
            setProtocolStatusText(AppI18n::text("%1 · 帧头 %2 B · 命令 %3 B · %4")
                                      .arg(item.name)
                                      .arg(item.header.size())
                                      .arg(item.commandSize)
                                      .arg(AppProtocol::hasChecksum(item)
                                               ? AppChecksum::labelForAlgorithm(item.checksumAlgorithm)
                                               : AppI18n::text("无校验")),
                                  true);
        }
    }
    if (!m_updatingProtocolTemplateUi) {
        updateProtocolTemplatePreview();
    }
}

void WorkbenchPage::showProtocolTemplateWindow()
{
    if (!m_protocolTemplateWindow) {
        return;
    }
    updateProtocolTemplatePreview();
    m_protocolTemplateWindow->showNormal();
    m_protocolTemplateWindow->raise();
    m_protocolTemplateWindow->activateWindow();
}

void WorkbenchPage::showProtocolAnalysisWindow()
{
    if (!m_protocolAnalysisWindow) {
        m_protocolAnalysisWindow = new ProtocolAnalysisWindow(this);
        connect(m_protocolAnalysisWindow, &ProtocolAnalysisWindow::parsingEnabledChanged, m_protocolEnabledCheck,
                &CheckBox::setChecked);
        connect(m_protocolAnalysisWindow, &ProtocolAnalysisWindow::editTemplateRequested, this,
                &WorkbenchPage::editProtocolTemplate);
        connect(m_protocolAnalysisWindow, &ProtocolAnalysisWindow::locateRecordRequested, this,
                &WorkbenchPage::locateRecordFromPlot);
    }
    m_protocolAnalysisWindow->setProtocolTemplates(m_protocolTemplates, selectedProtocolTemplate().name);
    m_protocolAnalysisWindow->setParsingEnabled(m_protocolEnabledCheck->isChecked());
    m_protocolAnalysisWindow->showNormal();
    m_protocolAnalysisWindow->raise();
    m_protocolAnalysisWindow->activateWindow();
}

void WorkbenchPage::editProtocolTemplate(const QString &name)
{
    const int index = m_protocolTemplateCombo->findText(name);
    if (index >= 0)
        m_protocolTemplateCombo->setCurrentIndex(index);
    showProtocolTemplateWindow();
}

void WorkbenchPage::updateProtocolTemplatePreview()
{
    if (!m_protocolTemplateWindow || m_updatingProtocolTemplateUi) {
        return;
    }
    if (auto *selector =
            m_protocolTemplateWindow->findChild<ComboBox *>(QStringLiteral("protocolEditorTemplateCombo"))) {
        const QSignalBlocker blocker(selector);
        QStringList names;
        for (const AppProtocol::ProtocolTemplate &item : m_protocolTemplates) {
            names.append(item.name);
        }
        bool changed = selector->count() != names.size();
        for (int i = 0; !changed && i < names.size(); ++i) {
            changed = selector->itemText(i) != names.at(i);
        }
        if (changed) {
            selector->clear();
            selector->addItems(names);
        }
        selector->setCurrentIndex(names.indexOf(m_protocolNameEdit->text().trimmed()));
    }
    m_protocolTemplateWindow->setConfigurationError(protocolTemplateInputError());
    m_protocolTemplateWindow->setProtocolTemplate(currentProtocolTemplateFromUi());
}

QString WorkbenchPage::protocolTemplateInputError() const
{
    const AppProtocol::ProtocolTemplate item = currentProtocolTemplateFromUi();
    if (item.format == AppProtocol::FrameFormat::Text) {
        if (!m_protocolNameEdit || m_protocolNameEdit->text().trimmed().isEmpty()) {
            return AppI18n::text("模板名称为空");
        }
        return AppProtocol::payloadConfigurationError(item);
    }
    const QString error = protocolInputError(m_protocolNameEdit, m_protocolHeaderEdit, m_protocolTrailerEdit,
                                             {{AppI18n::text("长度偏移"), m_protocolLengthOffsetEdit},
                                              {AppI18n::text("命令偏移"), m_protocolCommandOffsetEdit},
                                              {AppI18n::text("命令长度"), m_protocolCommandSizeEdit},
                                              {AppI18n::text("载荷偏移"), m_protocolPayloadOffsetEdit},
                                              {AppI18n::text("载荷长度"), m_protocolPayloadLengthEdit},
                                              {AppI18n::text("校验起始偏移"), m_protocolChecksumStartEdit}});
    return error.isEmpty() ? AppProtocol::payloadConfigurationError(item) : error;
}

AppProtocol::ProtocolTemplate WorkbenchPage::selectedProtocolTemplate() const
{
    const int index = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
    return index >= 0 && index < m_protocolTemplates.size() ? m_protocolTemplates.at(index)
                                                            : AppProtocol::defaultTemplate();
}

AppProtocol::ProtocolTemplate WorkbenchPage::currentProtocolTemplateFromUi() const
{
    AppProtocol::ProtocolTemplate item;
    item.name = m_protocolNameEdit ? m_protocolNameEdit->text().trimmed() : AppI18n::text("未命名模板");
    if (m_protocolHeaderEdit) {
        const HexParseResult result = parseHexPayload(m_protocolHeaderEdit->text());
        if (result.ok) {
            item.header = result.bytes;
        }
    }
    if (m_protocolTrailerEdit) {
        const HexParseResult result = parseHexPayload(m_protocolTrailerEdit->text());
        if (result.ok) {
            item.trailer = result.bytes;
        }
    }
    item.lengthOffset = intFromEdit(m_protocolLengthOffsetEdit);
    item.lengthSize = m_protocolLengthSizeCombo ? m_protocolLengthSizeCombo->currentData().toInt() : 0;
    item.lengthMode = AppProtocol::lengthModeFromKey(
        m_protocolLengthModeCombo ? m_protocolLengthModeCombo->currentData().toString()
                                  : AppProtocol::lengthModeKey(AppProtocol::LengthMode::PayloadLength));
    item.lengthByteOrder = AppChecksum::byteOrderFromKey(
        m_protocolLengthByteOrderCombo ? m_protocolLengthByteOrderCombo->currentData().toString()
                                       : AppChecksum::byteOrderKey(AppChecksum::ByteOrder::BigEndian));
    item.commandOffset = intFromEdit(m_protocolCommandOffsetEdit);
    item.commandSize = intFromEdit(m_protocolCommandSizeEdit);
    item.payloadOffset = intFromEdit(m_protocolPayloadOffsetEdit);
    item.payloadLength = intFromEdit(m_protocolPayloadLengthEdit);
    item.checksumAlgorithm = m_protocolChecksumAlgorithmCombo
                                 ? m_protocolChecksumAlgorithmCombo->currentData().toString()
                                 : AppProtocol::checksumNoneKey();
    item.checksumByteOrder = AppChecksum::byteOrderFromKey(
        m_protocolChecksumByteOrderCombo ? m_protocolChecksumByteOrderCombo->currentData().toString()
                                         : AppChecksum::byteOrderKey(AppChecksum::ByteOrder::LittleEndian));
    item.checksumStart = intFromEdit(m_protocolChecksumStartEdit);
    if (m_protocolPayloadEditor) {
        m_protocolPayloadEditor->applyTo(item);
    }
    if (m_protocolTemplateWindow) {
        m_protocolTemplateWindow->applyTo(item);
    }
    return item;
}

void WorkbenchPage::applyProtocolTemplate(int index)
{
    if (m_updatingProtocolTemplateUi || index < 0 || index >= m_protocolTemplates.size()) {
        updateProtocolTemplateActionState();
        return;
    }

    m_rxProtocolLabelBuffer.clear();
    m_protocolParsedFrameCount = 0;
    m_protocolErrorFrameCount = 0;
    const AppProtocol::ProtocolTemplate item = m_protocolTemplates.at(index);
    fillProtocolTemplateEditor(item);
    updateProtocolTemplateActionState();
    if (m_protocolTemplateWindow) {
        AppSettings settings;
        const QJsonDocument examples = QJsonDocument::fromJson(
            settings.value(QLatin1String(ProtocolTemplateExamplesSettingsKey)).toString().toUtf8());
        const QJsonValue example = examples.object().value(item.name);
        if (example.isString()) {
            m_protocolTemplateWindow->setSampleHex(example.toString());
        } else {
            m_protocolTemplateWindow->generateMatchingSample();
        }
    }
    if (m_protocolAnalysisWindow && m_protocolEnabledCheck->isChecked()) {
        m_protocolAnalysisWindow->setProtocolTemplates(m_protocolTemplates, item.name);
    }
    if (m_replayLoaded && m_replayRecordCursor > 0) {
        reparseLoadedCapture();
    }
}

void WorkbenchPage::fillProtocolTemplateEditor(const AppProtocol::ProtocolTemplate &item)
{
    m_updatingProtocolTemplateUi = true;
    if (m_protocolNameEdit) {
        m_protocolNameEdit->setText(item.name);
    }
    if (m_protocolHeaderEdit) {
        m_protocolHeaderEdit->setText(bytesToHex(item.header));
    }
    if (m_protocolTrailerEdit) {
        m_protocolTrailerEdit->setText(bytesToHex(item.trailer));
    }
    setEditValue(m_protocolLengthOffsetEdit, item.lengthOffset);
    setComboCurrentData(m_protocolLengthSizeCombo, item.lengthSize);
    setComboCurrentData(m_protocolLengthModeCombo, AppProtocol::lengthModeKey(item.lengthMode));
    setComboCurrentData(m_protocolLengthByteOrderCombo, AppChecksum::byteOrderKey(item.lengthByteOrder));
    setEditValue(m_protocolCommandOffsetEdit, item.commandOffset);
    setEditValue(m_protocolCommandSizeEdit, item.commandSize);
    setEditValue(m_protocolPayloadOffsetEdit, item.payloadOffset);
    setEditValue(m_protocolPayloadLengthEdit, item.payloadLength);
    setComboCurrentData(m_protocolChecksumAlgorithmCombo, item.checksumAlgorithm);
    setComboCurrentData(m_protocolChecksumByteOrderCombo, AppChecksum::byteOrderKey(item.checksumByteOrder));
    setEditValue(m_protocolChecksumStartEdit, item.checksumStart);
    if (m_protocolPayloadEditor) {
        m_protocolPayloadEditor->setProtocolTemplate(item);
    }
    if (m_protocolTemplateWindow) {
        m_protocolTemplateWindow->syncTextFieldsFromTemplate(item);
    }
    m_updatingProtocolTemplateUi = false;
}

void WorkbenchPage::saveCurrentProtocolTemplate()
{
    if (!m_protocolNameEdit || !m_protocolHeaderEdit) {
        return;
    }
    const QString inputError = protocolTemplateInputError();
    if (!inputError.isEmpty()) {
        showWarning(AppI18n::text("无法保存协议模板"), inputError);
        return;
    }

    AppProtocol::ProtocolTemplate item = currentProtocolTemplateFromUi();
    int index = -1;
    for (int i = 0; i < m_protocolTemplates.size(); ++i) {
        if (m_protocolTemplates.at(i).name == item.name) {
            index = i;
            break;
        }
    }
    if (index >= 0) {
        m_protocolTemplates[index] = item;
    } else {
        m_protocolTemplates.append(item);
        index = m_protocolTemplates.size() - 1;
    }

    if (m_protocolTemplateWindow) {
        if (item.format == AppProtocol::FrameFormat::Text) {
            const QString sample = m_protocolTemplateWindow->sampleHex();
            if (!sample.trimmed().isEmpty()) {
                AppSettings settings;
                QJsonObject examples =
                    QJsonDocument::fromJson(
                        settings.value(QLatin1String(ProtocolTemplateExamplesSettingsKey)).toString().toUtf8())
                        .object();
                examples.insert(item.name, sample);
                settings.setValue(QLatin1String(ProtocolTemplateExamplesSettingsKey),
                                  QString::fromUtf8(QJsonDocument(examples).toJson(QJsonDocument::Compact)));
            }
        } else {
            const HexParseResult example = parseHexPayload(m_protocolTemplateWindow->sampleHex());
            if (example.ok) {
                AppSettings settings;
                QJsonObject examples =
                    QJsonDocument::fromJson(
                        settings.value(QLatin1String(ProtocolTemplateExamplesSettingsKey)).toString().toUtf8())
                        .object();
                examples.insert(item.name, bytesToHex(example.bytes));
                settings.setValue(QLatin1String(ProtocolTemplateExamplesSettingsKey),
                                  QString::fromUtf8(QJsonDocument(examples).toJson(QJsonDocument::Compact)));
            }
        }
    }
    updateProtocolTemplateCombo(index, false);
    saveProtocolTemplates();
    if (m_protocolAnalysisWindow && m_protocolEnabledCheck->isChecked()) {
        m_protocolAnalysisWindow->setProtocolTemplates(m_protocolTemplates, item.name);
    }
    if (m_replayLoaded && m_replayRecordCursor > 0) {
        reparseLoadedCapture();
    }
    showSuccess(AppI18n::text("已保存协议模板"), item.name);
}

void WorkbenchPage::deleteCurrentProtocolTemplate()
{
    const int index = m_protocolTemplateCombo ? m_protocolTemplateCombo->currentIndex() : -1;
    if (index < 0 || index >= m_protocolTemplates.size()) {
        return;
    }
    if (!m_protocolNameEdit || m_protocolNameEdit->text().trimmed() != m_protocolTemplates.at(index).name) {
        return;
    }
    if (m_protocolTemplates.size() <= 1) {
        showWarning(AppI18n::text("无法删除协议模板"), AppI18n::text("至少保留一个协议模板"));
        return;
    }

    const QString name = m_protocolTemplates.at(index).name;
    AppSettings settings;
    QJsonObject examples =
        QJsonDocument::fromJson(settings.value(QLatin1String(ProtocolTemplateExamplesSettingsKey)).toString().toUtf8())
            .object();
    examples.remove(name);
    settings.setValue(QLatin1String(ProtocolTemplateExamplesSettingsKey),
                      QString::fromUtf8(QJsonDocument(examples).toJson(QJsonDocument::Compact)));
    m_protocolTemplates.removeAt(index);
    updateProtocolTemplateCombo(qMin(index, m_protocolTemplates.size() - 1));
    saveProtocolTemplates();
    showInfo(AppI18n::text("已删除协议模板"), name);
}

void WorkbenchPage::insertProtocolTemplateExample()
{
    AppProtocol::ProtocolTemplate item = AppProtocol::defaultTemplate();
    item.name = uniqueProtocolTemplateName(m_protocolTemplates, item.name);
    m_protocolTemplates.append(item);
    updateProtocolTemplateCombo(m_protocolTemplates.size() - 1);
    if (m_protocolTemplateWindow) {
        m_protocolTemplateWindow->setSampleHex(QStringLiteral("AA 55 03 10 01 02 03 4D 6E"));
    }
    saveProtocolTemplates();
    showProtocolTemplateWindow();
    showInfo(AppI18n::text("已添加示例模板"), item.name);
}

void WorkbenchPage::setProtocolStatusText(const QString &text, bool immediate)
{
    if (!m_protocolStatusLabel) {
        return;
    }
    const auto applyText = [this](const QString &value) {
        m_lastProtocolStatusText = value;
        const QString displayed =
            m_protocolStatusLabel->isVisible() && m_protocolStatusLabel->width() > 24
                ? m_protocolStatusLabel->fontMetrics().elidedText(value, Qt::ElideRight, m_protocolStatusLabel->width())
                : value;
        m_protocolStatusLabel->setText(displayed);
        m_protocolStatusLabel->setToolTip(value);
        m_protocolStatusLabel->setAccessibleDescription(value);
    };

    if (immediate) {
        m_protocolStatusTimer.stop();
        m_pendingProtocolStatusText.clear();
        applyText(text);
        return;
    }
    if (text == m_lastProtocolStatusText && m_pendingProtocolStatusText.isEmpty()) {
        return;
    }
    if (!m_protocolStatusTimer.isActive()) {
        m_pendingProtocolStatusText.clear();
        applyText(text);
        m_protocolStatusTimer.start();
    } else {
        m_pendingProtocolStatusText = text;
    }
}

void WorkbenchPage::flushPendingProtocolStatus()
{
    if (m_pendingProtocolStatusText.isEmpty()) {
        return;
    }
    const QString text = m_pendingProtocolStatusText;
    m_pendingProtocolStatusText.clear();
    if (text == m_lastProtocolStatusText || !m_protocolStatusLabel) {
        return;
    }
    m_lastProtocolStatusText = text;
    const QString displayed =
        m_protocolStatusLabel->isVisible() && m_protocolStatusLabel->width() > 24
            ? m_protocolStatusLabel->fontMetrics().elidedText(text, Qt::ElideRight, m_protocolStatusLabel->width())
            : text;
    m_protocolStatusLabel->setText(displayed);
    m_protocolStatusLabel->setToolTip(text);
    m_protocolStatusLabel->setAccessibleDescription(text);
}

QString WorkbenchPage::protocolParseSourceLabel(const QByteArray &data, bool receivedAsStream)
{
    if (!m_protocolEnabledCheck || !m_protocolEnabledCheck->isChecked() || m_protocolTemplates.isEmpty()) {
        // Keep the latest frame even while the editor is closed, so it is ready
        // when the editor opens.
        if (m_protocolTemplateWindow) {
            m_protocolTemplateWindow->setLastFrame(data);
        }
        return {};
    }

    // Parse with the saved template; unsaved editor changes apply once saved.
    const AppProtocol::ProtocolTemplate item = selectedProtocolTemplate();
    if (item.format == AppProtocol::FrameFormat::Text) {
        if (receivedAsStream) {
            const QList<AppProtocol::DecodedFrame> frames =
                AppProtocol::takeFrames(m_rxProtocolLabelBuffer, data, item, true);
            if (!frames.isEmpty()) {
                m_protocolParsedFrameCount += frames.size();
                const AppProtocol::DecodedFrame &lastFrame = frames.last();
                if (m_protocolTemplateWindow) {
                    m_protocolTemplateWindow->setLastFrame(lastFrame.bytes);
                }
                const QString statusText = m_protocolErrorFrameCount > 0 ? AppI18n::text("%1 · 累计 %2 帧（错误 %3）")
                                                                               .arg(lastFrame.parsed.summary)
                                                                               .arg(m_protocolParsedFrameCount)
                                                                               .arg(m_protocolErrorFrameCount)
                                                                         : AppI18n::text("%1 · 累计 %2 帧")
                                                                               .arg(lastFrame.parsed.summary)
                                                                               .arg(m_protocolParsedFrameCount);
                setProtocolStatusText(statusText);

                QString label = item.name;
                if (lastFrame.parsed.checksumChecked) {
                    label += lastFrame.parsed.checksumValid ? QStringLiteral(" OK") : QStringLiteral(" ERR");
                }
                if (frames.size() > 1) {
                    label += QStringLiteral(" (+%1)").arg(frames.size() - 1);
                }
                return label;
            }
            if (m_protocolParsedFrameCount == 0 && m_protocolErrorFrameCount == 0) {
                setProtocolStatusText(AppI18n::text("等待完整协议帧…"));
            }
            return {};
        }

        if (m_protocolTemplateWindow) {
            m_protocolTemplateWindow->setLastFrame(data);
        }
        const AppProtocol::ParseResult result = AppProtocol::parseFrame(data, item);
        if (!result.ok) {
            ++m_protocolErrorFrameCount;
            setProtocolStatusText(AppI18n::text("协议解析失败：%1").arg(result.errorMessage));
            return {};
        }
        if (result.checksumChecked && !result.checksumValid) {
            ++m_protocolErrorFrameCount;
        } else {
            ++m_protocolParsedFrameCount;
        }
        const QString statusText =
            m_protocolErrorFrameCount > 0
                ? AppI18n::text("%1 · 累计 %2 帧（错误 %3）")
                      .arg(result.summary)
                      .arg(m_protocolParsedFrameCount)
                      .arg(m_protocolErrorFrameCount)
                : AppI18n::text("%1 · 累计 %2 帧").arg(result.summary).arg(m_protocolParsedFrameCount);
        setProtocolStatusText(statusText);

        QString label = item.name;
        if (result.checksumChecked) {
            label += result.checksumValid ? QStringLiteral(" OK") : QStringLiteral(" ERR");
        }
        return label;
    }

    if (receivedAsStream && (item.lengthSize > 0 || item.payloadLength > 0)) {
        m_rxProtocolLabelBuffer.append(data);
        if (m_rxProtocolLabelBuffer.size() > 65536 * 2) {
            m_rxProtocolLabelBuffer = m_rxProtocolLabelBuffer.right(65536);
        }

        AppProtocol::ParseResult lastGood;
        int goodCountInChunk = 0;
        AppProtocol::ParseResult lastBad;
        bool hasBadInChunk = false;

        while (!m_rxProtocolLabelBuffer.isEmpty()) {
            if (!item.header.isEmpty()) {
                const int headerIndex = m_rxProtocolLabelBuffer.indexOf(item.header);
                if (headerIndex < 0) {
                    const int keep = qMax(0, static_cast<int>(item.header.size()) - 1);
                    m_rxProtocolLabelBuffer = keep > 0 ? m_rxProtocolLabelBuffer.right(keep) : QByteArray();
                    break;
                }
                if (headerIndex > 0) {
                    m_rxProtocolLabelBuffer.remove(0, headerIndex);
                }
            }

            if (item.lengthSize > 0 &&
                m_rxProtocolLabelBuffer.size() <
                    qMax<qint64>(item.header.size(), qint64(item.lengthOffset) + item.lengthSize)) {
                break;
            }

            const AppProtocol::FrameLayout layout = AppProtocol::frameLayout(m_rxProtocolLabelBuffer, item);
            if (layout.frameLength <= 0 || layout.frameLength > 65536) {
                ++m_protocolErrorFrameCount;
                m_rxProtocolLabelBuffer.remove(0, 1);
                continue;
            }
            if (m_rxProtocolLabelBuffer.size() < layout.frameLength) {
                break;
            }

            const QByteArray candidate = m_rxProtocolLabelBuffer.left(static_cast<int>(layout.frameLength));
            const AppProtocol::ParseResult parsed = AppProtocol::parseFrame(candidate, item);
            if (parsed.ok && (!parsed.checksumChecked || parsed.checksumValid)) {
                ++m_protocolParsedFrameCount;
                if (m_protocolTemplateWindow) {
                    m_protocolTemplateWindow->setLastFrame(candidate);
                }
                lastGood = parsed;
                ++goodCountInChunk;
                m_rxProtocolLabelBuffer.remove(0, parsed.frameLength);
            } else {
                ++m_protocolErrorFrameCount;
                lastBad = parsed;
                hasBadInChunk = true;
                m_rxProtocolLabelBuffer.remove(0, 1);
            }
        }

        if (goodCountInChunk > 0) {
            const QString statusText =
                m_protocolErrorFrameCount > 0
                    ? AppI18n::text("%1 · 累计 %2 帧（错误 %3）")
                          .arg(lastGood.summary)
                          .arg(m_protocolParsedFrameCount)
                          .arg(m_protocolErrorFrameCount)
                    : AppI18n::text("%1 · 累计 %2 帧").arg(lastGood.summary).arg(m_protocolParsedFrameCount);
            setProtocolStatusText(statusText);

            const QString command = lastGood.command.isEmpty() ? QStringLiteral("-") : bytesToHex(lastGood.command);
            QString label = AppI18n::text("协议 CMD %1").arg(command);
            if (lastGood.checksumChecked) {
                label += QStringLiteral(" OK");
            }
            if (goodCountInChunk > 1) {
                label += QStringLiteral(" (+%1)").arg(goodCountInChunk - 1);
            }
            return label;
        }

        if (hasBadInChunk) {
            setProtocolStatusText(lastBad.ok ? lastBad.summary
                                             : AppI18n::text("协议解析失败：%1").arg(lastBad.errorMessage));
            if (lastBad.ok && lastBad.checksumChecked && !lastBad.checksumValid) {
                const QString command = lastBad.command.isEmpty() ? QStringLiteral("-") : bytesToHex(lastBad.command);
                return AppI18n::text("协议 CMD %1").arg(command) + QStringLiteral(" ERR");
            }
            return {};
        }

        if (m_protocolParsedFrameCount == 0 && m_protocolErrorFrameCount == 0) {
            setProtocolStatusText(AppI18n::text("等待完整协议帧…"));
        }
        return {};
    }

    if (m_protocolTemplateWindow) {
        m_protocolTemplateWindow->setLastFrame(data);
    }
    const AppProtocol::ParseResult result = AppProtocol::parseFrame(data, item);
    if (!result.ok) {
        ++m_protocolErrorFrameCount;
        setProtocolStatusText(AppI18n::text("协议解析失败：%1").arg(result.errorMessage));
        return {};
    }

    if (result.checksumChecked && !result.checksumValid) {
        ++m_protocolErrorFrameCount;
    } else {
        ++m_protocolParsedFrameCount;
    }
    const QString statusText =
        m_protocolErrorFrameCount > 0
            ? AppI18n::text("%1 · 累计 %2 帧（错误 %3）")
                  .arg(result.summary)
                  .arg(m_protocolParsedFrameCount)
                  .arg(m_protocolErrorFrameCount)
            : AppI18n::text("%1 · 累计 %2 帧").arg(result.summary).arg(m_protocolParsedFrameCount);
    setProtocolStatusText(statusText);

    const QString command = result.command.isEmpty() ? QStringLiteral("-") : bytesToHex(result.command);
    QString label = AppI18n::text("协议 CMD %1").arg(command);
    if (result.checksumChecked) {
        label += result.checksumValid ? QStringLiteral(" OK") : QStringLiteral(" ERR");
    }
    return label;
}
