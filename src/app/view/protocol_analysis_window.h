#pragma once

#include "app/core/protocol_template.h"

#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QSet>
#include <QtCore/QVector>
#include <QtWidgets/QWidget>

class QStackedWidget;
class QTextStream;
class QTimer;
class PlotMeasurementOverlay;
namespace FluentQt {
class BodyLabel;
class CaptionLabel;
class CheckBox;
class PushButton;
class RealtimePlotWidget;
class TableWidget;
class ToggleButton;
} // namespace FluentQt

class ProtocolAnalysisWindow : public QWidget
{
    Q_OBJECT

    friend class ProtocolAnalysisTest;

  public:
    struct DecodedValueSnapshot
    {
        QString templateName;
        QString address;
        QString fieldName;
        double value = 0.0;
        QDateTime timestamp;
    };

    explicit ProtocolAnalysisWindow(QWidget *parent = nullptr);
    void setProtocolTemplates(const QList<AppProtocol::ProtocolTemplate> &templates,
                              const QString &selectedTemplate = {});
    void setParsingEnabled(bool enabled);
    void setPaused(bool paused);
    bool isPaused() const;
    void appendRecord(const QDateTime &timestamp, const QByteArray &bytes, bool stream = false, qint64 recordId = -1);
    void clearData();
    void resetStream();
    void writeCsv(QTextStream &out) const;
    bool savePlotImage(const QString &path) const;
    void addTriggerMarker(const QString &label, qint64 recordId = -1);
    QVector<DecodedValueSnapshot> latestValues() const;
    qint64 validFrameCount() const;
    PlotMeasurementOverlay *measurementOverlay() const;

  signals:
    void parsingEnabledChanged(bool enabled);
    void editTemplateRequested(const QString &name);
    void locateRecordRequested(qint64 recordId);

  protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;

  private:
    struct Channel
    {
        QString key;
        QString templateName;
        QString address;
        QString fieldName;
        QString label;
        double value = 0.0;
        double x = 0.0;
        QDateTime timestamp;
        int series = -1;
    };

    struct DeviceTimeOrigin
    {
        double baseline = 0.0;
        double lastRaw = 0.0;
        bool initialized = false;
    };

    struct RecordTimeEntry
    {
        double x = 0.0;
        qint64 recordId = -1;
    };

    bool isCapturing() const;
    void updateActivity();
    void resetChannels();
    void updateValues();
    void updateStatus();
    void updatePauseButtonMetrics();
    void syncMeasurementSeries();
    void exportCsv();
    void exportImage();
    int channelFor(const QString &templateName, const QString &address, const QString &fieldName);
    void setCurveVisible(int row, bool visible);
    void appendFrame(const QDateTime &timestamp, const QByteArray &frame,
                     const AppProtocol::ProtocolTemplate &protocolTemplate, const AppProtocol::ParseResult &parsed,
                     qint64 recordId = -1);
    qint64 nearestRecordIdForX(double dataX) const;

    QList<AppProtocol::ProtocolTemplate> m_templates;
    QSet<QString> m_selectedTemplates;
    QSet<QString> m_curveKeys;
    QHash<QString, QByteArray> m_streamBuffers;
    QHash<QString, DeviceTimeOrigin> m_deviceTimeOrigins;
    QVector<RecordTimeEntry> m_recordTimes;
    QVector<Channel> m_channels;
    QHash<QString, int> m_channelIndexes;
    FluentQt::CheckBox *m_enabledCheck = nullptr;
    FluentQt::ToggleButton *m_cursorButton = nullptr;
    FluentQt::PushButton *m_pauseButton = nullptr;
    FluentQt::TableWidget *m_templateTable = nullptr;
    FluentQt::TableWidget *m_valueTable = nullptr;
    QStackedWidget *m_plotStack = nullptr;
    FluentQt::RealtimePlotWidget *m_plot = nullptr;
    PlotMeasurementOverlay *m_measurementOverlay = nullptr;
    FluentQt::BodyLabel *m_plotHint = nullptr;
    FluentQt::CaptionLabel *m_measurementLabel = nullptr;
    FluentQt::CaptionLabel *m_status = nullptr;
    QTimer *m_valueTimer = nullptr;
    QDateTime m_startTime;
    double m_lastX = 0.0;
    qint64 m_frameCount = 0;
    int m_allocatedSeries = 0;
    int m_refreshRate = 30;
    bool m_addressOnly = false;
    bool m_paused = false;
    bool m_plotRenderingActive = false;
    bool m_limited = false;
};
