// The assistant panel against a scripted model (no network): reads run at once,
// a change waits for Apply/Decline on its card, an applied change is one Undo.
#include "assistant/AssistantDock.h"
#include "assistant/OpenAiChatBackend.h"
#include "assistant/WorkspaceAssistantHost.h"
#include "model/Project.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QLineEdit>
#include <QTimer>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QUuid>
#include <QDir>
#include <QtTest>

using namespace assistant;

namespace {

class MemoryCredentials final : public CredentialStore
{
public:
    bool write(const QString& id, const QString& secret, QString*) override { values_.insert(id, secret); return true; }
    bool read(const QString& id, QString* secret, QString*) const override
    {
        if (!values_.contains(id)) return false;
        *secret = values_.value(id);
        return true;
    }
    bool remove(const QString& id, QString*) override { return values_.remove(id); }

private:
    QHash<QString, QString> values_;
};

ChatMessage Reply(const QString& text, QVector<ToolCall> calls = {})
{
    ChatMessage message;
    message.role = ChatMessage::Role::Assistant;
    message.text = text;
    message.toolCalls = std::move(calls);
    return message;
}

bool Write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace

class AssistantDockTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readThenApprovedPaletteChangeIsOneUndo();
    void approvedChangeStaysWithTheMapItWasPreviewedFor();
    void declinedChangeLeavesTheProjectAsItWas();
    void newUserStartsWithTheSubscriptions();
    void cancelledConnectionsKeepTheStoredKey();
    void liveDockAnswersAboutTheProject();

private:
    struct Fixture
    {
        QTemporaryDir root;
        Project project;
        QString layerId;
        std::unique_ptr<WorkspaceAssistantHost> host;
        std::unique_ptr<AssistantDock> dock;
        FakeAssistantBackend* backend = nullptr;
        std::shared_ptr<MemoryCredentials> credentials = std::make_shared<MemoryCredentials>();
        QString profileId;
    };
    bool make(Fixture& fixture);
    QTemporaryDir settings_;
};

void AssistantDockTests::initTestCase()
{
    QVERIFY(settings_.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    QCoreApplication::setOrganizationName(QStringLiteral("AssistantDockTests"));
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::Id128));
}

bool AssistantDockTests::make(Fixture& fixture)
{
    if (!fixture.root.isValid()) return false;
    const QString terrain = fixture.root.filePath(QStringLiteral("terrain.asc"));
    if (!Write(terrain, "ncols 2\nnrows 1\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n10 20\n")) return false;
    fixture.project.setBathymetryPath(terrain);
    for (const WorkspaceLayerData& layer : fixture.project.layers())
        if (layer.kind == WorkspaceLayerKind::Bathymetry) fixture.layerId = layer.id;
    if (fixture.layerId.isEmpty()) return false;
    fixture.host = std::make_unique<WorkspaceAssistantHost>(&fixture.project, fixture.project.views().front().id,
                                                            nullptr, WorkspaceAssistantHost::Commands{});
    // One connection, already acknowledged, served by the scripted model.
    BackendProfile profile;
    profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    profile.name = QStringLiteral("Scripted");
    profile.baseUrl = QStringLiteral("http://127.0.0.1:9/v1");
    profile.model = QStringLiteral("script");
    AssistantProfileStore store(fixture.root.filePath(QStringLiteral("profiles.json")));
    store.setProfiles({profile});
    store.setActiveId(profile.id);
    if (!store.save()) return false;
    QSettings().setValue(QStringLiteral("assistant/acknowledged/%1/%2").arg(profile.id, QUrl(profile.baseUrl).host()), true);
    fixture.profileId = profile.id;
    AssistantDock::Storage storage;
    storage.profilesPath = store.path();
    storage.historyDirectory = fixture.root.filePath(QStringLiteral("history"));
    storage.credentials = fixture.credentials;
    storage.backendFactory = [&fixture](const BackendProfile&) {
        auto backend = std::make_unique<FakeAssistantBackend>();
        fixture.backend = backend.get();
        return std::unique_ptr<AssistantBackend>(std::move(backend));
    };
    fixture.dock = std::make_unique<AssistantDock>(fixture.host.get(), storage);
    fixture.dock->resize(420, 700);
    fixture.dock->show();
    return fixture.backend && fixture.dock->session();
}

