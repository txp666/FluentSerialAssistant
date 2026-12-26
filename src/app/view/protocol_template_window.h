#pragma once
#include "app/core/protocol_template.h"
#include <QtCore/QHash>
#include <QtWidgets/QWidget>
class QPlainTextEdit;
class QStandardItemModel;
class QStackedWidget;
class ProtocolPayloadEditor;
namespace FluentQt {
class BodyLabel;
class CaptionLabel;
class ComboBox;
class LineEdit;
class PushButton;
class SegmentedWidget;
class SingleDirectionScrollArea;
class StrongBodyLabel;
class TableView;
class TableWidget;
class TextBrowser;
} // namespace FluentQt
class ProtocolTemplateWindow : public QWidget
{
    Q_OBJECT
  public:
    explicit ProtocolTemplateWindow(QWidget *editor, QWidget *parent = nullptr,
                                    ProtocolPayloadEditor *payloadEditor = nullptr);
    void setProtocolTemplate(const AppProtocol::ProtocolTemplate &protocolTemplate);
    void syncTextFieldsFromTemplate(const AppProtocol::ProtocolTemplate &protocolTemplate);
    void applyTextFieldsToTemplate(AppProtocol::ProtocolTemplate *protocolTemplate) const;
    void applyTo(AppProtocol::ProtocolTemplate &protocolTemplate) const;
    void setConfigurationError(const QString &error);
    void setSampleHex(const QString &hex);
    QString sampleHex() const;
    void setLastFrame(const QByteArray &frame);
    void generateMatchingSample();
    void refreshGeneratedSample();

  signals:
    void createPlotRequested();
    void textConfigChanged();
    void changed();

  protected:
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    QWidget *createTextEditorPage(QWidget *parent);
    void updateFormatModeUi();
    void onTextConfigEdited(bool formatSwitched = false);
    void refreshTimestampFieldOptions(const AppProtocol::ProtocolTemplate &protocolTemplate);
    void syncTimestampUnitCombo(double unitSeconds);
    double currentTimestampUnitSeconds() const;
    void addTextFieldRow(const AppProtocol::TextField &field);
    void addDefaultTextField();
    void removeSelectedTextFields();
    void updatePreview();
    void updateTextPreview();
    void updateResultColumnWidths();
    void selectSection(const QString &kind, int field = -1);
    void updateInspector();
    AppProtocol::ProtocolTemplate m_protocolTemplate;
    QString m_configurationError;
    QByteArray m_lastFrame;
    QPlainTextEdit *m_sampleEdit = nullptr;
    FluentQt::StrongBodyLabel *m_sampleHeading = nullptr;
    FluentQt::CaptionLabel *m_positionHint = nullptr;
    QWidget *m_binaryFieldBar = nullptr;
    FluentQt::TextBrowser *m_structureView = nullptr;
    FluentQt::TableView *m_resultTable = nullptr;
    QStandardItemModel *m_resultModel = nullptr;
    FluentQt::BodyLabel *m_templateTitle = nullptr;
    FluentQt::CaptionLabel *m_validationLabel = nullptr;
    FluentQt::CaptionLabel *m_parseStatusLabel = nullptr;
    FluentQt::PushButton *m_lastFrameButton = nullptr;
    FluentQt::PushButton *m_removeFieldButton = nullptr;
    FluentQt::PushButton *m_createPlotButton = nullptr;
    FluentQt::SegmentedWidget *m_formatSegment = nullptr;
    QStackedWidget *m_formatStack = nullptr;
    FluentQt::ComboBox *m_sectionCombo = nullptr;
    FluentQt::LineEdit *m_textPrefixEdit = nullptr;
    FluentQt::LineEdit *m_textDelimiterEdit = nullptr;
    FluentQt::ComboBox *m_textTerminatorCombo = nullptr;
    FluentQt::LineEdit *m_textAddressColumnEdit = nullptr;
    FluentQt::ComboBox *m_textChecksumCombo = nullptr;
    FluentQt::TableWidget *m_textFieldsTable = nullptr;
    FluentQt::PushButton *m_textAddFieldButton = nullptr;
    FluentQt::PushButton *m_textRemoveFieldButton = nullptr;
    FluentQt::ComboBox *m_timestampFieldCombo = nullptr;
    FluentQt::ComboBox *m_timestampUnitCombo = nullptr;
    QList<FluentQt::PushButton *> m_addFieldButtons;
    ProtocolPayloadEditor *m_payloadEditor = nullptr;
    FluentQt::SingleDirectionScrollArea *m_editorScroll = nullptr;
    QStackedWidget *m_inspector = nullptr;
    QHash<QString, QWidget *> m_frameGroups;
    QString m_selectedKind = QStringLiteral("header");
    int m_selectedField = -1;
    bool m_internalPayloadEditor = false;
    bool m_refreshing = false;
    bool m_generatedSample = true;
    bool m_syncingTextUi = false;
    bool m_inTextConfigEdit = false;
};
