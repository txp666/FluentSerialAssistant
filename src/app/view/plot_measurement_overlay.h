#pragma once

#include <QtCore/QRectF>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QColor>
#include <QtWidgets/QWidget>

#include <functional>

class QEvent;
class QPaintEvent;
class QTimer;

namespace FluentQt {
class RealtimePlotWidget;
} // namespace FluentQt

class PlotMeasurementOverlay : public QWidget
{
    Q_OBJECT

  public:
    using TimeSecondsMapper = std::function<double(double x)>;

    struct PlotEventMarker
    {
        double x = 0.0;
        QString label;
        QColor color;
        qint64 recordId = -1;
    };

    struct MeasurementSummary
    {
        bool hasStats = false;
        QString seriesName;
        int sampleCount = 0;
        double min = 0.0;
        double max = 0.0;
        double avg = 0.0;
        double peakToPeak = 0.0;
        double rateHz = 0.0;
        bool hasCursorA = false;
        bool hasCursorB = false;
        double cursorAX = 0.0;
        double cursorAY = 0.0;
        double cursorBX = 0.0;
        double cursorBY = 0.0;
        double deltaX = 0.0;
        double deltaTimeSec = 0.0;
        double frequencyHz = 0.0;
        double deltaY = 0.0;
    };

    explicit PlotMeasurementOverlay(FluentQt::RealtimePlotWidget *plot);

    void setTimeSecondsMapper(TimeSecondsMapper mapper);

    void setCursorModeEnabled(bool enabled);
    bool isCursorModeEnabled() const;

    void setCursorA(double x);
    void setCursorB(double x);
    void clearCursors();

    void addEventMarker(double x, const QString &label, const QColor &color = QColor(), qint64 recordId = -1);
    void setEventMarkers(const QVector<PlotEventMarker> &markers);
    void clearEventMarkers();
    QVector<PlotEventMarker> eventMarkers() const;

    bool hasCursorA() const;
    bool hasCursorB() const;
    double cursorAX() const;
    double cursorBX() const;

    void setActiveSeriesIndex(int seriesIndex);
    int activeSeriesIndex() const;

    void setXIsSampleIndex(bool isSampleIndex);
    bool xIsSampleIndex() const;

    void refresh();

    QRectF plotRect() const;
    double viewXMinimum() const;
    double viewXMaximum() const;

    MeasurementSummary summary() const;
    QString formattedSummaryText() const;

  signals:
    void measurementChanged();
    void cursorModeChanged(bool enabled);
    void doubleClickedAtX(double dataX, qint64 markerRecordId);

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

  private:
    enum class DragTarget
    {
        None,
        CursorA,
        CursorB
    };

    void scheduleRecompute();
    void recomputeImmediate();
    void computeSummary() const;
    void viewXRange(double *xMin, double *xMax) const;
    int resolvedSeriesIndex() const;
    double mapTimeSeconds(double x) const;
    double xToPixel(double dataX, const QRectF &plot, double xMin, double xMax) const;
    double pixelToX(double pixelX, const QRectF &plot, double xMin, double xMax) const;

    FluentQt::RealtimePlotWidget *m_plot = nullptr;
    QTimer *m_recomputeTimer = nullptr;
    TimeSecondsMapper m_timeSecondsMapper;
    int m_activeSeriesIndex = -1;
    bool m_xIsSampleIndex = false;
    bool m_cursorModeEnabled = false;
    bool m_hasCursorA = false;
    bool m_hasCursorB = false;
    double m_cursorAX = 0.0;
    double m_cursorBX = 0.0;
    QVector<PlotEventMarker> m_eventMarkers;
    DragTarget m_draggingCursor = DragTarget::None;
    mutable MeasurementSummary m_summary;
    mutable bool m_summaryDirty = true;
};
