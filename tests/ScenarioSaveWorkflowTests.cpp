#include "ui/ScenarioEditor.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>

namespace {

constexpr qint64 AssetBytes = 48LL * 1024 * 1024;

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray Read(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QString WriteLargeAsset(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return {};
    QByteArray block(64 * 1024, 'x');
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (qint64 offset = 0; offset < AssetBytes; offset += block.size()) {
        block[0] = static_cast<char>((offset / block.size()) % 127);
        if (file.write(block) != block.size()) return {};
        hash.addData(block);
    }
    if (!file.flush()) return {};
    return QString::fromLatin1(hash.result().toHex());
}

// Occupy the only QtConcurrent slot while driving the actual widget dialogs.
// This makes the cancellation and edit tests independent of storage speed.
class HoldSaveWorker
{
public:
    HoldSaveWorker()
        : pool_(QThreadPool::globalInstance()), originalLimit_(pool_->maxThreadCount())
    {
        pool_->setMaxThreadCount(1);
        future_ = QtConcurrent::run([this] {
            entered_.release();
            (void)resume_.tryAcquire(1, 10000);
        });
    }

    ~HoldSaveWorker()
    {
        release();
        future_.waitForFinished();
        pool_->setMaxThreadCount(originalLimit_);
    }

    bool started() { return entered_.tryAcquire(1, 5000); }
    void release() { resume_.release(); }

private:
    QThreadPool* pool_;
    int originalLimit_;
    QSemaphore entered_;
    QSemaphore resume_;
    QFuture<void> future_;
};

QProgressDialog* SaveDialog(const ScenarioEditor& editor)
{
    return editor.findChild<QProgressDialog*>(QStringLiteral("scenarioSaveProgress"));
}

} // namespace

class ScenarioSaveWorkflowTests : public QObject
{
    Q_OBJECT

private slots:
    void cancelThenSaveLargeManagedAsset();
    void closeSaveKeepsNewerEditsAndUpdatesDiskRevision();
};

void ScenarioSaveWorkflowTests::cancelThenSaveLargeManagedAsset()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString cache = directory.filePath(QStringLiteral("cache"));
    QVERIFY(QDir().mkpath(cache));
    QString error;
    ProjectMountLease mount;
    QVERIFY2(ProjectMountStore::beginPrivate(cache, QString(64, 'a'), AssetBytes,
        static_cast<quint64>(AssetBytes) + 16384, QStringLiteral("zip"), mount, &error), qPrintable(error));
    const QString root = mount->rootDirectory();
    const QString asset = QStringLiteral("terrain.asc");
    const QString sha = WriteLargeAsset(QDir(root).filePath(asset));
    QVERIFY(!sha.isEmpty());
    auto config = ScenarioDocument::newCoastalConfiguration();
    config.insert("inputs", QJsonArray{QJsonObject{{"role", "bathymetry"}, {"path", asset}, {"sha256", sha}}});
    const QString source = QDir(root).filePath(QStringLiteral("scenario.json"));
    QVERIFY(Write(source, QJsonDocument(config).toJson()));
    QVERIFY2(ProjectMountStore::publishVerified(mount, &error), qPrintable(error));

