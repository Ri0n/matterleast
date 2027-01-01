// SPDX-License-Identifier: MIT
#pragma once

#include "BookmarkPage.h"
#include <QJsonObject>
#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QVariantList>

namespace Mattermost {
class Backend;

// One visible conversation. No transport or file reference crosses a session change.
class ChannelBookmarks final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* page READ page CONSTANT)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
public:
    explicit ChannelBookmarks(QObject* parent = nullptr);
    BookmarkPage* page() { return &page_; }
    void bind(Backend* session, const QString& channelId);
    bool active() const { return active_; }
    void setActive(bool value);
    bool available() const { return available_; }
    bool busy() const { return writing_; }
    QVariantList rows() const { return rows_; }
    static QVariantList parse(const QJsonArray& data, const QString& channelId);
    Q_INVOKABLE QString editorEmoji(const QString& name) const;
    Q_INVOKABLE void open(const QString& id);
    Q_INVOKABLE void save(const QString& id, const QString& title, const QString& url,
                          const QString& emoji, const QUrl& file);
    Q_INVOKABLE void remove(const QString& id);
    Q_INVOKABLE void move(const QString& id, int position);
signals:
    void changed();
    void activeChanged();
    void reset();
    void failed(const QString& reason);
    void saved();
    void linkRequested(const QUrl& url);
    void fileRequested(const QVariantMap& file);
private:
    friend class BookmarkPage;
    BookmarkPage page_;
    enum class Op { List, Create, Edit, Delete, Move, CreatePage, EditPage };
    void refresh();
    void request(Op operation, const QString& id = {}, const QJsonObject& data = {}, int position = -1);
    void finishError(const QString& error);
    QVariantMap find(const QString& id) const;
    QPointer<Backend> session_;
    QString channel_;
    QVariantList rows_;
    quint64 generation_ = 0;
    bool available_ = false;
    bool active_ = false;
    bool fetching_ = false;
    bool writing_ = false;
    bool dirty_ = false;
};
}
