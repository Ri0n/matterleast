// SPDX-License-Identifier: MIT
#pragma once
#include "backend/ChannelBookmarks.h"
#include <QWidget>
#include <QPointer>

class QDialog;
class QMenu;
class QToolButton;
namespace Mattermost {
class Account;
class ChannelHeaderTextLabel;
class BookmarkBar final : public QWidget {
    Q_OBJECT
public:
    BookmarkBar(Account& owner, ChannelHeaderTextLabel& header, QWidget* chat);
    void bind(Backend* session, const QString& channel);
    void installMenu(QMenu* menu);
protected:
    bool eventFilter(QObject*, QEvent*) override;
    void resizeEvent(QResizeEvent*) override;
private:
    void showPage();
    void rebuild();
    void arrange();
    void addActions(QMenu* menu, const QVariantMap& row, int index);
    void edit(const QVariantMap& row = {});
    void openFile(const QVariantMap& file);
    void saveFile(const QVariantMap& file);
    void report(const QString& message);
    Account& account_;
    ChannelHeaderTextLabel& header_;
    ChannelBookmarks model_;
    QList<QToolButton*> buttons_;
    QToolButton* more_;
    QToolButton* plus_;
    QVariantList rows_;
    QPoint press_;
    QPointer<QDialog> editor_;
};
}