void AssistantDockTests::approvedChangeStaysWithTheMapItWasPreviewedFor()
{
    Fixture fixture;
    QVERIFY(make(fixture));
    const QString first = fixture.project.views().front().id;
    const QString second = fixture.project.addView({}, QStringLiteral("View 2"));
    QVERIFY(!second.isEmpty());
    const auto paletteIn = [&fixture](const QString& view) {
        for (const WorkspaceLayerState& state : fixture.project.view(view)->layers)
            if (state.layerId == fixture.layerId) return state.palette;
        return QString();
    };
    const QString before = paletteIn(first);
    // The assistant works on the active map: the second one.
    fixture.host->setTarget(second, nullptr);
    const auto* tool = fixture.host->tools().find(QStringLiteral("set_palette_range"));
    QVERIFY(tool && tool->preview && tool->execute);
    const QJsonObject arguments{{"layer_id", fixture.layerId}, {"palette", "hot_r"}};
    const auto preview = tool->preview(arguments);
    QVERIFY2(preview.ok, qPrintable(preview.error));
    // The card names the map it changes.
    QVERIFY2(preview.summary.contains(QStringLiteral("Map 2")), qPrintable(preview.summary));
    // The user switches to the first map before approving: the change still goes to the second.
    fixture.host->setTarget(first, nullptr);
    const auto result = tool->execute(arguments);
    QVERIFY(result.ok);
    QCOMPARE(paletteIn(second), QStringLiteral("hot_r"));
    QCOMPARE(paletteIn(first), before);
    QCOMPARE(fixture.host->targetViewId(), first);

    // Opening a result package approved for the second map is shown in the second map.
    QString openedPath, openedView;
    WorkspaceAssistantHost host(&fixture.project, first, nullptr,
        {[&](const QString& path, const QString& view) { openedPath = path; openedView = view; }});
    const QString ref = host.addFolderReference(fixture.root.path());
    host.setTarget(second, nullptr);
    const auto* open = host.tools().find(QStringLiteral("open_result_package"));
    QVERIFY(open && open->preview && open->execute);
    const QJsonObject folder{{"ref", ref}};
    QVERIFY(open->preview(folder).ok);
    host.setTarget(first, nullptr);
    QVERIFY(open->execute(folder).ok);
    QCOMPARE(openedView, second);
    QCOMPARE(QDir::cleanPath(openedPath), QDir::cleanPath(fixture.root.path()));
}

