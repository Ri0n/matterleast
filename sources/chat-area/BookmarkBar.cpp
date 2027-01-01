// SPDX-License-Identifier: MIT
#include "BookmarkBar.h"
#include "backend/Account.h"
#include "backend/AttachmentService.h"
#include "backend/PlainTextAttachment.h"
#include "backend/types/BackendFile.h"
#include "choose-emoji-dialog/ChooseEmojiDialog.h"
#include "options/DownloadLocation.h"
#include "options/MLOptions.h"
#include "post/MessageContentWidget.h"
#include "post/attachments/AttachedImageFile.h"
#include "post/attachments/AttachmentSaveFile.h"
#include "Settings.h"
#include "ui/BusyIndicator.h"
#include "ui/ThemeIconWidgets.h"
#include "navigation/AppNavigationService.h"
#include "ui/EmojiRaster.h"
#include "ui/IconUtils.h"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QMouseEvent>
#include <QPushButton>
#include <QStyle>
#include <QToolButton>

namespace Mattermost {
namespace {
QString label(const QVariantMap& row)
{
    QString text = row.value("display_name").toString();
    text.replace('&', "&&");
    return text;
}
constexpr auto dragFormat = "application/x-matterleast-channel-bookmark";
}

BookmarkBar::BookmarkBar(Account& owner, ChannelHeaderTextLabel& header, QWidget* chat)
    : QWidget(chat), account_(owner), header_(header), more_(new QToolButton(this)), plus_(new QToolButton(this))
{
    setObjectName("channelBookmarkBar");
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* box = new QHBoxLayout(this);
    box->setContentsMargins(4, 0, 4, 0);
    box->setSpacing(2);
    for (auto* button : {more_, plus_}) {
        button->setAutoRaise(true);
        box->addWidget(button);
    }
    box->addStretch();
    plus_->setText("+");
    plus_->setToolTip(tr("Add bookmark"));
    plus_->setAccessibleName(plus_->toolTip());
    auto* createMenu = new QMenu(plus_);
    installMenu(createMenu);
    connect(plus_, &QToolButton::clicked, createMenu, [this, createMenu] {
        createMenu->popup(plus_->mapToGlobal(QPoint(0, plus_->height())));
    });
    connect(model_.page(), &BookmarkPage::opened, this, &BookmarkBar::showPage);
    more_->setText(QStringLiteral("…"));
    more_->setToolTip(tr("More bookmarks"));
    more_->setAccessibleName(more_->toolTip());
    more_->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more_);
    more_->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        qDeleteAll(menu->findChildren<QMenu*>(QString(), Qt::FindDirectChildrenOnly));
        menu->clear();
        for (int i = 0; i < buttons_.size(); ++i) {
            if (!buttons_[i]->isHidden()) continue;
            const auto row = rows_[i].toMap();
            auto* sub = menu->addMenu(label(row));
            addActions(sub, row, i);
        }
    });
    connect(&model_, &ChannelBookmarks::changed, this, &BookmarkBar::rebuild);
    connect(&model_, &ChannelBookmarks::linkRequested, this, [this](const QUrl& url) {
        account_.navigation().openUrl(url);
    });
    connect(&model_, &ChannelBookmarks::fileRequested, this, &BookmarkBar::openFile);
    connect(&model_, &ChannelBookmarks::failed, this, &BookmarkBar::report);
    connect(&model_, &ChannelBookmarks::reset, this, [this] {
        if (editor_) editor_->reject();
        more_->menu()->close();
    });
    hide();
    chat->installEventFilter(this);
}

void BookmarkBar::bind(Backend* session, const QString& channel)
{
    model_.bind(session, channel);
}

void BookmarkBar::installMenu(QMenu* menu)
{
    auto* add = menu->addAction(tr("Add bookmark…"), this, [this] { edit(); });
    add->setObjectName("addChannelBookmark");
    IconUtils::setMenuActionIcon(*add, QStringLiteral(":/icons/bookmark"));
    auto* page = menu->addAction(tr("Create page…"), model_.page(), &BookmarkPage::create);
    auto update = [this, add, page] {
        page->setVisible(model_.available());
        page->setEnabled(!model_.busy() && rows_.size() < 50);
        add->setVisible(model_.available());
        add->setEnabled(!model_.busy() && rows_.size() < 50);
    };
    connect(&model_, &ChannelBookmarks::changed, add, update);
    update();
}

