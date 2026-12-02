#pragma once
#include <QPointer>

#include <memory>
#include <vector>

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>


class QAbstractButton;
class QComboBox;
class QLabel;
class QToolButton;

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendPost;
class InteractiveTextEdit;
class ThemeIconButton;

/**
 * Virtualized post collection used by Saved, Drafts, Recent Mentions, Search,
 * and an in-channel Pinned view.
 *
 * Saved/Recent Mentions/Search entries own endpoint snapshots, Drafts owns
 * local synthetic snapshots, and all modes keep their original channel/thread
 * identity without becoming a fake BackendChannel timeline. Pinned mode borrows
 * the current channel's authoritative pinned-post objects; LongListWidget only
 * virtualizes collection presentation in all modes.
 *
 * Collection snapshots use shared ownership because LongListWidget destroys
 * evicted row widgets with deleteLater(). A materialized PostWidget therefore
 * keeps its snapshot alive until the deferred widget destruction has actually
 * completed, even if the collection is reset/reloaded in the meantime.
 */
class PostCollectionView final : public QWidget
{
    Q_OBJECT
public:
    enum class Mode {
        Saved,
        Drafts,
        RecentMentions,
        Search,
        Pinned,
    };

    explicit PostCollectionView(Account& account, Mode mode, QWidget* parent = nullptr);
    ~PostCollectionView() override;

    Mode viewMode() const { return mode; }
    Account* account() const;

    void activateSaved();
    void activateDrafts();
    void activateRecentMentions();
    void activateSearch(const QString& preferredTeamId = QString(),
                        const QString& presetTerms = QString());
    void activatePinned(BackendChannel& channel);

    // Feed the logged-in user's realtime flagged_post preference changes into
    // an already open Saved collection. Other collection modes ignore them.
    void syncFlaggedPost(const QString& postId, bool flagged)
    {
        handleFlaggedPostChanged(postId, flagged);
    }

signals:
    void networkAvailabilityChanged(bool available);
    void postActivated(const QString& postId);
    void draftActivated(const QString& channelId,
                        const QString& rootId,
                        const QString& draftKey);

private:
    class CollectionList;

    void bindSession(Backend* session);
    void buildUi();
    void rebuildSearchScopes(const QString& preferredTeamId);
    void configureSearchCompletions();
    void insertSearchToken(const QString& token);
    void startSearch();
    void refreshDrafts();
    void resetCollection();
    void loadNextPage();
    void appendPosts(const QVector<QJsonObject>& rawPosts);
    bool appendBufferedPage();
    bool hasMoreResults() const;
    QWidget* createRow(int index, QWidget* parent);
    int indexOfPost(const QString& postId) const;
    QString originLabel(const BackendPost& post) const;
    void removeSavedPost(const QString& postId);
    void removeSavedPostLocally(const QString& postId);
    void handleFlaggedPostChanged(const QString& postId, bool flagged);
    void unpinPost(const QString& postId, QAbstractButton* button);
    void updateStatus();

    QPointer<Account> _account;
    QPointer<Backend> session_;
    QObject* sessionConnections_ = nullptr;
    Mode mode;
    CollectionList* list = nullptr;
    QLabel* statusLabel = nullptr;
    InteractiveTextEdit* searchEdit = nullptr;
    QComboBox* scopeCombo = nullptr;
    QToolButton* searchAction = nullptr;
    BackendChannel* pinnedChannel = nullptr;

    QLabel* _titleLabel = nullptr;
    ThemeIconButton* _refreshButton = nullptr;

    std::vector<std::shared_ptr<BackendPost>> ownedPosts;
    std::vector<BackendPost*> posts;
    QSet<QString> postIds;
    QHash<QString, QString> draftKeyByPostId;
    QSet<QString> recoveredDraftPostIds;

    // A database-backed Mattermost search can ignore page/per_page and return
    // a large bounded snapshot. Keep that snapshot off-screen and reveal only
    // one normal collection page per explicit user scroll.
    QVector<QJsonObject> bufferedPosts;
    int bufferedOffset = 0;

    QString activeTerms;
    QString activeTeamId;
    quint64 generation = 0;
    int nextPage = 0;
    bool loading = false;
    bool serverHasMore = false;
    bool retryPage_ = false;

    static constexpr int PageSize = 10;
};

} // namespace Mattermost