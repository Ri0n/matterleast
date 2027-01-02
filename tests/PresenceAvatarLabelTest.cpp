#include <QtTest>

#include <QImage>
#include <QPainter>
#include <QSignalSpy>

#include "ui/BusyIndicator.h"
#include "ui/AvatarUtils.h"
#include "ui/PresenceAvatarLabel.h"

using namespace Mattermost;

namespace Mattermost::BusyIndicator {

struct AnimationTestAccess {
    static QTimer& timer() { return Animation::instance().timer_; }
};

} // namespace Mattermost::BusyIndicator

namespace {

QImage renderLabel(PresenceAvatarLabel& label)
{
    QImage image(label.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    label.render(&painter);
    return image;
}

} // namespace

class PresenceAvatarLabelTest : public QObject
{
    Q_OBJECT

private slots:
    void sharedBusyAnimationRunsOnlyWhileRequested()
    {
        auto& animation = BusyIndicator::Animation::instance();
        auto& timer = BusyIndicator::AnimationTestAccess::timer();
        QVERIFY(!timer.isActive());
        QWidget host;
        BusyIndicatorWidget first(&host), second(&host);
        host.show();
        QVERIFY(!first.isVisible() && !second.isVisible());
        first.setAnimating(true);
        QVERIFY(first.isVisible());
        QVERIFY(timer.isActive());
        QTRY_VERIFY_WITH_TIMEOUT(animation.phase() != 0, 1500);

        second.setAnimating(true);
        const int phase = animation.phase();
        first.setAnimating(false);
        QVERIFY(!first.isVisible() && second.isVisible());
        QVERIFY(timer.isActive());
        QCOMPARE(animation.phase(), phase);
        QTRY_VERIFY_WITH_TIMEOUT(animation.phase() != phase, 1500);

        second.setAnimating(false);
        QVERIFY(!second.isVisible());
        QVERIFY(!timer.isActive());
        QCOMPARE(animation.phase(), 0);

        {
            BusyIndicatorWidget temporary(&host);
            temporary.setAnimating(true);
            QVERIFY(timer.isActive());
        }
        QVERIFY(!timer.isActive());
    }

    void compactProfileBadge()
    {
        PresenceAvatarLabel label;
        label.setObjectName(QStringLiteral("usericon_label"));
        label.setFixedSize(32, 32);
        QPixmap avatar(32, 32);
        avatar.fill(Qt::gray);
        label.setPixmap(avatar);
        label.setStatus(QStringLiteral("online"));
        const auto expected = AvatarUtils::withStatus(avatar, 32, QStringLiteral("online"), 10,
                                                     qApp->palette().color(QPalette::Window));
        const auto rendered = renderLabel(label);
        QCOMPARE(rendered.pixelColor(22, 26), expected.toImage().pixelColor(22, 26));
    }

