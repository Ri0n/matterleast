#include "PostCollectionView.h"
#include "backend/Account.h"

#include <algorithm>

#include <QAbstractButton>
#include <QCalendarWidget>
#include <QComboBox>
#include <QDate>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QJsonArray>
#include "backend/PostCreateService.h"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidgetAction>

#include "backend/Backend.h"
#include "backend/DraftService.h"
#include "backend/PostProps.h"
#include "backend/PostRepository.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include "backend/types/BackendTeam.h"
#include "backend/types/BackendUser.h"
#include "chat-area/PostListWidget.h"
#include "chat-area/post/PostWidget.h"
#include "navigation/AppNavigationService.h"
#include "ui/ThemeIconWidgets.h"
#include "widgets/InteractiveTextEdit.h"

namespace Mattermost {
namespace {

// The list is a server entity view, not a timeline or a collection of
// synthetic BackendPosts. No local read state or outbox identity is created.
void openScheduledDialog(Backend& backend, QWidget* parent, const QString& filterChannel, const QString& filterRoot)
{
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("Scheduled messages"));
    dialog->resize(580, 420);
    auto* layout = new QVBoxLayout(dialog);
    auto* list = new QListWidget(dialog);
    list->setWordWrap(true);
    layout->addWidget(list, 1);
    auto* status = new QLabel(dialog);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QHBoxLayout;
    auto* edit = new QPushButton(QObject::tr("Edit…"), dialog);
    auto* remove = new QPushButton(QObject::tr("Cancel message…"), dialog);
    auto* close = new QPushButton(QObject::tr("Close"), dialog);
    buttons->addWidget(edit);
    buttons->addWidget(remove);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    const QPointer<QDialog> guard(dialog);
    const QPointer<Backend> origin(&backend);
    const auto syncButtons = [list, edit, remove] {
        edit->setEnabled(list->isEnabled() && list->currentItem());
        remove->setEnabled(edit->isEnabled());
    };
    const auto selected = [list] {
        return list->currentItem()
            ? QJsonObject::fromVariantMap(list->currentItem()->data(Qt::UserRole).toMap()) : QJsonObject{};
    };
    auto* timer = new QTimer(dialog);
    timer->setSingleShot(true);
    timer->setInterval(80);
    const auto refresh = [guard, origin, list, status, selected, syncButtons, filterChannel, filterRoot] {
        if (!guard || !origin) return;
        const auto id = selected().value(QStringLiteral("id")).toString();
        list->setEnabled(false);
        syncButtons();
        status->setText(QObject::tr("Loading scheduled messages…"));
        origin->postCreator().retrieveScheduledPosts([guard, origin, list, status, id, syncButtons, filterChannel, filterRoot](
            const QJsonArray& rows, const QString& error) {
            if (!guard || !origin) return;
            list->clear();
            for (const auto& value : rows) {
                const auto post = value.toObject();
                const auto channelId = post.value(QStringLiteral("channel_id")).toString();
                if ((!filterChannel.isEmpty() && channelId != filterChannel)
                    || (!filterRoot.isEmpty() && post.value(QStringLiteral("root_id")).toString() != filterRoot))
                    continue;
                const auto* channel = origin->getStorage().getChannelById(channelId);
                const auto time = QDateTime::fromMSecsSinceEpoch(qint64(post.value(QStringLiteral("scheduled_at")).toDouble()));
                QString label = (channel ? channel->display_name : channelId) + QStringLiteral(" · ")
                    + QLocale().toString(time, QLocale::ShortFormat) + QLatin1Char('\n')
                    + post.value(QStringLiteral("message")).toString();
                const auto errorCode = post.value(QStringLiteral("error_code")).toString();
                if (!errorCode.isEmpty()) label += QStringLiteral("\n") + QObject::tr("Failed: %1").arg(errorCode);
                auto* item = new QListWidgetItem(label, list);
                item->setData(Qt::UserRole, post.toVariantMap());
                if (post.value(QStringLiteral("id")).toString() == id) list->setCurrentItem(item);
            }
            list->setEnabled(true);
            if (!list->currentItem() && list->count()) list->setCurrentRow(0);
            status->setText(!error.isEmpty() ? error : !list->count() ? QObject::tr("No scheduled messages") : QString());
            syncButtons();
        });
    };
    QObject::connect(timer, &QTimer::timeout, dialog, refresh);
    QObject::connect(&backend, &Backend::scheduledPostsChanged, dialog, [timer] { timer->start(); });
    QObject::connect(&backend, &Backend::sessionEnding, dialog, &QDialog::close);
    QObject::connect(list, &QListWidget::currentItemChanged, dialog, syncButtons);
    QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::close);
    QObject::connect(remove, &QPushButton::clicked, dialog, [guard, origin, selected, status, timer] {
        const auto id = selected().value(QStringLiteral("id")).toString();
        if (!guard || !origin || id.isEmpty()) return;
        if (QMessageBox::question(guard, QObject::tr("Cancel scheduled message"),
                QObject::tr("Delete this scheduled message?")) != QMessageBox::Yes || !guard || !origin)
            return;
        origin->postCreator().deleteScheduledPost(id, [guard, status, timer](bool ok, const QString& error) {
            if (!guard) return;
            if (ok) timer->start();
            else status->setText(error);
        });
    });
    QObject::connect(edit, &QPushButton::clicked, dialog, [guard, origin, selected] {
        if (!guard || !origin) return;
        const auto post = selected();
        if (post.isEmpty()) return;
        auto* editor = new QDialog(guard);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->setWindowTitle(QObject::tr("Edit scheduled message"));
        auto* form = new QVBoxLayout(editor);
        auto* text = new QPlainTextEdit(post.value(QStringLiteral("message")).toString(), editor);
        form->addWidget(text);
        auto* when = new QDateTimeEdit(QDateTime::fromMSecsSinceEpoch(qint64(post.value(QStringLiteral("scheduled_at")).toDouble())), editor);
        when->setCalendarPopup(true);
        when->setMinimumDateTime(QDateTime::currentDateTime());
        form->addWidget(when);
        auto* errorLabel = new QLabel(editor);
        errorLabel->setTextFormat(Qt::PlainText);
        errorLabel->setWordWrap(true);
        form->addWidget(errorLabel);
        auto* actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, editor);
        form->addWidget(actions);
        const QPointer<QDialog> editing(editor);
        QObject::connect(actions, &QDialogButtonBox::rejected, editor, &QDialog::reject);
        QObject::connect(actions, &QDialogButtonBox::accepted, editor, [editing, origin, post, text, when, actions, errorLabel] {
            if (!editing || !origin) return;
            actions->setEnabled(false);
            text->setReadOnly(true);
            when->setEnabled(false);
            origin->postCreator().updateScheduledPost(post, text->toPlainText(), when->dateTime().toMSecsSinceEpoch(),
                [editing, actions, text, when, errorLabel](bool ok, const QString& error) {
                    if (!editing) return;
                    if (ok) editing->accept();
                    else {
                        actions->setEnabled(true);
                        text->setReadOnly(false);
                        when->setEnabled(true);
                        errorLabel->setText(error);
                    }
                });
        });
        editor->open();
    });
    syncButtons();
    dialog->open();
    refresh();
}

} // namespace

