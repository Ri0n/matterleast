#include "PostCollectionView.h"
#include "backend/Account.h"

#include <algorithm>

#include <QAbstractButton>
#include <QCalendarWidget>
#include <QComboBox>
#include <QDate>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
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
#include "backend/RecentMentionsPolicy.h"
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
                if (!_owner.hasMoreResults() || _owner.loading) {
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
{
    buildUi();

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
    retryPage_ = retryPage_ || loading;
    ++generation;
    loading = false;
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
    emit networkAvailabilityChanged(session != nullptr);
    updateStatus();
    if (session && retryPage_)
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
    ++generation;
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
    ++generation;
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

    ++generation;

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
        ownedPosts.erase(ownedPosts.begin() + index);
    };

    const auto insertAt = [&](int index, const DraftEntry& draft) {
        index = std::max(0, std::min(index, static_cast<int>(posts.size())));
        auto owned = makeSnapshot(draft);
        BackendPost* post = owned.get();

        posts.insert(posts.begin() + index, post);
        ownedPosts.insert(ownedPosts.begin() + index, std::move(owned));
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
                                        const QString& presetTerms)
{
    if (mode != Mode::Search) {
        return;
    }
    rebuildSearchScopes(preferredTeamId);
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
    ++generation;
    activeTerms.clear();
    activeTeamId.clear();
    resetCollection();
    searchEdit->setPlainText(presetTerms);
    QTextCursor cursor = searchEdit->textCursor();
    cursor.movePosition(QTextCursor::End);
    searchEdit->setTextCursor(cursor);
}

void PostCollectionView::activatePinned(BackendChannel& channel)
{
    if (mode != Mode::Pinned) {
        return;
    }

    ++generation;
    pinnedChannel = &channel;
    resetCollection();

    for (BackendPost& post : channel.pinnedPosts) {
        if (post.id.isEmpty() || postIds.contains(post.id)) {
            continue;
        }
        postIds.insert(post.id);
        posts.push_back(&post);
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
        ++generation;
        resetCollection();
        updateStatus();
        return;
    }

    activeTerms = terms;
    activeTeamId = scopeCombo ? scopeCombo->currentData().toString() : QString();
    ++generation;
    resetCollection();
    loadNextPage();
}

void PostCollectionView::resetCollection()
{
    if (list) {
        list->setItemCount(0);
    }
    posts.clear();
    ownedPosts.clear();
    postIds.clear();
    bufferedPosts.clear();
    bufferedOffset = 0;
    nextPage = 0;
    loading = false;
    serverHasMore = false;
    retryPage_ = false;
    updateStatus();
}

bool PostCollectionView::hasMoreResults() const
{
    return mode != Mode::Pinned && mode != Mode::Drafts
        && ((session_ && serverHasMore)
            || bufferedOffset < static_cast<int>(bufferedPosts.size()));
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
        auto owned = std::make_shared<BackendPost>(raw, *_account->storage());
        posts.push_back(owned.get());
        ownedPosts.push_back(std::move(owned));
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

bool PostCollectionView::appendBufferedPage()
{
    const int bufferedCount = static_cast<int>(bufferedPosts.size());
    if (bufferedOffset < 0 || bufferedOffset >= bufferedCount) {
        return false;
    }

    const int end = std::min(bufferedCount, bufferedOffset + PageSize);
    QVector<QJsonObject> page;
    page.reserve(end - bufferedOffset);
    for (int index = bufferedOffset; index < end; ++index) {
        page.push_back(bufferedPosts.at(index));
    }
    bufferedOffset = end;
    if (bufferedOffset >= bufferedCount) {
        bufferedPosts.clear();
        bufferedOffset = 0;
    }

    appendPosts(page);
    updateStatus();
    return true;
}

void PostCollectionView::loadNextPage()
{
    if (mode == Mode::Pinned || mode == Mode::Drafts || loading) {
        return;
    }
    if (bufferedOffset < static_cast<int>(bufferedPosts.size())) {
        appendBufferedPage();
        return;
    }
    if (nextPage > 0 && !serverHasMore) {
        return;
    }
    if (mode == Mode::Search && activeTerms.isEmpty()) {
        return;
    }

    if (!session_ || !_account)
        return;
    retryPage_ = false;
    loading = true;
    updateStatus();
    const quint64 requestGeneration = generation;
    const int page = nextPage;
    QPointer<PostCollectionView> guard(this);

    auto callback = [guard, requestGeneration, page](const PostRepository::CollectionPage& result) {
        if (!guard || requestGeneration != guard->generation) {
            return;
        }

        // Coalesced GET cancellation is delivered by PostRepository before
        // our sessionEnding slot runs. Preserve the request for rebinding.
        if (!result.success && guard->_account && !guard->_account->posts().online()) {
            guard->retryPage_ = true;
            return;
        }
        guard->loading = false;
        if (!result.success) {
            guard->serverHasMore = false;
            guard->bufferedPosts.clear();
            guard->bufferedOffset = 0;
            guard->updateStatus();
            if (guard->statusLabel) {
                const int count = static_cast<int>(guard->posts.size());
                guard->statusLabel->setVisible(true);
                if (count > 0) {
                    guard->statusLabel->setText(
                        guard->tr("%1 messages loaded — loading more failed").arg(count));
                } else if (guard->mode == Mode::Saved) {
                    guard->statusLabel->setText(
                        guard->tr("Could not load saved messages."));
                } else if (guard->mode == Mode::RecentMentions) {
                    guard->statusLabel->setText(
                        guard->tr("Could not load recent mentions."));
                } else {
                    guard->statusLabel->setText(guard->tr("Search failed."));
                }
            }
            return;
        }

        const int oldCount = static_cast<int>(guard->posts.size());
        guard->nextPage = page + 1;

        if (result.completeResultSet) {
            // The backend ignored per_page (database search is the common
            // example). Keep the full response in memory but expose only one
            // ten-row page now; subsequent pages are revealed on user scroll
            // without issuing the same expensive search again.
            guard->serverHasMore = false;
            guard->bufferedPosts = result.posts;
            guard->bufferedOffset = 0;
            guard->appendBufferedPage();
            return;
        }

        guard->appendPosts(result.posts);
        const int newCount = static_cast<int>(guard->posts.size());
        guard->serverHasMore = result.hasMore && newCount > oldCount;
        guard->updateStatus();
    };

    if (!_account) {
        callback({});
        return;
    }

    auto& repository = _account->posts();
    if (mode == Mode::RecentMentions) {
        const auto* user = _account->storage()->loginUser;
        if (!user) {
            callback({});
            return;
        }
        repository.searchRecentMentions(RecentMentionsPolicy::searchTerms(*user),
                                        page, PageSize, std::move(callback));
        return;
    }
    if (mode == Mode::Saved) {
        repository.loadFlaggedPosts(page, PageSize, std::move(callback));
    } else {
        repository.searchPosts(activeTeamId, activeTerms, page, PageSize,
                               std::move(callback));
    }
}

QWidget* PostCollectionView::createRow(int index, QWidget* parent)
{
    if (!_account || index < 0 || index >= static_cast<int>(posts.size()) || !posts[index]) {
        return nullptr;
    }

    BackendPost& post = *posts[index];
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
    std::shared_ptr<BackendPost> postLease;
    if (mode != Mode::Pinned && index < static_cast<int>(ownedPosts.size())) {
        postLease = ownedPosts[index];
    }
    auto* postWidget = new PostWidget(
        *_account, post, row, nullptr, nullptr, presentationMode, std::move(postLease));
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

    BackendUserPreferences preference {
        QStringLiteral("flagged_post"), postId, QStringLiteral("true")};
    session_->deleteUserPreferences(preference);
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
    ownedPosts.erase(ownedPosts.begin() + index);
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
    if (!postIds.contains(postId) && !loading) {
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

    session_->unpinPost(postId, pinnedChannel->id);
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
        _refreshButton->setProperty(ThemeIconBusyProperty, loading);
        _refreshButton->setEnabled(!loading && (session_ || mode == Mode::Drafts));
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
    if (loading) {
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
