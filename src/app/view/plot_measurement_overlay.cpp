#include "app/view/plot_measurement_overlay.h"

#include "app/core/app_i18n.h"

#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/RealtimePlotWidget.h>

#include <QtCore/QEvent>
#include <QtCore/QPointF>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QVector>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QFontMetricsF>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPen>

#include <cmath>
#include <limits>
#include <utility>

namespace {

constexpr double kMinimumRange = 1.0e-6;
constexpr double kCursorHitRadiusPx = 8.0;

QPointF mouseEventPos(const QMouseEvent *event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position();
#else
    return QPointF(event->pos());
#endif
}

QString formatValue(double value)
{
    if (!std::isfinite(value)) {
        return QStringLiteral("—");
    }
    if (std::abs(value) < 1e-12) {
        return QStringLiteral("0");
    }
    return QString::number(value, 'g', 5);
}

QString formatDeltaTime(double seconds)
{
    const double absSec = std::abs(seconds);
    if (absSec >= 1.0) {
        return QStringLiteral("%1 s").arg(QString::number(seconds, 'f', 3));
    }
    if (absSec >= 1e-3) {
        return QStringLiteral("%1 ms").arg(QString::number(seconds * 1000.0, 'f', 1));
    }
    if (absSec > 1e-9) {
        return QStringLiteral("%1 us").arg(QString::number(seconds * 1e6, 'f', 1));
    }
    return QStringLiteral("0.000 s");
}

QString formatFrequency(double hz)
{
    if (hz >= 1000.0) {
        return QStringLiteral("%1 kHz").arg(QString::number(hz / 1000.0, 'f', 2));
    }
    return QStringLiteral("%1 Hz").arg(QString::number(hz, 'f', 2));
}

bool nearestPointY(const QVector<QPointF> &points, double targetX, double *outY)
{
    if (points.isEmpty() || !outY) {
        return false;
    }

    bool found = false;
    double bestDist = std::numeric_limits<double>::max();
    double bestY = 0.0;
    for (const QPointF &pt : points) {
        if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
            continue;
        }
        const double dist = std::abs(pt.x() - targetX);
        if (!found || dist < bestDist) {
            found = true;
            bestDist = dist;
            bestY = pt.y();
        }
    }
    if (found) {
        *outY = bestY;
    }
    return found;
}

} // namespace

PlotMeasurementOverlay::PlotMeasurementOverlay(FluentQt::RealtimePlotWidget *plot)
    : QWidget(plot), m_plot(plot), m_recomputeTimer(new QTimer(this))
{
    setObjectName(QStringLiteral("plotMeasurementOverlay"));
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);

    m_recomputeTimer->setSingleShot(true);
    m_recomputeTimer->setInterval(50);
    connect(m_recomputeTimer, &QTimer::timeout, this, [this]() {
        computeSummary();
        update();
        emit measurementChanged();
    });

    if (m_plot) {
        setGeometry(m_plot->rect());
        raise();
        show();
        m_plot->installEventFilter(this);

        connect(m_plot, &FluentQt::RealtimePlotWidget::samplesChanged, this,
                &PlotMeasurementOverlay::scheduleRecompute);
        connect(m_plot, &FluentQt::RealtimePlotWidget::rangeChanged, this, &PlotMeasurementOverlay::scheduleRecompute);
        connect(m_plot, &FluentQt::RealtimePlotWidget::seriesChanged, this, &PlotMeasurementOverlay::scheduleRecompute);
        connect(m_plot, &FluentQt::RealtimePlotWidget::appearanceChanged, this,
                &PlotMeasurementOverlay::scheduleRecompute);
    }

    connect(FluentQt::ThemeManager::instance(), &FluentQt::ThemeManager::effectiveThemeChanged, this,
            [this](FluentQt::Theme) { update(); });

    computeSummary();
}

void PlotMeasurementOverlay::setTimeSecondsMapper(TimeSecondsMapper mapper)
{
    m_timeSecondsMapper = std::move(mapper);
    recomputeImmediate();
}

