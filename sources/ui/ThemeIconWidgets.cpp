/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 */

#include "ui/ButtonFeedback.h"
#include "ThemeIconWidgets.h"
#include "Settings.h"
#include "options/MLOptions.h"

#include <algorithm>

#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFontMetrics>
#include <QIcon>
#include <QLayout>
#include <QLayoutItem>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QSizePolicy>
#include <QStyleOptionToolButton>
#include <QVector>
#include <QWidget>

#include "BusyIndicator.h"
#include "FlowLayout.h"
#include "IconUtils.h"
#include "SvgRasterCache.h"

namespace Mattermost {
namespace {

constexpr qreal RestingOpacity = 0.8;
constexpr int BusyIndicatorExtent = 18;
constexpr qreal FormattingToolbarOpticalScale = 1.28;
constexpr int FormattingToolbarButtonPadding = 8;
constexpr int FormattingToolbarHorizontalPadding = 10;
constexpr char FormattingToolbarFlowProperty[] =
    "_matterleast_formatting_toolbar_flow";

QString tintKey(const QColor& color)
{
    return color.name(QColor::HexArgb);
}

bool isFormattingToolbarIcon(const QString& objectName)
{
    return objectName == QStringLiteral("formatLinkButton")
        || objectName == QStringLiteral("formatImageButton")
        || objectName == QStringLiteral("formatBulletListButton")
        || objectName == QStringLiteral("formatNumberedListButton")
        || objectName == QStringLiteral("messagePriorityButton");
}

bool isFormattingToolbar(const QWidget* widget)
{
    return widget && widget->objectName() == QStringLiteral("formattingToolbar");
}

void ensureFormattingToolbarFlowLayout(QWidget* toolbar)
{
    if (!isFormattingToolbar(toolbar)
        || toolbar->property(FormattingToolbarFlowProperty).toBool()) {
        return;
    }

    QLayout* oldLayout = toolbar->layout();
    if (!oldLayout) {
        return;
    }

    // A fixed QHBoxLayout cannot satisfy all fixed-size formatting buttons once
    // the composer gets narrower than their combined width. Preserve the same
    // button order but let the already shared FlowLayout wrap whole buttons onto
    // another row instead of squeezing their geometries into each other.
    QVector<QLayoutItem*> buttonItems;
    while (QLayoutItem* item = oldLayout->takeAt(0)) {
        if (item->widget()) {
            buttonItems.push_back(item);
        } else {
            // The horizontal layout may contain a trailing stretch/spacer. It
            // has no meaning in a wrapping layout and would create blank rows.
            delete item;
        }
    }

    const QString layoutName = oldLayout->objectName();
    delete oldLayout;

    auto* flow = new FlowLayout(toolbar, 0, 1);
    flow->setObjectName(layoutName);
    for (QLayoutItem* item : buttonItems) {
        flow->addItem(item);
    }

    QSizePolicy policy = toolbar->sizePolicy();
    policy.setVerticalPolicy(QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    toolbar->setSizePolicy(policy);
    toolbar->setProperty(FormattingToolbarFlowProperty, true);
    toolbar->updateGeometry();
}

int formattingToolbarOpticalExtent(const QWidget& widget)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 8, 0)
    const int capHeight = widget.fontMetrics().capHeight();
#else
    const int capHeight = widget.fontMetrics().height() * 3 / 4;
#endif
    return std::max(1, qRound(capHeight * FormattingToolbarOpticalScale));
}

void syncFormattingButtonFont(QAbstractButton* button, const QFont& toolbarFont)
{
    if (!button) {
        return;
    }

    // Individual toolbar buttons carry local traits (bold/italic/strike), but
    // their size must follow the toolbar font. Designer-local fonts otherwise
    // stop inheriting application font scaling and drift away from SVG icons.
    QFont font = toolbarFont;
    const auto name = button->objectName();
    if (name == QStringLiteral("formatBoldButton")) font.setBold(true);
    if (name == QStringLiteral("formatItalicButton")) font.setItalic(true);
    if (name == QStringLiteral("formatStrikeButton")) font.setStrikeOut(true);
    if (button->font() != font) {
        button->setFont(font);
    }
}

void syncFormattingToolbarButtonGeometry(QWidget* toolbar)
{
    if (!isFormattingToolbar(toolbar)) {
        return;
    }

    // Setting a local font can synchronously deliver FontChange to siblings.
    if (toolbar->property("_mlSyncingFormatButtons").toBool())
        return;
    toolbar->setProperty("_mlSyncingFormatButtons", true);
    const QFont toolbarFont = toolbar->font();
    const QFontMetrics metrics(toolbarFont);
    const int buttonHeight = std::max(
        28, metrics.height() + FormattingToolbarButtonPadding);
    bool geometryChanged = false;

    const auto buttons = toolbar->findChildren<QAbstractButton*>(
        QString(), Qt::FindDirectChildrenOnly);
    for (QAbstractButton* button : buttons) {
        if (!button) {
            continue;
        }

        syncFormattingButtonFont(button, toolbarFont);
        if (isFormattingToolbarIcon(button->objectName())) {
            const int extent = formattingToolbarOpticalExtent(*button);
            if (button->iconSize() != QSize(extent, extent))
                button->setIconSize(QSize(extent, extent));
        }

        // Our custom-painted controls use the entire QWidget rect. Native
        // styles (notably macOS) may report a smaller push-button layout item
        // rect, expecting the widget's native frame/shadow to extend outside
        // it. FlowLayout would then undercount the row height and the toolbar
        // parent would clip the glyphs. Measure and place actual widget rects.
        if (!button->testAttribute(Qt::WA_LayoutUsesWidgetRect)) {
            button->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            button->updateGeometry();
            geometryChanged = true;
        }

        int buttonWidth = buttonHeight;
        if (!button->text().isEmpty()) {
            const QFontMetrics buttonMetrics(button->font());
            buttonWidth = std::max(
                buttonHeight,
                buttonMetrics.horizontalAdvance(button->text())
                    + FormattingToolbarHorizontalPadding);
        }

        const QSize target(buttonWidth, buttonHeight);
        if (button->minimumSize() != target
            || button->maximumSize() != target) {
            button->setMinimumSize(target);
            button->setMaximumSize(target);
            button->updateGeometry();
            geometryChanged = true;
        }
    }

    toolbar->setProperty("_mlSyncingFormatButtons", false);
    if (geometryChanged && toolbar->layout()) {
        toolbar->layout()->invalidate();
        toolbar->updateGeometry();
    }
}

void tintPixmap(QPixmap& pixmap, const QColor& color)
{
    if (pixmap.isNull()) {
        return;
    }

    const qreal dpr = std::max<qreal>(1.0, pixmap.devicePixelRatioF());
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(
        QRectF(0.0,
               0.0,
               pixmap.width() / dpr,
               pixmap.height() / dpr),
        color);
}

} // namespace

