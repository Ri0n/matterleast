// SPDX-License-Identifier: MIT
#include "ui/ShortcutBindings.h"
#include "ChatArea.h"

#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QShortcut>
#include <QVBoxLayout>
#include <utility>

#include "ChatLogWidget.h"
#include "outgoing-post/OutgoingPostCreator.h"
#include "application/ThreadSearch.h"
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/PostRepository.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "ui/ThemeIconWidgets.h"
#include "ui_ChatArea.h"

namespace Mattermost {
namespace {

ThemeIconButton* findButton(QWidget* parent, const char* icon, const QString& label,
                           const char* name)
{
    auto* button = new ThemeIconButton(parent);
    button->setObjectName(QString::fromLatin1(name));
    button->setProperty(ThemeIconResourceProperty, QString::fromLatin1(icon));
    button->setProperty(ThemeIconToolbarProperty, true);
    button->setFixedSize(28, 28);
    button->setIconSize(QSize(16, 16));
    button->setToolTip(label);
    button->setAccessibleName(label);
    return button;
}
} // namespace

class ThreadFindBar final : public QWidget
{
public:
    explicit ThreadFindBar(ChatArea& area)
        : QWidget(&area), chat(area),
          search(area.account()->posts(), area.getChannel(), area.root_id, this)
    {
        setObjectName(QStringLiteral("threadFindBar"));
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 4, 6, 4);
        layout->setSpacing(2);
        auto* actions = new QHBoxLayout;
        actions->setSpacing(2);
        layout->addLayout(actions);
        input = new QLineEdit(this);
        input->setObjectName(QStringLiteral("threadFindInput"));
        input->setPlaceholderText(ChatArea::tr("Find in thread"));
        input->setAccessibleName(input->placeholderText());
        input->setMinimumWidth(0);
        actions->addWidget(input, 1);

        previousButton = findButton(this, ":/icons/find-previous", ChatArea::tr("Previous match"), "threadFindPrevious");
        nextButton = findButton(this, ":/icons/find-next", ChatArea::tr("Next match"), "threadFindNext");
        auto* closeButton = findButton(this, ":/icons/close", ChatArea::tr("Close search"), "threadFindClose");
        actions->addWidget(previousButton);
        actions->addWidget(nextButton);
        actions->addWidget(closeButton);

        status = new QLabel(this);
        status->setObjectName(QStringLiteral("threadFindStatus"));
        status->setWordWrap(true);
        layout->addWidget(status);

        connect(input, &QLineEdit::textChanged, this, [this] { reset(); });
        connect(input, &QLineEdit::returnPressed, this, &ThreadFindBar::next);
        connect(nextButton, &QPushButton::clicked, this, &ThreadFindBar::next);
        connect(previousButton, &QPushButton::clicked, &search, &ThreadSearch::previous);
        connect(closeButton, &QPushButton::clicked, this, &ThreadFindBar::dismiss);
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), &area);
        escape->setEnabled(false);
        escape->setAutoRepeat(false);
        escapeShortcut = escape;
        connect(this, &QObject::destroyed, escape, &QObject::deleteLater);
        escape->setContext(Qt::WidgetWithChildrenShortcut);
        connect(escape, &QShortcut::activated, this, &ThreadFindBar::dismiss);
        connect(&search, &ThreadSearch::changed, this, [this] { refresh(); });
        connect(&search, &ThreadSearch::matchSelected, this, &ThreadFindBar::jumpTo);
        connect(area.account(), &Account::sessionChanged, this, [this] { reset(); });
        refresh();
    }

    void activate()
    {
        show();
        input->setFocus(Qt::ShortcutFocusReason);
        input->selectAll();
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        escapeShortcut->setEnabled(true);
    }

    void hideEvent(QHideEvent* event) override
    {
        QWidget::hideEvent(event);
        escapeShortcut->setEnabled(false);
        reset();
    }