void PlotMeasurementOverlay::setCursorModeEnabled(bool enabled)
{
    if (m_cursorModeEnabled == enabled) {
        return;
    }
    m_cursorModeEnabled = enabled;
    if (!m_cursorModeEnabled) {
        m_draggingCursor = DragTarget::None;
    }
    update();
    emit cursorModeChanged(m_cursorModeEnabled);
}

bool PlotMeasurementOverlay::isCursorModeEnabled() const { return m_cursorModeEnabled; }

void PlotMeasurementOverlay::setCursorA(double x)
{
    if (!std::isfinite(x)) {
        return;
    }
    if (m_hasCursorA && qFuzzyCompare(m_cursorAX + 1.0, x + 1.0)) {
        return;
    }
    m_hasCursorA = true;
    m_cursorAX = x;
    recomputeImmediate();
}

void PlotMeasurementOverlay::setCursorB(double x)
{
    if (!std::isfinite(x)) {
        return;
    }
    if (m_hasCursorB && qFuzzyCompare(m_cursorBX + 1.0, x + 1.0)) {
        return;
    }
    m_hasCursorB = true;
    m_cursorBX = x;
    recomputeImmediate();
}

void PlotMeasurementOverlay::clearCursors()
{
    const bool hadCursors = m_hasCursorA || m_hasCursorB;
    m_hasCursorA = false;
    m_hasCursorB = false;
    m_cursorAX = 0.0;
    m_cursorBX = 0.0;
    m_draggingCursor = DragTarget::None;
    if (hadCursors) {
        recomputeImmediate();
    } else {
        update();
    }
}

void PlotMeasurementOverlay::addEventMarker(double x, const QString &label, const QColor &color, qint64 recordId)
{
    if (!std::isfinite(x)) {
        return;
    }
    m_eventMarkers.append(PlotEventMarker{x, label, color, recordId});
    update();
}

void PlotMeasurementOverlay::setEventMarkers(const QVector<PlotEventMarker> &markers)
{
    m_eventMarkers.clear();
    m_eventMarkers.reserve(markers.size());
    for (const PlotEventMarker &marker : markers) {
        if (std::isfinite(marker.x)) {
            m_eventMarkers.append(marker);
        }
    }
    update();
}

void PlotMeasurementOverlay::clearEventMarkers()
{
    if (m_eventMarkers.isEmpty()) {
        return;
    }
    m_eventMarkers.clear();
    update();
}

QVector<PlotMeasurementOverlay::PlotEventMarker> PlotMeasurementOverlay::eventMarkers() const { return m_eventMarkers; }

bool PlotMeasurementOverlay::hasCursorA() const { return m_hasCursorA; }

bool PlotMeasurementOverlay::hasCursorB() const { return m_hasCursorB; }

double PlotMeasurementOverlay::cursorAX() const { return m_cursorAX; }

double PlotMeasurementOverlay::cursorBX() const { return m_cursorBX; }

void PlotMeasurementOverlay::setActiveSeriesIndex(int seriesIndex)
{
    if (m_activeSeriesIndex == seriesIndex) {
        return;
    }
    m_activeSeriesIndex = seriesIndex;
    recomputeImmediate();
}

int PlotMeasurementOverlay::activeSeriesIndex() const { return m_activeSeriesIndex; }

void PlotMeasurementOverlay::setXIsSampleIndex(bool isSampleIndex)
{
    if (m_xIsSampleIndex == isSampleIndex) {
        return;
    }
    m_xIsSampleIndex = isSampleIndex;
    recomputeImmediate();
}

bool PlotMeasurementOverlay::xIsSampleIndex() const { return m_xIsSampleIndex; }

void PlotMeasurementOverlay::refresh() { recomputeImmediate(); }

QRectF PlotMeasurementOverlay::plotRect() const
{
    if (!m_plot) {
        return {};
    }
    return QRectF(m_plot->rect()).adjusted(58, 18, m_plot->areValueTagsVisible() ? -58 : -18, -42);
}

