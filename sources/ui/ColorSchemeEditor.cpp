// SPDX-License-Identifier: MIT
#include <QVariant>
#include "ui/CompactPushButton.h"
#include "ui/ThemeIconWidgets.h"
#include "ColorSchemeEditor.h"
#include "ChatWallpaper.h"
#include "channel-tree/ChannelIcons.h"
#include "graphics/AppearancePalette.h"
#include "graphics/SymbolicPixmap.h"
#include "options/AppearanceCatalog.h"
#include "options/AppearanceScheme.h"
#include "options/ApplicationSettings.h"
#include "ApplicationAppearance.h"
#include "settings-form/SettingsForm.h"
#include "Settings.h"

#include "ui/IconUtils.h"
#include <QTreeWidget>
#include <QSet>
#include <QTabWidget>
#include <functional>
#include <QShortcut>
#include <QTabBar>
#include <QCheckBox>
#include <QCoreApplication>
#include <QPixmap>
#include <QBrush>
#include <QColorDialog>
#include <QToolButton>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include "ui/FocusColor.h"
#include "ui/WindowCorners.h"
#include "options/MLOptions.h"
#include <QPainterPath>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QScreen>
#include <QWindow>
#include <QGuiApplication>
#include <QScrollBar>
#include <QSizePolicy>
#include <QUuid>
#include <QVBoxLayout>

namespace Mattermost {
namespace {

QString editorTr(const char* text)
{
    return QCoreApplication::translate("ColorSchemeEditor", text);
}

QLabel* label(const QString& text, QWidget* parent)
{
    auto* result = new QLabel(text, parent);
    result->setTextFormat(Qt::PlainText);
    return result;
}

// Paint only the rounded message surface; the contents are ordinary labels.
class PreviewBubble final : public QWidget
{
public:
    PreviewBubble(const QString& message, const QString& sender, const QString& time,
                  QWidget* parent) : QWidget(parent)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(9, 5, 9, 5);
        layout->setSpacing(2);
        sender_ = label(sender, this);
        auto font = sender_->font();
        font.setBold(true);
        sender_->setFont(font);
        sender_->setForegroundRole(QPalette::Link);
        if (!sender.isEmpty())
            layout->addWidget(sender_);
        else
            sender_->hide();
        message_ = label(message, this);
        message_->setWordWrap(true);
        layout->addWidget(message_);
        time_ = label(time, this);
        font = time_->font();
        if (font.pointSizeF() > 0)
            font.setPointSizeF(qMax(7.0, font.pointSizeF() * 0.8));
        time_->setFont(font);
        layout->addWidget(time_, 0, Qt::AlignRight);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    }

    void setAppearance(const AppearancePalette& appearance, const QColor& fill, QColor bar, QColor overlay, QColor ink)
    {
        bar_ = bar;
        fill_ = fill;
        overlay_ = appearance.advancedSelection ? overlay : QColor();
        auto colors = appearance.widgetPalette();
        colors.setColor(QPalette::WindowText, ink.isValid() ? ink : appearance.text);
        setPalette(colors);
        colors.setColor(QPalette::WindowText, appearance.advancedSelection
            ? appearance.chatWidgetPalette().color(QPalette::PlaceholderText) : appearance.muted);
        time_->setPalette(colors);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        if (bar_.isValid()) {
            painter.fillRect(rect().adjusted(3, 0, 0, 0), fill_);
            if (overlay_.isValid()) painter.fillRect(rect(), overlay_);
            painter.fillRect(0, 0, 3, height(), bar_);
            return;
        }
        if (overlay_.isValid()) painter.fillRect(rect(), overlay_);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill_);
        const qreal inset = overlay_.isValid() ? 3.5 : 0.5;
        painter.drawRoundedRect(QRectF(rect()).adjusted(inset, inset, -inset, -inset), 9, 9);
    }

private:
    QColor fill_, bar_, overlay_;
    QLabel *sender_, *message_, *time_;
};

// The demo uses ordinary Qt controls and the same widgetPalette as the
// application. It has no Account, Backend, storage or network side effects.
class PreviewSidebarDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QColor accent;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto row = option;
        if (accent.isValid() && (row.state & QStyle::State_Selected)) {
            paintSidebarSelection(*painter, row.rect, row.palette.highlight().color(), accent);
            row.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver);
            row.palette.setBrush(QPalette::Text, row.palette.highlightedText());
        }
        QStyledItemDelegate::paint(painter, row, index);
    }
};

class PreviewTimeline final : public QWidget
{
public:
    using QWidget::QWidget;
    QColor header, composer, sidebar;
    int radius = 0;

private:
    void paintEvent(QPaintEvent*) override
    {
        if (!radius) return;
        const auto background = palette().color(QPalette::Window);
        const int top = header == background ? 0 : radius;
        const int bottom = composer == background ? 0 : radius;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath outside;
        outside.addRect(QRectF(rect()));
        outside.addPath(WindowCorners::outline(QRectF(rect()), {top, top, bottom, bottom}, 0));
        painter.setClipPath(outside);
        painter.fillRect(rect(), sidebar);
        painter.fillRect(width() - radius, 0, radius, radius, header);
        painter.fillRect(width() - radius, height() - radius, radius, radius, composer);
    }
};

class SchemePreview final : public QWidget
{
public:
    explicit SchemePreview(QWidget* parent) : QWidget(parent)
    {
        setAutoFillBackground(true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        header_ = label(QStringLiteral("# development"), this);
        auto headerFont = header_->font();
        headerFont.setBold(true);
        header_->setFont(headerFont);
        header_->setMargin(8);
        header_->setAutoFillBackground(true);
        layout->addWidget(header_);
        auto* columns = new QHBoxLayout;
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(0);
        layout->addLayout(columns, 1);
        sidebar_ = new QListWidget(this);
        sidebarDelegate_ = new PreviewSidebarDelegate(sidebar_);
        sidebar_->setItemDelegate(sidebarDelegate_);
        sidebar_->setFrameShape(QFrame::NoFrame);
        sidebar_->setFocusPolicy(Qt::NoFocus);
        sidebar_->setSelectionMode(QAbstractItemView::SingleSelection);
        sidebar_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sidebar_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        sidebar_->setMinimumWidth(fontMetrics().horizontalAdvance(QStringLiteral("# development")) + 12);
        sidebar_->setSpacing(2);
        sidebar_->addItem(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Channels")));
        sidebar_->addItem(QStringLiteral("# general"));
        sidebar_->addItem(QStringLiteral("# development"));
        sidebar_->addItem(QStringLiteral("# off-topic"));
        sidebar_->addItem(QStringLiteral("Alex"));
        sidebar_->setCurrentRow(2);
        auto* sidebarColumn = new QVBoxLayout;
        sidebarColumn->setSpacing(0);
        columns->addLayout(sidebarColumn, 2);
        sidebarColumn->addWidget(sidebar_, 1);
        destinations_ = new QWidget(this);
        destinations_->setObjectName(QStringLiteral("schemeDestinationPreview"));
        destinations_->setAutoFillBackground(true);
        auto* icons = new QHBoxLayout(destinations_);
        icons->setContentsMargins(0, 0, 0, 0);
        icons->setSpacing(0);
        for (auto*& icon : destinationIcons_) {
            icon = new QLabel(destinations_);
            icon->setAlignment(Qt::AlignCenter);
            icon->setAutoFillBackground(true);
            icon->setMargin(4);
            icons->addWidget(icon, 1);
        }
        sidebarColumn->addWidget(destinations_);
        active_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Active button")), this);
        active_->setAutoFillBackground(true);
        active_->setAlignment(Qt::AlignCenter);
        active_->setMargin(4);
        active_->setObjectName(QStringLiteral("schemeActiveButtonPreview"));
        chat_ = new PreviewTimeline(this);
        auto* options = MLOptions::instance();
        if (options->value<bool>(APPEARANCE_ROUNDED_CORNERS, false))
            chat_->radius = qBound(1, options->value<int>(APPEARANCE_CORNER_RADIUS, CORNER_RADIUS_DEFAULT), CORNER_RADIUS_MAX);
        chat_->setAutoFillBackground(true);
        auto* messages = new QVBoxLayout(chat_);
        messages->setContentsMargins(9, 10, 9, 8);
        messages->setSpacing(8);
        columns->addWidget(chat_, 3);
        incoming_ = new PreviewBubble(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "New colors?")),
                                      QStringLiteral("Alex"), QStringLiteral("14:32"), chat_);
        outgoing_ = new PreviewBubble(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Looks good!")),
                                      QString(), QStringLiteral("14:33"), chat_);
        incoming_->setObjectName(QStringLiteral("schemeThreadPreview"));
        messages->addWidget(incoming_, 0, Qt::AlignLeft);
        messages->addWidget(outgoing_, 0, Qt::AlignRight);
        link_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Example link")), chat_);
        link_->setForegroundRole(QPalette::Link);
        auto font = link_->font();
        font.setUnderline(true);
        link_->setFont(font);
        link_->setMargin(7);
        messages->addWidget(link_, 0, Qt::AlignLeft);
        messages->addWidget(active_, 0, Qt::AlignLeft);
        for (auto*& sample : menuStates_) {
            sample = label(QString(), chat_);
            sample->setAutoFillBackground(true);
            sample->setMargin(4);
            messages->addWidget(sample);
        }
        menuStates_[0]->setText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Hover")));
        menuStates_[1]->setText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Selected")));
        menuSample_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Context menus")), chat_);
        menuSample_->setMargin(6);
        menuSample_->setAutoFillBackground(true);
        messages->addWidget(menuSample_);
        messages->addStretch(1);
        composer_ = new QLineEdit(chat_);
        composer_->setObjectName(QStringLiteral("schemeComposerPreview"));
        composer_->setReadOnly(true);
        composer_->setPlaceholderText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Write a message…")));
        messages->addWidget(composer_);
        setMinimumWidth(300);
    }

