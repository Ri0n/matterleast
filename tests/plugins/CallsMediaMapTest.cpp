// SPDX-License-Identifier: LGPL-3.0-or-later
#include <QtTest>

#include "sources/calls/CallsMediaMap.h"

class CallsMediaMapTest final : public QObject
{
    Q_OBJECT
private slots:
    void decodesVideoMap()
    {
        // MessageTypeMediaMap=9, map with one VP8 video sender and one
        // audio sender. The Go MessagePack encoder can use the uint8 marker.
        const QByteArray fixture = QByteArray::fromHex(
            "cc0982"
            "a13182a474797065a5766964656fa973656e6465725f6964a973657373696f6e2d31"
            "a13282a474797065a5766f696365a973656e6465725f6964a973657373696f6e2d32");
        const auto mapping = decodeRtcdVideoMediaMap(fixture);
        QCOMPARE(mapping.size(), 1);
        QCOMPARE(mapping.value(QStringLiteral("1")), QStringLiteral("session-1"));
        QVERIFY(mapping.value(QStringLiteral("2")).isEmpty());
        QByteArray fixInt = fixture.mid(1);
        QVERIFY(fixInt.startsWith(char(9)));
        QCOMPARE(decodeRtcdVideoMediaMap(fixInt), mapping);
    }

    void decodesForwardedSdp()
    {
        // Shape of Pion/RTCD forwarded tracks: stream ID is the sender's
        // session; the track ID also contains that session and random suffix.
        const QString sdp = QStringLiteral(
            "v=0\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "a=mid:0\r\na=msid:alice voice_alice_12345678\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:1\r\na=recvonly\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:2\r\na=sendonly\r\na=msid:bob video_bob_abcdefgh\r\n"
            "a=ssrc:123 msid:bob video_bob_abcdefgh\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:3\r\na=sendonly\r\na=ssrc:456 msid:charlie video_charlie_12345678\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:4\r\na=msid:bob screen_bob_abcdefgh\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:5\r\na=msid:bob video_alice_abcdefgh\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:6\r\na=inactive\r\na=msid:bob video_bob_abcdefgh\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:7\r\na=msid:bob video_bob_abcdefgh\r\n"
            "a=ssrc:789 msid:alice video_alice_abcdefgh\r\n");
        const auto tracks = decodeRtcdVideoSdpTracks(sdp);
        QCOMPARE(tracks.camera.size(), 2);
        QCOMPARE(tracks.camera.value(QStringLiteral("2")), QStringLiteral("bob"));
        QCOMPARE(tracks.camera.value(QStringLiteral("3")), QStringLiteral("charlie"));
        QCOMPARE(tracks.screen.size(), 1);
        QCOMPARE(tracks.screen.value(QStringLiteral("4")), QStringLiteral("bob"));
        QVERIFY(!tracks.camera.contains(QStringLiteral("4")));
    }

    void rejectsAmbiguousScreenIdentity()
    {
        const auto tracks = decodeRtcdVideoSdpTracks(QStringLiteral(
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:0\r\na=sendonly\r\na=msid:session-a screen_session-a_12345678\r\n"
            "a=ssrc:123 msid:session-a video_session-a_12345678\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:1\r\na=sendonly\r\na=msid:session-a screen_session-b_12345678\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
            "a=mid:2\r\na=inactive\r\na=msid:session-a screen_session-a_12345678\r\n"));
        QVERIFY(tracks.camera.isEmpty());
        QVERIFY(tracks.screen.isEmpty());
    }

    void rejectsMalformedFrames()
    {
        QVERIFY(decodeRtcdVideoMediaMap({}).isEmpty());
        QVERIFY(decodeRtcdVideoMediaMap(QByteArray::fromHex("cc09")).isEmpty());
        QVERIFY(decodeRtcdVideoMediaMap(QByteArray::fromHex("cc0981a131")).isEmpty());
        QVERIFY(decodeRtcdVideoMediaMap(QByteArray(65537, 'a')).isEmpty());
    }
};

QTEST_APPLESS_MAIN(CallsMediaMapTest)
#include "CallsMediaMapTest.moc"