void PostCollectionView::showScheduled(Backend& backend, QWidget* parent, const QString& channel, const QString& root)
{
    openScheduledDialog(backend, parent, channel, root);
}

class PostCollectionView::CollectionList final : public PostListWidget
{
public:
    explicit CollectionList(PostCollectionView& collectionOwner, QWidget* parent)
        : PostListWidget(parent)
        , _owner(collectionOwner)
    {
        setDefaultItemHeight(132);

        // Collection pagination is deliberately driven only by an actual user
        // viewport gesture. LongListWidget prefetch/materialization must never
        // turn a popular search into an automatic request chain.
        connect(this, &LongListWidget::userScrollStarted, this,
                [this] {
            // userScrollStarted() is an intent event and may precede Qt applying
            // an actionTriggered scrollbar value. Evaluate the logical viewport
            // on the next turn, after the user gesture has taken effect.
            QTimer::singleShot(0, this, [this] {
                if (!_owner.hasMoreResults() || _owner._pager.loading()) {
                    return;
                }
                const Range visible = visibleRange();
                const int threshold = std::max(
                    0, static_cast<int>(_owner.posts.size()) - 2);
                if (!isAtEnd()
                    && (!visible.isValid() || visible.last < threshold)) {
                    return;
                }
                _owner.loadNextPage();
            });
        });
    }

protected:
    QWidget* createItemWidget(int index) override
    {
        return _owner.createRow(index, viewport());
    }

private:
    PostCollectionView& _owner;
};

PostCollectionView::PostCollectionView(Account& account, Mode viewMode, QWidget* parent)
    : QWidget(parent)
    , _account(&account)
    , mode(viewMode)
    , _pager(account)
{
    buildUi();
    connect(&_pager, &PostCollectionPager::pageReady, this, &PostCollectionView::appendPosts);
    connect(&_pager, &PostCollectionPager::changed, this, &PostCollectionView::updateStatus);
    connect(&_pager, &PostCollectionPager::failed, this, [this] {
        if (!statusLabel)
            return;
        const int count = static_cast<int>(posts.size());
        statusLabel->setVisible(true);
        if (count > 0)
            statusLabel->setText(tr("%1 messages loaded — loading more failed").arg(count));
        else if (mode == Mode::Saved)
            statusLabel->setText(tr("Could not load saved messages."));
        else if (mode == Mode::RecentMentions)
            statusLabel->setText(tr("Could not load recent mentions."));
        else
            statusLabel->setText(tr("Search failed."));
    });

    if (mode == Mode::Drafts)
        connect(&account.drafts(), &DraftService::draftsChanged,
                this, &PostCollectionView::refreshDrafts);
    connect(&account, &Account::sessionChanged, this, &PostCollectionView::bindSession);
    bindSession(account.backend());
}

Account* PostCollectionView::account() const
{
    return _account.data();
}

void PostCollectionView::bindSession(Backend* session)
{
    if (session_ == session && (session ? sessionConnections_ != nullptr : !sessionConnections_))
        return;
    // Invalidate pending callbacks, but keep the rows and pagination cursor.
    // Only an explicitly interrupted request is resumed on the new session.
    delete sessionConnections_;
    sessionConnections_ = nullptr;
    session_ = session;
    if (session) {
        sessionConnections_ = new QObject(this);
        connect(session, &Backend::sessionEnding, sessionConnections_,
                [this] { bindSession(nullptr); });
        connect(session, &QObject::destroyed, sessionConnections_,
                [this] { bindSession(nullptr); });
        if (mode == Mode::Saved)
            connect(session, &Backend::onFlaggedPostChanged, sessionConnections_,
                    [this](const QString& id, bool flagged) { handleFlaggedPostChanged(id, flagged); });
    }
    if (auto* scheduled = findChild<QPushButton*>(QStringLiteral("scheduledPostsButton"))) {
        const auto update = [this, scheduled] {
            scheduled->setVisible(session_ && session_->postCreator().scheduledPostsAvailable());
        };
        if (session)
            connect(session, &Backend::scheduledPostsAvailabilityChanged, sessionConnections_, update);
        update();
    }
    _pager.sessionChanged(session != nullptr);
    emit networkAvailabilityChanged(session != nullptr);
    updateStatus();
    if (session && _pager.retryPending())
        loadNextPage();
}

