#pragma once
#include <QObject>
#include <QProcess>
#include <QVariant>

class Backend final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasGraph READ hasGraph CONSTANT)
    Q_PROPERTY(bool gpuTest READ gpuTest CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QVariantList operators READ operators CONSTANT)
public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;
    bool hasGraph() const { return qEnvironmentVariableIsSet("SHADOWS_GRAPH"); }
    bool gpuTest() const { return qEnvironmentVariableIsSet("SHADOWS_TEST_GPU"); }
    bool busy() const { return !operation.isEmpty(); }
    QVariantList operators() const;
    Q_INVOKABLE void request(QString op, QString arg);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void saveDraft(QString text);
    Q_INVOKABLE QString draft() const;
signals:
    void busyChanged();
    void finished(QString op, QVariantMap result);
private:
    void complete(QVariantMap result);
    QProcess worker;
    QString operation;
    QByteArray buffer;
};
