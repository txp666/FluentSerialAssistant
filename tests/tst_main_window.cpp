#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/core/plot_value_parser.h"
#include "app/core/terminal_color_rules.h"
#include "app/core/update_manager.h"
#include "app/view/main_window.h"
#include "app/view/plot_parser_dialog.h"
#include "app/view/terminal_color_dialog.h"
#include "app/view/update_dialog.h"

#include <FluentQtWidgets/Config.h>
#include <FluentQtWidgets/Dialogs/ColorDialog.h>
#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/Settings/SettingCard.h>
#include <FluentQtWidgets/StyleSheet.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/Label.h>
#include <FluentQtWidgets/Widgets/LineEdit.h>
#include <FluentQtWidgets/Widgets/ScrollArea.h>
#include <FluentQtWidgets/Window/FluentWindow.h>

#include <QtCore/QDir>
#include <QtCore/QScopeGuard>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QScreen>
#include <QtTest/QTest>
#include <QtWidgets/QAbstractButton>

class MainWindowTest : public QObject
{
    Q_OBJECT

  private slots:
    void initTestCase()
    {
        Q_INIT_RESOURCE(app);
        Q_INIT_RESOURCE(fluentqtwidgets);
        FluentQt::FluentConfig::instance()->setFileName(
            QDir(AppSettings::directoryPath()).filePath(QStringLiteral("fluent.json")));
    }

    // As in the Gallery, the window's background (Mica on Windows 11) shows through the title bar
    // and, under the page layer's translucent white, between the cards. A transparent window colour
    // stands in for Mica, which the test platforms do not have.
    void windowBackgroundShowsBetweenTheCards()
    {
        MainWindow window;
        window.setCustomBackgroundColor(Qt::transparent, Qt::transparent);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        for (auto *area : window.findChildren<FluentQt::ScrollArea *>()) {
            QVERIFY2(!area->viewport()->autoFillBackground(), area->metaObject()->className());
            QVERIFY2(!area->widget() || !area->widget()->autoFillBackground(), area->metaObject()->className());
        }

        const QImage image = window.grab().toImage();
        const qreal ratio = image.devicePixelRatio();
        const auto alphaAt = [&image, ratio](const QPoint &point) {
            return image.pixelColor((QPointF(point) * ratio).toPoint()).alpha();
        };
        QCOMPARE(alphaAt(QPoint(window.width() / 2, 2)), 0);
        QWidget *page = nullptr;
        for (auto *view : window.findChildren<QWidget *>(QStringLiteral("appPageView"))) {
            if (view->isVisible()) {
                page = view;
            }
        }
        QVERIFY(page != nullptr);
        // The page's bottom margin, below its cards.
        const int margin = alphaAt(page->mapTo(&window, QPoint(page->width() / 2, page->height() - 4)));
        QVERIFY2(margin > 0 && margin < 255, qPrintable(QString::number(margin)));
    }

    // The window follows the saved Mica setting, which the settings page switches on Windows only.
    // Mica needs Windows 11; elsewhere the window stays without it and the switch is disabled.
    void micaFollowsTheSetting()
    {
        auto *config = FluentQt::FluentConfig::instance();
        const bool original = config->isMicaEnabled();
        const auto restore = qScopeGuard([config, original]() { config->setMicaEnabled(original); });
        const bool available = FluentQt::isMicaEffectAvailable();

        config->setMicaEnabled(true);
        MainWindow window;
        QCOMPARE(window.isMicaEffectEnabled(), available);
        config->setMicaEnabled(false);
        QVERIFY(!window.isMicaEffectEnabled());

        auto *card = window.findChild<FluentQt::SwitchSettingCard *>(QStringLiteral("micaEffectCard"));
#ifdef Q_OS_WIN
        QVERIFY(card);
        QCOMPARE(card->isEnabled(), available);
        QVERIFY(!card->isChecked());
        if (available) {
            card->setChecked(true);
            QVERIFY(config->isMicaEnabled());
            QVERIFY(window.isMicaEffectEnabled());
        }
#else
        QVERIFY(!card);
#endif
    }

    // The offscreen screen is 800 pixels wide, narrower than the window's preferred minimum size.
    void sizeStaysWithinTheScreen()
    {
        MainWindow window;
        QScreen *screen = window.screen();
        QVERIFY(screen != nullptr);
        const QRect available = screen->availableGeometry();
        const QSize expectedMinimum = QSize(1040, 700).boundedTo(available.size());
        QCOMPARE(window.minimumSize(), expectedMinimum);
        QCOMPARE(window.size(), QSize(1120, 900).boundedTo(available.size()));
        QVERIFY(available.contains(window.geometry()));

        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCOMPARE(window.minimumSize(), expectedMinimum);
        QVERIFY(available.contains(window.geometry()));
    }