void AssistantDockTests::readThenApprovedPaletteChangeIsOneUndo()
{
    Fixture fixture;
    QVERIFY(make(fixture));
    fixture.backend->script({
        Reply({}, {{QStringLiteral("call-1"), QStringLiteral("list_layers"), {}}}),
        Reply(QStringLiteral("I will change the palette."),
              {{QStringLiteral("call-2"), QStringLiteral("set_palette_range"),
                QJsonObject{{"layer_id", fixture.layerId}, {"palette", "hot_r"}, {"minimum", 0.0}, {"maximum", 50.0}}}}),
        Reply(QStringLiteral("Done: **hot_r** on 0..50 m."))});
    fixture.dock->findChild<QPlainTextEdit*>(QStringLiteral("assistantInput"))->setPlainText(QStringLiteral("Make the terrain hot"));
    fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantSend"))->click();
    // The read ran by itself; the change waits for the card.
    QTRY_VERIFY(fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantApprove")) != nullptr);
    QCOMPARE(fixture.dock->session()->state(), AssistantSession::State::WaitingApproval);
    const auto state = [&fixture] {
        for (const WorkspaceLayerState& candidate : fixture.project.view(fixture.project.views().front().id)->layers)
            if (candidate.layerId == fixture.layerId) return candidate;
        return WorkspaceLayerState{};
    };
    QVERIFY(state().palette != QStringLiteral("hot_r"));
    // The card says what will change.
    bool described = false;
    for (QLabel* label : fixture.dock->findChildren<QLabel*>())
        described = described || (label->text().contains(QStringLiteral("hot_r")) && label->text().contains(QStringLiteral("50")));
    QVERIFY(described);
    // Optional capture for visual review: NSKTSH_ASSISTANT_SHOT=<png path>.
    if (const QString shot = qEnvironmentVariable("NSKTSH_ASSISTANT_SHOT"); !shot.isEmpty()) {
        QTest::qWait(200);
        QVERIFY(fixture.dock->grab().save(shot));
    }
    fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantApprove"))->click();
    QCOMPARE(state().palette, QStringLiteral("hot_r"));
    // The card tells what actually happened.
    QVERIFY(fixture.dock->findChild<QLabel*>(QStringLiteral("assistantApprovalResult"))->text().startsWith(QLatin1String("Applied")));
    QCOMPARE(state().rangeMaximum, std::optional<double>(50.0));
    QTRY_COMPARE(fixture.dock->session()->state(), AssistantSession::State::Idle);
    // The model saw the tool catalogue and the read result.
    QVERIFY(fixture.backend->requests().size() >= 3);
    bool sawRead = false;
    for (const ChatMessage& message : fixture.backend->requests().at(1))
        sawRead = sawRead || (message.role == ChatMessage::Role::Tool && message.text.contains(fixture.layerId));
    QVERIFY(sawRead);
    // One Undo restores the layer.
    QVERIFY(fixture.project.canUndo());
    QVERIFY(fixture.project.undo());
    QVERIFY(state().palette != QStringLiteral("hot_r"));
    // The conversation is kept for this project.
    QTRY_VERIFY(!QDir(fixture.root.filePath(QStringLiteral("history"))).entryList(QDir::Files).isEmpty());
}

void AssistantDockTests::declinedChangeLeavesTheProjectAsItWas()
{
    Fixture fixture;
    QVERIFY(make(fixture));
    fixture.backend->script({
        Reply(QStringLiteral("Changing it."),
              {{QStringLiteral("call-1"), QStringLiteral("set_palette_range"),
                QJsonObject{{"layer_id", fixture.layerId}, {"automatic", true}, {"palette", "Greys"}}}}),
        Reply(QStringLiteral("Understood, nothing changed."))});
    const QByteArray before = fixture.project.document().encode();
    fixture.dock->send(QStringLiteral("grey please"));
    QTRY_VERIFY(fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantDecline")) != nullptr);
    fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantDecline"))->click();
    QTRY_COMPARE(fixture.dock->session()->state(), AssistantSession::State::Idle);
    QCOMPARE(fixture.project.document().encode(), before);
    // The model was told the user declined.
    bool told = false;
    for (const ChatMessage& message : fixture.backend->requests().last())
        told = told || (message.role == ChatMessage::Role::Tool && message.text.contains(QStringLiteral("declined")));
    QVERIFY(told);
}

void AssistantDockTests::newUserStartsWithTheSubscriptions()
{
    // No connection was ever set up: Claude Code with the user's own subscription
    // is ready, with Codex and a local server to choose from; nothing runs yet.
    QTemporaryDir root;
    QVERIFY(root.isValid());
    Project project;
    WorkspaceAssistantHost host(&project, project.views().front().id, nullptr, WorkspaceAssistantHost::Commands{});
    AssistantDock::Storage storage;
    storage.profilesPath = root.filePath(QStringLiteral("profiles.json"));
    storage.historyDirectory = root.filePath(QStringLiteral("history"));
    storage.credentials = std::make_shared<MemoryCredentials>();
    AssistantDock dock(&host, storage);
    auto* profiles = dock.findChild<QComboBox*>(QStringLiteral("assistantProfile"));
    QVERIFY(profiles);
    QCOMPARE(profiles->count(), 4);
    QCOMPARE(profiles->currentText(), QStringLiteral("Claude Haiku (subscription)"));
    QVERIFY(dock.session());
    QCOMPARE(dock.session()->state(), AssistantSession::State::Idle);
    AssistantProfileStore saved(storage.profilesPath);
    QVERIFY(saved.load());
    QCOMPARE(saved.profiles().size(), 4);
    QCOMPARE(saved.active()->kind, QString(BackendKind::ClaudeCli));
    QCOMPARE(saved.profiles().at(2).kind, QString(BackendKind::CodexCli));
    QCOMPARE(saved.profiles().at(2).model, QStringLiteral("gpt-6.2-sol"));
    QVERIFY(saved.profiles().at(3).baseUrl.startsWith(QLatin1String("http://127.0.0.1:")));

    // The connection dialog shows the type, the program instead of a key, and whether it is installed.
    bool inspected = false;
    QTimer::singleShot(300, &dock, [&inspected] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* kind = dialog->findChild<QComboBox*>(QStringLiteral("assistantProfileKind"));
        auto* program = dialog->findChild<QLineEdit*>(QStringLiteral("assistantProfileProgram"));
        auto* hint = dialog->findChild<QLabel*>(QStringLiteral("assistantProfileHint"));
        inspected = kind && program && hint && kind->currentData().toString() == QString(BackendKind::ClaudeCli)
                    && program->isVisible() && hint->text().contains(QLatin1String("no API key"));
        if (const QString shot = qEnvironmentVariable("NSKTSH_ASSISTANT_SETTINGS_SHOT"); !shot.isEmpty())
            dialog->grab().save(shot);
        dialog->reject();
    });
    dock.openSettings();
    QVERIFY(inspected);
}

void AssistantDockTests::cancelledConnectionsKeepTheStoredKey()
{
    Fixture fixture;
    QVERIFY(make(fixture));
    const auto inDialog = [](const std::function<void(QDialog*)>& act) {
        QTimer::singleShot(300, [act] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) act(dialog);
        });
    };
    const auto keyField = [](QDialog* dialog) -> QLineEdit* {
        for (QLineEdit* field : dialog->findChildren<QLineEdit*>())
            if (field->echoMode() == QLineEdit::Password) return field;
        return nullptr;
    };
    // A key typed, another connection opened (which keeps the edits), then Cancel.
    inDialog([&keyField](QDialog* dialog) {
        if (QLineEdit* key = keyField(dialog)) key->setText(QStringLiteral("sk-typed-then-cancelled"));
        for (QPushButton* button : dialog->findChildren<QPushButton*>())
            if (button->text() == QLatin1String("New")) { button->click(); break; }
        dialog->reject();
    });
    fixture.dock->openSettings();
    QString secret;
    QVERIFY(!fixture.credentials->read(fixture.profileId, &secret, nullptr));
    // With OK the key is stored.
    inDialog([&keyField](QDialog* dialog) {
        if (QLineEdit* key = keyField(dialog)) key->setText(QStringLiteral("sk-kept"));
        if (auto* box = dialog->findChild<QDialogButtonBox*>()) box->button(QDialogButtonBox::Ok)->click();
    });
    fixture.dock->openSettings();
    QVERIFY(fixture.credentials->read(fixture.profileId, &secret, nullptr));
    QCOMPARE(secret, QStringLiteral("sk-kept"));
}