    void setAppearance(const AppearancePalette& appearance, QColor accent)
    {
        const auto palette = appearance.widgetPalette();
        setPalette(palette);
        auto headerPalette = palette;
        headerPalette.setColor(QPalette::Window, appearance.header);
        headerPalette.setColor(QPalette::WindowText, appearance.headerText);
        header_->setPalette(headerPalette);
        auto sidebarPalette = palette;
        sidebarPalette.setColor(QPalette::Base, appearance.sidebarBackground);
        sidebarPalette.setColor(QPalette::Text, appearance.sidebarText);
        if (appearance.advancedSelection) {
            sidebarPalette.setColor(QPalette::Highlight, appearance.selection.sidebarSelected);
            sidebarPalette.setColor(QPalette::HighlightedText, appearance.selection.sidebarSelectedText);
        }
        sidebarDelegate_->accent = appearance.advancedSelection ? appearance.accent : QColor();
        sidebar_->setPalette(sidebarPalette);
        sidebar_->viewport()->update();
        sidebar_->item(1)->setBackground(appearance.advancedSelection ? QBrush(appearance.selection.sidebarHover) : QBrush());
        sidebar_->item(1)->setForeground(appearance.advancedSelection ? appearance.selection.sidebarHoverText : appearance.unreadChannel);
        sidebar_->item(0)->setBackground(appearance.sidebarHeader);
        sidebar_->item(0)->setForeground(appearance.sidebarHeaderText);
        sidebar_->item(3)->setForeground(appearance.advancedSelection ? appearance.selection.sidebarMuted : appearance.muted);
        QPixmap avatar(16, 16);
        avatar.fill(Qt::transparent);
        QPainter avatarPainter(&avatar);
        avatarPainter.setRenderHint(QPainter::Antialiasing);
        avatarPainter.setPen(Qt::NoPen);
        avatarPainter.setBrush(appearance.avatar);
        avatarPainter.drawEllipse(avatar.rect().adjusted(1, 1, -1, -1));
        avatarPainter.end();
        sidebar_->item(4)->setIcon(QIcon(avatar));
        sidebar_->item(4)->setForeground(appearance.unreadChannel);
        auto chatPalette = appearance.chatWidgetPalette().resolve(palette);
        chatPalette.setColor(QPalette::Window, appearance.chat.background);
        const auto tile = chatWallpaperTile(appearance.advancedSelection ? appearance.selection.messageText : appearance.text, qRound(appearance.chat.patternOpacity * 255));
        if (!tile.isNull()) {
            // The sample is a miniature chat; keep the real pattern, scaled
            // to the preview rather than showing a few oversized fragments.
            const auto small = tile.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QPixmap pattern(small.size());
            pattern.fill(appearance.chat.background);
            QPainter painter(&pattern);
            painter.drawPixmap(0, 0, small);
            painter.end();
            chatPalette.setBrush(QPalette::Window, QBrush(pattern));
        }
        chat_->header = appearance.header;
        chat_->composer = appearance.advancedSelection ? appearance.selection.composerBackground : appearance.window;
        chat_->sidebar = appearance.sidebarBackground;
        chat_->setPalette(chatPalette);
        chat_->update();
        incoming_->setAppearance(appearance, accent.isValid() ? QColor(Qt::transparent) : appearance.chat.incoming, accent, appearance.selection.messageHover, appearance.selection.messageHoverText);
        outgoing_->setAppearance(appearance, accent.isValid() ? appearance.threads.tint(accent) : appearance.chat.outgoing, accent, appearance.selection.message, appearance.selection.messageSelectedText);
        for (auto* sample : menuStates_) sample->setVisible(appearance.advancedSelection);
        menuSample_->setVisible(appearance.advancedSelection);
        if (appearance.advancedSelection) {
            auto menu = palette;
            menu.setColor(QPalette::Window, appearance.selection.menuBackground);
            menu.setColor(QPalette::WindowText, appearance.selection.menuNormalText);
            menuSample_->setPalette(menu);
            const auto& roles = appearance.selection;
            for (auto* sample : menuStates_) {
                const bool hover = sample == menuStates_[0];
                menu.setColor(QPalette::Window, roles.menuFill(!hover, hover, roles.menuBackground));
                menu.setColor(QPalette::WindowText, roles.menuInk(!hover, hover));
                sample->setPalette(menu);
            }
        }
        destinations_->setVisible(appearance.advancedSelection);
        active_->setVisible(appearance.advancedSelection);
        if (appearance.advancedSelection) {
            auto bar = palette;
            bar.setColor(QPalette::Window, appearance.selection.destinationBackground);
            destinations_->setPalette(bar);
            const auto& buttons = appearance.selection.destinationButtons;
            const auto size = QSize(16, 16);
            const auto scale = devicePixelRatioF();
            destinationIcons_[0]->setPixmap(tintedIconPixmap(
                ChannelIcons::member(), buttons.text, size, scale));
            destinationIcons_[3]->setPixmap(tintedIconPixmap(
                ChannelIcons::mentions(), buttons.text, size, scale));
            for (int i : {1, 2}) {
                const bool hover = i == 1;
                bar.setColor(QPalette::Window, hover ? buttons.hover : buttons.active);
                destinationIcons_[i]->setPalette(bar);
                destinationIcons_[i]->setPixmap(IconUtils::tintedSymbolicPixmap(
                    hover ? QStringLiteral(":/icons/edit") : QStringLiteral(":/icons/bookmark"),
                    hover ? buttons.hoverText : buttons.activeText, size, scale));
            }
            auto buttonPalette = palette;
            buttonPalette.setColor(QPalette::Window, appearance.selection.chatButtons.active);
            buttonPalette.setColor(QPalette::WindowText, appearance.selection.chatButtons.activeText);
            active_->setPalette(buttonPalette);
        }
        composer_->setPalette(composerPalette(appearance.selection).resolve(palette));
        link_->setPalette(palette);
        update();
    }

private:
    QWidget* destinations_;
    QLabel* destinationIcons_[4];
    QLabel* menuStates_[2];
    QLabel *header_, *active_, *menuSample_;
    QListWidget* sidebar_;
    PreviewSidebarDelegate* sidebarDelegate_;
    PreviewTimeline* chat_;
    PreviewBubble *incoming_, *outgoing_;
    QLabel* link_;
    QLineEdit* composer_;
};

