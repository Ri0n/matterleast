#include <QtTest>

#include <QImage>
#include <QPainter>
#include <QSignalSpy>

#include "ui/BusyIndicator.h"
#include "ui/AvatarUtils.h"
#include "ui/PresenceAvatarLabel.h"

using namespace Mattermost;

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
        QWidget host;
        BusyIndicatorWidget first(&host), second(&host);
        host.show();
        QVERIFY(!first.isVisible() && !second.isVisible());
        first.setAnimating(true);
        QVERIFY(first.isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(animation.phase() != 0, 1500);

        second.setAnimating(true);
        const int phase = animation.phase();
        first.setAnimating(false);
        QVERIFY(!first.isVisible() && second.isVisible());
        QCOMPARE(animation.phase(), phase);
        QTRY_VERIFY_WITH_TIMEOUT(animation.phase() != phase, 1500);

        second.setAnimating(false);
        QVERIFY(!second.isVisible());
        QCOMPARE(animation.phase(), 0);
        QTest::qWait(2 * BusyIndicator::AnimationIntervalMs);
        QCOMPARE(animation.phase(), 0);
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
        label.setConnectionIndicatorState(
            PresenceAvatarLabel::ConnectionIndicatorState::Connecting);
        label.show();
        QCoreApplication::processEvents();

        const QImage image = renderLabel(label);
        bool hasPaintedPixel = false;
        for (int y = 12; y < 36 && !hasPaintedPixel; ++y) {
            for (int x = 12; x < 36; ++x) {
                if (image.pixelColor(x, y).alpha() != 0) {
                    hasPaintedPixel = true;
                    break;
                }
            }
        }
        QVERIFY(hasPaintedPixel);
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
        const auto& clock = BusyIndicator::Animation::instance();
        const auto phase = [start = clock.phase()](int step) {
            return (start + step) % BusyIndicator::AnimationSteps;
        };

        // Capture normal frames at known phases instead of guessing the timer delay.
        const QImage initial = renderLabel(other);
        QCOMPARE(renderLabel(label), initial);
        QTRY_COMPARE_WITH_TIMEOUT(clock.phase(), phase(1), 2500);
        const QImage next = renderLabel(other);
        QVERIFY(next != initial);
        QTRY_COMPARE_WITH_TIMEOUT(clock.phase(), phase(2), 2500);
        const QImage forward = renderLabel(other);
        const auto retry = [&] {
            QTest::mouseClick(&label, Qt::LeftButton, Qt::NoModifier, QPoint(125, 125), 0);
        };
        retry();
        QCOMPARE(reconnectSpy.count(), 1);
        QCOMPARE(renderLabel(label), next);
        QCOMPARE(renderLabel(other), forward);

        label.setConnectionIndicatorState(State::WaitingForReconnect);
        QTRY_COMPARE_WITH_TIMEOUT(clock.phase(), phase(3), 2500);
        QCOMPARE(renderLabel(label), initial);
        QVERIFY(renderLabel(other) != initial);
        retry();
        QCOMPARE(reconnectSpy.count(), 2);
        QCOMPARE(renderLabel(label), next);

        retry();
        label.setConnectionIndicatorState(State::None);
        label.setConnectionIndicatorState(State::Connecting);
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