private:
    QShortcut* escapeShortcut = nullptr;

    void dismiss()
    {
        hide();
        chat.ui->listWidget->setFocus(Qt::OtherFocusReason);
    }

    void reset()
    {
        if (jumpGeneration && jumpGeneration == chat.viewportNavigationGeneration)
            chat.preparePostNavigation();
        jumpGeneration = 0;
        search.clear();
    }

    void next()
    {
        if (!search.started())
            search.start(input->text());
        else
            search.next();
    }

    void refresh()
    {
        nextButton->setEnabled(search.started() ? search.canNext() : !input->text().trimmed().isEmpty());
        previousButton->setEnabled(search.canPrevious());
        QString text;
        if (search.searching())
            text = ChatArea::tr("Searching thread…");
        else if (search.failed())
            text = ChatArea::tr("Could not search the thread. Press Enter to retry.");
        else if (search.matchNumber() > 0)
            text = search.complete()
                ? ChatArea::tr("Match %1 of %2").arg(search.matchNumber()).arg(search.matchCount())
                : ChatArea::tr("Match %1").arg(search.matchNumber());
        else if (search.complete())
            text = ChatArea::tr("No matches");
        status->setText(text);
        status->setVisible(!text.isEmpty());
    }

    void jumpTo(const QString& postId)
    {
        chat.preparePostNavigation();
        const auto generation = jumpGeneration = chat.viewportNavigationGeneration;
        const QPointer<ThreadFindBar> guard(this);
        const auto present = [guard, generation, postId] {
            if (!guard || !guard->isVisible() || generation != guard->chat.viewportNavigationGeneration)
                return;
            auto& chat = guard->chat;
            const auto* post = chat.getChannel().postIdToPost.value(postId, nullptr);
            if (post && !post->isDeleted && (post->id == chat.root_id || post->root_id == chat.root_id)
                && chat.ui->listWidget->restoreViewportBookmark(postId, 0.0)) {
                chat.highlightPostWhenReady(postId, {}, false);
                return;
            }
            guard->status->setText(ChatArea::tr("Could not show this match."));
            guard->status->show();
        };
        if (chat.getChannel().postIdToPost.contains(postId)) {
            present();
        } else {
            chat.account()->posts().loadPost(postId,
                [present](const PostRepository::PostResult&) { present(); });
        }
    }

    ChatArea& chat;
    ThreadSearch search;
    QLineEdit* input = nullptr;
    QLabel* status = nullptr;
    ThemeIconButton* previousButton = nullptr;
    ThemeIconButton* nextButton = nullptr;
    quint64 jumpGeneration = 0;
};

void ChatArea::openFind()
{
    if (!isThread) {
        emit searchInConversationRequested(channel.id);
        return;
    }
    if (!threadFindBar_) {
        threadFindBar_ = new ThreadFindBar(*this);
        const int index = ui->verticalLayout->indexOf(ui->listWidget);
        ui->verticalLayout->insertWidget(index + 1, threadFindBar_);
    }
    threadFindBar_->activate();
}

void ChatArea::destroyThreadFind()
{
    delete std::exchange(threadFindBar_, nullptr);
}

void ChatArea::attachFileFromKeyboard()
{
    if (isVisible() && ui->attachButton->isVisible() && ui->attachButton->isEnabled()
        && ui->outgoingPostCreator->isEnabled())
        ui->outgoingPostCreator->onAttachButtonClick();
}

void ChatArea::updateDetachedFindShortcut()
{
    if (isThread && isWindow() && !detachedFind_) {
        detachedHelp_ = Shortcuts::bind(this, Shortcuts::Help);
        connect(detachedHelp_, &QShortcut::activated, this, [this] { Shortcuts::showHelp(this); });
        detachedAttach_ = Shortcuts::bind(this, Shortcuts::Attach);
        connect(detachedAttach_, &QShortcut::activated, this, &ChatArea::attachFileFromKeyboard);
        detachedHints_ = Shortcuts::bind(this, Shortcuts::Hints);
        connect(detachedHints_, &QShortcut::activated, this, &ChatArea::openLinkHints);
        detachedFind_ = Shortcuts::bind(this, Shortcuts::Find);
        connect(detachedFind_, &QShortcut::activated, this, &ChatArea::openFind);
    }
    if (detachedFind_) {
        detachedFind_->setEnabled(isWindow());
        detachedHints_->setEnabled(isWindow());
        detachedAttach_->setEnabled(isWindow());
        detachedHelp_->setEnabled(isWindow());
    }
}

} // namespace Mattermost
