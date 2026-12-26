#pragma once

#include "app/core/frame_inspector.h"
#include "app/core/protocol_template.h"
#include "app/view/data_table_model.h"

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QTimer>
#include <QtWidgets/QWidget>

class QSplitter;
class QStackedWidget;

namespace FluentQt {
class CaptionLabel;
class ComboBox;
class PushButton;
class RoundMenu;
class SearchLineEdit;
class SegmentedWidget;
class SimpleCardWidget;
class TableView;
class TableWidget;
class TextBrowser;
class ToggleButton;
} // namespace FluentQt

class DataTableWindow : public QWidget
{
    Q_OBJECT

    friend class WorkbenchDataTableTest;

  public:
    explicit DataTableWindow(QWidget *parent = nullptr);

    void setRecords(const QVector<DataTableRecord> &records);
    void appendRecords(const QVector<DataTableRecord> &records, qint64 firstRecordIndex);
    void setChecksumConfig(const QString &algorithmKey, AppChecksum::ByteOrder byteOrder);
    void setProtocolTemplates(const QList<AppProtocol::ProtocolTemplate> &templates, const QString &activeTemplateName,
                              bool protocolEnabled);
    void setPaused(bool paused);
    bool isPaused() const;
    bool selectRecordById(qint64 recordId);

  signals:
    void locateRequested(qint64 recordIndex);
    void refreshRequested();
    void pausedChanged(bool paused);

  protected:
    void changeEvent(QEvent *event) override;

  private:
    void applyFilter();
    void updatePauseButtonMetrics();
    void updateChecksumColumnWidth();
    void updateStatus();
    void updateActionState();
    void updateInspector(bool force = false);
    void renderInspectorHex();
    void populateFieldTable();
    void populateDiffTable();
    void syncHighlightFromActiveTable();
    void pinCurrentFrameAsBaseline();
    void clearPinnedBaseline();
    void retranslateInspectorUi();
    const AppProtocol::ProtocolTemplate *effectiveInspectorTemplate() const;
    qint64 selectedRecordIndex() const;
    int selectedRow() const;
    QByteArray selectedRawBytes() const;
    QString selectedFrameText() const;
    QString selectedHexText() const;
    void copySelectedFrame();
    void copySelectedHex();
    void locateSelectedFrame();
    void prepareContextMenuSelection(const QPoint &position);
    FluentQt::RoundMenu *createContextMenu(QWidget *parent = nullptr);
    void showContextMenu(const QPoint &position);

    FluentQt::SearchLineEdit *m_filterEdit = nullptr;
    FluentQt::ComboBox *m_directionCombo = nullptr;
    QSplitter *m_splitter = nullptr;
    FluentQt::TableView *m_table = nullptr;
    DataTableModel *m_model = nullptr;
    DataTableFilterModel *m_proxy = nullptr;
    QTimer m_filterTimer;
    FluentQt::PushButton *m_pauseButton = nullptr;
    FluentQt::PushButton *m_copyButton = nullptr;
    FluentQt::PushButton *m_copyHexButton = nullptr;
    FluentQt::PushButton *m_locateButton = nullptr;
    FluentQt::ToggleButton *m_inspectorButton = nullptr;
    FluentQt::CaptionLabel *m_statusLabel = nullptr;

    FluentQt::SimpleCardWidget *m_inspectorPanel = nullptr;
    FluentQt::CaptionLabel *m_inspectorSummaryLabel = nullptr;
    FluentQt::ComboBox *m_inspectorTemplateCombo = nullptr;
    FluentQt::ComboBox *m_diffModeCombo = nullptr;
    FluentQt::PushButton *m_pinBaselineButton = nullptr;
    FluentQt::PushButton *m_clearBaselineButton = nullptr;
    FluentQt::CaptionLabel *m_diffSummaryLabel = nullptr;
    QSplitter *m_inspectorSplitter = nullptr;
    FluentQt::TextBrowser *m_hexInspectorView = nullptr;
    FluentQt::SegmentedWidget *m_inspectorSegment = nullptr;
    QStackedWidget *m_inspectorStack = nullptr;
    QStackedWidget *m_fieldStack = nullptr;
    FluentQt::TableWidget *m_fieldTable = nullptr;
    FluentQt::CaptionLabel *m_fieldEmptyLabel = nullptr;
    QStackedWidget *m_diffStack = nullptr;
    FluentQt::TableWidget *m_diffTable = nullptr;
    FluentQt::CaptionLabel *m_diffEmptyLabel = nullptr;

    QList<AppProtocol::ProtocolTemplate> m_protocolTemplates;
    QString m_activeTemplateName;
    bool m_protocolEnabled = false;

    bool m_hasPinnedBaseline = false;
    qint64 m_pinnedRecordIndex = -1;
    QByteArray m_pinnedBytes;

    QByteArray m_inspectedBytes;
    AppInspector::FrameInspection m_currentInspection;
    AppInspector::FrameDiff m_currentDiff;
    int m_highlightByteOffset = -1;
    int m_highlightByteLength = 0;

    qint64 m_lastInspectedRecordIndex = -2;
    qint64 m_lastBaselineRecordIndex = -2;
    QString m_lastDiffMode;
    QString m_lastWholeChecksum;

    bool m_paused = false;
    bool m_followingBottom = true;
    bool m_updatingScroll = false;
};