void followInterfaceFont(QWidget* context, std::function<void(const QFont&)> apply)
{
    // ApplicationFont installs the user's font before notifying widget observers.
    auto* option = MLOptions::instance()->optionObject<QString>(INTERFACE_FONT, QString());
    QObject::connect(option, &MLOptionObject::changed, context, [apply] {
        apply(QApplication::font());
    });
    apply(QApplication::font());
}

void trackFormattingToolbar(QWidget* toolbar)
{
    followInterfaceFont(toolbar, [toolbar](const QFont& font) {
        toolbar->setFont(font);
        syncFormattingToolbarButtonGeometry(toolbar);
    });
}

void sizeInterfaceAction(QAbstractButton* button, int icon, QSize control)
{
    followInterfaceFont(button, [button, icon, control](const QFont& font) {
        const int growth = qMax(0, QFontMetrics(font).height() - 20);
        button->setFont(font);
        button->setIconSize(QSize(icon + growth, icon + growth));
        if (control.isValid())
            button->setFixedSize(control + QSize(growth, growth));
    });
}

void ThemeToolButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    const bool tabClose = property(ThemeTabCloseProperty).toBool();
    paintButtonFeedback(painter, *this, property(ThemeIconToolbarProperty).toBool()
        ? ButtonSelection::Solid : ButtonSelection::Tinted, tabClose);
    QStyleOptionToolButton option;
    initStyleOption(&option);
    if (isChecked() && isEnabled() && selectionColor().isValid())
        option.palette.setColor(QPalette::ButtonText, palette().color(QPalette::Highlight));
    option.state &= ~(QStyle::State_MouseOver | QStyle::State_Sunken | QStyle::State_Raised);
    if (menu() && !text().isEmpty() && icon().isNull()) {
        const int extent = style()->pixelMetric(QStyle::PM_MenuButtonIndicator, &option, this);
        QStyleOption arrow = option;
        arrow.rect = QStyle::visualRect(layoutDirection(), rect(),
            QRect(width() - extent, (height() - extent) / 2, extent, extent));
        style()->drawPrimitive(QStyle::PE_IndicatorArrowDown, &arrow, &painter, this);
        option.rect = QStyle::visualRect(layoutDirection(), rect(), rect().adjusted(0, 0, -extent, 0));
    }
    style()->drawControl(QStyle::CE_ToolButtonLabel, &option, &painter, this);
}

