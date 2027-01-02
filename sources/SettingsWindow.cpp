/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#include "ui/ApplicationAppearance.h"
#include "ui/FocusColor.h"
#include "options/ConversationAliases.h"
#include "ui/ContextMenus.h"
#include "ui/WorkProfileEditor.h"
#include "navigation/VimOptions.h"
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include "ui/ShortcutBindings.h"
#include "ui/NotificationExceptions.h"
#include <QTabWidget>
#include "SettingsWindow.h"

#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
#include "update/UpdateTrustPolicy.h"
#endif

#include <QApplication>
#include <QKeySequenceEdit>
#include <QSpinBox>
#include <QFrame>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QLocale>
#include <QPushButton>
#include <QTreeWidget>
#include "backend/AttachmentDownloadIndex.h"
#include "chat-area/post/attachments/AttachmentPresentation.h"
#include <QScrollArea>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPainter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QEvent>
#include <QVBoxLayout>

#include "options/ApplicationSettings.h"
#include "notifications/SoundThemeAudio.h"
#include "ui/OverlayScrollBarManager.h"
#include "ui/ColorSchemeEditor.h"
#include "ui/ThemeIconWidgets.h"
#include <QScreen>
#include <QWindow>
#include "settings-form/WidgetsRenderer.h"
#include "ui_SettingsWindow.h"