PostCollectionView::~PostCollectionView()
{
    if (list) {
        // Stop materialization before the collection container itself dies.
        // Collection-owned PostWidgets keep shared snapshot leases until their
        // deferred deleteLater() destruction actually runs.
        list->setItemCount(0);
    }
}

void PostCollectionView::buildUi()
{
    auto* root = new QVBoxLayout(this);
    // Pinned is embedded inside ChatArea, which already owns the standard 2px
    // page gutter. Standalone virtual collections provide that same gutter
    // themselves. Do not stack the old 8px collection inset on top of the
    // shared PostListWidget viewport policy.
    const int outerMargin = mode == Mode::Pinned ? 0 : 2;
    root->setContentsMargins(outerMargin, outerMargin, outerMargin, outerMargin);
    root->setSpacing(6);

    auto* header = new QHBoxLayout;
    QString titleText;
    switch (mode) {
    case Mode::Saved:
        titleText = tr("0 saved messages");
        break;
    case Mode::Drafts:
        titleText = tr("0 drafts");
        break;
    case Mode::RecentMentions:
        titleText = tr("0 recent mentions");
        break;
    case Mode::Search:
        titleText = tr("Search messages");
        break;
    case Mode::Pinned:
        titleText = tr("Pinned messages");
        break;
    }
    _titleLabel = new QLabel(titleText, this);
    QFont titleFont = _titleLabel->font();
    titleFont.setBold(true);
    titleFont.setPointSize(titleFont.pointSize() + 2);
    _titleLabel->setFont(titleFont);
    header->addWidget(_titleLabel);
    header->addStretch();
    if (mode == Mode::Drafts) {
        auto* scheduled = new QPushButton(tr("Scheduled"), this);
        scheduled->setObjectName(QStringLiteral("scheduledPostsButton"));
        scheduled->setVisible(false);
        header->addWidget(scheduled);
        connect(scheduled, &QPushButton::clicked, this, [this] {
            if (session_ && session_->postCreator().scheduledPostsAvailable())
                showScheduled(*session_, this);
        });
    }

    if (mode == Mode::Saved || mode == Mode::Drafts
        || mode == Mode::RecentMentions) {
        _refreshButton = new ThemeIconButton(this);
        _refreshButton->setText(QString());
        _refreshButton->setFixedSize(28, 28);
        _refreshButton->setIconSize(QSize(16, 16));
        _refreshButton->setProperty(ThemeIconResourceProperty,
                                    QStringLiteral(":/icons/refresh"));
        QString refreshLabel;
        if (mode == Mode::Drafts) {
            refreshLabel = tr("Refresh drafts");
        } else if (mode == Mode::RecentMentions) {
            refreshLabel = tr("Refresh recent mentions");
        } else {
            refreshLabel = tr("Refresh saved messages");
        }
        _refreshButton->setToolTip(refreshLabel);
        _refreshButton->setAccessibleName(refreshLabel);
        if (mode == Mode::Drafts) {
            connect(_refreshButton, &QPushButton::clicked,
                    this, &PostCollectionView::activateDrafts);
        } else if (mode == Mode::RecentMentions) {
            connect(_refreshButton, &QPushButton::clicked,
                    this, &PostCollectionView::activateRecentMentions);
        } else {
            connect(_refreshButton, &QPushButton::clicked,
                    this, &PostCollectionView::activateSaved);
        }
        header->addWidget(_refreshButton);
    }
    root->addLayout(header);

    if (mode == Mode::Search) {
        auto* searchRow = new QHBoxLayout;
        scopeCombo = new QComboBox(this);
        scopeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        searchRow->addWidget(scopeCombo);

        searchEdit = new InteractiveTextEdit(this);
        searchEdit->setAcceptRichText(false);
        searchEdit->setLineWrapMode(QTextEdit::NoWrap);
        searchEdit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        searchEdit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        searchEdit->setTabChangesFocus(true);
        searchEdit->setSubmitOnEnter(true);
        searchEdit->setSubmitHandler([this] { startSearch(); });
        searchEdit->setPlaceholderText(tr("Search messages…"));
        searchEdit->setFixedHeight(
            std::max(30, searchEdit->fontMetrics().lineSpacing() + 12));
        configureSearchCompletions();
        searchRow->addWidget(searchEdit, 1);

        searchAction = new QToolButton(this);
        searchAction->setText(tr("Search"));
        searchAction->setToolButtonStyle(Qt::ToolButtonTextOnly);
        searchRow->addWidget(searchAction);
        root->addLayout(searchRow);

        auto* modifiers = new QHBoxLayout;
        auto addModifier = [this, modifiers](const QString& label, const QString& token) {
            auto* button = new QToolButton(this);
            button->setText(label);
            button->setAutoRaise(true);
            connect(button, &QToolButton::clicked, this,
                    [this, token] { insertSearchToken(token); });
            modifiers->addWidget(button);
        };
        auto addDateModifier = [this, modifiers](const QString& label,
                                                 const QString& token) {
            auto* button = new QToolButton(this);
            button->setText(label);
            button->setAutoRaise(true);
            button->setPopupMode(QToolButton::InstantPopup);

            auto* menu = new QMenu(button);
            auto* calendar = new QCalendarWidget(menu);
            calendar->setGridVisible(true);
            auto* action = new QWidgetAction(menu);
            action->setDefaultWidget(calendar);
            menu->addAction(action);
            button->setMenu(menu);

            connect(calendar, &QCalendarWidget::clicked, this,
                    [this, token, menu](const QDate& date) {
                insertSearchToken(token + date.toString(Qt::ISODate));
                menu->close();
            });
            modifiers->addWidget(button);
        };
        addModifier(QStringLiteral("from:"), QStringLiteral("from:"));
        addModifier(QStringLiteral("in:"), QStringLiteral("in:"));
        addDateModifier(QStringLiteral("before:"), QStringLiteral("before:"));
        addDateModifier(QStringLiteral("after:"), QStringLiteral("after:"));
        addDateModifier(QStringLiteral("on:"), QStringLiteral("on:"));
        modifiers->addStretch();
        root->addLayout(modifiers);

        auto* syntax = new QLabel(
            tr("Syntax: from:user  in:channel  before:YYYY-MM-DD  after:YYYY-MM-DD  "
               "on:YYYY-MM-DD  \"exact phrase\"  -exclude  word*  #hashtag"), this);
        syntax->setWordWrap(true);
        syntax->setTextInteractionFlags(Qt::TextSelectableByMouse);
        QPalette mutedPalette = syntax->palette();
        mutedPalette.setColor(QPalette::WindowText,
                              mutedPalette.color(QPalette::Disabled, QPalette::Text));
        syntax->setPalette(mutedPalette);
        root->addWidget(syntax);

        connect(searchAction, &QToolButton::clicked,
                this, &PostCollectionView::startSearch);
    }

    statusLabel = new QLabel(this);
    statusLabel->setWordWrap(true);
    root->addWidget(statusLabel);

    list = new CollectionList(*this, this);
    root->addWidget(list, 1);

    updateStatus();
}