ThemeIconButton::ThemeIconButton(QWidget* parent)
    : QPushButton(parent)
{
    setCursor(Qt::PointingHandCursor);
}

QString ThemeIconButton::symbolicResource() const
{
    const QString configuredResource = property(ThemeIconResourceProperty).toString();
    if (!configuredResource.isEmpty()) {
        return configuredResource;
    }
    if (objectName() == QStringLiteral("addEmojiButton")) {
        return QStringLiteral(":/icons/emoji");
    }
    if (objectName() == QStringLiteral("attachButton")) {
        return QStringLiteral(":/icons/paperclip");
    }
    if (objectName() == QStringLiteral("formatLinkButton")) {
        return QStringLiteral(":/icons/link");
    }
    if (objectName() == QStringLiteral("formatImageButton")) {
        return QStringLiteral(":/icons/image");
    }
    if (objectName() == QStringLiteral("formatBulletListButton")) {
        return QStringLiteral(":/icons/format-bullet-list");
    }
    if (objectName() == QStringLiteral("formatNumberedListButton")) {
        return QStringLiteral(":/icons/format-numbered-list");
    }
    if (objectName() == QStringLiteral("messagePriorityButton")) {
        return QStringLiteral(":/icons/message-priority");
    }
    return {};
}

bool ThemeIconButton::isBusy() const
{
    if (property(ThemeIconBusyProperty).toBool()) {
        return true;
    }
    return objectName() == QStringLiteral("attachButton")
        && (!property(ComposerBusyTextProperty).toString().isEmpty()
            || property(ComposerMessageLoadingProperty).toBool());
}

void ThemeIconButton::syncBusyAnimation()
{
    const bool busy = isBusy();
    if (busy == _busyAnimationAcquired) {
        update();
        return;
    }

    _busyAnimationAcquired = busy;
    if (busy) {
        BusyIndicator::Animation::instance().acquire(*this);
    } else {
        BusyIndicator::Animation::instance().release(*this);
    }
    update();
}

void ThemeIconButton::invalidateRenderedIcon()
{
    _renderedTint.clear();
    _renderedGlyphKey.clear();
    _renderedSize = {};
    _renderedPixmap = {};
    _renderedDprMilli = 0;
}