namespace Mattermost {
namespace {

void showManagedDownloads(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Managed downloads"));
    dialog.resize(720, 420);
    auto* layout = new QVBoxLayout(&dialog);
    auto* help = new QLabel(QObject::tr(
        "These files count towards the managed download limit. To free space, "
        "show a file in the file manager and remove it there. Explicit exports "
        "and other files are not listed."), &dialog);
    help->setWordWrap(true);
    layout->addWidget(help);
    auto* tree = new QTreeWidget(&dialog);
    tree->setRootIsDecorated(false);
    tree->setUniformRowHeights(true);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setHeaderLabels({QObject::tr("File"), QObject::tr("Size"), QObject::tr("Folder")});
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(tree, 1);
    auto* summary = new QLabel(&dialog);
    layout->addWidget(summary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* refresh = buttons->addButton(QObject::tr("Refresh"), QDialogButtonBox::ActionRole);
    auto* reveal = buttons->addButton(QObject::tr("Show in file manager"), QDialogButtonBox::ActionRole);
    reveal->setEnabled(false);
    layout->addWidget(buttons);
    const auto reload = [tree, summary, reveal] {
        tree->clear();
        reveal->setEnabled(false);
        bool ok = false;
        const auto paths = AttachmentDownloadIndex::instance().managedPaths(&ok);
        qint64 bytes = 0;
        for (const auto& path : paths) {
            const QFileInfo file(path);
            bytes += file.size();
            auto* row = new QTreeWidgetItem(tree, {
                file.fileName(), QLocale().formattedDataSize(file.size()), file.absolutePath()});
            row->setData(0, Qt::UserRole, path);
            row->setToolTip(2, path);
            row->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
        summary->setText(ok ? QObject::tr("%1 files — %2")
            .arg(paths.size()).arg(QLocale().formattedDataSize(bytes))
            : QObject::tr("Download index unavailable"));
    };
    QObject::connect(refresh, &QPushButton::clicked, &dialog, reload);
    QObject::connect(tree, &QTreeWidget::itemSelectionChanged, &dialog, [tree, reveal] {
        reveal->setEnabled(!tree->selectedItems().isEmpty());
    });
    QObject::connect(reveal, &QPushButton::clicked, &dialog, [tree] {
        if (auto* row = tree->currentItem())
            AttachmentPresentation::revealFile(row->data(0, Qt::UserRole).toString());
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    reload();
    dialog.exec();
}

class SettingsSectionDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.rwidth() += option.fontMetrics.horizontalAdvance(QLatin1Char('M')) * 2;
        size.rheight() += qMax(6, option.fontMetrics.height() / 2);
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        const auto* style = item.widget ? item.widget->style() : QApplication::style();
        const bool selected = item.state.testFlag(QStyle::State_Selected);
        const int padding = item.fontMetrics.horizontalAdvance(QLatin1Char('M')) / 2;
        const QRect textRect = item.rect.adjusted(padding, 0, -padding, 0);

        const auto& roles = selectionColors();
        const bool hover = !selected && item.state.testFlag(QStyle::State_MouseOver)
            && item.state.testFlag(QStyle::State_Enabled) && roles.sidebarHover.isValid();
        painter->save();
        // Composite translucent interaction colors once over the same surface as the viewport.
        painter->fillRect(item.rect, item.palette.brush(QPalette::AlternateBase));
        if (selected) {
            if (roles.sidebarSelected.isValid())
                paintSidebarSelection(*painter, item.rect, roles.sidebarSelected, QApplication::palette().highlight().color());
            else
                painter->fillRect(item.rect, item.palette.color(QPalette::Highlight));
        } else if (hover) {
            painter->fillRect(item.rect, roles.sidebarHover);
            item.palette.setColor(QPalette::Text, roles.sidebarHoverText);
        }

        painter->setFont(item.font);
        const auto alignment = QStyle::visualAlignment(item.direction, Qt::AlignLeft | Qt::AlignVCenter);
        style->drawItemText(painter, textRect, alignment,
            item.palette, item.state.testFlag(QStyle::State_Enabled),
            item.fontMetrics.elidedText(item.text, item.textElideMode, textRect.width()),
            selected ? QPalette::HighlightedText : QPalette::Text);

        if (!selected && index.row() + 1 < index.model()->rowCount(index.parent())) {
            QColor separator = item.palette.color(QPalette::WindowText);
            separator.setAlpha(70);
            painter->setPen(QPen(separator, 1, Qt::DotLine));
            painter->drawLine(textRect.bottomLeft(), textRect.bottomRight());
        }
        if (item.state.testFlag(QStyle::State_HasFocus)) {
            QStyleOptionFocusRect focus;
            focus.rect = item.rect.adjusted(1, 1, -1, -1);
            focus.state = item.state | QStyle::State_Item;
            focus.direction = item.direction;
            focus.palette = item.palette;
            focus.backgroundColor = selected ? item.palette.color(QPalette::Highlight) : item.palette.color(QPalette::AlternateBase);
            style->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, painter, item.widget);
        }
        painter->restore();
    }
};

class SettingsSectionList final : public QListWidget
{
public:
    using QListWidget::QListWidget;

    QSize sizeHint() const override
    {
        auto result = QListWidget::sizeHint();
        const int textWidth = qMax(sizeHintForColumn(0), fontMetrics().horizontalAdvance(QStringLiteral("MMMMMMMMMM")));
        result.setWidth(textWidth + 2 * frameWidth() + style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this));
        return result;
    }

protected:
    void changeEvent(QEvent* event) override
    {
        QListWidget::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            updateGeometry();
    }
};

} // namespace

SettingsWindow::SettingsWindow(QWidget *parent, bool messageSoundControl, const QList<Account*>& accounts) :
    QDialog(parent),
    ui(new Ui::SettingsWindow)
{
    setButtonZone(this, ButtonZone::Settings);
    OverlayScrollBarManager::useNativeScrollBars(*this);
    ui->setupUi(this);
    ApplicationSettingsFeatures features;
    features.desktop = true;
    features.messageNotificationSoundControl = messageSoundControl;
#ifdef MATTERLEAST_ENABLE_AI
    features.ai = true;
#endif
#if (defined(Q_OS_WIN) || defined(Q_OS_MACOS)) && !defined(MATTERLEAST_UPDATES_DISABLED)
    if (updateChecksCompiled())
        features.updateChannelDefault = defaultUpdateChannelName();
#endif
    applicationSettings_ = createApplicationSettings(this, features);
    auto* body = new QWidget(this);
    auto* columns = new QHBoxLayout(body);
    columns->setContentsMargins(0, 0, 0, 0);
    sections_ = new SettingsSectionList(body);
    sections_->setObjectName(QStringLiteral("settingsSections"));
    sections_->setItemDelegate(new SettingsSectionDelegate(sections_));
    sections_->setSelectionMode(QAbstractItemView::SingleSelection);
    sections_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sections_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    sections_->setFrameShape(QFrame::NoFrame);
    // Use a palette role rather than a copied color: the navigation panel
    // must follow live appearance previews and native system themes.
    sections_->setBackgroundRole(QPalette::AlternateBase);
    sections_->setAutoFillBackground(true);
    sections_->viewport()->setBackgroundRole(QPalette::AlternateBase);
    sections_->viewport()->setAutoFillBackground(true);
    followApplicationAppearance(sections_, [sections = sections_] {
        const auto colors = AppearancePalette::forScheme(effectiveApplicationColorScheme());
        QPalette navigation;
        if (colors.advancedSelection) {
            navigation.setColor(QPalette::AlternateBase, colors.sidebarBackground);
            navigation.setColor(QPalette::WindowText, colors.sidebarText);
            navigation.setColor(QPalette::Text, colors.sidebarText);
            navigation.setColor(QPalette::Highlight, colors.selection.sidebarSelected);
            navigation.setColor(QPalette::HighlightedText, colors.selection.sidebarSelectedText);
        }
        sections->setPalette(navigation);
    });
    pages_ = new QStackedWidget(body);
    pages_->setObjectName(QStringLiteral("settingsPages"));
    columns->addWidget(sections_);
    columns->addWidget(pages_, 1);
    connect(sections_, &QListWidget::currentRowChanged, pages_, &QStackedWidget::setCurrentIndex);
    connect(pages_, &QStackedWidget::currentChanged, this, [](int) { stopSoundPreview(); });
    connect(this, &QDialog::finished, this, [](int) { stopSoundPreview(); });
    connect(applicationSettings_, &SettingsForm::Form::valuesChanged, this, [] { stopSoundPreview(); });
    for (const auto& entry : applicationSettings_->pages()) {
        const auto descriptor = entry.toMap();
        const auto id = descriptor.value("id").toString();
        auto* page = new QWidget(pages_);
        auto* layout = new QVBoxLayout(page);
        layout->setContentsMargins(12, 12, 12, 12);
        layout->setSpacing(8);
        if (id == QLatin1String("ai"))
            page->setObjectName(QStringLiteral("aiSettingsTab"));
        SettingsForm::FieldAction action;
        if (id == QLatin1String("appearance")) {
            action = [this](const QString& key) {
                if (key != Aliases::enabled) return;
                if (QMessageBox::question(this, tr("Clear all aliases"),
                        tr("Clear aliases for all accounts on this device, including offline accounts, when you save settings?"),
                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes) {
                    clearAliases_ = true;
                    if (clearAliasesButton_) clearAliasesButton_->setEnabled(false);
                }
            };
        }
        if (id == QLatin1String("sounds")) {
            if (soundPreviewAvailable()) {
                action = [this](const QString& key) {
                    for (const auto event : {SoundEvent::Message, SoundEvent::Favorite, SoundEvent::Mention,
                            SoundEvent::PersonalMention, SoundEvent::KTalk, SoundEvent::IncomingCall,
                            SoundEvent::Sent, SoundEvent::Missed, SoundEvent::Declined}) {
                        if (key != soundModeKey(event)) continue;
                        const auto values = applicationSettings_->values();
                        const auto choice = resolveSound(event, [&values](const QString& name, const QVariant& fallback) {
                            return values.value(name, fallback);
                        });
                        const auto error = previewSound(choice);
                        if (!error.isEmpty()) QMessageBox::information(this, tr("Sound preview"), error);
                        break;
                    }
                };
            } else {
                auto* help = new QLabel(tr("Local preview is not available in this build. System notification sounds may still work."), page);
                help->setWordWrap(true);
                layout->addWidget(help);
            }
        }
        auto* fields = SettingsForm::renderWidgets(*applicationSettings_, id, page, action);
        if (id == QLatin1String("notifications")) {
            auto* tabs = new QTabWidget(page);
            exceptions_ = new NotificationExceptions(accounts, tabs);
            tabs->addTab(fields, tr("Defaults"));
            tabs->addTab(exceptions_, tr("Exceptions"));
            layout->addWidget(tabs, 1);
        } else if (id == QLatin1String("navigation")) {
            auto* tabs = new QTabWidget(page);
            tabs->addTab(fields, tr("General"));
            auto* scroll = new QScrollArea(tabs);
            scroll->setWidgetResizable(true);
            scroll->setFrameShape(QFrame::NoFrame);
            auto* vimPage = new QWidget(scroll);
            scroll->setWidget(vimPage);
            auto* column = new QVBoxLayout(vimPage);
            vimEnabled_ = new QCheckBox(tr("Enable Vim mode"), vimPage);
            vimEnabled_->setObjectName(QStringLiteral("vimEnabled"));
            vimEnabled_->setChecked(VimOptions::enabled()->value().toBool());
            column->addWidget(vimEnabled_);
            auto* controls = new QWidget(vimPage);
            column->addWidget(controls);
            column->addStretch();
            auto* form = new QFormLayout(controls);
            form->setRowWrapPolicy(QFormLayout::WrapLongRows);
            auto* help = new QLabel(tr("Press keys in order to record a sequence of up to four steps. Cancel and hint deletion use one step."), controls);
            help->setWordWrap(true);
            form->addRow(help);
            vimDistance_ = new QSpinBox(controls);
            vimDistance_->setObjectName(QStringLiteral("vimScrollDistance"));
            vimDistance_->setRange(1, 1000);
            vimDistance_->setValue(VimOptions::scrollDistance()->value().toInt());
            form->addRow(tr("Scroll distance (pixels)"), vimDistance_);
            for (int i = 0; i < VimOptions::Count; ++i) {
                auto* edit = new QKeySequenceEdit(VimOptions::binding(i), controls);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
                if (i == VimOptions::Cancel || i == VimOptions::HintBackspace) edit->setMaximumSequenceLength(1);
#endif
                edit->setAccessibleName(VimOptions::title(i));
                edit->setObjectName(i <= VimOptions::HalfUp ? QStringLiteral("vimMotion%1").arg(i)
                    : QStringLiteral("vimKey_") + QString::fromLatin1(VimOptions::commands[i].name));
                vimKeys_.append(edit);
                auto* row = new QHBoxLayout;
                row->addWidget(edit, 1);
                if (i != VimOptions::Cancel) {
                    auto* clear = new QPushButton(tr("Clear"), controls);
                    clear->setAutoDefault(false);
                    connect(clear, &QPushButton::clicked, edit, &QKeySequenceEdit::clear);
                    row->addWidget(clear);
                }
                form->addRow(VimOptions::title(i), row);
            }
            {
                auto* combo = new QComboBox(controls);
                for (auto mod : {Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier})
                    combo->addItem(VimOptions::modifierName(mod), int(mod));
                combo->setCurrentIndex(combo->findData(int(VimOptions::modifier())));
                vimReverse_ = combo;
                form->addRow(VimOptions::modifierTitle(), combo);
            }
            auto* reset = new QPushButton(tr("Reset to defaults"), controls);
            reset->setObjectName(QStringLiteral("vimReset"));
            reset->setAutoDefault(false);
            connect(reset, &QPushButton::clicked, this, [this] {
                for (int i = 0; i < VimOptions::Count; ++i)
                    vimKeys_[i]->setKeySequence(QKeySequence::fromString(
                        QString::fromLatin1(VimOptions::commands[i].initial), QKeySequence::PortableText));
                vimDistance_->setValue(VimOptions::defaultDistance);
                vimReverse_->setCurrentIndex(0);
            });
            form->addRow(reset);
            controls->setVisible(vimEnabled_->isChecked());
            connect(vimEnabled_, &QCheckBox::toggled, controls, &QWidget::setVisible);
            tabs->addTab(scroll, tr("Vim mode"));
            contextMenus_ = new ContextMenus::Page(tabs);
            tabs->addTab(contextMenus_, QCoreApplication::translate("ContextMenus", "Context menus"));
            layout->addWidget(tabs, 1);
        } else {
            layout->addWidget(fields, 1);
        }
        if (id == QLatin1String("appearance")) {
            clearAliasesButton_ = fields->findChild<QPushButton*>(Aliases::enabled + QStringLiteral("/action"));
            if (clearAliasesButton_) {
                clearAliasesButton_->setAccessibleName(clearAliasesButton_->text());
                clearAliasesButton_->setToolTip(tr("Remove all saved aliases on this device when you save settings."));
                clearAliasesButton_->setEnabled(!Aliases::Store::instance().snapshot().isEmpty());
            }
            auto* edit = new ThemeIconButton(page);
            edit->setObjectName(QStringLiteral("editColorSchemes"));
            edit->setAutoDefault(false);
            edit->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/edit"));
            edit->setProperty(ThemeIconToolbarProperty, true);
            edit->setToolTip(tr("Edit schemes…"));
            edit->setAccessibleName(edit->toolTip());
            const int extent = qMax(26, edit->fontMetrics().height() + 8);
            edit->setFixedSize(extent, extent);
            edit->setIconSize(QSize(extent - 8, extent - 8));
            auto* mode = fields->findChild<QWidget*>(QStringLiteral("appearanceMode"));
            auto* line = mode ? qobject_cast<QHBoxLayout*>(mode->layout()) : nullptr;
            if (line)
                line->insertWidget(line->count() - 1, edit);
            else
                layout->insertWidget(0, edit, 0, Qt::AlignRight);
            connect(edit, &QPushButton::clicked, this, [this] {
                editColorSchemes(*applicationSettings_, this);
            });
        }
        if (id == QLatin1String("attachments")) {
            auto* group = new QGroupBox(tr("Managed downloads"), page);
            auto* groupLayout = new QHBoxLayout(group);
            auto* usage = new QLabel(group);
            usage->setObjectName(QStringLiteral("managedDownloadUsage"));
            usage->setWordWrap(true);
            auto* manage = new QPushButton(tr("Manage downloaded files…"), group);
            manage->setObjectName(QStringLiteral("manageDownloadsButton"));
            groupLayout->addWidget(usage, 1);
            groupLayout->addWidget(manage);
            const auto refresh = [usage] {
                const qint64 bytes = AttachmentDownloadIndex::instance().managedBytes();
                usage->setText(bytes < 0 ? tr("Download index unavailable")
                    : tr("Used: %1").arg(QLocale().formattedDataSize(bytes)));
            };
            connect(manage, &QPushButton::clicked, page, [page, refresh] {
                showManagedDownloads(page);
                refresh();
            });
            layout->addWidget(group);
            connect(pages_, &QStackedWidget::currentChanged, page, [page, refresh](int) {
                if (page->isVisible()) refresh();
            });
            refresh();
        }
        addSettingsPage(page, descriptor.value("title").toString());
    }
#ifdef MATTERLEAST_HAS_DIRECTORY
    if (auto* work = WorkProfileEditor::settingsPage(accounts, this))
        addSettingsPage(work, WorkProfileEditor::tr("Work profile"));
#endif
    addSettingsPage(Shortcuts::makePage(pages_, &shortcutEditors_),
                    Shortcuts::title(Shortcuts::commands[Shortcuts::Help].title));
    if (sections_->count())
        sections_->setCurrentRow(0);
    ui->verticalLayout->insertWidget(0, body, 1);
    // Keep the initial page readable at translated label lengths; the
    // dialog remains resizable and small screens retain the scroll fallback.
    const auto* screen = parent && parent->windowHandle()
        ? parent->windowHandle()->screen() : QApplication::primaryScreen();
    const int available = screen ? qMax(320, screen->availableGeometry().width() - 48) : 1200;
    int preferred = width();
    for (int i = 0; i < pages_->count(); ++i) {
        auto* scroll = qobject_cast<QScrollArea*>(pages_->widget(i));
        if (scroll && scroll->widget())
            preferred = qMax(preferred, scroll->widget()->minimumSizeHint().width()
                + sections_->sizeHint().width() + 52);
    }
    resize(qMin(preferred, available), height());
}

void SettingsWindow::addSettingsPage(QWidget* page, const QString& title)
{
    auto* scroll = new QScrollArea(pages_);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(page);
    pages_->addWidget(scroll);
    sections_->addItem(title);
    sections_->updateGeometry();
}

SettingsWindow::~SettingsWindow()
{
    stopSoundPreview();
    delete ui;
}

void SettingsWindow::accept()
{
    if (!contextMenus_->validate()) return;
    if (vimEnabled_ && vimEnabled_->isChecked()) {
        QVector<QKeySequence> bindings;
        for (auto* edit : vimKeys_) bindings.append(VimOptions::normalize(edit->keySequence()));
        const auto problem = VimOptions::conflict(bindings,
            vimReverse_->currentData().toInt(),
            shortcutEditors_.at(Shortcuts::Switch)->keySequence());
        if (!problem.isEmpty()) {
            QMessageBox::warning(this, tr("Vim mode"), problem);
            return;
        }
    }
    QVector<QKeySequence> keys;
    for (auto* edit : shortcutEditors_) keys.append(edit->keySequence());
    const auto error = Shortcuts::conflict(keys);
    if (!error.isEmpty()) {
        QMessageBox::warning(this, Shortcuts::title(Shortcuts::commands[Shortcuts::Help].title), error);
        return;
    }
    if (clearAliases_) Aliases::Store::instance().replace(QVariantMap{});
    QDialog::accept();
}

void SettingsWindow::reject()
{
    if (!applicationSettings_->discard())
        qWarning("Could not restore previewed settings");
    QDialog::reject();
}

void SettingsWindow::applyNewSettings ()
{
    contextMenus_->apply();
    for (int i = 0; i < shortcutEditors_.size(); ++i) {
        const auto key = shortcutEditors_.at(i)->keySequence();
        auto* option = Shortcuts::option(Shortcuts::Command(i));
        if (key != Shortcuts::sequence(Shortcuts::Command(i)))
            option->setValue(key.toString(QKeySequence::PortableText));
    }
    for (int i = 0; i < vimKeys_.size(); ++i)
        VimOptions::option(i)->setValue(VimOptions::normalize(vimKeys_[i]->keySequence()).toString(QKeySequence::PortableText));
    if (vimReverse_) VimOptions::modifierOption()->setValue(vimReverse_->currentData());
    if (vimDistance_) VimOptions::scrollDistance()->setValue(vimDistance_->value());
    if (vimEnabled_) VimOptions::enabled()->setValue(vimEnabled_->isChecked());
    if (exceptions_) exceptions_->apply();
    if (!applicationSettings_->apply())
        qWarning("Could not persist application settings");
}

} /* namespace Mattermost */
