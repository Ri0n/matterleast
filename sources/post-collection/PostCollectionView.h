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
#include "backend/PostCollectionPager.h"

class QComboBox;
class QLabel;

namespace Mattermost {

class Account;
class Backend;
class BackendChannel;
class BackendPost;
class InteractiveTextEdit;
class ThemeIconButton;
class PostListWidget;

/**
 * Virtualized post collection used by Saved, Drafts, Recent Mentions, Search,
 * and an in-channel Pinned view.
 *
 * Saved/Recent Mentions/Search entries own endpoint snapshots, Drafts owns
 * local synthetic snapshots, and all modes keep their original channel/thread
 * identity without becoming a fake BackendChannel timeline. Pinned mode shares
 * the channel's pinned-post snapshots; LongListWidget only virtualizes the
 * collection presentation in all modes.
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

    PostListWidget* vimList() const;
    void openVimHints(bool newTab);
    void stepRow(int direction);
    void activateSaved();
    void activateDrafts();
    static void showScheduled(Account& account, QWidget* parent, const QString& channel = {}, const QString& root = {});
    void activateRecentMentions();
    void activateSearch(const QString& preferredTeamId = QString(),
                        const QString& presetTerms = QString(), bool submit = false,
                        bool exactScope = false);
    void activatePinned(BackendChannel& channel);
    void clearPinned() { if (mode == Mode::Pinned && !posts.empty()) resetCollection(); }

signals:
    void postActivated(const QString& postId);
    void draftActivated(const QString& channelId,
                        const QString& rootId,
                        const QString& draftKey, bool newTab);

private:
    friend class VimNavigation;
    class CollectionList;

    void bindSession(Backend* session);
    void buildUi();
    void rebuildSearchScopes(const QString& preferredTeamId);
    void configureSearchCompletions();
    void insertSearchToken(const QString& token);
    void startSearch();
    void updateSearchFavorite();
    void refreshDrafts();
    void resetCollection();
    void loadNextPage();
    void appendPosts(const QVector<QJsonObject>& rawPosts);
    bool hasMoreResults() const;
    QWidget* createRow(int index, QWidget* parent);
    int indexOfPost(const QString& postId) const;
    QString originLabel(const BackendPost& post) const;
    void removeSavedPostLocally(const QString& postId);
    void handleFlaggedPostChanged(const QString& postId, bool flagged);
    void updateStatus();

    QPointer<Account> _account;
    QPointer<Backend> session_;
    QObject* sessionConnections_ = nullptr;
    Mode mode;
    CollectionList* list = nullptr;
    QLabel* statusLabel = nullptr;
    InteractiveTextEdit* searchEdit = nullptr;
    QComboBox* scopeCombo = nullptr;
    ThemeIconButton* searchAction = nullptr;
    ThemeIconButton* favoriteSearchAction = nullptr;

    QLabel* _titleLabel = nullptr;
    ThemeIconButton* _refreshButton = nullptr;

    std::vector<std::shared_ptr<BackendPost>> posts;
    QSet<QString> postIds;
    QHash<QString, QString> draftKeyByPostId;
    QSet<QString> recoveredDraftPostIds;

    PostCollectionPager _pager;
    QString activeTerms;
    QString activeTeamId;
};

} // namespace Mattermost