void PlotMeasurementOverlay::viewXRange(double *xMin, double *xMax) const
{
    if (!m_plot) {
        if (xMin) {
            *xMin = 0.0;
        }
        if (xMax) {
            *xMax = 1.0;
        }
        return;
    }

    if (!m_plot->autoScroll()) {
        if (xMin) {
            *xMin = m_plot->xMinimum();
        }
        if (xMax) {
            *xMax = m_plot->xMaximum();
        }
        return;
    }

    double earliestForMax = std::numeric_limits<double>::max();
    double latest = std::numeric_limits<double>::lowest();
    double earliestForMin = std::numeric_limits<double>::max();
    bool hasData = false;

    const int count = m_plot->seriesCount();
    for (int i = 0; i < count; ++i) {
        if (!m_plot->isSeriesVisible(i)) {
            continue;
        }
        const QVector<QPointF> pts = m_plot->points(i);
        if (pts.isEmpty()) {
            continue;
        }
        hasData = true;
        earliestForMax = qMin(earliestForMax, pts.first().x());
        latest = qMax(latest, pts.last().x());

        bool monotonic = true;
        for (int p = 1; p < pts.size(); ++p) {
            if (pts.at(p).x() < pts.at(p - 1).x()) {
                monotonic = false;
                break;
            }
        }
        earliestForMin = monotonic ? qMin(earliestForMin, pts.first().x()) : std::numeric_limits<double>::lowest();
    }

    const double maxVal = (latest == std::numeric_limits<double>::lowest())
                              ? 1.0
                              : (latest > earliestForMax ? latest : earliestForMax + 1.0);
    if (!hasData) {
        earliestForMin = 0.0;
    }
    const double minVal = qMax(earliestForMin, maxVal - m_plot->visibleSpan());

    if (xMin) {
        *xMin = minVal;
    }
    if (xMax) {
        *xMax = maxVal;
    }
}

double PlotMeasurementOverlay::viewXMinimum() const
{
    double xMin = 0.0;
    viewXRange(&xMin, nullptr);
    return xMin;
}

double PlotMeasurementOverlay::viewXMaximum() const
{
    double xMax = 1.0;
    viewXRange(nullptr, &xMax);
    return xMax;
}

double PlotMeasurementOverlay::xToPixel(double dataX, const QRectF &plot, double xMin, double xMax) const
{
    const double xRange = qMax(kMinimumRange, xMax - xMin);
    return plot.left() + (dataX - xMin) / xRange * plot.width();
}

double PlotMeasurementOverlay::pixelToX(double pixelX, const QRectF &plot, double xMin, double xMax) const
{
    const double xRange = qMax(kMinimumRange, xMax - xMin);
    return xMin + (pixelX - plot.left()) / qMax<double>(1.0, plot.width()) * xRange;
}

int PlotMeasurementOverlay::resolvedSeriesIndex() const
{
    if (!m_plot) {
        return -1;
    }
    const int count = m_plot->seriesCount();
    if (m_activeSeriesIndex >= 0 && m_activeSeriesIndex < count && m_plot->isSeriesVisible(m_activeSeriesIndex) &&
        !m_plot->points(m_activeSeriesIndex).isEmpty()) {
        return m_activeSeriesIndex;
    }
    for (int i = 0; i < count; ++i) {
        if (m_plot->isSeriesVisible(i) && !m_plot->points(i).isEmpty()) {
            return i;
        }
    }
    if (m_activeSeriesIndex >= 0 && m_activeSeriesIndex < count && m_plot->isSeriesVisible(m_activeSeriesIndex)) {
        return m_activeSeriesIndex;
    }
    for (int i = 0; i < count; ++i) {
        if (m_plot->isSeriesVisible(i)) {
            return i;
        }
    }
    return -1;
}

double PlotMeasurementOverlay::mapTimeSeconds(double x) const
{
    return m_timeSecondsMapper ? m_timeSecondsMapper(x) : x;
}

void PlotMeasurementOverlay::scheduleRecompute()
{
    m_summaryDirty = true;
    if (window() && window()->isMinimized()) {
        return;
    }
    if (!m_recomputeTimer->isActive()) {
        m_recomputeTimer->start();
    }
}

void PlotMeasurementOverlay::recomputeImmediate()
{
    if (m_recomputeTimer->isActive()) {
        m_recomputeTimer->stop();
    }
    m_summaryDirty = true;
    computeSummary();
    update();
    emit measurementChanged();
}

