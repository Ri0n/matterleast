#include <QtTest>

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QTimer>
#include <QMouseEvent>
#include <QScrollBar>
#include <QWheelEvent>

#include "channel-tree/ChannelTree.h"

namespace Mattermost {

class ChannelTreeDragScrollTest : public QObject
{
    Q_OBJECT
private slots:
    void categoryLabelTogglesWithOneClick()
    {
        QWidget window;
        ChannelTree tree(&window);
        QLineEdit editor(&window);
        editor.move(0, 210);
        auto* other = tree.appendNode();
        other->setText(QStringLiteral("Channel B"));
        tree.resize(320, 200);
        auto* category = tree.appendNode();
        category->setData(ChannelTree::ItemKindRole, int(ChannelTree::CategoryItemKind));
        category->setText(QStringLiteral("Group A"));
        category->appendChild()->setText(QStringLiteral("Channel A"));
        window.show();
        window.activateWindow();
        tree.setCurrentItem(other);
        editor.setFocus();
        QTRY_VERIFY(editor.hasFocus());
        QSignalSpy changes(tree.selectionModel(), &QItemSelectionModel::currentChanged);
        tree.setNodeExpanded(category, true);
        QCoreApplication::processEvents();
        const auto click = [&] {
            QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree.visualItemRect(category).center());
            QVERIFY(editor.hasFocus());
            QCOMPARE(tree.currentItem(), other);
            QVERIFY(tree.isNodeSelected(other));
            QVERIFY(changes.isEmpty());
        };
        click();
        QVERIFY(!tree.isNodeExpanded(category));
        click();
        QVERIFY(tree.isNodeExpanded(category));
    }