void PostCollectionView::activateSaved()
{
    if (mode != Mode::Saved || !session_) {
        return;
    }
    activeTerms.clear();
    activeTeamId.clear();
    resetCollection();
    loadNextPage();
}

void PostCollectionView::activateDrafts()
{
    if (mode != Mode::Drafts) {
        return;
    }
    refreshDrafts();
    if (_account)
        _account->drafts().syncAllTeams();
}

void PostCollectionView::activateRecentMentions()
{
    if (mode != Mode::RecentMentions || !session_) {
        return;
    }
    activeTerms.clear();
    activeTeamId.clear();
    resetCollection();
    loadNextPage();
}

void PostCollectionView::refreshDrafts()
{
    if (mode != Mode::Drafts) {
        return;
    }


    if (!_account || !_account->storage()->loginUser)
        return;
    const QVector<DraftEntry> drafts = _account->drafts().drafts();
    const BackendUser& currentUser = *_account->storage()->loginUser;
    const QString senderName = currentUser.getDisplayName();

    const auto syntheticId = [](const DraftEntry& draft) {
        QString id = QStringLiteral("_draft:") + draft.channelId
            + QLatin1Char(':') + draft.rootId;
        if (draft.isRecovered()) {
            id += QStringLiteral(":recovered:") + draft.recoveryId;
        }
        return id;
    };

    const auto replyToPostId = [](const BackendPost& post) {
        return post.props.toObject()
            .value(QString::fromLatin1(PostProps::ReplyToPostId))
            .toString();
    };

    const auto snapshotMatches = [&](const BackendPost& post,
                                     const DraftEntry& draft) {
        return post.id == syntheticId(draft)
            && post.channel_id == draft.channelId
            && post.root_id == draft.rootId
            && post.message == draft.message
            && post.create_at == static_cast<uint64_t>(draft.updateAt)
            && replyToPostId(post) == draft.replyToPostId;
    };

    const auto makeSnapshot = [&](const DraftEntry& draft) {
        QJsonObject props;
        if (!draft.replyToPostId.isEmpty()) {
            props.insert(QString::fromLatin1(PostProps::ReplyToPostId),
                         draft.replyToPostId);
        }

        const QJsonObject raw {
            {QStringLiteral("id"), syntheticId(draft)},
            {QStringLiteral("create_at"), static_cast<double>(draft.updateAt)},
            {QStringLiteral("update_at"), static_cast<double>(draft.updateAt)},
            {QStringLiteral("user_id"), currentUser.id},
            {QStringLiteral("_mmqt_sender_name"), senderName},
            {QStringLiteral("channel_id"), draft.channelId},
            {QStringLiteral("root_id"), draft.rootId},
            {QStringLiteral("message"), draft.message},
            {QStringLiteral("props"), props},
        };
        return std::make_shared<BackendPost>(raw, *_account->storage());
    };

    const auto removeAt = [&](int index) {
        if (index < 0 || index >= static_cast<int>(posts.size())) {
            return;
        }

        // LongListWidget removes the logical row immediately, while the
        // materialized widget itself may be deferred with deleteLater(). Its
        // PostWidget keeps a shared snapshot lease through that interval.
        if (list) {
            list->removeItems(index, 1);
        }
        draftKeyByPostId.remove(posts[index]->id);
        recoveredDraftPostIds.remove(posts[index]->id);
        postIds.remove(posts[index]->id);
        posts.erase(posts.begin() + index);
    };

    const auto insertAt = [&](int index, const DraftEntry& draft) {
        index = std::max(0, std::min(index, static_cast<int>(posts.size())));
        auto post = makeSnapshot(draft);
        posts.insert(posts.begin() + index, post);
        postIds.insert(post->id);
        draftKeyByPostId.insert(post->id, draft.key());
        if (draft.isRecovered()) {
            recoveredDraftPostIds.insert(post->id);
        }

        if (list) {
            list->insertItems(index, 1);
            list->setRangeAvailable(index, index, true);
        }
    };

    // Reconcile by stable draft identity rather than resetting the whole
    // collection. Besides avoiding needless PostWidget churn, this preserves
    // the scroll anchor when a draft is deleted from the visible tail.
    for (int desiredIndex = 0;
         desiredIndex < static_cast<int>(drafts.size());
         ++desiredIndex) {
        const DraftEntry& draft = drafts.at(desiredIndex);
        const QString id = syntheticId(draft);
        const int existingIndex = indexOfPost(id);

        if (existingIndex == desiredIndex) {
            if (!posts[desiredIndex]
                || !snapshotMatches(*posts[desiredIndex], draft)) {
                removeAt(desiredIndex);
                insertAt(desiredIndex, draft);
            }
            continue;
        }

        if (existingIndex >= 0) {
            removeAt(existingIndex);
        }
        insertAt(desiredIndex, draft);
    }

    while (posts.size() > static_cast<size_t>(drafts.size())) {
        removeAt(static_cast<int>(posts.size()) - 1);
    }

    updateStatus();
}