    const QString destination = directory.filePath(QStringLiteral("saved.json"));
    const QByteArray previous = QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson();
    QVERIFY(Write(destination, previous));
    ScenarioEditor editor;
    QVERIFY2(editor.openConfig(source, &error), qPrintable(error));
    mount.reset();
    auto* rows = editor.findChild<QLineEdit*>(QStringLiteral("grid.rows"));
    QVERIFY(rows);
    rows->setText(QStringLiteral("7"));
    editor.commitPendingEdits();
    QVERIFY(editor.isDirty());
    QSignalSpy changed(&editor, &ScenarioEditor::configChanged);
    {
        HoldSaveWorker hold;
        QVERIFY(hold.started());
        bool cancelledFromDialog = false;
        QTimer respond;
        connect(&respond, &QTimer::timeout, &editor, [&] {
            auto* dialog = SaveDialog(editor);
            auto* button = dialog ? dialog->findChild<QPushButton*>() : nullptr;
            if (!dialog || !dialog->isVisible() || !button) return;
            respond.stop();
            cancelledFromDialog = true;
            button->click();
            hold.release();
        });
        respond.start(1);
        QVERIFY(!editor.saveConfig(destination, &error));
        QVERIFY(cancelledFromDialog);
    }
    QVERIFY(error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive));
    QCOMPARE(Read(destination), previous);
    QCOMPARE(editor.configPath(), source);
    QCOMPARE(editor.document().value(QStringLiteral("grid.rows")).toInt(), 7);
    QVERIFY(editor.isDirty());
    QCOMPARE(changed.count(), 0);
    QVERIFY(QDir(directory.path()).entryList({QStringLiteral("tsunami-assets-*")}, QDir::Dirs).isEmpty());

    bool heartbeatBeforeCommit = false;
    QTimer heartbeat;
    heartbeat.setSingleShot(true);
    connect(&heartbeat, &QTimer::timeout, &editor, [&] {
        heartbeatBeforeCommit = SaveDialog(editor) && Read(destination) == previous;
    });
    heartbeat.start(1);
    QVERIFY2(editor.saveConfig(destination, &error), qPrintable(error));
    heartbeat.stop();
    QVERIFY(heartbeatBeforeCommit);
    QCOMPARE(editor.configPath(), destination);
    QCOMPARE(changed.count(), 1);
    QVERIFY(!editor.isDirty());
    QVERIFY(ProjectMountStore::waitForCleanup(10000));
    QVERIFY(!QFileInfo::exists(root));

    ScenarioDocument persisted;
    QVERIFY2(persisted.load(destination, &error), qPrintable(error));
    const auto resolved = ScenarioDocument::resolveInputPaths(persisted.configuration(), directory.path());
    const QString savedAsset = resolved.value("inputs").toArray().at(0).toObject().value("path").toString();
    QVERIFY(savedAsset.startsWith(directory.filePath(QStringLiteral("tsunami-assets-"))));
    QFile savedFile(savedAsset);
    QVERIFY(savedFile.open(QIODevice::ReadOnly));
    QCOMPARE(savedFile.size(), AssetBytes);
    QCOMPARE(LoadIo::HashFile(savedFile, {}, QStringLiteral("verify")), sha);
    QCOMPARE(persisted.value(QStringLiteral("grid.rows")).toInt(), 7);
}

void ScenarioSaveWorkflowTests::closeSaveKeepsNewerEditsAndUpdatesDiskRevision()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("scenario.json"));
    QVERIFY(Write(path, QJsonDocument(ScenarioDocument::newCoastalConfiguration()).toJson()));
    ScenarioEditor editor;
    QVERIFY(editor.openConfig(path));
    auto* rows = editor.findChild<QLineEdit*>(QStringLiteral("grid.rows"));
    QVERIFY(rows);
    rows->setText(QStringLiteral("7"));
    editor.commitPendingEdits();
    QVERIFY(editor.isDirty());
    QSignalSpy changed(&editor, &ScenarioEditor::configChanged);

    {
        HoldSaveWorker hold;
        QVERIFY(hold.started());
        bool choseSave = false;
        bool enteredNewValue = false;
        QTimer respond;
        connect(&respond, &QTimer::timeout, &editor, [&] {
            if (auto* question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                if (!choseSave && question->button(QMessageBox::Save)) {
                    choseSave = true;
                    question->button(QMessageBox::Save)->click();
                } else {
                    question->reject();
                }
            } else if (auto* dialog = SaveDialog(editor); dialog && dialog->isVisible()) {
                respond.stop();
                enteredNewValue = true;
                // Leave the text pending to exercise owner-thread adoption.
                rows->setText(QStringLiteral("9"));
                hold.release();
            }
        });
        respond.start(1);
        QVERIFY(!editor.prepareForClose());
        QVERIFY(choseSave);
        QVERIFY(enteredNewValue);
    }

    ScenarioDocument saved;
    QString error;
    QVERIFY2(saved.load(path, &error), qPrintable(error));
    QCOMPARE(saved.value(QStringLiteral("grid.rows")).toInt(), 7);
    QCOMPARE(rows->text(), QStringLiteral("9"));
    QCOMPARE(editor.document().value(QStringLiteral("grid.rows")).toInt(), 9);
    QVERIFY(editor.isDirty());
    QCOMPARE(changed.count(), 0);

    QVERIFY2(editor.saveConfig(path, &error), qPrintable(error));
    QVERIFY(!editor.isDirty());
    QVERIFY(editor.prepareForClose());
    QCOMPARE(changed.count(), 1);
    QVERIFY2(saved.load(path, &error), qPrintable(error));
    QCOMPARE(saved.value(QStringLiteral("grid.rows")).toInt(), 9);
}

QTEST_MAIN(ScenarioSaveWorkflowTests)
#include "ScenarioSaveWorkflowTests.moc"
