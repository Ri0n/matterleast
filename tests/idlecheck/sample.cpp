// SPDX-License-Identifier: MIT
#include "WaylandIdleSource.h"
#include "../../sources/backend/PresenceActivityPolicy.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>
#include <cstdio>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    auto provider = Mattermost::makeWaylandIdleProvider();
    Mattermost::PresenceActivityPolicy policy;
    QElapsedTimer clock;
    clock.start();
    QTimer timer;
    timer.setTimerType(Qt::PreciseTimer);
    int i = 0;
    auto sample = [&] {
        if (i == 96)
            provider = Mattermost::makeWaylandIdleProvider();
        const auto idle = provider();
        const bool heartbeat = policy.shouldSendActive(clock.elapsed(), idle, true);
        printf("%d %lld %d\n", i++, static_cast<long long>(idle), int(heartbeat));
        fflush(stdout);
        if (i >= 102)
            app.quit();
    };
    QObject::connect(&timer, &QTimer::timeout, sample);
    sample();
    timer.start(1000);
    return app.exec();
}
