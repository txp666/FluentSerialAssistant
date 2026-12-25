#include "app/view/dialog_button_normalizer.h"

#include <FluentQtWidgets/StyleSheet.h>

#include <QtWidgets/QPushButton>

namespace AppUi {

void configureDialogFooterButtons(QPushButton *secondary, QPushButton *primary, int minWidth)
{
    if (!secondary || !primary) {
        return;
    }

    const QString secondaryCss = QStringLiteral(
        "QPushButton[fqw=\"PushButton\"], QPushButton[fqw=\"PushButton\"][hasIcon=\"false\"] { padding: 0px 14px; }");
    const QString primaryCss = QStringLiteral(
        "QPushButton[fqw=\"PrimaryPushButton\"], QPushButton[fqw=\"PrimaryPushButton\"][hasIcon=\"false\"]"
        " { padding: 0px 14px; }");

    for (QPushButton *button : {secondary, primary}) {
        button->setAttribute(Qt::WA_LayoutUsesWidgetRect, true);
        button->setAttribute(Qt::WA_MacShowFocusRect, false);
        button->setFixedHeight(32);
    }

    FluentQt::FluentStyleSheet::setCustomStyleSheet(secondary, secondaryCss, secondaryCss);
    FluentQt::FluentStyleSheet::setCustomStyleSheet(primary, primaryCss, primaryCss);
    secondary->ensurePolished();
    primary->ensurePolished();

    const int secondaryW =
        qMax(secondary->sizeHint().width(), secondary->fontMetrics().horizontalAdvance(secondary->text()) + 32);
    const int primaryW =
        qMax(primary->sizeHint().width(), primary->fontMetrics().horizontalAdvance(primary->text()) + 32);
    const int pairW = qMax(minWidth, qMax(secondaryW, primaryW));
    secondary->setFixedWidth(pairW);
    primary->setFixedWidth(pairW);
}

} // namespace AppUi