QIcon colorChip(QColor color)
{
    QPixmap chip(24, 16);
    chip.fill(color);
    return QIcon(chip);
}

class ColorSwatch final : public QPushButton
{
public:
    explicit ColorSwatch(QWidget* parent) : QPushButton(parent)
    {
        setAutoDefault(false);
        setIconSize(QSize(44, 16));
        setFixedWidth(qMax(58, fontMetrics().height() * 2));
    }

    void setPreview(const QColor& color, const QString& paletteName)
    {
        if (color_ == color && paletteName_ == paletteName) return;
        color_ = color;
        paletteName_ = paletteName;
        const auto hex = AppearancePalette::colorName(color);
        if (paletteName.isEmpty()) {
            setToolTip(hex);
            setAccessibleDescription({});
        } else {
            // Palette names are user input and may look like rich text.
            setToolTip(paletteName.contains('<')
                ? QStringLiteral("<b>%1</b><br>%2").arg(paletteName.toHtmlEscaped(), hex)
                : paletteName + QLatin1Char('\n') + hex);
            setAccessibleDescription(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Linked"))
                                     + QLatin1Char(' ') + paletteName);
        }
        refreshIcon();
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange
            || event->type() == QEvent::EnabledChange)
            refreshIcon();
    }

private:
    void refreshIcon()
    {
        if (!color_.isValid()) return;
        const auto scale = devicePixelRatioF();
        QPixmap iconImage(iconSize() * scale);
        iconImage.setDevicePixelRatio(scale);
        iconImage.fill(Qt::transparent);
        QPainter painter(&iconImage);
        const QRect chip(0, 1, 24, 14);
        painter.fillRect(chip, color_);
        painter.setPen(palette().color(QPalette::Mid));
        painter.drawRect(chip.adjusted(0, 0, -1, -1));
        if (!paletteName_.isEmpty())
            painter.drawPixmap(28, 0, IconUtils::tintedSymbolicPixmap(
                QStringLiteral(":/icons/link"), palette().color(QPalette::ButtonText), QSize(16, 16), scale));
        painter.end();
        setIcon(QIcon(iconImage));
    }

    QColor color_;
    QString paletteName_;
};