void PlotMeasurementOverlay::computeSummary() const
{
    MeasurementSummary s;
    s.hasCursorA = m_hasCursorA;
    s.hasCursorB = m_hasCursorB;
    s.cursorAX = m_cursorAX;
    s.cursorBX = m_cursorBX;

    const int seriesIndex = resolvedSeriesIndex();
    QVector<QPointF> pts;
    if (m_plot && seriesIndex >= 0) {
        s.seriesName = m_plot->seriesName(seriesIndex);
        pts = m_plot->points(seriesIndex);
    }

    if (m_hasCursorA) {
        nearestPointY(pts, m_cursorAX, &s.cursorAY);
    }
    if (m_hasCursorB) {
        nearestPointY(pts, m_cursorBX, &s.cursorBY);
    }

    double rangeMin = 0.0;
    double rangeMax = 1.0;
    if (m_hasCursorA && m_hasCursorB) {
        s.deltaX = m_cursorBX - m_cursorAX;
        s.deltaTimeSec = mapTimeSeconds(m_cursorBX) - mapTimeSeconds(m_cursorAX);
        s.frequencyHz = std::abs(s.deltaTimeSec) > 1e-9 ? 1.0 / std::abs(s.deltaTimeSec) : 0.0;
        s.deltaY = s.cursorBY - s.cursorAY;
        rangeMin = qMin(m_cursorAX, m_cursorBX);
        rangeMax = qMax(m_cursorAX, m_cursorBX);
    } else {
        viewXRange(&rangeMin, &rangeMax);
    }

    if (!pts.isEmpty()) {
        int count = 0;
        double minY = std::numeric_limits<double>::max();
        double maxY = std::numeric_limits<double>::lowest();
        double sumY = 0.0;
        double firstX = 0.0;
        double lastX = 0.0;
        for (const QPointF &pt : pts) {
            if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) {
                continue;
            }
            if (pt.x() < rangeMin || pt.x() > rangeMax) {
                continue;
            }
            if (count == 0) {
                firstX = pt.x();
            }
            lastX = pt.x();
            minY = qMin(minY, pt.y());
            maxY = qMax(maxY, pt.y());
            sumY += pt.y();
            ++count;
        }
        if (count > 0) {
            s.hasStats = true;
            s.sampleCount = count;
            s.min = minY;
            s.max = maxY;
            s.avg = sumY / static_cast<double>(count);
            s.peakToPeak = maxY - minY;
            if (count >= 2) {
                const double spanSec = std::abs(mapTimeSeconds(lastX) - mapTimeSeconds(firstX));
                s.rateHz = spanSec > 1e-9 ? static_cast<double>(count - 1) / spanSec : 0.0;
            }
        }
    }

    m_summary = s;
    m_summaryDirty = false;
}

PlotMeasurementOverlay::MeasurementSummary PlotMeasurementOverlay::summary() const
{
    if (m_summaryDirty) {
        computeSummary();
    }
    return m_summary;
}

QString PlotMeasurementOverlay::formattedSummaryText() const
{
    const MeasurementSummary s = summary();
    QStringList parts;

    if (s.hasCursorA && s.hasCursorB) {
        QString ab;
        if (s.frequencyHz > 0.0) {
            ab = QStringLiteral("A/B: Δt %1 (%2) · ΔY %3")
                     .arg(formatDeltaTime(s.deltaTimeSec), formatFrequency(s.frequencyHz), formatValue(s.deltaY));
        } else {
            ab = QStringLiteral("A/B: ΔX %1 · ΔY %2").arg(formatValue(s.deltaX), formatValue(s.deltaY));
        }
        parts.append(ab);
    } else if (s.hasCursorA) {
        parts.append(QStringLiteral("A: X %1 / Y %2").arg(formatValue(s.cursorAX), formatValue(s.cursorAY)));
    } else if (s.hasCursorB) {
        parts.append(QStringLiteral("B: X %1 / Y %2").arg(formatValue(s.cursorBX), formatValue(s.cursorBY)));
    }

    if (s.hasStats) {
        const QString scope = (s.hasCursorA && s.hasCursorB) ? AppI18n::text("区间") : AppI18n::text("视窗");
        const QString prefix = s.seriesName.isEmpty() ? scope : QStringLiteral("%1 · %2").arg(s.seriesName, scope);
        parts.append(AppI18n::text("%1 %2 点: Min %3 / Max %4 / Avg %5 / Pk-Pk %6")
                         .arg(prefix)
                         .arg(s.sampleCount)
                         .arg(formatValue(s.min), formatValue(s.max), formatValue(s.avg), formatValue(s.peakToPeak)));
    }

    if (parts.isEmpty()) {
        return AppI18n::text("游标测量：开启游标模式或 Shift+左键设 A / Alt+左键设 B");
    }
    return parts.join(QStringLiteral("   |   "));
}