void BookmarkBar::report(const QString& message)
{
    auto* dialog = new QMessageBox(QMessageBox::Warning, tr("Channel bookmarks"), message,
                                   QMessageBox::Ok, editor_ ? static_cast<QWidget*>(editor_.data()) : this);
    dialog->setTextFormat(Qt::PlainText);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void BookmarkBar::openFile(const QVariantMap& fileData)
{
    BackendFile file(QJsonObject::fromVariantMap(fileData));
    if (file.mimeType.isEmpty() || file.mimeType == QStringLiteral("application/octet-stream"))
        file.mimeType = QMimeDatabase().mimeTypeForFile(file.name, QMimeDatabase::MatchExtension).name();
    auto& service = account_.attachments();
    if (AttachedImageFile::tryOpenMedia(service, file, this)) return;

    // Markdown pages are handled by ChannelBookmarks before fileRequested.
    // Never launch an arbitrary binary from a shared bookmark.
    const qint64 size = fileData.value("size", -1).toLongLong();
    if (!isPlainTextAttachment(file.name, file.mimeType) || size < 0 || size > plainTextAttachmentLimit) {
        saveFile(fileData);
        return;
    }
    const auto directory = MLOptions::instance()->value<QString>(DOWNLOAD_LOCATION, defaultDownloadLocation());
    service.downloadManagedFile(file.id, file.name, size, directory, {},
        [self = QPointer<BookmarkBar>(this), generation = service.dataGeneration(),
         fileData, mime = file.mimeType](const QString& path, const QString& error) {
            if (!self || generation != self->account_.attachments().dataGeneration()) return;
            if (!error.isEmpty()) self->report(error);
            else if (!MessageContentWidget::openPlainTextFile(path, mime, self))
                self->saveFile(fileData);
        });
}

void BookmarkBar::saveFile(const QVariantMap& file)
{
    auto* dialog = new QFileDialog(this, tr("Save bookmark file"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->selectFile(QFileInfo(file.value("name").toString()).fileName());
    connect(&model_, &ChannelBookmarks::reset, dialog, &QDialog::reject);
    connect(dialog, &QFileDialog::fileSelected, this, [this, file](const QString& path) {
        AttachmentSaveFile::saveToPath(account_.attachments(), file.value("id").toString(), path, this);
    });
    dialog->open();
}

void BookmarkBar::addActions(QMenu* menu, const QVariantMap& row, int index)
{
    const auto id = row.value("id").toString();
    menu->addAction(tr("Open"), this, [this, id] { model_.open(id); });
    if (row.value("type") == "link")
        menu->addAction(tr("Copy link"), this, [row] {
            QApplication::clipboard()->setText(row.value("link_url").toString());
        });
    menu->addSeparator();
    if (row.value("type") == "file")
        menu->addAction(tr("Save bookmark file"), this, [this, row] { saveFile(row.value("file").toMap()); });
    menu->addAction(tr("Edit…"), this, [this, row] { edit(row); });
    if (index > 0)
        menu->addAction(tr("Move left"), this, [this, id, index] { model_.move(id, index - 1); });
    if (index + 1 < rows_.size())
        menu->addAction(tr("Move right"), this, [this, id, index] { model_.move(id, index + 1); });
    menu->addAction(tr("Delete…"), this, [this, id] {
        auto* confirm = new QMessageBox(QMessageBox::Question, tr("Delete bookmark"),
            tr("Remove this bookmark for everyone in the channel?"),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        confirm->setDefaultButton(QMessageBox::Cancel);
        confirm->setAttribute(Qt::WA_DeleteOnClose);
        connect(&model_, &ChannelBookmarks::reset, confirm, &QDialog::reject);
        connect(confirm, &QDialog::finished, this, [this, id](int answer) {
            if (answer == QMessageBox::Yes) model_.remove(id);
        });
        confirm->open();
    });
}

void BookmarkBar::rebuild()
{
    plus_->setEnabled(!model_.busy() && model_.rows().size() < 50);
    if (rows_ == model_.rows()) return;
    rows_ = model_.rows();
    more_->menu()->close();
    for (auto* button : buttons_) {
        layout()->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    buttons_.clear();
    for (const auto& value : rows_) {
        const auto row = value.toMap();
        auto* button = new QToolButton(this);
        const auto title = row.value("display_name").toString();
        const auto name = row.value("emoji").toString();
        QString glyph;
        if (!name.isEmpty()) {
            auto& registry = account_.emojiRegistry();
            const auto updateIcon = [button, &registry, name] {
                if (const auto emoji = registry.lookupByName(name)) {
                    const auto path = EmojiRegistry::presentationImagePath(*emoji);
                    if (!path.isEmpty())
                        button->setIcon(QIcon(EmojiRaster::sourcePath(path)));
                }
            };
            connect(&registry, &EmojiRegistry::customEmojiAdded, button, [updateIcon, name](const QString& added) {
                if (added == name) updateIcon();
            });
            if (const auto emoji = registry.resolveByName(name)) {
                if (EmojiRegistry::presentationImagePath(*emoji).isEmpty()) glyph = emoji->unicodeString;
                else updateIcon();
            }
        }
        const auto caption = fontMetrics().elidedText(title, Qt::ElideRight, 180);
        button->setText((glyph.isEmpty() ? QString() : glyph + " ") + QString(caption).replace('&', "&&"));
        if (glyph.isEmpty() && button->icon().isNull())
            button->setIcon(row.value("type") == "file" ? style()->standardIcon(QStyle::SP_FileIcon)
                                                        : IconUtils::symbolicIcon(QStringLiteral(":/icons/link")));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setAutoRaise(true);
        button->setAccessibleName(title);
        button->setToolTip(QStringLiteral("<qt>") + title.toHtmlEscaped() + QStringLiteral("<br>")
                           + row.value("link_url").toString().toHtmlEscaped() + QStringLiteral("</qt>"));
        button->setAcceptDrops(true);
        button->installEventFilter(this);
        const int i = buttons_.size();
        static_cast<QHBoxLayout*>(layout())->insertWidget(i, button);
        buttons_.append(button);
        connect(button, &QToolButton::clicked, this, [this, row] { model_.open(row.value("id").toString()); });
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(button, &QWidget::customContextMenuRequested, button, [this, button, row, i](QPoint point) {
            auto* menu = new QMenu(button);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            addActions(menu, row, i);
            menu->popup(button->mapToGlobal(point));
        });
    }
    setVisible(!rows_.isEmpty());
    arrange();
}

void BookmarkBar::resizeEvent(QResizeEvent*) { arrange(); }

void BookmarkBar::arrange()
{
    int remaining = width() - 10 - plus_->sizeHint().width();
    int total = 0;
    for (auto* b : buttons_) total += b->sizeHint().width() + 2;
    more_->setVisible(total > remaining);
    if (total > remaining) remaining -= more_->sizeHint().width() + 2;
    for (auto* b : buttons_) {
        remaining -= b->sizeHint().width() + 2;
        b->setVisible(remaining >= 0);
    }
}

bool BookmarkBar::eventFilter(QObject* target, QEvent* event)
{
    if (target == parentWidget()) {
        if (event->type() == QEvent::Show) model_.setActive(true);
        if (event->type() == QEvent::Hide) model_.setActive(false);
        return false;
    }
    auto* button = qobject_cast<QToolButton*>(target);
    const int i = buttons_.indexOf(button);
    if (i < 0 || model_.busy()) return false;
    if (event->type() == QEvent::MouseButtonPress)
        press_ = static_cast<QMouseEvent*>(event)->pos();
    if (event->type() == QEvent::MouseMove) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        if ((mouse->buttons() & Qt::LeftButton) && button->isDown()
            && (mouse->pos() - press_).manhattanLength() >= QApplication::startDragDistance()) {
            button->setDown(false);
            auto* drag = new QDrag(this);
            auto* mimeData = new QMimeData;
            mimeData->setData(dragFormat, rows_[i].toMap().value("id").toByteArray());
            drag->setMimeData(mimeData);
            drag->setPixmap(button->grab());
            drag->exec(Qt::MoveAction);
            return true;
        }
    }
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::Drop) {
        auto* drop = static_cast<QDropEvent*>(event);
        if (drop->source() == this && drop->mimeData()->hasFormat(dragFormat)) {
            drop->acceptProposedAction();
            if (event->type() == QEvent::Drop)
                model_.move(QString::fromUtf8(drop->mimeData()->data(dragFormat)), i);
            return true;
        }
    }
    return false;
}

void BookmarkBar::edit(const QVariantMap& row)
{
    if (editor_ || model_.busy() || !model_.available()) return;
    const auto id = row.value("id").toString();
    auto* dialog = new QDialog(parentWidget());
    editor_ = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(id.isEmpty() ? tr("Add bookmark") : tr("Edit bookmark"));
    auto* form = new QFormLayout(dialog);
    auto* title = new QLineEdit(row.value("display_name").toString());
    title->setObjectName("bookmarkTitle");
    auto* link = new QLineEdit(row.value("link_url").toString());
    auto* emoji = new QLineEdit(model_.editorEmoji(row.value("emoji").toString()));
    emoji->setPlaceholderText(tr("Optional emoji or :name:"));
    auto* file = new QPushButton(tr("Choose file…"));
    file->setObjectName("bookmarkFile");
    const bool isFile = row.value("type") == "file";
    form->addRow(tr("Title"), title);
    if (!isFile) {
        link->setPlaceholderText("https://");
        form->addRow(tr("Link"), link);
    } else {
        link->setParent(dialog);
        link->hide();
        file->setText(row.value("file").toMap().value("name").toString());
    }
    if (id.isEmpty() || isFile) form->addRow(isFile ? tr("File") : tr("Or attach"), file);
    else {
        file->setParent(dialog);
        file->hide();
    }
    auto* iconRow = new QHBoxLayout;
    auto* choose = new ThemeIconButton(dialog);
    choose->setObjectName("bookmarkEmojiButton");
    choose->setAutoDefault(false);
    choose->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/emoji"));
    choose->setToolTip(tr("Choose emoji"));
    choose->setAccessibleName(choose->toolTip());
    sizeInterfaceAction(choose, 18, {28, 28});
    iconRow->addWidget(emoji, 1);
    iconRow->addWidget(choose);
    form->addRow(tr("Icon"), iconRow);
    connect(choose, &QPushButton::clicked, dialog, [this, emoji] {
        ChooseEmojiDialog::showFor(account_.emojiRegistry(), account_.backend(), *emoji,
            [field = QPointer<QLineEdit>(emoji)](const Emoji& selected) {
                if (field) field->setText(QStringLiteral(":%1:").arg(selected.name));
            });
    });
    auto* box = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto* actions = new QHBoxLayout;
    auto* spinner = new BusyIndicatorWidget(dialog);
    spinner->setObjectName("bookmarkSaveSpinner");
    auto* status = new QLabel(dialog);
    status->hide();
    actions->addWidget(spinner);
    actions->addWidget(status);
    actions->addWidget(box, 1);
    form->addRow(actions);
    connect(file, &QPushButton::clicked, dialog, [dialog, file, title, link] {
        auto* picker = new QFileDialog(dialog, tr("Choose file"));
        picker->setAttribute(Qt::WA_DeleteOnClose);
        picker->setFileMode(QFileDialog::ExistingFile);
        connect(picker, &QFileDialog::fileSelected, dialog, [file, title, link](const QString& path) {
            const auto name = QFileInfo(path).fileName();
            file->setProperty("selectedFile", QUrl::fromLocalFile(path));
            file->setText(file->fontMetrics().elidedText(name, Qt::ElideMiddle, 260));
            if (title->text().isEmpty()) title->setText(name);
            link->clear();
        });
        picker->open();
    });
    connect(link, &QLineEdit::textEdited, dialog, [file] {
        file->setProperty("selectedFile", QUrl());
        file->setText(tr("Choose file…"));
    });
    connect(box, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, dialog, [this, id, title, link, emoji, file] {
        model_.save(id, title->text(), link->text(), emoji->text(), file->property("selectedFile").toUrl());
    });
    connect(&model_, &ChannelBookmarks::changed, dialog,
            [this, box, title, link, file, emoji, choose, spinner, status] {
        const bool busy = model_.busy();
        box->button(QDialogButtonBox::Save)->setEnabled(!busy);
        title->setEnabled(!busy);
        link->setEnabled(!busy);
        file->setEnabled(!busy);
        emoji->setEnabled(!busy);
        choose->setEnabled(!busy);
        spinner->setAnimating(busy);
        status->setText(file->property("selectedFile").toUrl().isEmpty()
            ? tr("Saving…") : tr("Uploading…"));
        status->setVisible(busy);
    });
    connect(&model_, &ChannelBookmarks::saved, dialog, &QDialog::accept);
    dialog->resize(400, dialog->sizeHint().height());
    dialog->open();
}
}