class PaletteChoices final : public QTreeWidget
{
public:
    void mark(QTreeWidgetItem* item)
    {
        if (linked_) {
            linked_->setIcon(0, {});
            linked_->setData(0, Qt::AccessibleTextRole, {});
        }
        linked_ = item;
        if (linked_) {
            linked_->setData(0, Qt::AccessibleTextRole, editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Linked")));
            refreshIcon();
            scrollToItem(linked_);
        }
    }

    PaletteChoices()
    {
        connect(this, &QTreeWidget::itemSelectionChanged, this, [this] { refreshIcon(); });
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QTreeWidget::changeEvent(event);
        if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
            refreshIcon();
    }

private:
    void refreshIcon()
    {
        if (!linked_) return;
        const auto role = linked_->isSelected() ? QPalette::HighlightedText : QPalette::Text;
        linked_->setIcon(0, IconUtils::tintedSymbolicIcon(":/icons/link", palette().color(role)));
    }

    QTreeWidgetItem* linked_ = nullptr;
};

bool pickColor(QWidget* owner, const QString& title, QColor color, bool alpha, const QJsonArray& entries, QString& link,
    const std::function<void(QColor)>& preview)
{
    QDialog dialog(owner);
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    auto* tabs = new QTabWidget(&dialog);
    layout->addWidget(tabs);
    auto* manual = new QColorDialog(color, tabs);
    manual->setWindowFlags(Qt::Widget);
    manual->setOptions(QColorDialog::DontUseNativeDialog | QColorDialog::NoButtons);
    tabs->addTab(manual, editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Manual color")));
    auto* opacity = new QSpinBox(&dialog);
    opacity->setObjectName("paletteAlpha");
    opacity->setRange(0, 100);
    opacity->setSuffix(QStringLiteral("%"));
    opacity->setValue(qRound(color.alphaF() * 100));
    opacity->setVisible(alpha);
    const auto caption = editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Opacity"));
    opacity->setPrefix(caption + QLatin1Char(' '));
    opacity->setAccessibleName(caption);
    layout->addWidget(opacity);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    int alphaValue = color.alpha();
    const auto changed = [manual, &alphaValue, preview] {
        auto next = manual->currentColor();
        next.setAlpha(alphaValue);
        preview(next);
    };
    QObject::connect(manual, &QColorDialog::currentColorChanged, &dialog, changed);
    QObject::connect(opacity, qOverload<int>(&QSpinBox::valueChanged), &dialog, [&](int value) {
        alphaValue = qRound(value * 255.0 / 100);
        changed();
    });
    auto* list = new PaletteChoices;
    list->setObjectName("paletteChoices");
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setColumnCount(2);
    list->setColumnWidth(0, 32);
    tabs->addTab(list, editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Palette color")));
    tabs->setUsesScrollButtons(false);
    tabs->setElideMode(Qt::ElideNone);
    tabs->setMinimumWidth(tabs->tabBar()->sizeHint().width() + 2 * tabs->style()->pixelMetric(QStyle::PM_DefaultFrameWidth));
    tabs->setCurrentIndex(link.isEmpty() ? 0 : 1);
    for (const auto& item : entries) {
        const auto row = item.toObject();
        auto* choice = new QTreeWidgetItem(list);
        choice->setText(1, row.value("name").toString());
        choice->setIcon(1, colorChip(QColor(row.value("rgb").toString())));
        choice->setData(0, Qt::UserRole, row.value("id").toString());
        choice->setData(1, Qt::UserRole, row.value("rgb").toString());
        if (row.value("id").toString() == link) list->mark(choice);
    }
    const auto refresh = [&] { manual->setEnabled(link.isEmpty()); };
    const auto toggle = [&](QTreeWidgetItem* choice) {
        const auto id = choice->data(0, Qt::UserRole).toString();
        link = link == id ? QString() : id;
        list->mark(link.isEmpty() ? nullptr : choice);
        QColor next(choice->data(1, Qt::UserRole).toString());
        manual->setCurrentColor(next);
        refresh();
    };
    QObject::connect(list, &QTreeWidget::itemClicked, &dialog, toggle);
    auto* space = new QShortcut(QKeySequence(Qt::Key_Space), list);
    space->setContext(Qt::WidgetShortcut);
    QObject::connect(space, &QShortcut::activated, &dialog, [&] {
        if (list->currentItem()) toggle(list->currentItem());
    });
    refresh();
    dialog.adjustSize();
    return dialog.exec() == QDialog::Accepted;
}

class SchemeEditor final : public QDialog
{
public:
    SchemeEditor(const AppearanceCatalog& catalog, const QString& selected, QWidget* parent)
        : QDialog(parent), catalog_(catalog)
    {
        setWindowTitle(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color scheme editor")));
        setObjectName(QStringLiteral("colorSchemeEditor"));
        setButtonZone(this, ButtonZone::Settings);
        auto* layout = new QVBoxLayout(this);
        auto* toolbar = new QHBoxLayout;
        layout->addLayout(toolbar);
        schemes_ = new QComboBox(this);
        schemes_->setObjectName(QStringLiteral("colorSchemeEditorSchemes"));
        schemes_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        schemes_->setMinimumContentsLength(12);
        toolbar->addWidget(schemes_, 1);
        const auto action = [&](const QString& text, auto handler) {
            auto* button = new QPushButton(text, this);
            button->setAutoDefault(false);
            connect(button, &QPushButton::clicked, this, handler);
            toolbar->addWidget(button);
            return button;
        };
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Save as…")), [this] { saveAs(); });
        reset_ = action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Reset")), [this] {
            catalog_.remove(id_);
            refresh(id_);
        });
        remove_ = action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Delete")), [this] {
            catalog_.remove(id_);
            refresh(QStringLiteral("dark"));
        });
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Import…")), [this] { importScheme(); });
        action(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Export…")), [this] { exportScheme(); });

        auto* columns = new QHBoxLayout;
        layout->addLayout(columns, 1);
        auto* scroll = new QScrollArea(this);
        scroll->setObjectName(QStringLiteral("schemeColorScroll"));
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setFrameShape(QFrame::NoFrame);
        auto* controls = new QWidget(scroll);
        auto* groups = new QVBoxLayout(controls);
        groups->setContentsMargins(0, 0, 0, 0);
        QGridLayout* grid = nullptr;
        scroll->setWidget(controls);
        scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
        columns->addWidget(scroll, 1);

        const auto addSwatch = [&](const char* key, const QString& name, QColor* field, bool alpha) {
            const auto role = QString::fromLatin1(key);
            auto* button = new ColorSwatch(controls);
            button->setObjectName(QStringLiteral("schemeColor_") + role);
            button->setAccessibleName(name);
            swatches_.insert(role, button);
            fields_.insert(role, field);
            connect(button, &QPushButton::clicked, this, [this, role, field, button, alpha] {
                editColor(role, button->accessibleName(), field, alpha);
            });
            return button;
        };
        using Group = AppearanceCatalog::ColorGroup;
        int row = 0, col = 0;
        auto* mode = new QComboBox(this);
        mode->setObjectName(QStringLiteral("schemeMode"));
        mode->addItems({editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Simple")),
                        editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Advanced"))});
        mode_ = mode;
        auto* resetAdvanced = new QPushButton(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Reset advanced colors")), this);
        resetAdvanced->setAutoDefault(false);
        resetAdvanced->setObjectName(QStringLiteral("schemeResetAdvanced"));
        auto* modes = new QHBoxLayout;
        modes->addWidget(mode);
        modes->addWidget(resetAdvanced);
        modes->addStretch();
        layout->insertLayout(layout->indexOf(columns), modes);
        focusControls_.append(resetAdvanced);
        connect(resetAdvanced, &QPushButton::clicked, this, [this] {
            for (auto it = fields_.begin(); it != fields_.end(); ++it) {
                const auto key = it.key();
                if (key == "header" || key == "headerText" || key == "sidebarHeader" || key == "sidebarText"
                    || key == "sidebarHeaderText" || key == "unreadChannel" || advancedFields_.contains(key))
                    links_.remove(key);
            }
            palette_.resetAdvanced();
            store();
            updatePreview();
        });
        connect(mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
            if (index && !palette_.selection.menu.isValid()) {
                if (palette_.legacyDesktopColors) palette_.initializeSelection();
                else palette_.resetAdvanced();
            }
            palette_.legacyDesktopColors = false;
            palette_.advancedSelection = index == 1;
            store();
            updatePreview();
        });
        setupPalette(groups);
        auto& roles = palette_.selection;
        const auto bg = editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "BG"));
        const auto fg = editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "FG"));
        const auto heading = [&](const char* title, bool advancedOnly = false) {
            auto* box = new QGroupBox(editorTr(title), controls);
            groups->addWidget(box);
            categories_.append(box);
            if (advancedOnly) focusControls_.append(box);
            grid = new QGridLayout(box);
            grid->setHorizontalSpacing(8);
            grid->setVerticalSpacing(4);
            grid->setColumnStretch(0, 1);
            row = col = 0;
            for (const auto& caption : {bg, fg}) {
                auto* column = label(caption, box);
                grid->addWidget(column, row, 2 + col++, Qt::AlignCenter);
                focusControls_.append(column);
            }
            ++row;
        };
        // Shared swatches move between the compact Simple rows and their
        // semantic BG/FG positions. Both modes edit the same draft fields.
        QHash<QColor*, Placement> shared;
        const auto simpleRows = [&](Group group) {
            col = 0;
            AppearanceCatalog::visitColors([&](Group section, const char* key, const char* name, auto field) {
                auto* value = &field(palette_);
                if (section != group || value == &palette_.header || value == &palette_.headerText
                    || (group == Group::Sidebar && value != &palette_.sidebarBackground)) return;
                auto* button = addSwatch(key, editorTr(name), value, false);
                auto* title = label(editorTr(name), controls);
                title->setBuddy(button);
                grid->addWidget(title, row, col);
                grid->addWidget(button, row, col + 1);
                shared.insert(value, Placement{grid, button, title, row, col + 1, 0, 0, {}});
                col = 2 - col;
                if (!col) ++row;
            });
            if (col) ++row;
            col = 0;
        };
        const auto sectionTitle = [&](const char* title) {
            auto* text = label(editorTr(title), controls);
            auto font = text->font();
            font.setBold(true);
            text->setFont(font);
            grid->addWidget(text, row++, 0, 1, 4);
            focusControls_.append(text);
        };
        const auto pair = [&](const char* caption, const QByteArray& bgKey, QColor* fill,
                              const QByteArray& fgKey, QColor* ink, bool alpha = false) {
            auto* title = label(editorTr(caption), controls);
            grid->addWidget(title, row, 0, 1, 2);
            focusControls_.append(title);
            const auto cell = [&](QColor* value, const QByteArray& key, int column, const QString& side) {
                if (!value) return;
                const auto name = editorTr(caption) + " " + side;
                QPushButton* button;
                if (shared.contains(value)) {
                    auto placement = shared.take(value);
                    button = placement.button;
                    placement.row = row;
                    placement.column = column;
                    placement.name = name;
                    placements_.append(placement);
                } else {
                    Q_ASSERT(!key.isEmpty());
                    button = addSwatch(key.constData(), name, value, alpha && column == 2);
                    grid->addWidget(button, row, column);
                    focusControls_.append(button);
                }
                if (!title->buddy()) title->setBuddy(button);
            };
            cell(fill, bgKey, 2, bg);
            cell(ink, fgKey, 3, fg);
            ++row;
        };
        const auto normal = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Normal");
        const auto hover = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Hover");
        const auto selectedLabel = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Selected");
        const auto muted = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Muted text");
        const auto vimFocus = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Vim focus");
        const auto divider = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Divider");
        const auto placeholder = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Placeholder");
        const auto header = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header");
        const auto selection = QT_TRANSLATE_NOOP("ColorSchemeEditor", "Text selection");
        const auto buttonGroup = [&](const char* prefix, const char* title, ButtonColors& colors, QColor* background = nullptr) {
            sectionTitle(title);
            const QByteArray key = QByteArray(prefix) + "Button";
            pair(normal, QByteArray(prefix) + "Background", background, key + "Text", &colors.text);
            pair(hover, key + "Hover", &colors.hover, key + "HoverText", &colors.hoverText, true);
            pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Active"), key + "Active", &colors.active,
                 key + "ActiveText", &colors.activeText, true);
        };
        heading(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Interface"));
        simpleRows(Group::Interface);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Window"), {}, &palette_.window, {}, &palette_.text);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Surface"), {}, &palette_.surface, {}, nullptr);
        pair(muted, {}, nullptr, {}, &palette_.muted);
        pair(placeholder, {}, nullptr, {}, &palette_.placeholder);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Link"), {}, nullptr, {}, &palette_.link);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent"), {}, &palette_.accent, {}, &palette_.accentText);
        pair(vimFocus, {}, nullptr, "vimFocus", &roles.vimFocus);
        pair(divider, {}, &palette_.divider, {}, nullptr);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Avatar"), {}, &palette_.avatar, {}, nullptr);

        heading(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Context menus"), true);
        pair(normal, "menuBackground", &roles.menuBackground, "menuNormalText", &roles.menuNormalText);
        pair(muted, {}, nullptr, "menuMuted", &roles.menuMuted);
        pair(hover, "hover", &roles.hover, "menuHoverText", &roles.menuHoverText, true);
        pair(selectedLabel, "selection", &roles.menu, "selectedMenuText", &roles.menuText, true);

        heading(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar"));
        simpleRows(Group::Sidebar);
        pair(normal, {}, &palette_.sidebarBackground, "sidebarText", &palette_.sidebarText);
        pair(header, "sidebarHeader", &palette_.sidebarHeader, "sidebarHeaderText", &palette_.sidebarHeaderText);
        pair(muted, {}, nullptr, "sidebarMuted", &roles.sidebarMuted);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Unread channel"), {}, nullptr, "unreadChannel", &palette_.unreadChannel);
        pair(divider, "sidebarDivider", &roles.sidebarDivider, {}, nullptr);
        pair(hover, "sidebarHover", &roles.sidebarHover, "sidebarHoverText", &roles.sidebarHoverText, true);
        pair(selectedLabel, "sidebarSelected", &roles.sidebarSelected, "sidebarSelectedText", &roles.sidebarSelectedText, true);
        buttonGroup("sidebar", QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar buttons"), roles.sidebarButtons);
        buttonGroup("destination", QT_TRANSLATE_NOOP("ColorSchemeEditor", "Destination bar"),
                    roles.destinationButtons, &roles.destinationBackground);

        heading(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat"));
        simpleRows(Group::Chat);
        pair(header, "header", &palette_.header, "headerText", &palette_.headerText);
        pair(divider, "chatDivider", &roles.chatDivider, {}, nullptr);
        buttonGroup("header", QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat header buttons"), roles.headerButtons);
        sectionTitle(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Messages"));
        pair(normal, {}, &palette_.chat.background, "messageText", &roles.messageText);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Incoming"), {}, &palette_.chat.incoming, {}, nullptr);
        pair(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Outgoing"), {}, &palette_.chat.outgoing, {}, nullptr);
        pair(muted, {}, nullptr, "chatMuted", &roles.chatMuted);
        pair(hover, "hoveredChatMessage", &roles.messageHover, "messageHoverText", &roles.messageHoverText, true);
        pair(selectedLabel, "selectedChatMessage", &roles.message, "messageSelectedText", &roles.messageSelectedText, true);
        pair(selection, "chatTextSelection", &roles.chatTextSelection, "chatTextSelectionText", &roles.chatTextSelectionText, true);
        buttonGroup("chat", QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat content buttons"), roles.chatButtons);
        disclosure_ = new ThemeToolButton(controls);
        disclosure_->setObjectName(QStringLiteral("schemeThreadAccents"));
        disclosure_->setText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Thread accents")));
        disclosure_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        disclosure_->setCheckable(true);
        disclosure_->setArrowType(Qt::RightArrow);
        grid->addWidget(disclosure_, row + 2, 0, 1, 4);
        auto* section = new QWidget(controls);
        auto* options = new QGridLayout(section);
        options->setContentsMargins(0, 0, 0, 0);
        randomColors_ = new QCheckBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Random thread colors")), section);
        randomColors_->setObjectName(QStringLiteral("schemeRandomThreadColors"));
        options->addWidget(randomColors_, 0, 0, 1, 2);
        fixedColors_ = new QWidget(section);
        options->addWidget(fixedColors_, 2, 0, 1, 2);
        addColor_ = new QPushButton(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Add color")), fixedColors_);
        addColor_->setObjectName(QStringLiteral("schemeAddThreadColor"));
        connect(addColor_, &QPushButton::clicked, this, [this] {
            if (palette_.threads.accents.size() >= 64) return;
            palette_.threads.accents.push_back(
                AppearancePalette::ThreadColors::defaultFixedAccent(palette_.surface));
            previewAccent_ = int(palette_.threads.accents.size()) - 1;
            updatePreview();
            store();
        });
        connect(randomColors_, &QCheckBox::toggled, this, [this](bool enabled) {
            if (!enabled && palette_.threads.accents.isEmpty())
                palette_.threads.accents.push_back(
                    AppearancePalette::ThreadColors::defaultFixedAccent(palette_.surface));
            palette_.threads.randomHues = enabled;
            store();
            updatePreview();
        });
        auto* threads = new QGridLayout(fixedColors_);
        threads->setContentsMargins(0, 0, 0, 0);
        threadGrid_ = threads;
        grid->addWidget(section, row + 3, 0, 1, 4);
        section->hide();
        connect(disclosure_, &QToolButton::toggled, this, [this, section](bool expanded) {
            disclosure_->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
            section->setVisible(expanded);
            updatePreview();
        });
        opacity_ = new QSpinBox(controls);
        opacity_->setObjectName(QStringLiteral("schemePatternOpacity"));
        opacity_->setRange(0, 100);
        opacity_->setSuffix(QStringLiteral("%"));
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Pattern")), controls), row, col);
        grid->addWidget(opacity_, row, col + 1);
        dark_ = new QCheckBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Dark scheme")), controls);
        dark_->setObjectName(QStringLiteral("schemeDark"));
        modes->insertWidget(1, dark_);
        threadOpacity_ = new QSpinBox(section);
        threadOpacity_->setObjectName(QStringLiteral("schemeThreadOpacity"));
        threadOpacity_->setRange(0, 100);
        threadOpacity_->setSuffix(QStringLiteral("%"));
        auto* tintLabel = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Reply background opacity")), section);
        tintLabel->setBuddy(threadOpacity_);
        options->addWidget(tintLabel, 1, 0);
        options->addWidget(threadOpacity_, 1, 1);
        connect(threadOpacity_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            palette_.threads.opacity = value / 100.0;
            store();
            updatePreview();
        });
        heading(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Composer"), true);
        pair(normal, "composerBackground", &roles.composerBackground, "composerText", &roles.composerText);
        pair(placeholder, {}, nullptr, "composerPlaceholder", &roles.composerPlaceholder);
        pair(selection, "composerTextSelection", &roles.composerTextSelection,
             "composerTextSelectionText", &roles.composerTextSelectionText, true);
        buttonGroup("composer", QT_TRANSLATE_NOOP("ColorSchemeEditor", "Composer buttons"), roles.composerButtons);
        Q_ASSERT(shared.isEmpty());
        AppearanceCatalog::visitAdvanced([this, &roles](const char* key, bool, auto field) {
            fields_.insert(key, &field(roles));
            advancedFields_.insert(key);
        });
        groups->addStretch();
        connect(opacity_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            palette_.chat.patternOpacity = value / 100.0;
            store();
            updatePreview();
        });
        connect(dark_, &QCheckBox::toggled, this, [this] { store(); });
        auto* previewGroup = new QGroupBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Preview")), this);
        auto* previewLayout = new QVBoxLayout(previewGroup);
        previewLayout->setContentsMargins(5, 6, 5, 5);
        preview_ = new SchemePreview(previewGroup);
        previewLayout->addWidget(preview_);
        columns->addWidget(previewGroup, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            if (invalidDraft_) store();
            if (invalidDraft_) return;
            if (catalog_.toJson().size() > 1024 * 1024) {
                QMessageBox::warning(this, windowTitle(), editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes exceed the storage limit.")));
                return;
            }
            accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(schemes_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            if (invalidDraft_) {
                const QSignalBlocker blocker(schemes_);
                schemes_->setCurrentIndex(schemes_->findData(id_));
                store();
                return;
            }
            load(schemes_->currentData().toString());
        });
        refresh(catalog_.contains(selected) ? selected : QStringLiteral("dark"));
        // Base the initial height on the actual controls and font metrics,
        // not a guessed pixel budget. Scroll only on a genuinely small screen.
        groups->activate();
        layout->activate();
        const auto* screen = parent && parent->windowHandle()
            ? parent->windowHandle()->screen() : QGuiApplication::primaryScreen();
        const int heightBudget = screen ? qMax(240, screen->availableGeometry().height() - 72) : 800;
        const int chrome = qMax(0, layout->sizeHint().height() - scroll->sizeHint().height());
        const int controlsHeight = controls->sizeHint().height() + 4;
        scroll->setMinimumHeight(qMin(controlsHeight, qMax(120, heightBudget - chrome)));
        scroll->setMinimumWidth(controls->minimumSizeHint().width() + scroll->verticalScrollBar()->sizeHint().width());
        layout->activate();
        resize(qMax(800, minimumSizeHint().width()),
               qMax(qMin(480, heightBudget), minimumSizeHint().height()));
    }

    const AppearanceCatalog& catalog() const { return catalog_; }

private:
    QToolButton* togglePalette_;
    QSet<QString> advancedFields_;
    QJsonArray entries_;
    QJsonObject links_;
    QTreeWidget* names_;
    QMap<QString, QColor*> fields_;

    static QString threadKey(int i) { return QStringLiteral("thread%1").arg(i); }

    QJsonObject draft(const QString& name) const
    {
        auto entry = palette_.toEntry(name, dark_->isChecked());
        if (!entries_.isEmpty()) {
            entry.insert("palette", entries_);
            entry.insert("links", links_);
        }
        return entry;
    }

    template <class Visitor> void visitFields(Visitor visit)
    {
        for (auto it = fields_.begin(); it != fields_.end(); ++it)
            visit(it.key(), *it.value());
        for (int i = 0; i < palette_.threads.accents.size(); ++i)
            visit(threadKey(i), palette_.threads.accents[i]);
    }

    void loadPalette(const QJsonObject& entry)
    {
        entries_ = entry.value("palette").toArray();
        links_ = entry.value("links").toObject();
        // Only pristine built-ins opt in. A saved override can intentionally have no links.
        if (entry.isEmpty() && id_ == "mattermostish") {
            // Equal RGBs serve different purposes on the navy and white surfaces.
            const auto add = [&](const QString& name, std::initializer_list<const char*> keys) {
                const auto rgb = fields_.value(*keys.begin())->name();
                entries_.append(QJsonObject{{"id", name}, {"name", name}, {"rgb", rgb}});
                for (const auto* key : keys) {
                    Q_ASSERT(fields_.value(key) && fields_.value(key)->name() == rgb);
                    links_.insert(key, name);
                }
            };
            add("Base", {"window"});
            add("Surface 0", {"surface", "sidebarBackground", "sidebarHeader", "destinationBackground"});
            add("Surface 1", {"activeButton", "sidebarButtonActive", "destinationButtonActive"});
            add("Subtext", {"placeholder", "sidebarMuted"});
            add("Text", {"text", "accentText", "buttonNormalText", "buttonHoverText", "activeButtonText",
                         "sidebarText", "sidebarHeaderText", "unreadChannel", "sidebarHoverText", "sidebarSelectedText",
                         "sidebarButtonText", "sidebarButtonHoverText", "sidebarButtonActiveText",
                         "destinationButtonText", "destinationButtonHoverText", "destinationButtonActiveText"});
            add("Accent", {"accent", "buttonHover", "sidebarHover", "vimFocus", "sidebarButtonHover", "destinationButtonHover"});
            add("LightBase", {"header", "background", "menuBackground", "composerBackground"});
            add("LightSubtext", {"chatMuted", "menuMuted", "composerPlaceholder"});
            add("LightText", {"headerText", "menuNormalText", "menuHoverText", "selectedMenuText", "composerText",
                              "messageText", "messageHoverText", "messageSelectedText",
                              "headerButtonText", "headerButtonHoverText", "headerButtonActiveText",
                              "chatButtonText", "chatButtonHoverText", "chatButtonActiveText",
                              "composerButtonText", "composerButtonHoverText", "composerButtonActiveText"});
            add("LightAccent", {"hover", "selection", "selectedChatMessage", "hoveredChatMessage",
                                "chatTextSelection", "composerTextSelection",
                                "headerButtonHover", "headerButtonActive", "chatButtonHover", "chatButtonActive",
                                "composerButtonHover", "composerButtonActive"});
            add("LightAccentText", {"chatTextSelectionText", "composerTextSelectionText"});
        } else if (entry.isEmpty() && id_ == "amber-dusk") {
            QHash<QString, QStringList> roles;
            visitFields([&](const QString& key, const QColor& color) {
                if (color.isValid()) roles[color.name()].append(key);
            });
            // Keep one-off values manual. Number shades from dark to light.
            const auto add = [&](const char* name, const QColor& color) {
                const auto rgb = color.name();
                const auto keys = roles.take(rgb);
                if (keys.size() < 2) return;
                entries_.append(QJsonObject{{"id", rgb}, {"name", QString::fromLatin1(name)}, {"rgb", rgb}});
                for (const auto& key : keys) links_.insert(key, rgb);
            };
            add("Base 0", palette_.window);
            add("Base 1", palette_.header);
            add("Base 2", palette_.chat.background);
            add("Surface 0", palette_.surface);
            add("Surface 1", palette_.divider);
            add("Subtext", palette_.placeholder);
            add("Text", palette_.text);
            add("Blue 0", palette_.link);
            add("Blue 1", palette_.selection.hover);
            add("Green", palette_.unreadChannel);
            add("Accent", palette_.accent);
        }
        refreshNames();
    }

    QHash<QString, QString> paletteNames_;

    QString linkedName(const QString& role) const
    {
        return paletteNames_.value(links_.value(role).toString());
    }

    void refreshNames()
    {
        names_->clear();
        paletteNames_.clear();
        for (const auto& item : entries_) {
            const auto row = item.toObject();
            auto* line = new QTreeWidgetItem(names_);
            line->setIcon(0, colorChip(QColor(row.value("rgb").toString())));
            line->setText(1, row.value("name").toString());
            paletteNames_.insert(row.value("id").toString(), line->text(1));
        }
        // The surrounding scheme form owns scrolling, including for long palettes.
        const int count = names_->topLevelItemCount();
        names_->setVisible(count > 0);
        if (count > 0)
            names_->setFixedHeight(count * names_->sizeHintForRow(0) + 2 * names_->frameWidth());
    }

    void setupPalette(QVBoxLayout* groups)
    {
        auto* toggle = new ThemeToolButton(this);
        togglePalette_ = toggle;
        toggle->setObjectName("schemePalette");
        toggle->setText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Palette")));
        toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        toggle->setCheckable(true);
        toggle->setArrowType(Qt::RightArrow);
        groups->addWidget(toggle);
        focusControls_.append(toggle);
        auto* panel = new QWidget;
        groups->addWidget(panel);
        panel->hide();
        connect(toggle, &QToolButton::toggled, this, [=](bool open) {
            toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
            panel->setVisible(open);
        });
        connect(mode_, qOverload<int>(&QComboBox::currentIndexChanged), toggle, [toggle](int index) {
            if (!index) toggle->setChecked(false);
        });
        auto* box = new QVBoxLayout(panel);
        names_ = new QTreeWidget;
        names_->setObjectName("schemePaletteRows");
        names_->setColumnCount(2);
        names_->setRootIsDecorated(false);
        names_->setHeaderHidden(true);
        names_->setColumnWidth(0, 40);
        names_->setUniformRowHeights(true);
        names_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        names_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        box->addWidget(names_);
        auto* actions = new QHBoxLayout;
        box->addLayout(actions);
        auto* add = new QPushButton(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Add color")));
        auto* rename = new QPushButton(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Rename")));
        auto* remove = new QPushButton(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Remove")));
        for (auto* button : { add, rename, remove }) {
            actions->addWidget(button);
            button->setAutoDefault(false);
        }
        rename->setEnabled(false);
        remove->setEnabled(false);
        connect(names_, &QTreeWidget::itemSelectionChanged, this, [this, rename, remove] {
            const bool selected = !names_->selectedItems().isEmpty();
            rename->setEnabled(selected);
            remove->setEnabled(selected);
        });
        const auto editName = [this](int i) {
            auto row = i < 0
                ? QJsonObject { { "id", QUuid::createUuid().toString() }, { "rgb", palette_.accent.name() } }
                : entries_.at(i).toObject();
            const auto name = QInputDialog::getText(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color name")), QLineEdit::Normal,
                row.value("name").toString())
                                  .trimmed();
            if (name.isEmpty()) return;
            row.insert("name", name);
            if (i < 0) {
                i = int(entries_.size());
                entries_.append(row);
            } else
                entries_.replace(i, row);
            refreshNames();
            names_->setCurrentItem(names_->topLevelItem(i));
            store();
            updatePreview();
        };
        connect(add, &QPushButton::clicked, this, [editName] { editName(-1); });
        connect(rename, &QPushButton::clicked, this, [this, editName] {
            if (names_->currentItem()) editName(names_->indexOfTopLevelItem(names_->currentItem()));
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            if (!names_->currentItem()) return;
            const auto id
                = entries_.takeAt(names_->indexOfTopLevelItem(names_->currentItem())).toObject().value("id").toString();
            for (const auto& key : links_.keys())
                if (links_.value(key) == id) links_.remove(key);
            refreshNames();
            store();
            updatePreview();
        });
        connect(names_, &QTreeWidget::itemActivated, this, [this, editName](QTreeWidgetItem* item, int column) {
            if (column == 1) editName(names_->indexOfTopLevelItem(item));
        });
        connect(names_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
            if (column != 0) return;
            const int i = names_->indexOfTopLevelItem(item);
            auto row = entries_.at(i).toObject();
            const auto original = palette_;
            QColorDialog dialog(QColor(row.value("rgb").toString()), this);
            const auto apply = [&](QColor color) {
                visitFields([&](const QString& key, QColor& field) {
                    if (links_.value(key) != row.value("id")) return;
                    color.setAlpha(field.alpha());
                    field = color;
                });
                updatePreview();
            };
            connect(&dialog, &QColorDialog::currentColorChanged, this, apply);
            if (dialog.exec() == QDialog::Accepted) {
                apply(dialog.selectedColor());
                row.insert("rgb", dialog.selectedColor().name());
                entries_.replace(i, row);
                item->setIcon(0, colorChip(dialog.selectedColor()));
                store();
            } else
                palette_ = original;
            updatePreview();
        });
    }

    void editColor(const QString& key, QString title, QColor* field, bool alpha)
    {
        const auto original = palette_;
        const int previousAccent = previewAccent_;
        if (key.startsWith("thread")) {
            previewAccent_ = key.mid(6).toInt();
            field = &palette_.threads.accents[previewAccent_];
            updatePreview();
        }
        const auto initial = swatchColor(field);
        auto link = links_.value(key).toString();
        const auto change = [&](QColor value) {
            if (field == &palette_.selection.hover)
                palette_.selection.automaticHover
                    = original.selection.automaticHover && value.alpha() == initial.alpha();
            *field = value;
            updatePreview();
        };
        bool accepted;
        if (palette_.advancedSelection)
            accepted = pickColor(this, title, initial, alpha, entries_, link, change);
        else {
            QColorDialog dialog(initial, this);
            dialog.setWindowTitle(title);
            connect(&dialog, &QColorDialog::currentColorChanged, this, change);
            accepted = dialog.exec() == QDialog::Accepted;
            if (accepted) {
                change(dialog.selectedColor());
                if (field->rgb() != initial.rgb()) link.clear();
            }
        }
        if (accepted) {
            if (link.isEmpty())
                links_.remove(key);
            else
                links_.insert(key, link);
            store();
        } else {
            palette_ = original;
            previewAccent_ = previousAccent;
        }
        updatePreview();
    }

    void refresh(const QString& id)
    {
        const QSignalBlocker blocker(schemes_);
        schemes_->clear();
        for (const auto& key : catalog_.ids())
            schemes_->addItem(catalog_.name(key), key);
        schemes_->setCurrentIndex(schemes_->findData(id));
        load(id);
    }

    void load(const QString& id)
    {
        if (!catalog_.contains(id))
            return;
        id_ = id;
        previewAccent_ = 0;
        invalidDraft_ = false;
        const auto entry = catalog_.entry(id);
        loadedEntry_ = entry;
        palette_ = entry.isEmpty() ? AppearancePalette::builtinForScheme(id) : AppearancePalette::fromEntry(entry);
        if (AppearanceScheme::desktopChatUsesBase(id, catalog_))
            palette_.sidebarBackground = palette_.chat.background = palette_.surface;
        togglePalette_->setChecked(false);
        loadPalette(entry);
        // Generated fallback accents are local to the thread editor.
        if (palette_.threads.accents.size() == 12 && !palette_.threads.accents.front().isValid())
            for (int i = 0; i < palette_.threads.accents.size(); ++i)
                palette_.threads.accents[i] = palette_.threads.color(i, palette_.surface);

        const QSignalBlocker opacityBlock(opacity_), darkBlock(dark_);
        const QSignalBlocker threadBlock(threadOpacity_), randomBlock(randomColors_);
        randomColors_->setChecked(palette_.threads.randomHues);
        threadOpacity_->setValue(qRound(palette_.threads.opacity * 100));
        opacity_->setValue(qRound(palette_.chat.patternOpacity * 100));
        const QSignalBlocker focusBlock(mode_);
        mode_->setCurrentIndex(palette_.advancedSelection);
        dark_->setChecked(catalog_.dark(id));
        updatePreview();
    }

    void store()
    {
        if (!catalog_.setEntry(id_, draft(catalog_.name(id_)))) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid scheme or scheme limit reached.")));
            invalidDraft_ = true;
        } else invalidDraft_ = false;
    }

    struct ThreadRow { QLabel* title; ColorSwatch* swatch; CompactPushButton* remove; };
    QList<ThreadRow> threadRows_;
    void updateThreadSwatches()
    {
        const int count = int(palette_.threads.accents.size());
        const bool resized = count != threadRows_.size() || !threadGrid_->count();
        while (threadRows_.size() > count) {
            const auto row = threadRows_.takeLast();
            for (QWidget* widget : {static_cast<QWidget*>(row.title), static_cast<QWidget*>(row.swatch),
                                    static_cast<QWidget*>(row.remove)}) {
                threadGrid_->removeWidget(widget);
                widget->hide();
                widget->deleteLater();
            }
        }
        while (threadRows_.size() < count) {
            const int i = int(threadRows_.size());
            auto* title = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Thread %1")).arg(i + 1), fixedColors_);
            auto* button = new ColorSwatch(fixedColors_);
            button->setObjectName(QStringLiteral("schemeThreadColor%1").arg(i));
            button->setAccessibleName(title->text());
            connect(button, &QPushButton::clicked, this, [this, i, title] {
                editColor(threadKey(i), title->text(), &palette_.threads.accents[i], false);
            });
            auto* remove = new CompactPushButton(QStringLiteral("−"), fixedColors_);
            threadRows_.append({title, button, remove});
            remove->setAccessibleName(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Remove thread color")));
            connect(remove, &QPushButton::clicked, this, [this, i] {
                for (int j = i; j < palette_.threads.accents.size(); ++j)
                    links_.insert(threadKey(j), links_.value(threadKey(j + 1)));
                palette_.threads.accents.removeAt(i);
                if (previewAccent_ > i || previewAccent_ >= palette_.threads.accents.size())
                    --previewAccent_;
                updatePreview();
                store();
            });
            const int row = i / 2, col = i % 2 * 3;
            threadGrid_->addWidget(title, row, col);
            threadGrid_->addWidget(button, row, col + 1);
            threadGrid_->addWidget(remove, row, col + 2);
        }
        for (int i = 0; i < count; ++i) {
            const auto& row = threadRows_.at(i);
            row.swatch->setPreview(palette_.threads.accents.at(i), linkedName(threadKey(i)));
            if (resized) row.remove->setEnabled(count > 1);
        }
        if (resized) {
            addColor_->setEnabled(count < 64);
            threadGrid_->addWidget(addColor_, (count + 1) / 2, 0, 1, 6);
        }
    }

    QColor swatchColor(const QColor* field) const
    {
        return field == &palette_.selection.hover ? palette_.selection.hoverFill(31) : *field;
    }

    void updatePreview()
    {
        const bool advanced = palette_.advancedSelection;
        if (advanced != advancedLayout_) {
            advancedLayout_ = advanced;
            for (const auto& cell : placements_) {
                cell.simpleLabel->setVisible(!advanced);
                cell.button->setAccessibleName(advanced ? cell.name : cell.simpleLabel->text());
                cell.grid->removeWidget(cell.button);
                cell.grid->addWidget(cell.button, advanced ? cell.row : cell.simpleRow,
                                     advanced ? cell.column : cell.simpleColumn);
            }
        }
        for (auto* box : categories_) box->setFlat(!palette_.advancedSelection);
        for (auto* control : focusControls_) control->setVisible(palette_.advancedSelection);
        for (auto it = swatches_.cbegin(); it != swatches_.cend(); ++it) {
            const auto* field = fields_.value(it.key());
            if (field->isValid()) it.value()->setPreview(swatchColor(field), linkedName(it.key()));
        }
        updateThreadSwatches();
        const bool builtin = AppearanceCatalog::builtinIds().contains(id_);
        reset_->setEnabled(builtin && !catalog_.entry(id_).isEmpty());
        remove_->setEnabled(!builtin);
        fixedColors_->setVisible(!palette_.threads.randomHues);
        QColor accent;
        if (disclosure_->isChecked()) {
            accent = palette_.threads.randomHues
                ? palette_.threads.accentFor(QStringLiteral("preview"), palette_.widgetPalette())
                : palette_.threads.accents.isEmpty() ? QColor() : palette_.threads.accents.at(previewAccent_);
        }
        preview_->setAppearance(palette_.desktopColors(), accent);
    }

    void saveAs()
    {
        bool ok = false;
        const auto name = QInputDialog::getText(this, windowTitle(),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Scheme name")),
            QLineEdit::Normal,
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "%1 copy")).arg(catalog_.name(id_)), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const auto entry = draft(name);
        // Save As copies the draft rather than also overriding its source.
        const auto previous = catalog_;
        if (loadedEntry_.isEmpty())
            catalog_.remove(id_);
        else
            catalog_.setEntry(id_, loadedEntry_);
        if (!addNew(entry))
            catalog_ = previous;
    }

    bool addNew(const QJsonObject& entry)
    {
        const auto id = QStringLiteral("custom-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!catalog_.setEntry(id, entry)) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid scheme or scheme limit reached.")));
            return false;
        }
        refresh(id);
        return true;
    }

    void importScheme()
    {
        const auto path = QFileDialog::getOpenFileName(this, windowTitle(), {},
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes (*.json)")));
        if (path.isEmpty()) return;
        QFile file(path);
        QJsonObject root;
        if (file.open(QIODevice::ReadOnly) && file.size() <= 1024 * 1024)
            root = QJsonDocument::fromJson(file.read(1024 * 1024 + 1)).object();
        const auto entry = root.value("scheme").toObject();
        if (root.value("version").toInt() != 1 || !AppearanceCatalog::validEntry(entry)) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid color scheme file.")));
            return;
        }
        addNew(entry);
    }

    void exportScheme()
    {
        const auto path = QFileDialog::getSaveFileName(this, windowTitle(), {},
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes (*.json)")));
        if (path.isEmpty()) return;
        QSaveFile file(path);
        const auto bytes = QJsonDocument(QJsonObject{{"version", 1},
            {"scheme", draft(catalog_.name(id_))}}).toJson();
        if (bytes.size() > 1024 * 1024) {
            QMessageBox::warning(this, windowTitle(), editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color schemes exceed the storage limit.")));
            return;
        }
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Could not export color scheme.")));
    }

    AppearanceCatalog catalog_;
    AppearancePalette palette_{};
    QString id_;
    QJsonObject loadedEntry_;
    QComboBox* schemes_;
    QPushButton *reset_, *remove_;
    QSpinBox* opacity_;
    QComboBox* mode_;
    struct Placement {
        QGridLayout* grid;
        QPushButton* button;
        QLabel* simpleLabel;
        int simpleRow, simpleColumn, row, column;
        QString name;
    };
    QVector<Placement> placements_;
    bool advancedLayout_ = false;
    QList<QWidget*> focusControls_;
    QList<QGroupBox*> categories_;
    QCheckBox* dark_;
    SchemePreview* preview_;
    int previewAccent_ = 0;
    bool invalidDraft_ = false;
    QToolButton* disclosure_;
    QSpinBox* threadOpacity_;
    QCheckBox* randomColors_;
    QGridLayout* threadGrid_;
    QPushButton* addColor_;
    QWidget* fixedColors_;
    QHash<QString, ColorSwatch*> swatches_;
};

} // namespace

void editColorSchemes(SettingsForm::Form& form, QWidget* parent)
{
    const auto selected = effectiveApplicationColorScheme();
    const auto original = AppearanceCatalog::current();
    SchemeEditor editor(original, selected, parent);
    if (editor.exec() != QDialog::Accepted)
        return;
    const auto& catalog = editor.catalog();
    if (catalog.toJson() == original.toJson())
        return;
    if (!form.updateChoices(applicationSchemeChoices(catalog, true),
            {{APPEARANCE_CUSTOM_SCHEMES, catalog.toJson()}})) {
        QMessageBox::warning(parent, editor.windowTitle(),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Could not save color schemes.")));
    }
}

} // namespace Mattermost