bool PlotMeasurementOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_plot || !m_plot) {
        return QWidget::eventFilter(watched, event);
    }

    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Show:
        setGeometry(m_plot->rect());
        raise();
        update();
        return false;

    case QEvent::MouseButtonPress: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() != Qt::LeftButton) {
            return false;
        }
        const QRectF plot = plotRect();
        const QPointF pos = mouseEventPos(mouseEvent);
        if (!plot.contains(pos)) {
            return false;
        }

        double xMin = 0.0;
        double xMax = 1.0;
        viewXRange(&xMin, &xMax);
        const double dataX = pixelToX(pos.x(), plot, xMin, xMax);
        const Qt::KeyboardModifiers mods = mouseEvent->modifiers();

        if (mods.testFlag(Qt::ShiftModifier) && !mods.testFlag(Qt::AltModifier)) {
            setCursorA(dataX);
            m_draggingCursor = DragTarget::CursorA;
            mouseEvent->accept();
            return true;
        }
        if (mods.testFlag(Qt::AltModifier) && !mods.testFlag(Qt::ShiftModifier)) {
            setCursorB(dataX);
            m_draggingCursor = DragTarget::CursorB;
            mouseEvent->accept();
            return true;
        }

        if (!m_cursorModeEnabled) {
            return false;
        }

        const double distA = m_hasCursorA ? std::abs(pos.x() - xToPixel(m_cursorAX, plot, xMin, xMax))
                                          : std::numeric_limits<double>::max();
        const double distB = m_hasCursorB ? std::abs(pos.x() - xToPixel(m_cursorBX, plot, xMin, xMax))
                                          : std::numeric_limits<double>::max();

        if (distA <= kCursorHitRadiusPx || distB <= kCursorHitRadiusPx) {
            m_draggingCursor = distA <= distB ? DragTarget::CursorA : DragTarget::CursorB;
        } else if (!m_hasCursorA) {
            setCursorA(dataX);
            m_draggingCursor = DragTarget::CursorA;
        } else if (!m_hasCursorB) {
            setCursorB(dataX);
            m_draggingCursor = DragTarget::CursorB;
        } else {
            const double dataDistA = std::abs(dataX - m_cursorAX);
            const double dataDistB = std::abs(dataX - m_cursorBX);
            if (dataDistA <= dataDistB) {
                setCursorA(dataX);
                m_draggingCursor = DragTarget::CursorA;
            } else {
                setCursorB(dataX);
                m_draggingCursor = DragTarget::CursorB;
            }
        }
        mouseEvent->accept();
        return true;
    }

    case QEvent::MouseMove: {
        if (m_draggingCursor == DragTarget::None) {
            return false;
        }
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (!mouseEvent->buttons().testFlag(Qt::LeftButton)) {
            m_draggingCursor = DragTarget::None;
            return false;
        }
        const QRectF plot = plotRect();
        const QPointF pos = mouseEventPos(mouseEvent);
        double xMin = 0.0;
        double xMax = 1.0;
        viewXRange(&xMin, &xMax);
        const double clampedPx = qBound(plot.left(), pos.x(), plot.right());
        const double dataX = pixelToX(clampedPx, plot, xMin, xMax);
        if (m_draggingCursor == DragTarget::CursorA) {
            setCursorA(dataX);
        } else if (m_draggingCursor == DragTarget::CursorB) {
            setCursorB(dataX);
        }
        mouseEvent->accept();
        return true;
    }

    case QEvent::MouseButtonRelease: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (m_draggingCursor != DragTarget::None && mouseEvent->button() == Qt::LeftButton) {
            m_draggingCursor = DragTarget::None;
            mouseEvent->accept();
            return true;
        }
        return false;
    }

    case QEvent::MouseButtonDblClick: {
        auto *mouseEvent = static_cast<QMouseEvent *>(event);
        if (mouseEvent->button() != Qt::LeftButton) {
            return false;
        }
        const QRectF plot = plotRect();
        const QPointF pos = mouseEventPos(mouseEvent);
        if (!plot.contains(pos)) {
            return false;
        }

        double xMin = 0.0;
        double xMax = 1.0;
        viewXRange(&xMin, &xMax);
        const double dataX = pixelToX(pos.x(), plot, xMin, xMax);

        qint64 bestRecordId = -1;
        double bestDistPx = 10.0;
        for (const PlotEventMarker &marker : m_eventMarkers) {
            if (marker.recordId < 0 || !std::isfinite(marker.x)) {
                continue;
            }
            const double px = xToPixel(marker.x, plot, xMin, xMax);
            const double distPx = std::abs(pos.x() - px);
            if (distPx <= bestDistPx) {
                bestDistPx = distPx;
                bestRecordId = marker.recordId;
            }
        }

        emit doubleClickedAtX(dataX, bestRecordId);
        mouseEvent->accept();
        return true;
    }

    default:
        return false;
    }
}