void PostCollectionView::activateSearch(const QString& preferredTeamId,
                                        const QString& presetTerms, bool submit)
{
    if (mode != Mode::Search) {
        return;
    }
    rebuildSearchScopes(preferredTeamId);
    if (submit && scopeCombo)
        scopeCombo->setCurrentIndex(0); // Match the account-wide mobile search.
    if (!searchEdit) {
        return;
    }

    searchEdit->setFocus(Qt::ShortcutFocusReason);
    if (presetTerms.isEmpty()) {
        searchEdit->selectAll();
        return;
    }

    // A contextual search opens the ordinary Search surface, but it should not
    // leave stale results from a previous query under a newly scoped input.
    activeTerms.clear();
    activeTeamId.clear();
    resetCollection();
    searchEdit->setPlainText(presetTerms);
    QTextCursor cursor = searchEdit->textCursor();
    cursor.movePosition(QTextCursor::End);
    searchEdit->setTextCursor(cursor);
    if (submit)
        startSearch();
}

void PostCollectionView::activatePinned(BackendChannel& channel)
{
    if (mode != Mode::Pinned) {
        return;
    }

    pinnedChannel = &channel;
    resetCollection();

    for (const auto& post : channel.pinnedPosts) {
        if (!post || post->id.isEmpty() || postIds.contains(post->id)) {
            continue;
        }
        postIds.insert(post->id);
        posts.push_back(post);
    }

    if (list) {
        const int count = static_cast<int>(posts.size());
        list->setItemCount(count);
        for (int index = 0; index < count; ++index) {
            list->setRangeAvailable(index, index, true);
        }
        if (count > 0) {
            list->scrollToIndex(0, LongListWidget::Alignment::Top);
        }
    }
    updateStatus();
}

void PostCollectionView::rebuildSearchScopes(const QString& preferredTeamId)
{
    if (!scopeCombo) {
        return;
    }

    const QString previous = scopeCombo->currentData().toString();
    scopeCombo->clear();
    scopeCombo->addItem(tr("All teams"), QString());

    QVector<const BackendTeam*> teams;
    teams.reserve(static_cast<int>(_account->storage()->teams.size()));
    for (const auto& entry : _account->storage()->teams) {
        teams.push_back(&entry.second);
    }
    std::sort(teams.begin(), teams.end(), [](const BackendTeam* lhs, const BackendTeam* rhs) {
        return QString::localeAwareCompare(lhs->display_name, rhs->display_name) < 0;
    });
    for (const BackendTeam* team : teams) {
        scopeCombo->addItem(team->display_name, team->id);
    }

    QString desired = previous;
    if (desired.isEmpty() && !preferredTeamId.isEmpty()) {
        desired = preferredTeamId;
    }
    if (!desired.isEmpty()) {
        const int index = scopeCombo->findData(desired);
        if (index >= 0) {
            scopeCombo->setCurrentIndex(index);
        }
    }
}

