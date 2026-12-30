// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <QtTest>
#include <QApplication>
#include <QMouseEvent>
#include <QStyleOptionViewItem>
#include <QCryptographicHash>
#include <QPainter>
#include <QScopeGuard>
#include <algorithm>

#include "AccountTestSession.h"
#include "Settings.h"
#include "backend/types/BackendChannel.h"
#include "channel-tree/ChannelTree.h"
#include "options/MLOptions.h"

namespace Mattermost {

// Keep this fixture usable on the revision before Channels had thread rows.
// Compare the same build type, platform, style and fonts on both revisions.
// For a reference run copy this header into the base tests directory, include
// it from SidebarRightClickTest.cpp and add the following private slot body.
// SidebarThreadFixture fixture; fixture.seed(1000); fixture.checkHidden("baseline");
struct SidebarThreadFixture
{
    SingleAccountTestSession session{QStringLiteral("account-a")};
    ChannelTree tree;
    SidebarTreeNode* category = nullptr;
    const quint64 now = QDateTime::currentMSecsSinceEpoch();

    void seed(int channels)
    {
        auto& account = session.account;
        account.storage()->addUser(QJsonObject{{"id", "user-a"}, {"username", "user-a"}}, true);
        QVERIFY(tree.registerAccount(account));
        tree.resize(300, 440);
        tree.setAnimated(false);
        category = tree.appendNode();
        category->setData(SidebarItem::KindRole, SidebarItem::Category);
        QVector<ThreadFollowService::ThreadSummary> subscriptions;
        for (int i = 0; i < channels; ++i) {
            const auto id = QString("group-%1").arg(i);
            QVERIFY(account.storage()->addGroupChannel(QJsonObject{
                {"id", id}, {"type", "G"}, {"display_name", id}}));
            auto* parent = category->appendChild();
            parent->setText(QStringLiteral("Group %1").arg(i));
            parent->setData(SidebarItem::KindRole, SidebarItem::Channel);
            parent->setData(SidebarItem::AccountIdRole, account.id());
            parent->setData(SidebarItem::IdRole, id);
            parent->setData(SidebarItem::ChannelTypeRole, int(BackendChannel::groupChannel));
            parent->setData(SidebarItem::UnreadRole, i % 3 == 1);
            parent->setData(SidebarItem::MutedRole, i % 3 == 2);
            for (int j = i; j < 5000; j += channels) {
                ThreadFollowService::ThreadSummary row;
                row.id = QString("root-%1").arg(j);
                row.channelId = id;
                row.lastReplyAt = now - j;
                subscriptions.append(row);
                account.following().markPostUnread(id, row.id, "reply", row.lastReplyAt);
            }
        }
        ThreadFollowService::instance(session.backend).acceptFollowingSnapshot(subscriptions);
        tree.setNodeExpanded(category, true);
        tree.show();
    }

    void checkHidden(const char* phase)
    {
        auto& model = session.account.following();
        QCOMPARE(category->childCount(), 1000);
        QCOMPARE(model.entries().size(), 5000);
        QSignalSpy inserted(tree.model(), &QAbstractItemModel::rowsInserted);
        QSignalSpy removed(tree.model(), &QAbstractItemModel::rowsRemoved);
        auto* compact = MLOptions::instance()->optionObject<bool>(SIDEBAR_COMPACT, true);
        const auto saved = compact->value();
        const auto restore = qScopeGuard([&] { compact->setValue(saved); });
        tree.projectSelection(category->childNode(0));
        tree.scrollToTop();
        for (bool dense : {true, false}) {
            compact->setValue(dense);
            QCoreApplication::processEvents();
            tree.doItemsLayout();
            QVector<QRect> rects;
            for (int i = 0; i < 4; ++i) {
                const auto row = tree.visualItemRect(category->childNode(i));
                QVERIFY(row.isValid());
                if (i) QCOMPARE(row.top(), rects.last().bottom() + 1);
                rects.append(row);
            }
            // Paint the real rows at their actual coordinates with deterministic
            // selection and pointer state, independent of desktop focus changes.
            QImage pixels(tree.viewport()->size(), QImage::Format_ARGB32_Premultiplied);
            const auto paint = [&] {
                pixels.fill(Qt::transparent);
                QPainter painter(&pixels);
                QStyleOptionViewItem option;
                option.initFrom(&tree);
                option.widget = &tree;
                for (int i = 0; i < rects.size(); ++i) {
                    option.state = QStyle::State_Enabled;
                    if (!i) option.state |= QStyle::State_Selected;
                    option.rect = rects.at(i);
                    tree.itemDelegate()->paint(&painter, option, tree.indexFromItem(category->childNode(i)));
                }
            };
            const auto us = medianMicros([&] { for (int i = 0; i < 10; ++i) paint(); });
            const auto data = QByteArray::fromRawData(reinterpret_cast<const char*>(pixels.constBits()),
                                                       int(pixels.sizeInBytes()));
            qInfo() << phase << "compact" << dense << "40 row paints (us)" << us << rects
                    << QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
            if (images[dense].isNull()) {
                bounds[dense] = rects;
                images[dense] = pixels;
            } else {
                QCOMPARE(rects, bounds[dense]);
                QCOMPARE(pixels, images[dense]);
            }
        }
        const auto hover = medianMicros([&] {
            for (int i = 0; i < 1000; ++i) {
                const auto pos = bounds[false].at(i % 4).center();
                QMouseEvent move(QEvent::MouseMove, QPointF(pos), QPointF(tree.viewport()->mapToGlobal(pos)),
                                 Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(tree.viewport(), &move);
            }
        });
        const auto updates = medianMicros([&] {
            for (int i = 0; i < 5000; i += 17)
                model.markPostUnread(QString("group-%1").arg(i % 1000), QString("root-%1").arg(i), "next", now);
            QCoreApplication::processEvents();
        });
        qInfo() << phase << "1000 pointer moves (us)" << hover << "295 thread updates (us)" << updates;
        QCOMPARE(inserted.size(), 0);
        QCOMPARE(removed.size(), 0);
        for (int i = 0; i < category->childCount(); ++i)
            QCOMPARE(category->childNode(i)->childCount(), 0);
    }

private:
    QImage images[2];
    QVector<QRect> bounds[2];

    template<typename Work>
    static qint64 medianMicros(Work work)
    {
        work();
        QVector<qint64> samples;
        QElapsedTimer timer;
        for (int round = 0; round < 7; ++round) {
            timer.start();
            work();
            samples.append(timer.nsecsElapsed());
        }
        std::sort(samples.begin(), samples.end());
        return samples.at(3) / 1000;
    }
};

} // namespace Mattermost