    void connectionIndicatorIsVisibleBeforeAvatarLoads()
    {
        PresenceAvatarLabel label;
        label.setFixedSize(48, 48);
        label.show();
        QCoreApplication::processEvents();
        const QRect center(12, 12, 24, 24);
        const auto empty = renderLabel(label).copy(center);
        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::Connecting);
        QVERIFY(renderLabel(label).copy(center) != empty);
        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::None);
        QCOMPARE(renderLabel(label).copy(center), empty);
    }

    void connectionIndicatorAnimatesAndRestoresPresence()
    {
        PresenceAvatarLabel label;
        label.setFixedSize(48, 48);
        QPixmap avatar(48, 48);
        avatar.fill(QColor(QStringLiteral("#607D8B")));
        label.setPixmap(avatar);
        label.setStatus(QStringLiteral("online"));
        label.show();
        QCoreApplication::processEvents();

        const QImage presence = renderLabel(label);
        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::Connecting);
        const QImage firstFrame = renderLabel(label);
        QVERIFY(firstFrame != presence);

        // At a 12 px badge two adjacent 30-degree phases can rasterize to the
        // same pixels on some Qt/platform combinations. Wait until any later
        // animation phase is visibly different instead of assuming the very
        // next timer tick must differ bit-for-bit.
        QTRY_VERIFY_WITH_TIMEOUT(renderLabel(label) != firstFrame, 1000);

        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::None);
        QCOMPARE(renderLabel(label), presence);
    }

    void clickingReconnectReversesOnlyItsSpinner()
    {
        using State = PresenceAvatarLabel::ConnectionIndicatorState;
        PresenceAvatarLabel label, other;
        QPixmap avatar(144, 144);
        avatar.fill(Qt::gray);
        for (auto* view : {&label, &other}) {
            view->setFixedSize(avatar.size());
            view->setPixmap(avatar);
            view->setConnectionIndicatorState(State::Connecting);
            view->show();
        }
        QCoreApplication::processEvents();
        QSignalSpy reconnectSpy(&label, &PresenceAvatarLabel::reconnectRequested);
        // Test real ticks above. Here deliver exactly one timeout at a time,
        // even if rendering or a mouse event takes longer than a full frame.
        auto& timer = BusyIndicator::AnimationTestAccess::timer();
        QVERIFY(timer.isActive());
        timer.stop();
        const auto tick = [&] {
            return QMetaObject::invokeMethod(&timer, "timeout", Qt::DirectConnection);
        };
        const QImage initial = renderLabel(other);
        QCOMPARE(renderLabel(label), initial);
        QVERIFY(tick());
        const QImage next = renderLabel(other);
        QVERIFY(next != initial);
        QVERIFY(tick());
        const QImage forward = renderLabel(other);
        const auto retry = [&] {
            QTest::mouseClick(&label, Qt::LeftButton, Qt::NoModifier, QPoint(125, 125), 0);
        };
        retry();
        QCOMPARE(reconnectSpy.count(), 1);
        QCOMPARE(renderLabel(label), next);
        QCOMPARE(renderLabel(other), forward);

        label.setConnectionIndicatorState(State::WaitingForReconnect);
        QVERIFY(tick());
        QCOMPARE(renderLabel(label), initial);
        QVERIFY(renderLabel(other) != initial);
        retry();
        QCOMPARE(reconnectSpy.count(), 2);
        QCOMPARE(renderLabel(label), next);

        retry();
        QCOMPARE(reconnectSpy.count(), 3);
        QCOMPARE(renderLabel(label), initial);
        label.setConnectionIndicatorState(State::None);
        label.setConnectionIndicatorState(State::Connecting);
        QCOMPARE(renderLabel(label), renderLabel(other));
        QVERIFY(tick());
        QCOMPARE(renderLabel(label), renderLabel(other));
    }

    void reconnectRequestComesFromConnectionBadge()
    {
        PresenceAvatarLabel label;
        label.setFixedSize(48, 48);
        QPixmap avatar(48, 48);
        avatar.fill(Qt::gray);
        label.setPixmap(avatar);
        label.show();
        QCoreApplication::processEvents();

        QSignalSpy reconnectSpy(&label, &PresenceAvatarLabel::reconnectRequested);
        QSignalSpy avatarClickSpy(&label, &ClickableLabel::clicked);

        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::Connecting);
        QTest::mouseClick(&label, Qt::LeftButton, Qt::NoModifier, QPoint(42, 42));
        QCOMPARE(reconnectSpy.count(), 1);
        QCOMPARE(avatarClickSpy.count(), 0);

        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::WaitingForReconnect);
        QTest::mouseClick(&label, Qt::LeftButton, Qt::NoModifier, QPoint(42, 42));
        QCOMPARE(reconnectSpy.count(), 2);
        QCOMPARE(avatarClickSpy.count(), 0);

        QTest::mouseClick(&label, Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
        QCOMPARE(reconnectSpy.count(), 2);
        QCOMPARE(avatarClickSpy.count(), 1);
    }
};

QTEST_MAIN(PresenceAvatarLabelTest)
#include "PresenceAvatarLabelTest.moc"