void PostCollectionView::configureSearchCompletions()
{
    if (!searchEdit) {
        return;
    }

    QVector<InteractiveTextEdit::CompletionRule> rules;

    InteractiveTextEdit::CompletionRule channelRule;
    channelRule.prefix = QStringLiteral("in:");
    channelRule.provider = [this] {
        QVector<InteractiveTextEdit::CompletionCandidate> candidates;
        const auto& channels = _account->storage()->channels;
        candidates.reserve(channels.size());

        for (auto it = channels.cbegin(); it != channels.cend(); ++it) {
            BackendChannel* channel = it.value();
            if (!channel || channel->id.isEmpty()) {
                continue;
            }

            const bool namedChannel = channel->type == BackendChannel::publicChannel
                || channel->type == BackendChannel::privateChannel;
            const QString canonical = namedChannel && !channel->name.isEmpty()
                ? channel->name : channel->id;
            QString display = channel->display_name.trimmed();
            if (display.isEmpty()) {
                display = !channel->name.isEmpty() ? channel->name : canonical;
            }

            InteractiveTextEdit::CompletionCandidate candidate;
            candidate.displayText = display;
            candidate.insertText = canonical;
            if (namedChannel && !channel->name.isEmpty()
                && channel->name != display) {
                candidate.detailText = channel->name;
                candidate.filterKeys.push_back(channel->name);
            }
            candidates.push_back(std::move(candidate));
        }

        std::sort(candidates.begin(), candidates.end(),
                  [](const auto& lhs, const auto& rhs) {
            return QString::localeAwareCompare(lhs.displayText, rhs.displayText) < 0;
        });
        return candidates;
    };
    rules.push_back(std::move(channelRule));

    InteractiveTextEdit::CompletionRule userRule;
    userRule.prefix = QStringLiteral("from:");
    userRule.provider = [this] {
        QVector<InteractiveTextEdit::CompletionCandidate> candidates;
        const auto& users = _account->storage()->getAllUsers();
        candidates.reserve(static_cast<int>(users.size()));

        for (const auto& entry : users) {
            const BackendUser& user = entry.second;
            if (user.username.isEmpty()) {
                continue;
            }

            InteractiveTextEdit::CompletionCandidate candidate;
            candidate.displayText = user.getDisplayName();
            if (candidate.displayText.isEmpty()) {
                candidate.displayText = user.username;
            }
            candidate.insertText = user.username;
            candidate.detailText = QStringLiteral("@") + user.username;
            if (!user.nickname.isEmpty()) {
                candidate.filterKeys.push_back(user.nickname);
            }
            if (!user.first_name.isEmpty()) {
                candidate.filterKeys.push_back(user.first_name);
            }
            if (!user.last_name.isEmpty()) {
                candidate.filterKeys.push_back(user.last_name);
            }
            candidates.push_back(std::move(candidate));
        }

        std::sort(candidates.begin(), candidates.end(),
                  [](const auto& lhs, const auto& rhs) {
            return QString::localeAwareCompare(lhs.displayText, rhs.displayText) < 0;
        });
        return candidates;
    };
    rules.push_back(std::move(userRule));

    searchEdit->setCompletionRules(std::move(rules));
}

void PostCollectionView::insertSearchToken(const QString& token)
{
    if (!searchEdit) {
        return;
    }
    const QString current = searchEdit->toPlainText();
    if (!current.isEmpty() && !current.endsWith(QLatin1Char(' '))) {
        searchEdit->insertPlainText(QStringLiteral(" "));
    }
    searchEdit->insertPlainText(token);
    searchEdit->setFocus(Qt::ShortcutFocusReason);
}

void PostCollectionView::startSearch()
{
    if (mode != Mode::Search || !searchEdit || !session_) {
        return;
    }

    const QString terms = searchEdit->toPlainText().trimmed();
    if (terms.isEmpty()) {
        activeTerms.clear();
        resetCollection();
        updateStatus();
        return;
    }

    activeTerms = terms;
    activeTeamId = scopeCombo ? scopeCombo->currentData().toString() : QString();
    resetCollection();
    loadNextPage();
}

void PostCollectionView::resetCollection()
{
    if (list) {
        list->setItemCount(0);
    }
    posts.clear();
    postIds.clear();
    _pager.reset();
    updateStatus();
}

bool PostCollectionView::hasMoreResults() const
{
    return mode != Mode::Pinned && mode != Mode::Drafts
        && _pager.hasMore();
}

void PostCollectionView::appendPosts(const QVector<QJsonObject>& rawPosts)
{
    const int oldCount = static_cast<int>(posts.size());
    for (const QJsonObject& raw : rawPosts) {
        const QString postId = raw.value(QStringLiteral("id")).toString();
        if (postId.isEmpty() || postIds.contains(postId)) {
            continue;
        }
        postIds.insert(postId);
        posts.push_back(std::make_shared<BackendPost>(raw, *_account->storage()));
    }

    const int newCount = static_cast<int>(posts.size());
    if (!list || newCount == oldCount) {
        return;
    }

    list->setItemCount(newCount);
    for (int index = oldCount; index < newCount; ++index) {
        list->setRangeAvailable(index, index, true);
    }

    // Result collections have a meaningful server-defined origin. The first
    // result is shown at the top; later pages preserve the current viewport.
    if ((mode == Mode::Search || mode == Mode::RecentMentions
         || mode == Mode::Drafts) && oldCount == 0) {
        list->scrollToIndex(0, LongListWidget::Alignment::Top);
    }
}

void PostCollectionView::loadNextPage()
{
    if (mode == Mode::Saved)
        _pager.loadNext(PostCollectionPager::Kind::Saved);
    else if (mode == Mode::RecentMentions)
        _pager.loadNext(PostCollectionPager::Kind::RecentMentions);
    else if (mode == Mode::Search)
        _pager.loadNext(PostCollectionPager::Kind::Search, activeTeamId, activeTerms);
}

