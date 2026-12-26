#pragma once

#include "app/core/plot_value_parser.h"
#include "app/core/protocol_template.h"

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QHash>
#include <QtCore/QPointF>
#include <QtCore/QVector>
#include <QtWidgets/QWidget>

class QTextStream;
class QTimer;
class PlotMeasurementOverlay;

namespace FluentQt {
class CaptionLabel;
class DoubleSpinBox;
class PushButton;
class RealtimePlotWidget;
class TableWidget;
class ToggleButton;
} // namespace FluentQt

class QuickPlotWindow : public QWidget
{
    Q_OBJECT

    friend class WorkbenchQuickPlotTest;

  public:
    struct ChannelStatsSnapshot
    {
        QString name;
        int count = 0;
        double latest = 0.0;
        double min = 0.0;
        double max = 0.0;
        double avg = 0.0;
        double peakToPeak = 0.0;
    };

    explicit QuickPlotWindow(QWidget *parent = nullptr);

    // The parser configuration a window last applied, used to prefill new windows.
    static AppPlot::ParserConfig savedParserConfig();

    void appendRecord(const QDateTime &timestamp, const QString &text, const QByteArray &frame, bool stream = false,
                      qint64 recordId = -1);
    void clearData();
    void resetStream();
    bool configureParser(const AppPlot::ParserConfig &config);
    void setProtocolTemplates(const QList<AppProtocol::ProtocolTemplate> &protocolTemplates);
    void setProtocolTemplate(const AppProtocol::ProtocolTemplate &protocolTemplate);
    bool requiresProtocolPayload() const;
    bool isPlottingActive() const;
    bool isPaused() const;
    void setPaused(bool paused);
    bool savePlotImage(const QString &path) const;
    void addTriggerMarker(const QString &label, qint64 recordId = -1);
    QVector<ChannelStatsSnapshot> channelStats() const;
    PlotMeasurementOverlay *measurementOverlay() const;

  signals:
    void editTemplateRequested(const QString &name);
    void locateRecordRequested(qint64 recordId);

  protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;

  private:
    struct PlotRow
    {
        QDateTime timestamp;
        qint64 sample = 0;
        qint64 recordId = -1;
        bool hasDeviceTimeSec = false;
        double deviceTimeSec = 0.0;
        QVector<double> values;
    };

    struct ChannelTransform
    {
        double scale = 1.0;
        double offset = 0.0;
        QVector<QPointF> samples;
    };

    void appendValues(const QDateTime &timestamp, const AppPlot::PlotSample &values, qint64 recordId = -1,
                      bool hasDeviceTimestamp = false, double deviceTimestampRaw = 0.0);
    void appendParsedValues(const QDateTime &timestamp, const QString &text, const QByteArray &frame,
                            const QByteArray &payload = {}, qint64 recordId = -1);
    // The channel for a value, or -1 when it would exceed AppPlot::MaximumChannels.
    int channelIndexFor(const QString &name, int position);
    void ensureSeriesCount(int count);
    QWidget *createChannelPanel();
    void setChannelPanelVisible(bool visible);
    void setChannelSettingsVisible(bool visible);
    void updateChannelValues();
    void updateChannelSelection();
    void applyChannelTransform(double scale, double offset);
    double transformedValue(int channel, double value) const;
    void rebuildPlot(int channel);
    void scheduleStatusUpdate(bool immediate = false);
    void updateStatus();
    void updatePauseButtonMetrics();
    void updateProtocolName();
    void setPlottingActive(bool active);
    void updatePlotRenderingState();
    void showParserSettings();
    void exportCsv();
    void exportImage();
    void writeCsv(QTextStream &out) const;
    double elapsedSecondsForSample(double sampleX) const;
    qint64 nearestRecordIdForX(double sampleX) const;

    FluentQt::RealtimePlotWidget *m_plot = nullptr;
    PlotMeasurementOverlay *m_measurementOverlay = nullptr;
    FluentQt::PushButton *m_protocolButton = nullptr;
    FluentQt::ToggleButton *m_cursorButton = nullptr;
    FluentQt::PushButton *m_pauseButton = nullptr;
    FluentQt::PushButton *m_channelToggleButton = nullptr;
    FluentQt::PushButton *m_channelSettingsToggleButton = nullptr;
    FluentQt::CaptionLabel *m_measurementLabel = nullptr;
    FluentQt::CaptionLabel *m_statusLabel = nullptr;
    FluentQt::TableWidget *m_channelTable = nullptr;
    FluentQt::DoubleSpinBox *m_channelScaleSpin = nullptr;
    FluentQt::DoubleSpinBox *m_channelOffsetSpin = nullptr;
    FluentQt::CaptionLabel *m_parsedValueLabel = nullptr;
    QWidget *m_channelSettings = nullptr;
    QWidget *m_channelPanel = nullptr;
    QTimer *m_channelValueTimer = nullptr;
    QTimer *m_statusTimer = nullptr;
    QVector<QString> m_channelNames;
    QVector<double> m_latestValues;
    QHash<QString, ChannelTransform> m_channelTransforms;
    QVector<PlotRow> m_rows;
    AppPlot::ParserConfig m_parserConfig;
    QList<AppProtocol::ProtocolTemplate> m_protocolTemplates;
    AppProtocol::ProtocolTemplate m_protocolTemplate;
    QByteArray m_frameBuffer;
    QString m_textLineBuffer;
    int m_channelCount = 0;
    qint64 m_nextSample = 0;
    int m_plotRefreshRate = 0;
    bool m_paused = false;
    bool m_plottingActive = false;
    bool m_plotRenderingActive = false;
    bool m_channelsLimited = false;
    bool m_lastStatusChannelsLimited = false;
    bool m_statusDirty = false;
    bool m_hasProtocolTemplate = false;
    bool m_followTemplateFields = false;
    bool m_hasDeviceTimeOrigin = false;
    double m_deviceTimeOrigin = 0.0;
    double m_lastDeviceTimeRaw = 0.0;
};
