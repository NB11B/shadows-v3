#include "backend.h"
#include <QJsonArray>
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

Backend::Backend(QObject *parent) : QObject(parent) {
    worker.setProgram("/usr/bin/python");
    worker.setArguments({"-B", QCoreApplication::applicationDirPath()+"/../backend/worker.py",
                         QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)});
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("PYTHONPATH");
    env.insert("PYTHONNOUSERSITE","1");
    env.insert("OPENBLAS_NUM_THREADS","1");
    worker.setProcessEnvironment(env);
    worker.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    connect(&worker,&QProcess::readyReadStandardOutput,this,[this] {
        buffer += worker.readAllStandardOutput();
        if (!buffer.contains('\n')) return;
        const auto doc = QJsonDocument::fromJson(buffer);
        buffer.clear();
        if (!doc.isObject()) complete({{"error","Invalid reply from engine"}});
        else complete(doc.object().toVariantMap());
    });
    connect(&worker,&QProcess::errorOccurred,this,[this](auto) {
        if (busy()) complete({{"error",worker.errorString()}});
    });
    connect(&worker,&QProcess::finished,this,[this] {
        if (busy()) complete({{"error","Engine stopped. Retry the request."}});
    });
}

Backend::~Backend() {
    if (worker.state()!=QProcess::NotRunning) {
        worker.closeWriteChannel();
        if (!worker.waitForFinished(500)) { worker.kill(); worker.waitForFinished(); }
    }
}
void Backend::complete(QVariantMap result) {
    auto op = operation;
    operation.clear();
    emit busyChanged();
    emit finished(op,result);
}
void Backend::request(QString op, QString arg) {
    if (busy()) return;
    operation=op;
    emit busyChanged();
    if (worker.state()==QProcess::NotRunning) worker.start();
    worker.write(QJsonDocument(QJsonObject{{"op",op},{"arg",arg}}).toJson(QJsonDocument::Compact)+"\n");
}
void Backend::cancel() {
    if (!busy()) return;
    operation.clear();
    worker.kill();
    worker.waitForFinished(1000);
    buffer.clear();
    emit busyChanged();
    emit finished("cancel",{{"error","Cancelled"}});
}
QVariantList Backend::operators() const {
    QFile f(":/Map.json");
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(f.readAll()).object()["operators"].toArray().toVariantList();
}
void Backend::saveDraft(QString text) { QSettings().setValue("draft",text); }
QString Backend::draft() const { return QSettings().value("draft","1/5 + (1/2 × 1)").toString(); }