QWidget* PostCollectionView::createRow(int index, QWidget* parent)
{
    if (!_account || index < 0 || index >= static_cast<int>(posts.size()) || !posts[index]) {
        return nullptr;
    }

    const auto postLease = posts[index];
    BackendPost& post = *postLease;
    const QString postId = post.id;

    auto* row = new QFrame(parent);
    auto* layout = new QVBoxLayout(row);
    layout->setContentsMargins(4, 4, 4, 8);
    layout->setSpacing(2);

    auto* metadata = new QHBoxLayout;
    metadata->setContentsMargins(0, 0, 0, 0);
    if (mode != Mode::Pinned) {
        auto* origin = new QLabel(originLabel(post), row);
        QFont originFont = origin->font();
        originFont.setBold(true);
        origin->setFont(originFont);
        metadata->addWidget(origin);

        if (BackendChannel* channel =
                _account->storage()->getChannelById(post.channel_id)) {
            const QString rootSuffix =
                post.root_id.isEmpty() ? QString() : tr(" • thread");

            if (session_ && channel->type == BackendChannel::directChannel
                && !_account->storage()->getUserById(channel->name)) {
                const QString userId = channel->name;
                QPointer<QLabel> originGuard(origin);
                UserProfileService::instance(*session_).ensureUser(
                    userId,
                    [originGuard, rootSuffix](const BackendUser* user) {
                        if (!originGuard || !user) {
                            return;
                        }
                        originGuard->setText(
                            user->getDisplayName() + rootSuffix);
                    });
            } else if (session_ && channel->type == BackendChannel::groupChannel
                       && channel->display_name.isEmpty()) {
                QPointer<QLabel> originGuard(origin);
                QPointer<BackendChannel> channelGuard(channel);
                UserProfileService::instance(*session_).ensureGroupChannelMembers(
                    *channel,
                    [originGuard, channelGuard, rootSuffix] {
                        if (!originGuard || !channelGuard
                            || channelGuard->display_name.isEmpty()) {
                            return;
                        }
                        originGuard->setText(
                            channelGuard->display_name + rootSuffix);
                    });
            }
        }
    }
    if (mode == Mode::Drafts && recoveredDraftPostIds.contains(post.id)) {
        auto* recovered = new QLabel(tr("Recovered unsent"), row);
        QFont recoveredFont = recovered->font();
        recoveredFont.setItalic(true);
        recovered->setFont(recoveredFont);
        recovered->setToolTip(
            tr("Recovered after MatterLeast closed before the send was confirmed"));
        metadata->addWidget(recovered);
    }
    metadata->addStretch();

    auto configureActionButton = [](ThemeIconButton* button, const QString& resource) {
        button->setText(QString());
        button->setFixedSize(26, 24);
        button->setIconSize(QSize(16, 16));
        button->setProperty(ThemeIconResourceProperty, resource);
    };

    if (mode == Mode::Saved || mode == Mode::Drafts || mode == Mode::Pinned) {
        auto* remove = new ThemeIconButton(row);
        configureActionButton(remove, QStringLiteral(":/icons/trash"));
        QString removeLabel;
        if (mode == Mode::Pinned) {
            removeLabel = tr("Unpin message");
        } else if (mode == Mode::Drafts) {
            removeLabel = tr("Delete draft");
        } else {
            removeLabel = tr("Remove from saved");
        }
        remove->setToolTip(removeLabel);
        remove->setAccessibleName(removeLabel);
        if (mode != Mode::Drafts) {
            remove->setEnabled(session_ != nullptr);
            connect(this, &PostCollectionView::networkAvailabilityChanged,
                    remove, &QWidget::setEnabled);
        }
        if (mode == Mode::Pinned) {
            connect(remove, &QPushButton::clicked, this,
                    [this, postId, remove] { unpinPost(postId, remove); });
        } else if (mode == Mode::Drafts) {
            const QString draftKey = draftKeyByPostId.value(post.id);
            connect(remove, &QPushButton::clicked, this,
                    [this, draftKey] {
                if (_account && !draftKey.isEmpty()) {
                    _account->drafts().removeDraftByKey(draftKey);
                }
            });
        } else {
            connect(remove, &QPushButton::clicked, this,
                    [this, postId] { removeSavedPost(postId); });
        }
        metadata->addWidget(remove);
    }

    auto* jump = new ThemeIconButton(row);
    configureActionButton(jump, QStringLiteral(":/icons/jump"));
    if (mode == Mode::Drafts) {
        jump->setToolTip(tr("Open draft"));
        jump->setAccessibleName(tr("Open draft"));
        const QString channelId = post.channel_id;
        const QString rootId = post.root_id;
        const QString draftKey = draftKeyByPostId.value(post.id);
        connect(jump, &QPushButton::clicked, this,
                [this, channelId, rootId, draftKey] {
            emit draftActivated(channelId, rootId, draftKey);
        });
    } else {
        jump->setToolTip(tr("Show this message in its conversation"));
        jump->setAccessibleName(tr("Jump to message"));
        connect(jump, &QPushButton::clicked, this, [this, postId] {
            if (mode == Mode::Pinned) {
                emit postActivated(postId);
                return;
            }
            if (_account) _account->navigation().openPost(postId);
        });
    }
    metadata->addWidget(jump);
    layout->addLayout(metadata);

    const auto presentationMode = mode == Mode::Drafts
        ? PostWidget::PresentationMode::ReadOnlySnapshot
        : PostWidget::PresentationMode::Interactive;
    auto* postWidget = new PostWidget(
        *_account, post, row, nullptr, presentationMode);
    // Collections mix messages from unrelated dates and conversations; the
    // clock-only channel display requires a hover for every item's date.
    postWidget->setShowFullTimestamp(true);
    connect(postWidget, &PostWidget::defaultActivated, jump, &QPushButton::click);
    layout->addWidget(postWidget);
    connect(postWidget, &PostWidget::dimensionsChanged, this, [this, postId] {
        const int currentIndex = indexOfPost(postId);
        if (currentIndex >= 0 && list) {
            list->itemsChanged(currentIndex, currentIndex);
        }
    });
    return row;
}

