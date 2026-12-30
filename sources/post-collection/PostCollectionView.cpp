#include "PostCollectionView.h"
#include "CollectionRow.h"
#include "backend/Account.h"

#include <algorithm>
#include <utility>

#include <QAbstractButton>
#include <QCalendarWidget>
#include <QComboBox>
#include <QDate>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QJsonArray>
#include "backend/PostCreateService.h"
#include "application/ScheduledPostPresentation.h"
#include "chat-area/ChatArea.h"
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QMenu>
#include <QPalette>
#include <QPainter>
#include "ui/IconUtils.h"
#include "chat-area/InlineThreadExcerpt.h"
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidgetAction>

#include "backend/Backend.h"
#include "backend/DraftService.h"
#include "navigation/ThreadNavigationOptions.h"
#include "backend/PostProps.h"
#include "backend/PostRepository.h"
#include "backend/PostSearchOrder.h"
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
#include "navigation/VimOptions.h"

namespace Mattermost {
namespace {

class CollectionTitle final : public QAbstractButton
{
public:
    explicit CollectionTitle(QWidget* parent) : QAbstractButton(parent)
    {
        setObjectName(QStringLiteral("collectionTitle"));
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
    }

    QSize sizeHint() const override
    {
        return {20 + fontMetrics().horizontalAdvance(text()), qMax(24, fontMetrics().height())};
    }

    QSize minimumSizeHint() const override { return {20, sizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const auto color = palette().color(QPalette::WindowText);
        painter.drawPixmap(0, (height() - 16) / 2, IconUtils::tintedSymbolicPixmap(
            QStringLiteral(":/icons/jump"), color, QSize(16, 16), devicePixelRatioF()));
        auto titleFont = font();
        titleFont.setUnderline(underMouse() || hasFocus());
        painter.setFont(titleFont);
        painter.setPen(color);
        const auto area = rect().adjusted(20, 0, 0, 0);
        painter.drawText(area, Qt::AlignVCenter | Qt::TextSingleLine,
                         fontMetrics().elidedText(text(), Qt::ElideRight, area.width()));
    }
};

// Keep the existing completion-aware QTextEdit, with one flat action inside
// its trailing edge. Reserve viewport space rather than covering query text.
class SearchTextEdit final : public InteractiveTextEdit
{
public:
    explicit SearchTextEdit(QWidget* parent)
        : InteractiveTextEdit(parent), _favorite(new ThemeIconButton(this))
    {
        _favorite->setFocusPolicy(Qt::TabFocus);
        // A symbolic glyph has a centered optical box independent of the
        // fallback font's star baseline and ascent/descent.
        _favorite->setIconSize(QSize(20, 20));
        _favorite->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/star-outline"));
        setViewportMargins(0, 0, ActionWidth, 0);
    }

    ThemeIconButton* favoriteButton() const { return _favorite; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        InteractiveTextEdit::resizeEvent(event);
        const auto area = viewport()->geometry();
        _favorite->setGeometry(area.right() + 1, area.top(), ActionWidth, area.height());
    }

private:
    static constexpr int ActionWidth = 28;
    ThemeIconButton* _favorite;
};

// Reuse the same virtualized post renderer as Saved and Search. The
// scheduled ID is a collection key only, not a repository/timeline identity.
class ScheduledList final : public PostListWidget
{
public:
    ScheduledList(Account& account, QWidget* parent)
        : PostListWidget(parent), account_(&account)
    {
        setDefaultItemHeight(100);
    }

    ~ScheduledList() override { setItemCount(0); }

    void replace(const QJsonArray& rows, const QString& channel, const QString& root,
                 const QString& focusId)
    {
        setItemCount(0);
        entries_.clear();
        if (!account_) return;
        for (const auto& value : rows) {
            const auto raw = value.toObject();
            if ((!channel.isEmpty() && raw.value("channel_id").toString() != channel)
                || (!root.isEmpty() && raw.value("root_id").toString() != root))
                continue;
            entries_.push_back({raw, std::make_shared<BackendPost>(
                scheduledPostPresentation(raw), *account_->storage())});
        }
        const int count = static_cast<int>(entries_.size());
        setItemCount(count);
        if (count) setRangeAvailable(0, count - 1, true);
        const int index = indexOf(focusId);
        if (index >= 0) scrollToIndex(index, LongListWidget::Alignment::Center);
    }