void AssistantDockTests::liveDockAnswersAboutTheProject()
{
    // NSKTSH_ASSISTANT_LIVE=claude|codex: the real program with the user's own
    // account answers in the panel, with the window's real tools.
    const QString live = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE");
    if (live != QLatin1String("claude") && live != QLatin1String("codex"))
        QSKIP("NSKTSH_ASSISTANT_LIVE=claude|codex asks the installed program with the user's own account.");
    Fixture fixture;
    QVERIFY(fixture.root.isValid());
    const QString terrain = fixture.root.filePath(QStringLiteral("terrain.asc"));
    QVERIFY(Write(terrain, "ncols 3\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\nNODATA_value -9999\n-120 -80 -40\n-10 5 30\n"));
    fixture.project.setBathymetryPath(terrain);
    for (const WorkspaceLayerData& layer : fixture.project.layers())
        if (layer.kind == WorkspaceLayerKind::Bathymetry) fixture.layerId = layer.id;
    fixture.host = std::make_unique<WorkspaceAssistantHost>(&fixture.project, fixture.project.views().front().id,
                                                            nullptr, WorkspaceAssistantHost::Commands{});
    BackendProfile profile = AssistantProfileStore::defaultProfiles().at(live == QLatin1String("claude") ? 0 : 2);
    if (const QString model = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE_MODEL"); !model.isEmpty()) profile.model = model;
    if (const QString effort = qEnvironmentVariable("NSKTSH_ASSISTANT_LIVE_EFFORT"); !effort.isEmpty()) profile.effort = effort;
    AssistantProfileStore store(fixture.root.filePath(QStringLiteral("profiles.json")));
    store.setProfiles({profile});
    store.setActiveId(profile.id);
    QVERIFY(store.save());
    QSettings().setValue(QStringLiteral("assistant/acknowledged/%1/%2").arg(profile.id, profile.kind), true);
    AssistantDock::Storage storage;
    storage.profilesPath = store.path();
    storage.historyDirectory = fixture.root.filePath(QStringLiteral("history"));
    storage.credentials = std::make_shared<MemoryCredentials>();
    fixture.dock = std::make_unique<AssistantDock>(fixture.host.get(), storage);
    fixture.dock->resize(440, 760);
    fixture.dock->show();
    QVERIFY(fixture.dock->session());

    // Ask, approve the palette change when its card appears, wait for the answer.
    connect(fixture.dock->session(), &AssistantSession::approvalRequested, this, [&fixture] {
        QTimer::singleShot(300, fixture.dock.get(), [&fixture] {
            if (auto* apply = fixture.dock->findChild<QPushButton*>(QStringLiteral("assistantApprove"))) apply->click();
        });
    });
    fixture.dock->send(QStringLiteral("Какая минимальная и максимальная глубина у батиметрии? "
                                      "Потом поставь ей палитру hot_r с диапазоном от -120 до 30."));
    QVERIFY(QTest::qWaitFor([&fixture] {
        return fixture.dock->session()->state() == AssistantSession::State::Idle
            && !fixture.dock->session()->conversation().isEmpty()
            && fixture.dock->session()->conversation().last().role == ChatMessage::Role::Assistant;
    }, 300000));
    QTest::qWait(300);
    const QString answer = fixture.dock->session()->conversation().last().text;
    qInfo().noquote() << "answer:" << answer;
    if (const QString shot = qEnvironmentVariable("NSKTSH_ASSISTANT_SHOT"); !shot.isEmpty())
        QVERIFY(fixture.dock->grab().save(shot));
    QVERIFY(!answer.trimmed().isEmpty());
    for (const WorkspaceLayerState& state : fixture.project.view(fixture.project.views().front().id)->layers)
        if (state.layerId == fixture.layerId) QCOMPARE(state.palette, QStringLiteral("hot_r"));
}

QTEST_MAIN(AssistantDockTests)
#include "AssistantDockTests.moc"