bool ThemeIconButton::event(QEvent* event)
{
    const QEvent::Type type = event ? event->type() : QEvent::None;
    const bool result = QPushButton::event(event);

    if ((type == QEvent::Polish || type == QEvent::ShowToParent
         || type == QEvent::ParentChange)
        && isFormattingToolbar(parentWidget())) {
        ensureFormattingToolbarFlowLayout(parentWidget());
        syncFormattingToolbarButtonGeometry(parentWidget());
    }

    if (type == QEvent::DynamicPropertyChange) {
        invalidateRenderedIcon();
        syncBusyAnimation();
    } else if (type == QEvent::PaletteChange
               || type == QEvent::ApplicationPaletteChange
               || type == QEvent::StyleChange
               || type == QEvent::FontChange
               || type == QEvent::ScreenChangeInternal) {
        invalidateRenderedIcon();
        if (isFormattingToolbar(parentWidget())) {
            syncFormattingToolbarButtonGeometry(parentWidget());
        }
        update();
    } else if (type == QEvent::Enter
               || type == QEvent::Leave
               || type == QEvent::EnabledChange) {
        update();
    }
    return result;
}

void ThemeIconButton::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);

    const bool toolbarAction = property(ThemeIconToolbarProperty).toBool();
    const QPalette currentPalette = toolbarAction ? palette()
        : (qApp ? qApp->palette() : palette());

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (isBusy()) {
        QColor busyColor = currentPalette.color(QPalette::WindowText);
        busyColor.setAlpha(190);
        const int indicatorExtent = BusyIndicatorExtent - 5;
        const QPixmap frame = BusyIndicator::Animation::instance().frame(
            indicatorExtent, busyColor, 2.0, devicePixelRatioF());
        painter.drawPixmap(
            QPointF((width() - indicatorExtent) / 2.0 + 2.5,
                    (height() - indicatorExtent) / 2.0 + 2.5),
            frame);
        return;
    }

    const QPalette::ColorGroup group = isEnabled() || toolbarAction
        ? QPalette::Active : QPalette::Disabled;
    const bool checkedToolbarAction = toolbarAction && isChecked();
    const bool inverted = checkedToolbarAction && !selectionColor().isValid();
    const bool subtext = property(ThemeIconSubtextProperty).toBool();
    QColor color = currentPalette.color(group, subtext ? QPalette::PlaceholderText : QPalette::ButtonText);
    if (checkedToolbarAction) {
        color = currentPalette.color(inverted ? QPalette::HighlightedText : QPalette::Highlight);
    } else if (isChecked() && isEnabled()) {
        color = currentPalette.color(QPalette::Highlight);
    }
    if (toolbarAction) {
        // Checked toolbar toggles use a persistent, contrasting selection
        // background. Mouse focus must not look like another checked toggle.
        color.setAlphaF((subtext ? color.alphaF() : 1.0) * (isEnabled() ? 1.0 : 0.35));
    } else if (!underMouse() && !isChecked()) {
        color.setAlphaF(color.alphaF() * RestingOpacity);
    }

    const auto selection = toolbarAction && property(ThemeIconFullSelectionProperty).toBool()
        ? ButtonSelection::FullRect : ButtonSelection::Solid;
    paintButtonFeedback(painter, *this, toolbarAction ? selection : ButtonSelection::None);

    const QString resource = symbolicResource();
    // Some toolbar glyphs are already supplied as symbolic QIcons by the
    // channel list or the platform style. Tint those masks exactly like SVGs.
    const QIcon suppliedIcon = toolbarAction && resource.isEmpty() ? icon() : QIcon();
    if (!resource.isEmpty() || !suppliedIcon.isNull()) {
        const QString glyphKey = suppliedIcon.isNull()
            ? resource : QString::number(suppliedIcon.cacheKey());
        const QSize targetSize = iconSize().isValid() ? iconSize() : QSize(24, 24);
        const qreal currentDpr = std::max<qreal>(1.0, devicePixelRatioF());
        const int currentDprMilli = qRound(currentDpr * 1000.0);
        const QString desiredTint = tintKey(color);
        if (_renderedTint != desiredTint
            || _renderedGlyphKey != glyphKey
            || _renderedSize != targetSize
            || _renderedDprMilli != currentDprMilli) {
            if (!suppliedIcon.isNull()) {
                const QSize deviceSize = targetSize * currentDpr;
                _renderedPixmap = suppliedIcon.pixmap(deviceSize);
                if (!_renderedPixmap.isNull()) {
                    if (_renderedPixmap.size() != deviceSize)
                        _renderedPixmap = _renderedPixmap.scaled(
                            deviceSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    _renderedPixmap.setDevicePixelRatio(currentDpr);
                    tintPixmap(_renderedPixmap, color);
                }
            } else if (toolbarAction || isFormattingToolbarIcon(objectName())) {
                _renderedPixmap = SvgRasterCache::instance().raster(
                    resource, targetSize, currentDpr);
                tintPixmap(_renderedPixmap, color);
            } else {
                _renderedPixmap =
                    IconUtils::tintedSymbolicIcon(resource, color).pixmap(targetSize);
            }
            _renderedTint = desiredTint;
            _renderedGlyphKey = glyphKey;
            _renderedSize = targetSize;
            _renderedDprMilli = currentDprMilli;
        }

        if (!_renderedPixmap.isNull()) {
            const qreal dpr = std::max<qreal>(
                1.0, _renderedPixmap.devicePixelRatioF());
            const QSizeF logicalSize(
                _renderedPixmap.width() / dpr,
                _renderedPixmap.height() / dpr);
            QPointF topLeft(
                (width() - logicalSize.width()) / 2.0,
                (height() - logicalSize.height()) / 2.0);
            if (toolbarAction) {
                // Avoid an additional fractional-device-pixel bitmap shift.
                topLeft = QPointF(qRound(topLeft.x() * dpr) / dpr,
                                  qRound(topLeft.y() * dpr) / dpr);
            }
            painter.drawPixmap(topLeft, _renderedPixmap);
            const int count = property(ThemeIconCountProperty).toInt();
            if (count > 0) {
                QFont badgeFont = font();
                badgeFont.setPixelSize(qBound(9, targetSize.height() / 2, 11));
                badgeFont.setBold(true);
                painter.setFont(badgeFont);
                const QFontMetrics metrics(badgeFont);
                const QString label = count > 99 ? QStringLiteral("99+") : QString::number(count);
                const int h = metrics.height() + 2;
                const int textWidth = metrics.horizontalAdvance(label);
                // Leave room for the pencil even with a wide interface font.
                const int w = qMin(qMin(width(), 34), qMax(h, textWidth + 6));
                // Overlap the empty corner below the pencil, keeping long labels inside the button.
                const QRect badge(qMin(width() - w, width() / 2 + 5),
                                  qMin(height() - h, height() / 2 + 4), w, h);
                painter.setPen(Qt::NoPen);
                painter.setBrush(currentPalette.brush(inverted
                    ? QPalette::HighlightedText : QPalette::Highlight));
                painter.drawRoundedRect(badge, h / 2., h / 2.);
                painter.setPen(currentPalette.color(inverted
                    ? QPalette::Highlight : QPalette::HighlightedText));
                if (textWidth > w - 6 && textWidth > 0) {
                    painter.translate(badge.x() + w / 2., badge.y());
                    painter.scale(qreal(qMax(1, w - 6)) / textWidth, 1);
                    painter.drawText(QRectF(-textWidth / 2., 0, textWidth, h), Qt::AlignCenter, label);
                } else {
                    painter.drawText(badge, Qt::AlignCenter, label);
                }
            }
        }
        return;
    }

    painter.setPen(color);
    painter.setFont(font());
    painter.drawText(rect(), Qt::AlignCenter, text());
}

} // namespace Mattermost