void PlotMeasurementOverlay::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    if (!m_plot || (!m_hasCursorA && !m_hasCursorB && m_eventMarkers.isEmpty())) {
        return;
    }

    const QRectF plot = plotRect();
    if (plot.width() <= 2.0 || plot.height() <= 2.0) {
        return;
    }

    double xMin = 0.0;
    double xMax = 1.0;
    viewXRange(&xMin, &xMax);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipRect(plot);

    const bool isDark = FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark;

    if (m_hasCursorA && m_hasCursorB) {
        const double pxA = xToPixel(m_cursorAX, plot, xMin, xMax);
        const double pxB = xToPixel(m_cursorBX, plot, xMin, xMax);
        const double left = qMin(pxA, pxB);
        const double right = qMax(pxA, pxB);
        if (right > plot.left() && left < plot.right()) {
            const QRectF band(left, plot.top(), right - left, plot.height());
            painter.fillRect(band, QColor(0, 159, 170, isDark ? 28 : 20));
        }
    }

    QVector<QRectF> occupiedBadges;
    const auto cursorBadgeRectFor = [&](double dataX) -> QRectF {
        const double px = xToPixel(dataX, plot, xMin, xMax);
        if (px < plot.left() - 24.0 || px > plot.right() + 24.0) {
            return {};
        }
        constexpr double badgeW = 20.0;
        constexpr double badgeH = 18.0;
        const double maxLeft = qMax(plot.left() + 2.0, plot.right() - badgeW - 2.0);
        const double badgeX = qBound(plot.left() + 2.0, px - badgeW * 0.5, maxLeft);
        return QRectF(badgeX, plot.top() + 4.0, badgeW, badgeH);
    };
    if (m_hasCursorA) {
        const QRectF rect = cursorBadgeRectFor(m_cursorAX);
        if (!rect.isEmpty()) {
            occupiedBadges.append(rect);
        }
    }
    if (m_hasCursorB) {
        const QRectF rect = cursorBadgeRectFor(m_cursorBX);
        if (!rect.isEmpty()) {
            occupiedBadges.append(rect);
        }
    }

    if (!m_eventMarkers.isEmpty()) {
        const QColor defaultMarkerColor = isDark ? QColor(251, 113, 133) : QColor(225, 29, 72);
        QFont markerFont = painter.font();
        markerFont.setPixelSize(11);
        markerFont.setBold(true);
        const QFontMetricsF fm(markerFont);

        constexpr double kMaxBadgeWidth = 112.0;
        constexpr double kBadgePadX = 6.0;
        constexpr double kBadgeHeight = 18.0;

        for (const PlotEventMarker &marker : m_eventMarkers) {
            if (!std::isfinite(marker.x) || marker.x < xMin || marker.x > xMax) {
                continue;
            }
            const double px = xToPixel(marker.x, plot, xMin, xMax);
            const QColor color = marker.color.isValid() ? marker.color : defaultMarkerColor;

            QPen markerPen(color, 1.5, Qt::DashDotLine);
            painter.setPen(markerPen);
            painter.drawLine(QPointF(px, plot.top()), QPointF(px, plot.bottom()));

            const QString trimmed = marker.label.trimmed();
            const QString rawText = trimmed.isEmpty() ? QStringLiteral("⚡") : QStringLiteral("⚡ %1").arg(trimmed);
            const QString elided = fm.elidedText(rawText, Qt::ElideRight, kMaxBadgeWidth - kBadgePadX * 2.0);
            const double badgeW = qBound(22.0, fm.horizontalAdvance(elided) + kBadgePadX * 2.0, kMaxBadgeWidth);
            const double maxLeft = qMax(plot.left() + 2.0, plot.right() - badgeW - 2.0);
            const double badgeX = qBound(plot.left() + 2.0, px - badgeW * 0.5, maxLeft);

            double badgeY = plot.top() + 4.0;
            for (int attempt = 0; attempt < 4; ++attempt) {
                const QRectF candidate(badgeX, badgeY, badgeW, kBadgeHeight);
                bool collides = false;
                for (const QRectF &occupied : occupiedBadges) {
                    if (candidate.adjusted(-2.0, -1.0, 2.0, 1.0).intersects(occupied)) {
                        collides = true;
                        break;
                    }
                }
                if (!collides || badgeY + kBadgeHeight * 2.0 + 3.0 > plot.bottom()) {
                    break;
                }
                badgeY += kBadgeHeight + 3.0;
            }

            const QRectF badgeRect(badgeX, badgeY, badgeW, kBadgeHeight);
            occupiedBadges.append(badgeRect);

            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawRoundedRect(badgeRect, kBadgeHeight * 0.5, kBadgeHeight * 0.5);

            painter.setFont(markerFont);
            const double luma = 0.299 * color.redF() + 0.587 * color.greenF() + 0.114 * color.blueF();
            painter.setPen(luma > 0.62 ? QColor(24, 24, 27) : QColor(Qt::white));
            painter.drawText(badgeRect.adjusted(kBadgePadX, 0.0, -kBadgePadX, 0.0), Qt::AlignCenter, elided);
        }
    }

    const auto drawCursor = [&](double dataX, const QColor &color, const QString &badge) {
        const double px = xToPixel(dataX, plot, xMin, xMax);
        if (px < plot.left() - 24.0 || px > plot.right() + 24.0) {
            return;
        }

        QPen linePen(color, 1.5, Qt::DashLine);
        painter.setPen(linePen);
        painter.drawLine(QPointF(px, plot.top()), QPointF(px, plot.bottom()));

        constexpr double badgeW = 20.0;
        constexpr double badgeH = 18.0;
        const double maxLeft = qMax(plot.left() + 2.0, plot.right() - badgeW - 2.0);
        const double badgeX = qBound(plot.left() + 2.0, px - badgeW * 0.5, maxLeft);
        const QRectF badgeRect(badgeX, plot.top() + 4.0, badgeW, badgeH);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(badgeRect, 4.0, 4.0);

        QFont badgeFont = painter.font();
        badgeFont.setPixelSize(11);
        badgeFont.setBold(true);
        painter.setFont(badgeFont);
        painter.setPen(Qt::white);
        painter.drawText(badgeRect, Qt::AlignCenter, badge);
    };

    if (m_hasCursorA) {
        drawCursor(m_cursorAX, QColor(0, 159, 170), QStringLiteral("A"));
    }
    if (m_hasCursorB) {
        drawCursor(m_cursorBX, QColor(217, 119, 6), QStringLiteral("B"));
    }
}
