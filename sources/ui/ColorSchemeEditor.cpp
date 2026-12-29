// SPDX-License-Identifier: MIT
#include "ui/CompactPushButton.h"
#include "ui/ThemeIconWidgets.h"
#include "ColorSchemeEditor.h"
#include "ChatWallpaper.h"
#include "graphics/AppearancePalette.h"
#include "options/AppearanceCatalog.h"
#include "options/AppearanceScheme.h"
#include "options/ApplicationSettings.h"
#include "ApplicationAppearance.h"
#include "settings-form/SettingsForm.h"
#include "Settings.h"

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
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QScreen>
#include <QWindow>
#include <QGuiApplication>
#include <QScrollBar>
#include <QSizePolicy>
#include <QUuid>
#include <QVBoxLayout>
#include <array>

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

    void setAppearance(const AppearancePalette& appearance, const QColor& fill, QColor bar = {})
    {
        bar_ = bar;
        fill_ = fill;
        auto colors = appearance.widgetPalette();
        colors.setColor(QPalette::WindowText, appearance.text);
        setPalette(colors);
        colors.setColor(QPalette::WindowText, appearance.muted);
        time_->setPalette(colors);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        if (bar_.isValid()) {
            painter.fillRect(0, 0, 3, height(), bar_);
            painter.fillRect(rect().adjusted(3, 0, 0, 0), fill_);
            return;
        }
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill_);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
    }

private:
    QColor fill_, bar_;
    QLabel *sender_, *message_, *time_;
};

// The demo uses ordinary Qt controls and the same widgetPalette as the
// application. It has no Account, Backend, storage or network side effects.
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
        columns->addWidget(sidebar_, 2);
        chat_ = new QWidget(this);
        chat_->setAutoFillBackground(true);
        auto* messages = new QVBoxLayout(chat_);
        messages->setContentsMargins(9, 10, 9, 8);
        messages->setSpacing(8);
        columns->addWidget(chat_, 3);
        incoming_ = new PreviewBubble(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "New colors?")),
                                      QStringLiteral("Alex"), QStringLiteral("14:32"), chat_);
        outgoing_ = new PreviewBubble(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Looks good!")),
                                      QString(), QStringLiteral("14:33"), chat_);
        messages->addWidget(incoming_, 0, Qt::AlignLeft);
        messages->addWidget(outgoing_, 0, Qt::AlignRight);
        link_ = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Example link")), chat_);
        link_->setForegroundRole(QPalette::Link);
        auto font = link_->font();
        font.setUnderline(true);
        link_->setFont(font);
        link_->setMargin(7);
        messages->addWidget(link_, 0, Qt::AlignLeft);
        messages->addStretch(1);
        composer_ = new QLineEdit(chat_);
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
        sidebar_->setPalette(sidebarPalette);
        sidebar_->item(1)->setForeground(appearance.unreadChannel);
        sidebar_->item(0)->setBackground(appearance.sidebarHeader);
        sidebar_->item(0)->setForeground(appearance.headerText);
        sidebar_->item(3)->setForeground(appearance.muted);
        QPixmap avatar(16, 16);
        avatar.fill(Qt::transparent);
        QPainter avatarPainter(&avatar);
        avatarPainter.setRenderHint(QPainter::Antialiasing);
        avatarPainter.setPen(Qt::NoPen);
        avatarPainter.setBrush(appearance.avatar);
        avatarPainter.drawEllipse(avatar.rect().adjusted(1, 1, -1, -1));
        avatarPainter.end();
        sidebar_->item(4)->setIcon(QIcon(avatar));
        auto chatPalette = palette;
        chatPalette.setColor(QPalette::Window, appearance.chat.background);
        const auto tile = chatWallpaperTile(appearance.text, qRound(appearance.chat.patternOpacity * 255));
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
        chat_->setPalette(chatPalette);
        incoming_->setAppearance(appearance, accent.isValid() ? QColor(Qt::transparent) : appearance.chat.incoming, accent);
        outgoing_->setAppearance(appearance, accent.isValid() ? appearance.threads.tint(accent) : appearance.chat.outgoing, accent);
        composer_->setPalette(palette);
        link_->setPalette(palette);
        update();
    }

private:
    QLabel* header_;
    QListWidget* sidebar_;
    QWidget* chat_;
    PreviewBubble *incoming_, *outgoing_;
    QLabel* link_;
    QLineEdit* composer_;
};

