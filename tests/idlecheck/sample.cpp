#include "WaylandIdleSource.h"
#include <QCoreApplication>
#include <QTimer>
#include <cstdio>
int main(int argc, char**argv){
 QCoreApplication app(argc,argv);
 auto provider=Mattermost::makeWaylandIdleProvider();
 QTimer t; t.setTimerType(Qt::PreciseTimer); int i=0;
 auto sample=[&]{printf("%d %lld\n",i++,(long long)provider());fflush(stdout);if(i>=16)app.quit();};
 QObject::connect(&t,&QTimer::timeout,sample);sample(); t.start(1000);return app.exec();
}