    int count() const { return static_cast<int>(entries_.size()); }
    QJsonObject entry(const QString& id) const {
        const int index = indexOf(id);
        return index < 0 ? QJsonObject{} : entries_[index].raw;
    }
    std::function<void(const QJsonObject&)> reschedule;
    std::function<void(const QJsonObject&)> remove;
    std::function<void(const QJsonObject&)> edit;

protected:
    QWidget* createItemWidget(int index) override
    {
        if (!account_ || index < 0 || index >= count()) return nullptr;
        const auto& entry = entries_[index];
        auto* post = new PostWidget(*account_, *entry.post, viewport(), nullptr,
                                    PostWidget::PresentationMode::ReadOnlySnapshot);
        post->enableScheduledActions();
        const auto day = entry.post->getCreationTime().date();
        if (!index || entries_[index - 1].post->getCreationTime().date() != day)
            post->setDayBoundary(day);
        const auto raw = entry.raw;
        connect(post, &PostWidget::timestampActivated, this, [this, raw] {
            if (reschedule) reschedule(raw);
        });
        connect(post, &PostWidget::scheduledDeleteRequested, this, [this, raw] {
            if (remove) remove(raw);
        });
        connect(post, &PostWidget::defaultActivated, this, [this, raw] {
            if (edit) edit(raw);
        });
        const auto id = entry.post->id;
        connect(post, &PostWidget::dimensionsChanged, this, [this, id] {
            const int index = indexOf(id);
            if (index >= 0) itemsChanged(index, index);
        });
        return post;
    }

private:
    int indexOf(const QString& id) const
    {
        for (int i = 0; i < count(); ++i)
            if (entries_[i].post->id == id) return i;
        return -1;
    }
    struct Entry { QJsonObject raw; std::shared_ptr<BackendPost> post; };
    QPointer<Account> account_;
    std::vector<Entry> entries_;
};

} // namespace

void PostCollectionView::showScheduled(Account& account, QWidget* parent,
                                       const QString& channel, const QString& root)
{
    auto* backend = account.backend();
    if (!backend || !backend->postCreator().scheduledPostsAvailable()) return;
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Scheduled messages"));
    dialog->resize(580, 480);
    auto* layout = new QVBoxLayout(dialog);
    auto* list = new ScheduledList(account, dialog);
    layout->addWidget(list, 1);
    auto* status = new QLabel(dialog);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    layout->addWidget(close);
    connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    const QPointer<QDialog> guard(dialog);
    const QPointer<Backend> origin(backend);
    const QPointer<Account> owner(&account);
    struct State { bool loading = false; bool dirty = false; bool mutating = false; QString focus; };
    auto state = std::make_shared<State>();
    auto* timer = new QTimer(dialog);
    timer->setSingleShot(true);
    timer->setInterval(80);
    const auto refresh = [guard, origin, list, status, state, timer, channel, root] {
        if (!guard || !origin) return;
        if (state->loading || state->mutating) { state->dirty = true; return; }
        state->loading = true;
        origin->postCreator().retrieveScheduledPosts([guard, origin, list, status, state, timer, channel, root](
            const QJsonArray& rows, const QString& error) {
            if (!guard || !origin) return;
            state->loading = false;
            if (error.isEmpty()) {
                list->replace(rows, channel, root, state->focus);
                state->focus.clear();
            }
            status->setText(!error.isEmpty() ? error : !list->count() ? tr("No scheduled messages") : QString());
            if (std::exchange(state->dirty, false)) timer->start();
        });
    };
    connect(timer, &QTimer::timeout, dialog, refresh);
    connect(backend, &Backend::scheduledPostsChanged, dialog, [timer] { timer->start(); });
    connect(backend, &Backend::sessionEnding, dialog, &QDialog::close);
    const auto finish = [guard, state, status, timer](bool ok, const QString& error) {
        if (!guard) return;
        state->mutating = false;
        if (!ok) status->setText(error);
        if (ok || std::exchange(state->dirty, false)) timer->start();
    };
    list->remove = [guard, origin, state, finish](const QJsonObject& post) {
        if (!guard || !origin || state->mutating || state->loading) return;
        if (QMessageBox::question(guard, tr("Delete scheduled message"),
                tr("Delete this scheduled message?")) != QMessageBox::Yes || !guard || !origin)
            return;
        state->mutating = true;
        origin->postCreator().deleteScheduledPost(post.value("id").toString(), finish);
    };
    list->reschedule = [guard, origin, state, finish, list](const QJsonObject& post) {
        if (!guard || !origin || state->mutating || state->loading) return;
        auto* editor = new QDialog(guard);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->setWindowTitle(tr("Reschedule message"));
        auto* form = new QVBoxLayout(editor);
        auto* when = new QDateTimeEdit(QDateTime::fromMSecsSinceEpoch(
            qint64(post.value("scheduled_at").toDouble())), editor);
        when->setCalendarPopup(true);
        when->setMinimumDateTime(QDateTime::currentDateTime());
        form->addWidget(when);
        auto* actions = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, editor);
        form->addWidget(actions);
        connect(actions, &QDialogButtonBox::rejected, editor, &QDialog::reject);
        connect(actions, &QDialogButtonBox::accepted, editor, [editor, origin, state, post, when, finish, list] {
            if (!origin || state->mutating || state->loading) return;
            const auto current = list->entry(post.value("id").toString());
            if (current.isEmpty()) { editor->reject(); return; }
            state->mutating = true;
            state->focus = post.value("id").toString();
            const auto time = when->dateTime().toMSecsSinceEpoch();
            editor->accept();
            origin->postCreator().updateScheduledPost(current, current.value("message").toString(), time, finish);
        });
        editor->open();
    };
    list->edit = [guard, owner, status, state](const QJsonObject& post) {
        if (!guard || !owner || state->mutating || state->loading) return;
        if (auto* chat = qobject_cast<ChatArea*>(guard->parentWidget())) {
            if (chat->getChannel().id == post.value("channel_id").toString()
                && chat->root_id == post.value("root_id").toString()) {
                if (chat->editScheduledPost(post)) guard->accept();
                else status->setText(tr("Finish the current composer operation first."));
                return;
            }
        }
        owner->navigation().requestScheduledEdit(post);
        if (guard) guard->accept();
    };
    dialog->open();
    refresh();
}

class PostCollectionView::CollectionList final : public PostListWidget
{
public:
    explicit CollectionList(PostCollectionView& collectionOwner, QWidget* parent)
        : PostListWidget(parent)
        , _owner(collectionOwner)
    {
        setDefaultItemHeight(132);
        starterTimer.setSingleShot(true);
        connect(&starterTimer, &QTimer::timeout, this, &CollectionList::loadVisibleStarters);
        connect(this, &LongListWidget::visibleRangeChanged, this, [this] { starterTimer.start(); });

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

    void step(int direction) { scrollToUserBottom(adjacentBottomIndex(direction), direction); }

    void sessionChanged()
    {
        ++starterSession;
        loading.clear();
        starterTimer.start();
    }

protected:
    void showEvent(QShowEvent* event) override
    {
        PostListWidget::showEvent(event);
        starterTimer.start();
    }

    QWidget* createItemWidget(int index) override
    {
        // Replacing a row need not change the visible range.
        starterTimer.start();
        return _owner.createRow(index, viewport());
    }

private:
    // Recompute demand instead of queuing work for rows scrolled out of view.
    void loadVisibleStarters()
    {
        if (!isVisible() || !_owner._account) return;
        const auto visible = visibleRange();
        if (!visible.isValid()) return;
        for (int i = visible.first; i <= visible.last; ++i) {
            auto* row = static_cast<CollectionRow*>(itemWidget(i));
            if (!row || !row->excerpt || !row->excerpt->needsStarter()
                || row->starterSession == starterSession) continue;
            const auto& post = row->message->post;
            const auto key = qMakePair(post.channel_id, post.root_id);
            auto* channel = _owner._account->storage()->getChannelById(key.first);
            if (!channel || channel->postIdToPost.contains(key.second)) {
                row->excerpt->refresh();
                continue;
            }
            const bool join = loading.contains(key);
            if (!join && loading.size() >= 4) continue;
            row->starterSession = starterSession;
            loading[key].append(row->excerpt);
            if (join) continue;

            const QPointer<CollectionList> guard(this);
            const unsigned generation = starterSession;
            _owner._account->posts().loadPost(key.second,
                [guard, generation, key](const PostRepository::PostResult&) {
                    if (!guard || guard->starterSession != generation) return;
                    const auto waiting = guard->loading.value(key);
                    for (const auto& excerpt : waiting)
                        if (excerpt) excerpt->refresh();
                }, false, [guard, generation, key] {
                    if (!guard || guard->starterSession != generation) return;
                    guard->loading.remove(key);
                    guard->starterTimer.start();
                });
        }
    }

    PostCollectionView& _owner;
    QTimer starterTimer;
    unsigned starterSession = 1;
    QHash<QPair<QString, QString>, QList<QPointer<InlineThreadExcerpt>>> loading;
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
    list->sessionChanged();
    _pager.sessionChanged(session != nullptr);
    updateStatus();
    if (session && (_pager.retryPending() || (mode == Mode::Search && !activeTerms.isEmpty() && posts.empty())))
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

    // Keep the shared message viewport gutter unchanged. The search form
    // itself needs more breathing room than the timeline.
    auto* controls = root;
    if (mode == Mode::Search) {
        controls = new QVBoxLayout;
        controls->setContentsMargins(8, 4, 8, 2);
        controls->setSpacing(8);
        root->addLayout(controls);
    }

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
                showScheduled(*_account, this);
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
    controls->addLayout(header);

    if (mode == Mode::Search) {
        auto* searchRow = new QHBoxLayout;
        scopeCombo = new QComboBox(this);
        scopeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        searchRow->addWidget(scopeCombo);

        auto* editor = new SearchTextEdit(this);
        searchEdit = editor;
        searchEdit->setObjectName(QStringLiteral("messageSearchEdit"));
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

        favoriteSearchAction = editor->favoriteButton();
        favoriteSearchAction->setObjectName(QStringLiteral("favoriteSearchAction"));
        favoriteSearchAction->setToolTip(tr("Save search to Favorites"));
        favoriteSearchAction->setAccessibleName(tr("Save search to Favorites"));
        auto* favoriteMenu = new QMenu(favoriteSearchAction);
        auto* favoriteForm = new QWidget(favoriteMenu);
        auto* favoriteLayout = new QVBoxLayout(favoriteForm);
        auto* bookmarkTitle = new QLabel(tr("Edit bookmark"), favoriteForm);
        QFont bookmarkTitleFont = bookmarkTitle->font();
        bookmarkTitleFont.setBold(true);
        bookmarkTitle->setFont(bookmarkTitleFont);
        favoriteLayout->addWidget(bookmarkTitle);
        favoriteLayout->addWidget(new QLabel(tr("Name"), favoriteForm));
        auto* nameEdit = new QLineEdit(favoriteForm);
        favoriteLayout->addWidget(nameEdit);
        auto* saveButton = new QPushButton(tr("Save"), favoriteForm);
        auto* removeButton = new QPushButton(tr("Delete"), favoriteForm);
        auto* bookmarkActions = new QHBoxLayout;
        bookmarkActions->addWidget(saveButton);
        bookmarkActions->addWidget(removeButton);
        favoriteLayout->addLayout(bookmarkActions);
        auto* formAction = new QWidgetAction(favoriteMenu);
        formAction->setDefaultWidget(favoriteForm);
        favoriteMenu->addAction(formAction);
        connect(favoriteSearchAction, &QPushButton::clicked, this, [this, favoriteMenu] {
            favoriteMenu->popup(favoriteSearchAction->mapToGlobal(
                QPoint(favoriteSearchAction->width() - favoriteMenu->sizeHint().width(),
                       favoriteSearchAction->height())));
        });

        connect(favoriteMenu, &QMenu::aboutToShow, this, [this, nameEdit, removeButton] {
            const auto terms = searchEdit->toPlainText().trimmed();
            const auto team = scopeCombo->currentData().toString();
            nameEdit->setText(terms);
            removeButton->setVisible(false);
            if (_account) {
                for (const auto& search : _account->savedSearches()) {
                    if (search.teamId == team && search.terms == terms) {
                        nameEdit->setText(search.name);
                        removeButton->setVisible(true);
                        break;
                    }
                }
            }
            nameEdit->selectAll();
            nameEdit->setFocus();
        });
        connect(nameEdit, &QLineEdit::textChanged, saveButton, [saveButton](const QString& text) {
            saveButton->setEnabled(!text.trimmed().isEmpty());
        });
        const auto save = [this, nameEdit, favoriteMenu] {
            if (_account && !nameEdit->text().trimmed().isEmpty())
                _account->saveSearch(scopeCombo->currentData().toString(),
                    searchEdit->toPlainText(), nameEdit->text());
            favoriteMenu->close();
        };
        connect(saveButton, &QPushButton::clicked, this, save);
        connect(nameEdit, &QLineEdit::returnPressed, this, save);
        connect(removeButton, &QPushButton::clicked, this, [this, favoriteMenu] {
            if (_account)
                for (const auto& search : _account->savedSearches())
                    if (search.teamId == scopeCombo->currentData().toString()
                        && search.terms == searchEdit->toPlainText().trimmed()) {
                        _account->removeSavedSearch(search.id);
                        break;
                    }
            favoriteMenu->close();
        });
        connect(searchEdit, &QTextEdit::textChanged, this, &PostCollectionView::updateSearchFavorite);
        connect(scopeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
                this, &PostCollectionView::updateSearchFavorite);
        connect(_account.data(), &Account::savedSearchesChanged,
                this, &PostCollectionView::updateSearchFavorite);
        updateSearchFavorite();

        searchAction = new ThemeIconButton(this);
        searchAction->setObjectName(QStringLiteral("messageSearchAction"));
        searchAction->setProperty(ThemeIconResourceProperty, QStringLiteral(":/icons/search"));
        searchAction->setIconSize(QSize(20, 20));
        searchAction->setFixedSize(32, searchEdit->height());
        searchAction->setToolTip(tr("Search"));
        searchAction->setAccessibleName(tr("Search"));
        searchRow->addWidget(searchAction);
        controls->addLayout(searchRow);

        auto* modifiers = new QHBoxLayout;
        auto addModifier = [this, modifiers](const QString& label, const QString& token) {
            auto* button = new ThemeToolButton(this);
            button->setText(label);
            button->setAutoRaise(true);
            connect(button, &QToolButton::clicked, this,
                    [this, token] { insertSearchToken(token); });
            modifiers->addWidget(button);
        };
        auto addDateModifier = [this, modifiers](const QString& label,
                                                 const QString& token) {
            auto* button = new ThemeToolButton(this);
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
        controls->addLayout(modifiers);

        auto* syntax = new QLabel(
            tr("Syntax: from:user  in:channel  before:YYYY-MM-DD  after:YYYY-MM-DD  "
               "on:YYYY-MM-DD  \"exact phrase\"  -exclude  word*  #hashtag"), this);
        syntax->setWordWrap(true);
        syntax->setTextInteractionFlags(Qt::TextSelectableByMouse);
        QPalette mutedPalette = syntax->palette();
        mutedPalette.setColor(QPalette::WindowText,
                              mutedPalette.color(QPalette::Disabled, QPalette::Text));
        syntax->setPalette(mutedPalette);
        controls->addWidget(syntax);

        connect(searchAction, &QPushButton::clicked,
                this, &PostCollectionView::startSearch);
    }

    statusLabel = new QLabel(this);
    statusLabel->setWordWrap(true);
    controls->addWidget(statusLabel);

    list = new CollectionList(*this, this);
    root->addWidget(list, 1);

    updateStatus();
}

PostListWidget* PostCollectionView::vimList() const
{
    return list;
}

void PostCollectionView::stepRow(int direction)
{
    list->step(direction);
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
    const QString senderName = currentUser.serverDisplayName();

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
                                        const QString& presetTerms, bool submit, bool exactScope)
{
    if (mode != Mode::Search) {
        return;
    }
    rebuildSearchScopes(preferredTeamId);
    if (exactScope && scopeCombo) {
        const int index = scopeCombo->findData(preferredTeamId);
        if (index < 0)
            return; // Never silently broaden a saved search with a missing team.
        scopeCombo->setCurrentIndex(index);
    } else if (submit && scopeCombo) {
        scopeCombo->setCurrentIndex(0); // Contextual hashtag search is account-wide.
    }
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
        if (count > 0) {
            list->setRangeAvailable(0, count - 1, true);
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
            QString display = channel->localDisplayName(false).trimmed();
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

void PostCollectionView::updateSearchFavorite()
{
    if (!favoriteSearchAction || !searchEdit || !scopeCombo)
        return;
    const auto terms = searchEdit->toPlainText().trimmed();
    const auto team = scopeCombo->currentData().toString();
    bool saved = false;
    if (_account)
        for (const auto& search : _account->savedSearches())
            if (search.teamId == team && search.terms == terms) {
                saved = true;
                break;
            }
    favoriteSearchAction->setProperty(ThemeIconResourceProperty,
        saved ? QStringLiteral(":/icons/star-filled") : QStringLiteral(":/icons/star-outline"));
    favoriteSearchAction->update();
    favoriteSearchAction->setEnabled(_account && !terms.isEmpty());
}

void PostCollectionView::startSearch()
{
    if (mode != Mode::Search || !searchEdit) {
        return;
    }

    if (VimOptions::enabled()->value().toBool() && isVisible())
        list->setFocus(Qt::ShortcutFocusReason);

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
        auto post = std::make_shared<BackendPost>(raw, *_account->storage());
        if (mode == Mode::Search) {
            // Search engines may return relevance-ordered pages. Insert by
            // creation time without remapping existing materialized widgets.
            const auto position = std::lower_bound(posts.begin(), posts.end(), post,
                [](const auto& lhs, const auto& rhs) {
                    return PostSearchOrder::precedes(lhs->create_at, lhs->id, rhs->create_at, rhs->id);
                });
            const int index = int(position - posts.begin());
            posts.insert(position, std::move(post));
            if (list) {
                list->insertItems(index, 1, LongListWidget::InsertViewportPolicy::PreserveVisibleContent);
                list->setRangeAvailable(index, index, true);
            }
        } else {
            posts.push_back(std::move(post));
        }
    }

    const int newCount = static_cast<int>(posts.size());
    if (!list || newCount == oldCount) {
        return;
    }

    if (mode != Mode::Search) {
        list->setItemCount(newCount);
        list->setRangeAvailable(oldCount, newCount - 1, true);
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

    auto* row = new CollectionRow(parent);
    auto* layout = new QVBoxLayout(row);
    layout->setContentsMargins(4, 4, 4, 8);
    layout->setSpacing(2);

    auto* metadata = new QHBoxLayout;
    metadata->setContentsMargins(0, 0, 0, 0);
    auto* jump = new CollectionTitle(row);
    jump->setText(originLabel(post));
    QFont originFont = jump->font();
    originFont.setBold(true);
    jump->setFont(originFont);

    if (BackendChannel* channel =
            _account->storage()->getChannelById(post.channel_id)) {
        if (session_ && channel->type == BackendChannel::directChannel
            && !_account->storage()->getUserById(channel->name)) {
            const QString userId = channel->name;
            const auto originGuard = QPointer(jump);
            UserProfileService::instance(*session_).ensureUser(
                userId,
                [originGuard](const BackendUser* user) {
                    if (!originGuard || !user) {
                        return;
                    }
                    originGuard->setText(user->getDisplayName());
                });
        } else if (session_ && channel->type == BackendChannel::groupChannel
                   && channel->localDisplayName().isEmpty()) {
            const auto originGuard = QPointer(jump);
            QPointer<BackendChannel> channelGuard(channel);
            UserProfileService::instance(*session_).ensureGroupChannelMembers(
                *channel,
                [originGuard, channelGuard] {
                    if (!originGuard || !channelGuard
                        || channelGuard->localDisplayName().isEmpty()) {
                        return;
                    }
                    originGuard->setText(channelGuard->localDisplayName());
                });
        }
    }
    metadata->addWidget(jump);
    row->title = jump;

    if (!post.root_id.isEmpty()) {
        auto* balloon = PostWidget::createThreadButton(row);
        row->thread = balloon;
        connect(balloon, &QPushButton::clicked, this,
                [this, channelId = post.channel_id, rootId = post.root_id] {
            if (_account) _account->navigation().openThread(channelId, rootId, false);
        });
        metadata->addWidget(balloon);
        if (auto* channel = _account->storage()->getChannelById(post.channel_id)) {
            row->excerpt = new InlineThreadExcerpt(*_account, *channel, post.root_id,
                mode == Mode::Drafts ? ThreadExcerptMode::Draft : ThreadExcerptMode::Collection, row);
            if (mode != Mode::Drafts) metadata->addWidget(row->excerpt, 1);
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
    if (!row->excerpt || mode == Mode::Drafts) metadata->addStretch();

    if (mode == Mode::Drafts) {
        jump->setToolTip(tr("Open draft"));
        const QString channelId = post.channel_id;
        const QString rootId = post.root_id;
        const QString draftKey = draftKeyByPostId.value(post.id);
        row->jump = [this, channelId, rootId, draftKey](bool newTab) {
            emit draftActivated(channelId, rootId, draftKey, newTab);
        };
    } else {
        jump->setToolTip(tr("Show this message in its conversation"));
        row->jump = [this, postId](bool newTab) {
            if (mode == Mode::Pinned && !newTab) emit postActivated(postId);
            else if (_account && newTab) _account->navigation().openPostInTab(postId);
            else if (_account) _account->navigation().openPost(postId);
        };
    }
    connect(jump, &QAbstractButton::clicked, this, [row] { row->jump(false); });
    layout->addLayout(metadata);
    if (mode == Mode::Drafts && row->excerpt) layout->addWidget(row->excerpt);

    const auto presentationMode = mode == Mode::Drafts
        ? PostWidget::PresentationMode::ReadOnlySnapshot
        : PostWidget::PresentationMode::Interactive;
    auto* postWidget = new PostWidget(
        *_account, post, row, nullptr, presentationMode);
    row->message = postWidget;
    if (mode == Mode::Drafts) {
        const QString key = draftKeyByPostId.value(postId);
        postWidget->setCollection(PostWidget::Collection::Standard, [this, postId, key, row] {
            const int index = indexOfPost(postId);
            if (_account && !key.isEmpty() && index >= 0 && list->itemWidget(index) == row
                && draftKeyByPostId.value(postId) == key)
                _account->drafts().removeDraftByKey(key);
        });
    } else {
        postWidget->setCollection(mode == Mode::Pinned ? PostWidget::Collection::Pinned
            : mode == Mode::Saved ? PostWidget::Collection::Saved : PostWidget::Collection::Standard);
    }
    // Collections mix messages from unrelated dates and conversations; the
    // clock-only channel display requires a hover for every item's date.
    postWidget->setShowFullTimestamp(true);
    connect(postWidget, &PostWidget::defaultActivated, jump, [jump] {
        if (ThreadNavigation::messageClick()) jump->click();
    });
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
            label = channel->localDisplayName();
            if (label.isEmpty()) {
                label = tr("Group message");
            }
        } else {
            label = channel->localDisplayName();
            if (label.isEmpty()) {
                label = channel->name;
            }
        }
    }
    if (label.isEmpty()) {
        label = tr("Channel %1").arg(post.channel_id.left(8));
    }
    return label;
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