    void aShownWindowIsFittedIntoAScreenTooSmallForIt()
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QScreen *screen = window.screen();
        QVERIFY(screen != nullptr);
        const QRect available = screen->availableGeometry();
        // As the window would be when it comes from a larger screen.
        window.setMinimumSize(QSize(0, 0));
        window.setGeometry(QRect(available.topLeft() + QPoint(200, 150), available.size() + QSize(400, 300)));
        QTRY_COMPARE(window.size(), available.size() + QSize(400, 300));
        emit screen->availableGeometryChanged(available);
        QTRY_VERIFY(available.contains(window.frameGeometry()));
        QCOMPARE(window.frameGeometry().size(), available.size());
    }

    void allPopupDialogsKeepIdenticalActionButtonSizesAndAlignment_data()
    {
        QTest::addColumn<QString>("locale");
        QTest::addColumn<int>("theme");
        QTest::newRow("zh_CN-light") << QStringLiteral("zh_CN") << static_cast<int>(FluentQt::Theme::Light);
        QTest::newRow("zh_CN-dark") << QStringLiteral("zh_CN") << static_cast<int>(FluentQt::Theme::Dark);
        QTest::newRow("en_US-light") << QStringLiteral("en_US") << static_cast<int>(FluentQt::Theme::Light);
        QTest::newRow("en_US-dark") << QStringLiteral("en_US") << static_cast<int>(FluentQt::Theme::Dark);
    }

    void allPopupDialogsKeepIdenticalActionButtonSizesAndAlignment()
    {
        QFETCH(QString, locale);
        QFETCH(int, theme);

        auto *config = FluentQt::FluentConfig::instance();
        const QString originalLocale = config->localeName();
        const FluentQt::Theme originalTheme = FluentQt::ThemeManager::instance()->theme();
        const auto restore = qScopeGuard([originalLocale, originalTheme]() {
            AppI18n::applyLocale(originalLocale);
            FluentQt::ThemeManager::instance()->setTheme(originalTheme);
        });

        AppI18n::applyLocale(locale);
        FluentQt::ThemeManager::instance()->setTheme(static_cast<FluentQt::Theme>(theme));

        const auto colorDelta = [](const QColor &a, const QColor &b) {
            return qMax(qAbs(a.red() - b.red()), qMax(qAbs(a.green() - b.green()), qAbs(a.blue() - b.blue())));
        };

        const auto verifyDialogButtons = [&colorDelta](QDialog &dialog, QAbstractButton *yes, QAbstractButton *cancel,
                                                       const char *dialogName) {
            dialog.show();
            QCoreApplication::processEvents();
            FluentQt::StyleSheetManager::instance()->ensureUpdated(&dialog);
            QCoreApplication::processEvents();
            QVERIFY2(yes != nullptr, dialogName);
            QVERIFY2(cancel != nullptr, dialogName);
            QVERIFY2(yes->isVisible(), dialogName);
            QVERIFY2(cancel->isVisible(), dialogName);
            QCOMPARE(yes->height(), 32);
            QCOMPARE(cancel->height(), 32);
            QCOMPARE(yes->size(), cancel->size());
            QCOMPARE(yes->mapTo(&dialog, QPoint(0, 0)).y(), cancel->mapTo(&dialog, QPoint(0, 0)).y());

            QWidget *container = yes->parentWidget();
            QVERIFY2(container != nullptr, dialogName);
            QCOMPARE(cancel->parentWidget(), container);
            const QImage img = container->grab().toImage();
            const qreal dpr = img.devicePixelRatio();
            const QRect yesRect = yes->geometry();
            const QRect cancelRect = cancel->geometry();
            const int gapLeft = qMin(yesRect.right(), cancelRect.right());
            const int gapRight = qMax(yesRect.left(), cancelRect.left());
            const int midX = qBound(0, qRound(((gapLeft + gapRight) / 2.0) * dpr), img.width() - 1);
            const int midY = qBound(0, qRound(yesRect.center().y() * dpr), img.height() - 1);
            const QColor bg = img.pixelColor(midX, midY);

            struct VisualBounds
            {
                bool found = false;
                int top = -1;
                int bottom = -1;
                int width = -1;
            };

            const auto measureBounds = [&img, dpr, &bg, &colorDelta](const QRect &btnRect) {
                VisualBounds result;
                const int sampleX = qBound(0, qRound((btnRect.left() + btnRect.width() / 6.0) * dpr), img.width() - 1);
                const int yStart = qMax(0, qRound((btnRect.top() - 2) * dpr));
                const int yEnd = qMin(img.height() - 1, qRound((btnRect.bottom() + 2) * dpr));
                int top = -1;
                int bottom = -1;
                for (int y = yStart; y <= yEnd; ++y) {
                    if (colorDelta(img.pixelColor(sampleX, y), bg) >= 28) {
                        if (top < 0) {
                            top = y;
                        }
                        bottom = y;
                    }
                }

                const int sampleY = qBound(0, qRound(btnRect.center().y() * dpr), img.height() - 1);
                const int xStart = qMax(0, qRound((btnRect.left() - 2) * dpr));
                const int xEnd = qMin(img.width() - 1, qRound((btnRect.right() + 2) * dpr));
                int left = -1;
                int right = -1;
                for (int x = xStart; x <= xEnd; ++x) {
                    if (colorDelta(img.pixelColor(x, sampleY), bg) >= 28) {
                        if (left < 0) {
                            left = x;
                        }
                        right = x;
                    }
                }

                result.found = top >= 0 && bottom >= 0 && left >= 0 && right >= 0;
                result.top = top;
                result.bottom = bottom;
                result.width = result.found ? (right - left + 1) : -1;
                return result;
            };

            const VisualBounds yesVis = measureBounds(yesRect);
            const VisualBounds cancelVis = measureBounds(cancelRect);
            QVERIFY2(yesVis.found, dialogName);
            QVERIFY2(cancelVis.found, dialogName);
            QCOMPARE(yesVis.top, cancelVis.top);
            QCOMPARE(yesVis.bottom, cancelVis.bottom);
            QCOMPARE(yesVis.width, cancelVis.width);

            dialog.hide();
            QCoreApplication::processEvents();
        };

        {
            FluentQt::Dialog dialog(AppI18n::text("重命名会话"), AppI18n::text("输入会话别名（留空恢复默认名称）"));
            dialog.yesButton()->setText(AppI18n::text("确定"));
            dialog.cancelButton()->setText(AppI18n::text("取消"));
            verifyDialogButtons(dialog, dialog.yesButton(), dialog.cancelButton(), "FluentQt::Dialog");
        }

        {
            FluentQt::MessageBox dialog(AppI18n::text("确认关闭会话"),
                                        AppI18n::text("该会话正在连接或传输数据，确定断开并关闭吗？"));
            dialog.yesButton()->setText(AppI18n::text("确定"));
            dialog.cancelButton()->setText(AppI18n::text("取消"));
            verifyDialogButtons(dialog, dialog.yesButton(), dialog.cancelButton(), "FluentQt::MessageBox");
        }

        {
            FluentQt::MessageBoxBase dialog;
            dialog.setWindowTitle(AppI18n::text("重命名会话"));
            dialog.view()->setMinimumWidth(360);
            auto *titleLabel = new FluentQt::SubtitleLabel(AppI18n::text("重命名会话"), dialog.view());
            auto *hintLabel = new FluentQt::BodyLabel(AppI18n::text("输入会话别名（留空恢复默认名称）"), dialog.view());
            hintLabel->setWordWrap(true);
            auto *aliasEdit = new FluentQt::LineEdit(dialog.view());
            aliasEdit->setObjectName(QStringLiteral("sessionAliasEdit"));
            aliasEdit->setFixedHeight(34);
            aliasEdit->setPlaceholderText(AppI18n::text("会话 1"));
            dialog.viewLayout()->addWidget(titleLabel);
            dialog.viewLayout()->addWidget(hintLabel);
            dialog.viewLayout()->addWidget(aliasEdit);
            dialog.yesButton()->setText(AppI18n::text("确定"));
            dialog.cancelButton()->setText(AppI18n::text("取消"));
            verifyDialogButtons(dialog, dialog.yesButton(), dialog.cancelButton(), "RenameSessionMessageBoxBase");
            if (locale == QStringLiteral("zh_CN")) {
                QCOMPARE(dialog.yesButton()->width(), 149);
                QCOMPARE(dialog.cancelButton()->width(), 149);
            }
        }

        {
            AppUpdate::UpdateManager manager;
            UpdateDialog dialog(&manager);
            dialog.yesButton()->setEnabled(true);
            verifyDialogButtons(dialog, dialog.yesButton(), dialog.cancelButton(), "UpdateDialog");
        }

        {
            FluentQt::ColorDialog dialog(QColor(QStringLiteral("#009faa")), AppI18n::text("选择颜色"));
            verifyDialogButtons(dialog, dialog.yesButton(), dialog.cancelButton(), "FluentQt::ColorDialog");
            QCOMPARE(dialog.yesButton()->size(), QSize(213, 32));
            QCOMPARE(dialog.cancelButton()->size(), QSize(213, 32));
            QCOMPARE(dialog.yesButton()->geometry().left(), 24);
            QCOMPARE(dialog.cancelButton()->geometry().right(), dialog.buttonGroup()->width() - 1 - 24);
        }

        {
            PlotParserDialog dialog(AppPlot::ParserConfig{}, nullptr, false);
            auto *apply = dialog.findChild<QAbstractButton *>(QStringLiteral("plotApplyButton"));
            auto *cancel = dialog.findChild<QAbstractButton *>(QStringLiteral("plotCancelButton"));
            verifyDialogButtons(dialog, apply, cancel, "PlotParserDialog");
        }

        {
            TerminalColorDialog dialog(AppTerminal::ColorConfig{});
            auto *apply = dialog.findChild<QAbstractButton *>(QStringLiteral("terminalColorApplyButton"));
            auto *cancel = dialog.findChild<QAbstractButton *>(QStringLiteral("terminalColorCancelButton"));
            verifyDialogButtons(dialog, apply, cancel, "TerminalColorDialog");
        }
    }
};

QTEST_MAIN(MainWindowTest)
#include "tst_main_window.moc"