class SchemeEditor final : public QDialog
{
public:
    SchemeEditor(const AppearanceCatalog& catalog, const QString& selected, QWidget* parent)
        : QDialog(parent), catalog_(catalog)
    {
        setWindowTitle(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Color scheme editor")));
        setObjectName(QStringLiteral("colorSchemeEditor"));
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
        auto* grid = new QGridLayout(controls);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(4);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(2, 1);
        scroll->setWidget(controls);
        scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
        columns->addWidget(scroll, 1);

        std::array<QString, roleCount> names{
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Window")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Surface")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Muted text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Placeholder")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Link")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent text")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Divider")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Avatar")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Unread channel")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar background")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar header")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat background")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Incoming")),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Outgoing"))
        };
        const auto addSwatch = [&](size_t i, int row, int col) {
            auto* button = new QPushButton(controls);
            button->setObjectName(QStringLiteral("schemeColor%1").arg(int(i)));
            button->setAccessibleName(names[i]);
            button->setAutoDefault(false);
            button->setFixedWidth(qMax(44, button->fontMetrics().height() * 2));
            auto* title = label(names[i], controls);
            title->setBuddy(button);
            grid->addWidget(title, row, col);
            grid->addWidget(button, row, col + 1);
            swatches_[i] = button;
            connect(button, &QPushButton::clicked, this, [this, i, name = names[i]] {
                const auto original = palette_;
                QColorDialog dialog(swatchColor(i), this);
                dialog.setWindowTitle(name);
                connect(&dialog, &QColorDialog::currentColorChanged, this, [this, i](const QColor& color) {
                    if (color.isValid()) {
                        setSwatchColor(i, color);
                        updatePreview();
                    }
                });
                if (dialog.exec() == QDialog::Accepted) {
                    setSwatchColor(i, dialog.selectedColor());
                    store();
                } else {
                    palette_ = original;
                }
                updatePreview();
            });
        };
        const auto& roles = AppearanceCatalog::interfaceRoles();
        const int sidebarStart = int(roles.indexOf(QStringLiteral("unreadChannel")));
        const int sidebarRow = 1 + (sidebarStart + 1) / 2;
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Interface")), controls), 0, 0, 1, 4);
        for (int i = 0; i < sidebarStart; ++i)
            addSwatch(size_t(i), 1 + i / 2, i % 2 * 2);

        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar")), controls), sidebarRow, 0, 1, 4);
        addSwatch(size_t(roles.indexOf(QStringLiteral("sidebarBackground"))), sidebarRow + 1, 0);
        addSwatch(size_t(roles.indexOf(QStringLiteral("sidebarHeader"))), sidebarRow + 1, 2);
        addSwatch(size_t(sidebarStart), sidebarRow + 2, 0);

        const int chatRow = sidebarRow + 3;
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat")), controls), chatRow, 0, 1, 4);
        for (int i = 0; i < AppearanceCatalog::chatRoles().size(); ++i)
            addSwatch(size_t(roles.size() + i), chatRow + 1 + i / 2, i % 2 * 2);
        disclosure_ = new ThemeToolButton(controls);
        disclosure_->setObjectName(QStringLiteral("schemeThreadAccents"));
        disclosure_->setText(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Thread accents")));
        disclosure_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        disclosure_->setCheckable(true);
        disclosure_->setArrowType(Qt::RightArrow);
        grid->addWidget(disclosure_, chatRow + 4, 0, 1, 4);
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
            updateThreadSwatches();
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
        grid->addWidget(section, chatRow + 5, 0, 1, 4);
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
        grid->addWidget(label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Pattern")), controls), chatRow + 2, 2);
        grid->addWidget(opacity_, chatRow + 2, 3);
        dark_ = new QCheckBox(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Dark scheme")), controls);
        dark_->setObjectName(QStringLiteral("schemeDark"));
        grid->addWidget(dark_, chatRow + 3, 0, 1, 4);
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
        grid->setRowStretch(chatRow + 6, 1);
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
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(schemes_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
            load(schemes_->currentData().toString());
        });
        refresh(catalog_.contains(selected) ? selected : QStringLiteral("dark"));
        // Base the initial height on the actual controls and font metrics,
        // not a guessed pixel budget. Scroll only on a genuinely small screen.
        grid->activate();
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
        const auto entry = catalog_.entry(id);
        loadedEntry_ = entry;
        palette_ = entry.isEmpty() ? AppearancePalette::builtinForScheme(id) : AppearancePalette::fromEntry(entry);
        if (palette_.threads.accents.size() == 12 && !palette_.threads.accents.front().isValid())
            for (int i = 0; i < palette_.threads.accents.size(); ++i)
                palette_.threads.accents[i] = palette_.threads.color(i, palette_.surface);
        if (AppearanceScheme::desktopChatUsesBase(id, catalog_))
            palette_.sidebarBackground = palette_.chat.background = palette_.surface;
        const QSignalBlocker opacityBlock(opacity_), darkBlock(dark_);
        const QSignalBlocker threadBlock(threadOpacity_), randomBlock(randomColors_);
        randomColors_->setChecked(palette_.threads.randomHues);
        threadOpacity_->setValue(qRound(palette_.threads.opacity * 100));
        opacity_->setValue(qRound(palette_.chat.patternOpacity * 100));
        dark_->setChecked(catalog_.dark(id));
        updatePreview();
    }

    void store()
    {
        if (!catalog_.setEntry(id_, palette_.toEntry(catalog_.name(id_), dark_->isChecked()))) {
            QMessageBox::warning(this, windowTitle(),
                editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Invalid scheme or scheme limit reached.")));
            load(id_);
        }
    }

    QColor swatchColor(size_t i)
    {
        return *palette_.colorRoles()[i];
    }

    void updateThreadSwatches()
    {
        threadGrid_->removeWidget(addColor_);
        while (threadGrid_->count()) {
            auto* item = threadGrid_->takeAt(0);
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        for (int i = 0; i < palette_.threads.accents.size(); ++i) {
            auto* title = label(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Thread %1")).arg(i + 1), fixedColors_);
            auto* button = new QPushButton(fixedColors_);
            button->setObjectName(QStringLiteral("schemeThreadColor%1").arg(i));
            const auto color = palette_.threads.accents[i];
            QPixmap pixmap(24, 14);
            pixmap.fill(color);
            button->setIcon(QIcon(pixmap));
            button->setToolTip(color.name());
            connect(button, &QPushButton::clicked, this, [this, i, title] {
                QColorDialog dialog(palette_.threads.accents[i], this);
                dialog.setWindowTitle(title->text());
                if (dialog.exec() == QDialog::Accepted) {
                    palette_.threads.accents[i] = dialog.selectedColor();
                    store();
                    updatePreview();
                }
            });
            auto* remove = new CompactPushButton(QStringLiteral("−"), fixedColors_);
            remove->setEnabled(palette_.threads.accents.size() > 1);
            remove->setAccessibleName(editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Remove thread color")));
            connect(remove, &QPushButton::clicked, this, [this, i] {
                palette_.threads.accents.removeAt(i);
                updatePreview();
                store();
            });
            const int row = i / 2, col = i % 2 * 3;
            threadGrid_->addWidget(title, row, col);
            threadGrid_->addWidget(button, row, col + 1);
            threadGrid_->addWidget(remove, row, col + 2);
        }
        addColor_->setEnabled(palette_.threads.accents.size() < 64);
        threadGrid_->addWidget(addColor_, (palette_.threads.accents.size() + 1) / 2, 0, 1, 6);
    }

    void setSwatchColor(size_t i, const QColor& color)
    {
        if (i < roleCount) {
            *palette_.colorRoles()[i] = color;
            return;
        }

    }

    void updatePreview()
    {
        for (size_t i = 0; i < swatches_.size(); ++i) {
            const auto color = swatchColor(i);
            QPixmap swatch(24, 14);
            swatch.fill(color);
            QPainter painter(&swatch);
            painter.setPen(QColor(Qt::gray));
            painter.drawRect(swatch.rect().adjusted(0, 0, -1, -1));
            painter.end();
            swatches_[i]->setIcon(QIcon(swatch));
            swatches_[i]->setIconSize(swatch.size());
            swatches_[i]->setToolTip(color.name());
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
                : palette_.threads.accents.isEmpty() ? QColor() : palette_.threads.accents.at(qMin<size_t>(previewAccent_, palette_.threads.accents.size() - 1));
        }
        preview_->setAppearance(palette_, accent);
    }

    void saveAs()
    {
        bool ok = false;
        const auto name = QInputDialog::getText(this, windowTitle(),
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "Scheme name")),
            QLineEdit::Normal,
            editorTr(QT_TRANSLATE_NOOP("ColorSchemeEditor", "%1 copy")).arg(catalog_.name(id_)), &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        const auto entry = palette_.toEntry(name, dark_->isChecked());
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
            {"scheme", palette_.toEntry(catalog_.name(id_), dark_->isChecked())}}).toJson();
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
    QCheckBox* dark_;
    SchemePreview* preview_;
    static constexpr size_t roleCount = 18;
    size_t previewAccent_ = 0;
    QToolButton* disclosure_;
    QSpinBox* threadOpacity_;
    QCheckBox* randomColors_;
    QGridLayout* threadGrid_;
    QPushButton* addColor_;
    QWidget* fixedColors_;
    std::array<QPushButton*, roleCount> swatches_{};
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
