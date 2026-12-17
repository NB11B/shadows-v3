#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include "theme.h"
#include "backend.h"

int main(int argc,char **argv) {
    QGuiApplication app(argc,argv);
    app.setApplicationName("shadows-v3");
    app.setOrganizationName("SHADOWS");
    app.setApplicationVersion("3.0.0-dev");
    app.setDesktopFileName("shadows-v3");
    QQuickStyle::setStyle("Material");
    const bool testing=app.arguments().contains("--smoke");
    Theme theme(testing ? "/nonexistent" : "");
    Backend backend;
    QQmlApplicationEngine engine;
    auto context=engine.rootContext();
    context->setContextProperty("engineApi",&backend);
    context->setContextProperty("paletteSource",&theme);
    context->setContextProperty("testing",testing);
    engine.load(QUrl("qrc:/Main.qml"));
    if(engine.rootObjects().isEmpty()) return 1;
    if(testing) {
        auto win=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QTimer::singleShot(60000,&app,[&]{app.exit(3);});
        auto timer=new QTimer(win);
        QObject::connect(timer,&QTimer::timeout,win,[win,&app]{
            int step=win->property("capture").toInt();
            if(step<1) return;
            if(!win->grabWindow().save(QString("screen%1.png").arg(step))) app.exit(4);
            win->setProperty("capture",0);
            if(step==5) app.exit(0);
        });
        timer->start(100);
    }
    return app.exec();
}