int PostCollectionView::indexOfPost(const QString& postId) const
{
    for (int index = 0; index < static_cast<int>(posts.size()); ++index) {
        if (posts[index] && posts[index]->id == postId) {
            return index;
        }
    }
    return -1;
}

QString PostCollectionView::originLabel(const BackendPost& post) const
{
    QString label;
    if (BackendChannel* channel =
            _account->storage()->getChannelById(post.channel_id)) {
        if (channel->type == BackendChannel::directChannel) {
            if (BackendUser* user =
                    _account->storage()->getUserById(channel->name)) {
                label = user->getDisplayName();
            } else {
                label = tr("Direct message");
            }
        } else if (channel->type == BackendChannel::groupChannel) {
            label = channel->display_name;
            if (label.isEmpty()) {
                label = tr("Group message");
            }
        } else {
            label = channel->display_name;
            if (label.isEmpty()) {
                label = channel->name;
            }
        }
    }
    if (label.isEmpty()) {
        label = tr("Channel %1").arg(post.channel_id.left(8));
    }
    if (!post.root_id.isEmpty()) {
        label += tr(" • thread");
    }
    return label;
}

void PostCollectionView::removeSavedPost(const QString& postId)
{
    if (mode != Mode::Saved || !session_ || postId.isEmpty() || indexOfPost(postId) < 0) {
        return;
    }

    session_->setPostSaved(postId, false);
    removeSavedPostLocally(postId);
}

void PostCollectionView::removeSavedPostLocally(const QString& postId)
{
    if (mode != Mode::Saved || postId.isEmpty()) {
        return;
    }
    const int index = indexOfPost(postId);
    if (index < 0) {
        return;
    }

    // The row may be destroyed with deleteLater(); its PostWidget owns a shared
    // snapshot lease until the deferred destruction completes.
    if (list) {
        list->removeItems(index, 1);
    }
    posts.erase(posts.begin() + index);
    postIds.remove(postId);
    updateStatus();
}

void PostCollectionView::handleFlaggedPostChanged(const QString& postId, bool flagged)
{
    if (mode != Mode::Saved || postId.isEmpty()) {
        return;
    }
    if (!flagged) {
        removeSavedPostLocally(postId);
        return;
    }
    if (!postIds.contains(postId) && !_pager.loading()) {
        QTimer::singleShot(0, this, &PostCollectionView::activateSaved);
    }
}

void PostCollectionView::unpinPost(const QString& postId, QAbstractButton* button)
{
    if (mode != Mode::Pinned || !session_ || !pinnedChannel || postId.isEmpty()) {
        return;
    }
    if (button) {
        button->setEnabled(false);
    }

    session_->setPostPinned(postId, pinnedChannel->id, false);
}

void PostCollectionView::updateStatus()
{
    const int count = static_cast<int>(posts.size());

    if (_titleLabel && mode == Mode::Saved) {
        _titleLabel->setText(tr("%n saved message(s)", nullptr, count));
    } else if (_titleLabel && mode == Mode::Drafts) {
        _titleLabel->setText(tr("%n draft(s)", nullptr, count));
    } else if (_titleLabel && mode == Mode::RecentMentions) {
        _titleLabel->setText(tr("%n recent mention(s)", nullptr, count));
    }
    if (_refreshButton) {
        _refreshButton->setProperty(ThemeIconBusyProperty, _pager.loading());
        _refreshButton->setEnabled(!_pager.loading() && (session_ || mode == Mode::Drafts));
    }
    if (searchAction) searchAction->setEnabled(session_ != nullptr);
    if (!statusLabel) {
        return;
    }

    statusLabel->setVisible(false);

    // Compact virtual destinations use their count as the title and the refresh
    // icon itself as the sync/loading affordance, so a second status line would
    // only duplicate the collection state.
    if (mode == Mode::Saved || mode == Mode::Drafts
        || mode == Mode::RecentMentions) {
        return;
    }

    // A non-empty pinned list already has its count in the channel-header badge.
    if (mode == Mode::Pinned) {
        if (posts.empty()) {
            statusLabel->setText(tr("No pinned messages."));
            statusLabel->setVisible(true);
        }
        return;
    }

    statusLabel->setVisible(true);
    if (!session_) {
        statusLabel->setText(tr("Offline — %n cached message(s)", nullptr, count));
        return;
    }
    if (_pager.loading()) {
        statusLabel->setText(tr("Loading…"));
        return;
    }
    if (activeTerms.isEmpty()) {
        statusLabel->setText(tr("Enter search terms or use a modifier above."));
        return;
    }
    if (posts.empty()) {
        statusLabel->setText(tr("No matching messages."));
        return;
    }
    statusLabel->setText(hasMoreResults()
        ? tr("%1 messages loaded — scroll for more").arg(count)
        : tr("%1 messages").arg(count));
}

} // namespace Mattermost