    void categoryClickJitterDoesNotStartReorder()
    {
        ChannelTree tree;
        tree.resize(400, 240);
        auto* category = tree.appendNode();
        category->setData(ChannelTree::ItemKindRole, int(ChannelTree::CategoryItemKind));
        category->setText(QStringLiteral("Group A"));
        category->appendChild()->setText(QStringLiteral("Channel A"));
        auto* other = tree.appendNode();
        other->setData(ChannelTree::ItemKindRole, int(ChannelTree::CategoryItemKind));
        other->setText(QStringLiteral("Group B"));
        other->appendChild()->setText(QStringLiteral("Channel B"));
        tree.show();
        tree.setNodeExpanded(category, true);
        QCoreApplication::processEvents();

        const int distance = qMax(12, 2 * QApplication::startDragDistance());
        const auto move = [&](const QPoint& pos) {
            QMouseEvent event(QEvent::MouseMove, QPointF(pos), QPointF(pos),
                              QPointF(tree.viewport()->mapToGlobal(pos)),
                              Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(tree.viewport(), &event);
        };
        const auto clickWithJitter = [&](bool expanded) {
            const QPoint origin = tree.visualItemRect(category).center();
            const QPoint jitter = origin + QPoint(2, 2);
            const QPoint sideways = origin + QPoint(distance + 1, 2);
            QTest::mousePress(tree.viewport(), Qt::LeftButton, Qt::NoModifier, origin);
            move(jitter);
            QVERIFY(!tree.sidebarDragActive);
            move(sideways);
            move(sideways + QPoint(1, 0));
            QVERIFY(!tree.sidebarDragActive);
            QTest::mouseRelease(tree.viewport(), Qt::LeftButton, Qt::NoModifier, jitter);
            QCOMPARE(tree.isNodeExpanded(category), expanded);
        };
        clickWithJitter(false);
        clickWithJitter(true);

        const QPoint origin = tree.visualItemRect(category).center();
        QTest::mousePress(tree.viewport(), Qt::LeftButton, Qt::NoModifier, origin);
        move(origin + QPoint(0, distance - 1));
        QVERIFY(!tree.sidebarDragActive);
        move(origin + QPoint(0, distance + 1));
        move(origin + QPoint(0, distance + 2));
        QVERIFY(tree.sidebarDragActive);
        tree.finishInternalDrag(origin, false);
        QVERIFY(!tree.sidebarDragActive);
        QVERIFY(tree.isNodeExpanded(category));
    }

    void edgeScrollMovesTheRealSidebarViewportAndContentProbe()
    {
        ChannelTree tree;
        tree.resize(280, 180);
        tree.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        for (int i = 0; i < 90; ++i) {
            auto* item = tree.appendNode();
            item->setText(QString::number(i));
        }
        tree.show();
        QCoreApplication::processEvents();

        QScrollBar* scroll = tree.verticalScrollBar();
        QVERIFY(scroll);
        QVERIFY(scroll->maximum() > 50);
        tree.sidebarDragActive = true;
        const int startOffset = tree.verticalOffset();
        tree.scrollDuringDrag(50, QPoint(80, tree.viewport()->height() - 1));
        QVERIFY(scroll->value() > 0);
        QCOMPARE(tree.dragViewportScrollPixels,
                 tree.verticalOffset() - startOffset);

        tree.scrollDuringDrag(-12, QPoint(80, 0));
        QCOMPARE(tree.dragViewportScrollPixels,
                 tree.verticalOffset() - startOffset);
        tree.sidebarDragActive = false;
    }

    void dropKeepsTheScrolledViewportInsteadOfReturningToSource()
    {
        ChannelTree tree;
        tree.resize(300, 180);
        tree.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

        auto* team = tree.appendNode();
        team->setData(ChannelTree::ItemKindRole,
                      int(ChannelTree::TeamItemKind));
        team->setText(QStringLiteral("Team"));
        tree.setNodeExpanded(team, true);

        SidebarTreeNode* source = nullptr;
        for (int i = 0; i < 45; ++i) {
            auto* category = team->appendChild();
            category->setText(QStringLiteral("Group %1").arg(i));
            category->setData(ChannelTree::ItemKindRole,
                              int(ChannelTree::CategoryItemKind));
            category->setData(ChannelTree::ItemIdRole,
                              QStringLiteral("cat%1").arg(i));
            tree.setNodeExpanded(category, true);

            auto* channel = category->appendChild();
            channel->setText(QStringLiteral("Contact %1").arg(i));
            channel->setData(ChannelTree::ItemKindRole,
                             int(ChannelTree::ChannelItemKind));
            channel->setData(ChannelTree::ItemIdRole,
                             QStringLiteral("contact%1").arg(i));
            if (i == 1) source = category;
        }
        QVERIFY(source);
        tree.show();
        QCoreApplication::processEvents();
        tree.categoryPress = tree.indexFromItem(source);
        tree.scrollToItem(source);
        QCoreApplication::processEvents();

        tree.startDrag(Qt::MoveAction);
        QVERIFY(tree.sidebarDragActive);
        auto* scroll = tree.verticalScrollBar();
        QVERIFY(scroll);
        QVERIFY(scroll->maximum() > 200);

        // Move multiple screens away while dragging a whole category.
        // Re-exposing its selected rows must not snap back to the source.
        tree.scrollDuringDrag(280, QPoint(70, 120));
        const int destination = scroll->value();
        QVERIFY(destination > 100);
        tree.finishInternalDrag(QPoint(75, 110), true);
        QCOMPARE(scroll->value(), destination);
        QCoreApplication::processEvents();
        QCOMPARE(scroll->value(), destination);
    }

    void wheelEventsAreInterceptedOnlyDuringDrag()
    {
        ChannelTree tree;
        tree.resize(280, 180);
        tree.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        for (int i = 0; i < 70; ++i) {
            auto* item = tree.appendNode();
            item->setText(QString::number(i));
        }
        tree.show();
        QCoreApplication::processEvents();

        // Use the actual internal drag lifecycle rather than artificially
        // setting the active flag: QDrag::exec would swallow this wheel input.
        SidebarTreeNode* source = tree.topLevelItem(2);
        QVERIFY(source);
        source->setData(ChannelTree::ItemKindRole,
                        int(ChannelTree::ChannelItemKind));
        tree.setCurrentItem(source);
        tree.startDrag(Qt::MoveAction);
        QVERIFY(tree.sidebarDragActive);
        QVERIFY(tree.dragScrollTimer);
        QVERIFY(tree.dragScrollTimer->isActive());
        QVERIFY(tree.window()->findChild<QLabel*>("reorderPreview"));

        auto* scroll = tree.verticalScrollBar();
        QVERIFY(scroll);
        QVERIFY(scroll->maximum() > 30);
        const QPoint local(80, tree.viewport()->height() / 2);
        const QPoint global = tree.viewport()->mapToGlobal(local);
        QWheelEvent wheel(QPointF(local), QPointF(global), QPoint(),
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::ScrollUpdate, false);
        const int before = scroll->value();
        QCoreApplication::sendEvent(tree.viewport(), &wheel);
        QVERIFY(wheel.isAccepted());
        QVERIFY(scroll->value() > before);
        QVERIFY(tree.dragViewportScrollPixels > 0);

        // Crossing the top of the viewport does not hand off to native DnD
        // or turn the drag into an invalid target/cursor.
        tree.updateInternalDragPointer(QPoint(local.x(), -30));
        QVERIFY(tree.sidebarDragActive);
        const int afterWheel = scroll->value();
        tree.scrollDuringDrag(-2, QPoint(local.x(), -30));
        QVERIFY(scroll->value() < afterWheel);

        // A real mouse release outside the viewport cancels the internal
        // drag and must clear preview, timer and application event filter.
        const QPoint outside(-40, -40);
        QMouseEvent release(QEvent::MouseButtonRelease,
                            QPointF(outside), QPointF(outside),
                            QPointF(tree.viewport()->mapToGlobal(outside)),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(tree.viewport(), &release);
        QVERIFY(release.isAccepted());
        QVERIFY(!tree.sidebarDragActive);
        QVERIFY(!tree.dragScrollTimer);
        QVERIFY(!tree.window()->findChild<QLabel*>("reorderPreview"));
    }
};

} // namespace Mattermost

QTEST_MAIN(Mattermost::ChannelTreeDragScrollTest)
#include "ChannelTreeDragScrollTest.moc"
