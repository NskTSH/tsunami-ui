#include "assistant/AssistantDock.h"

#include "assistant/CommandLineAgents.h"
#include "assistant/OpenAiChatBackend.h"
#include "assistant/WorkspaceAssistantHost.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

using namespace assistant;

namespace {

// Markdown of the model, never HTML: the label shows what Qt renders from it.
QString MarkdownHtml(const QString& text)
{
    QTextDocument document;
    document.setMarkdown(text, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub |
                                                               QTextDocument::MarkdownNoHTML));
    return document.toHtml();
}

QString ToolTitle(const QString& name)
{
    QString title = name;
    title.replace(QLatin1Char('_'), QLatin1Char(' '));
    return title;
}

QString ProfileNameForDisplay(const BackendProfile& profile)
{
    return QCoreApplication::translate("AssistantProfiles", profile.name.toUtf8().constData());
}

// Where the assistant's messages go, for the data-use question.
QString Destination(const BackendProfile& profile)
{
    if (profile.kind == BackendKind::ClaudeCli)
        return QObject::tr("Anthropic, through Claude Code and your Claude subscription");
    if (profile.kind == BackendKind::CodexCli)
        return QObject::tr("OpenAI, through Codex and your ChatGPT account");
    return QUrl(profile.baseUrl).host();
}

// The connections the user set up: name, type, model, and per type the server
// and key (write-only) or the program and reasoning effort.
class ProfilesDialog final : public QDialog
{
    Q_DECLARE_TR_FUNCTIONS(ProfilesDialog)

public:
    ProfilesDialog(QVector<BackendProfile> profiles, QString activeId, CredentialStore* credentials, QWidget* parent)
        : QDialog(parent), profiles_(std::move(profiles)), activeId_(std::move(activeId)), credentials_(credentials)
    {
        setWindowTitle(tr("Assistant connections"));
        auto* layout = new QVBoxLayout(this);
        auto* top = new QHBoxLayout;
        list_ = new QComboBox(this);
        list_->setObjectName(QStringLiteral("assistantProfileList"));
        auto* add = new QPushButton(tr("New"), this);
        remove_ = new QPushButton(tr("Delete"), this);
        top->addWidget(list_, 1);
        top->addWidget(add);
        top->addWidget(remove_);
        layout->addLayout(top);
        auto* form = new QFormLayout;
        form_ = form;
        name_ = new QLineEdit(this);
        kind_ = new QComboBox(this);
        kind_->setObjectName(QStringLiteral("assistantProfileKind"));
        kind_->addItem(tr("Claude Code: your Claude subscription"), QString(BackendKind::ClaudeCli));
        kind_->addItem(tr("Codex: your ChatGPT subscription"), QString(BackendKind::CodexCli));
        kind_->addItem(tr("Model server: cloud with a key, or local"), QString(BackendKind::OpenAiChat));
        program_ = new QLineEdit(this);
        program_->setObjectName(QStringLiteral("assistantProfileProgram"));
        program_->setPlaceholderText(tr("found automatically"));
        effort_ = new QComboBox(this);
        effort_->addItem(tr("Default"), QString());
        effort_->addItem(tr("low"), QStringLiteral("low"));
        effort_->addItem(tr("medium"), QStringLiteral("medium"));
        effort_->addItem(tr("high"), QStringLiteral("high"));
        effort_->addItem(tr("xhigh"), QStringLiteral("xhigh"));
        hint_ = new QLabel(this);
        hint_->setObjectName(QStringLiteral("assistantProfileHint"));
        hint_->setWordWrap(true);
        hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        url_ = new QLineEdit(this);
        url_->setPlaceholderText(QStringLiteral("https://api.openai.com/v1"));
        url_->setToolTip(tr("An OpenAI-compatible server: a cloud service over HTTPS, or a local server on this "
                            "computer (http://127.0.0.1:<port>/v1)."));
        model_ = new QLineEdit(this);
        key_ = new QLineEdit(this);
        key_->setEchoMode(QLineEdit::Password);
        key_->setToolTip(tr("Kept in the Windows Credential Manager of your account, never in files or logs. "
                            "Leave empty to keep the stored key; local servers need none."));
        timeout_ = new QSpinBox(this);
        timeout_->setRange(10, 900);
        timeout_->setSuffix(tr(" s"));
        form->addRow(tr("Name"), name_);
        form->addRow(tr("Type"), kind_);
        form->addRow(tr("Server address"), url_);
        form->addRow(tr("Model"), model_);
        form->addRow(tr("API key"), key_);
        form->addRow(tr("Program"), program_);
        form->addRow(tr("Reasoning effort"), effort_);
        form->addRow(tr("Time limit"), timeout_);
        form->addRow(hint_);
        layout->addLayout(form);
        connect(kind_, &QComboBox::currentIndexChanged, this, [this] { showKind(); });
        connect(program_, &QLineEdit::editingFinished, this, [this] { showKind(); });
        error_ = new QLabel(this);
        error_->setWordWrap(true);
        error_->setStyleSheet(QStringLiteral("color: #c0392b;"));
        layout->addWidget(error_);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] { if (store()) accept(); });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(add, &QPushButton::clicked, this, [this] {
            if (!store()) return;
            BackendProfile profile;
            profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            profile.name = tr("Connection %1").arg(profiles_.size() + 1);
            // The subscription the user already has needs no key.
            profile.kind = QString(BackendKind::ClaudeCli);
            profile.maximumToolRounds = 24;
            profiles_.append(profile);
            fill(profile.id);
        });
        connect(remove_, &QPushButton::clicked, this, [this] {
            const int index = list_->currentIndex();
            if (index < 0) return;
            removed_.append(profiles_.at(index).id);
            keys_.remove(profiles_.at(index).id);
            profiles_.removeAt(index);
            shown_ = -1;
            fill(profiles_.isEmpty() ? QString() : profiles_.front().id);
        });
        connect(list_, &QComboBox::activated, this, [this](int index) {
            if (index == shown_) return;
            if (!store()) { list_->setCurrentIndex(shown_); return; }
            show(index);
        });
        if (profiles_.isEmpty()) add->click();
        else fill(activeId_.isEmpty() ? profiles_.front().id : activeId_);
    }

    QVector<BackendProfile> profiles() const { return profiles_; }
    QString activeId() const { return activeId_; }

private:
    void fill(const QString& selectId)
    {
        list_->clear();
        for (const auto& profile : profiles_) list_->addItem(ProfileNameForDisplay(profile), profile.id);
        shown_ = -1;
        show(std::max(0, list_->findData(selectId)));
    }
    void show(int index)
    {
        shown_ = index;
        const bool valid = index >= 0 && index < profiles_.size();
        for (QWidget* field : std::initializer_list<QWidget*>{name_, kind_, url_, model_, key_, program_, effort_, timeout_, remove_})
            field->setEnabled(valid);
        if (!valid) return;
        list_->setCurrentIndex(index);
        const BackendProfile& profile = profiles_.at(index);
        name_->setText(ProfileNameForDisplay(profile));
        {
            const QSignalBlocker blocker(kind_);
            const int kind = kind_->findData(profile.kind);
            kind_->setCurrentIndex(kind >= 0 ? kind : kind_->findData(QString(BackendKind::OpenAiChat)));
        }
        url_->setText(profile.baseUrl);
        model_->setText(profile.model);
        program_->setText(profile.executablePath);
        effort_->setCurrentIndex(std::max(0, effort_->findData(profile.effort)));
        key_->clear();
        QString stored;
        key_->setPlaceholderText(keys_.contains(profile.id) ? tr("entered; kept when you press OK")
                                 : credentials_ && credentials_->read(profile.id, &stored) && !stored.isEmpty()
                                     ? tr("stored; type to replace") : tr("none"));
        timeout_->setValue(profile.timeoutSeconds);
        activeId_ = profile.id;
        error_->clear();
        showKind();
    }
    // The rows of the chosen type, and whether its program is on this computer.
    void showKind()
    {
        const QString kind = kind_->currentData().toString();
        const bool claude = kind == BackendKind::ClaudeCli;
        const bool codex = kind == BackendKind::CodexCli;
        const bool agent = claude || codex;
        form_->setRowVisible(url_, !agent);
        form_->setRowVisible(key_, !agent);
        form_->setRowVisible(timeout_, !agent);
        form_->setRowVisible(program_, agent);
        form_->setRowVisible(effort_, codex);
        model_->setPlaceholderText(claude  ? tr("empty: Claude Code's default, e.g. claude-sonnet-5-5")
                                   : codex ? tr("empty: Codex's default, e.g. gpt-6.2-sol")
                                           : QStringLiteral("gpt-4.1-mini"));
        program_->setToolTip(claude ? tr("claude.exe, or claude.cmd of npm; empty finds the installed Claude Code.")
                                    : tr("codex.cmd of npm, codex.js or codex.exe; empty finds the installed Codex CLI."));
        if (!agent) {
            hint_->setText(tr("An OpenAI-compatible server: a cloud service over HTTPS with its API key, or a model "
                              "server on this computer (Ollama, LM Studio, llama.cpp) without a key."));
            return;
        }
        QString found;
        if (claude)
            found = ClaudeCliBackend::findExecutable(program_->text());
        else if (const auto launcher = CodexCliBackend::findLauncher(program_->text()))
            found = launcher->prefix.isEmpty() ? launcher->program : launcher->prefix.front();
        const QString uses = claude
            ? tr("Uses Claude Code on this computer and the Claude account signed in there: no API key.")
            : tr("Uses Codex CLI on this computer and the ChatGPT account signed in there: no API key.");
        const QString state = !found.isEmpty()
            ? tr("Found: %1").arg(QDir::toNativeSeparators(found))
            : claude ? tr("Not found. Install it with \"npm install -g @anthropic-ai/claude-code\" and run \"claude\" once to sign in.")
                     : tr("Not found. Install it with \"npm install -g @openai/codex\" and run \"codex login\".");
        hint_->setText(uses + QLatin1Char('\n') + state);
    }
    // Validates and keeps the edits of the shown profile (the key goes to the store).
    bool store()
    {
        if (shown_ < 0 || shown_ >= profiles_.size()) return true;
        const QString kind = kind_->currentData().toString();
        const bool agent = kind != BackendKind::OpenAiChat;
        const QUrl url(url_->text().trimmed());
        const bool loopback = url.host() == QLatin1String("127.0.0.1") || url.host() == QLatin1String("localhost") ||
                              url.host() == QLatin1String("::1");
        const QString program = program_->text().trimmed();
        QString problem;
        if (name_->text().trimmed().isEmpty()) problem = tr("Give the connection a name.");
        else if (agent && !program.isEmpty() && !QFileInfo(QString(program).remove(QLatin1Char('"'))).isFile())
            problem = tr("The program %1 does not exist.").arg(program);
        else if (!agent && (!url.isValid() || url.host().isEmpty() || !(url.scheme() == QLatin1String("https") ||
                 (url.scheme() == QLatin1String("http") && loopback))))
            problem = tr("The server address must use https, or http on this computer (127.0.0.1).");
        else if (!agent && model_->text().trimmed().isEmpty()) problem = tr("Name the model, e.g. gpt-4.1-mini.");
        if (!problem.isEmpty()) { error_->setText(problem); return false; }
        BackendProfile& profile = profiles_[shown_];
        if (profile.kind != kind) {
            // An agent takes one step per tool call; a server one exchange per round of calls.
            profile.maximumToolRounds = agent ? 24 : 8;
            profile.kind = kind;
        }
        const QString name = name_->text().trimmed();
        if (name != ProfileNameForDisplay(profile))
            profile.name = name;
        if (!agent) profile.baseUrl = url_->text().trimmed();
        profile.model = model_->text().trimmed();
        profile.executablePath = agent ? program : QString();
        profile.effort = kind == BackendKind::CodexCli ? effort_->currentData().toString() : QString();
        profile.timeoutSeconds = timeout_->value();
        // Keys are written only when the dialog is accepted: Cancel keeps the stored ones.
        if (!agent && !key_->text().isEmpty()) {
            keys_.insert(profile.id, key_->text());
            key_->clear();
        }
        list_->setItemText(shown_, ProfileNameForDisplay(profile));
        return true;
    }

public:
    QStringList removed() const { return removed_; }
    // Keys typed in this dialog, by profile; written to the store on OK.
    QHash<QString, QString> keys() const { return keys_; }

private:
    QVector<BackendProfile> profiles_;
    QString activeId_;
    CredentialStore* credentials_ = nullptr;
    QHash<QString, QString> keys_;
    QStringList removed_;
    int shown_ = -1;
    QFormLayout* form_ = nullptr;
    QComboBox* list_ = nullptr;
    QPushButton* remove_ = nullptr;
    QComboBox* kind_ = nullptr;
    QLineEdit* program_ = nullptr;
    QComboBox* effort_ = nullptr;
    QLabel* hint_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* url_ = nullptr;
    QLineEdit* model_ = nullptr;
    QLineEdit* key_ = nullptr;
    QSpinBox* timeout_ = nullptr;
    QLabel* error_ = nullptr;
};

} // namespace

AssistantDock::AssistantDock(WorkspaceAssistantHost* host, Storage storage, QWidget* parent)
    : QWidget(parent), host_(host), storage_(std::move(storage)), profiles_(storage_.profilesPath),
      history_(storage_.historyDirectory),
      credentials_(storage_.credentials ? storage_.credentials : std::shared_ptr<CredentialStore>(CredentialStore::createSystem()))
{
    setObjectName(QStringLiteral("assistantPanel"));
    buildUi();
    loadProfiles();
    newConversation();
}

AssistantDock::~AssistantDock()
{
    // The session goes before the backend it talks to.
    if (session_) session_->disconnect(this);
    session_.reset();
    backend_.reset();
}

void AssistantDock::buildUi()
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    auto* top = new QHBoxLayout;
    profile_ = new QComboBox(this);
    profile_->setObjectName(QStringLiteral("assistantProfile"));
    profile_->setToolTip(tr("The connection to the language model"));
    settings_ = new QToolButton(this);
    settings_->setObjectName(QStringLiteral("assistantSettings"));
    settings_->setText(tr("..."));
    settings_->setToolTip(tr("Connections: Claude Code, Codex or a model server"));
    historyButton_ = new QToolButton(this);
    historyButton_->setObjectName(QStringLiteral("assistantHistory"));
    historyButton_->setText(tr("History"));
    historyButton_->setPopupMode(QToolButton::InstantPopup);
    historyButton_->setMenu(new QMenu(historyButton_));
    new_ = new QToolButton(this);
    new_->setObjectName(QStringLiteral("assistantNewConversation"));
    new_->setText(tr("New"));
    new_->setToolTip(tr("Start a new conversation"));
    top->addWidget(profile_, 1);
    top->addWidget(settings_);
    top->addWidget(historyButton_);
    top->addWidget(new_);
    layout->addLayout(top);
    connect(settings_, &QToolButton::clicked, this, &AssistantDock::openSettings);
    connect(new_, &QToolButton::clicked, this, &AssistantDock::newConversation);
    connect(historyButton_->menu(), &QMenu::aboutToShow, this, &AssistantDock::refreshHistoryMenu);
    connect(profile_, &QComboBox::activated, this, [this](int index) {
        activateProfile(profile_->itemData(index).toString());
    });

    scroll_ = new QScrollArea(this);
    scroll_->setObjectName(QStringLiteral("assistantTranscript"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::StyledPanel);
    auto* content = new QWidget(scroll_);
    transcript_ = new QVBoxLayout(content);
    transcript_->setContentsMargins(6, 6, 6, 6);
    transcript_->setSpacing(8);
    transcript_->addStretch(1);
    scroll_->setWidget(content);
    layout->addWidget(scroll_, 1);

    input_ = new QPlainTextEdit(this);
    input_->setObjectName(QStringLiteral("assistantInput"));
    input_->setPlaceholderText(tr("Ask about the open project. Enter sends, Shift+Enter starts a new line."));
    input_->setTabChangesFocus(true);
    input_->setFixedHeight(input_->fontMetrics().lineSpacing() * 4 + 12);
    input_->installEventFilter(this);
    layout->addWidget(input_);

    auto* bottom = new QHBoxLayout;
    attach_ = new QToolButton(this);
    attach_->setObjectName(QStringLiteral("assistantAttach"));
    attach_->setText(tr("Attach"));
    attach_->setPopupMode(QToolButton::InstantPopup);
    auto* attachMenu = new QMenu(attach_);
    attachMenu->addAction(tr("Result package folder..."), this, &AssistantDock::attachFolder);
    attach_->setMenu(attachMenu);
    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("assistantStatus"));
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    sendStop_ = new QPushButton(tr("Send"), this);
    sendStop_->setObjectName(QStringLiteral("assistantSend"));
    sendStop_->setDefault(false);
    sendStop_->setAutoDefault(false);
    bottom->addWidget(attach_);
    bottom->addWidget(status_, 1);
    bottom->addWidget(sendStop_);
    layout->addLayout(bottom);
    connect(sendStop_, &QPushButton::clicked, this, [this] {
        if (session_ && session_->state() != AssistantSession::State::Idle) stop();
        else send(input_->toPlainText());
    });
}

bool AssistantDock::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == input_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            if (!session_ || session_->state() == AssistantSession::State::Idle) send(input_->toPlainText());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void AssistantDock::loadProfiles()
{
    QString error;
    if (!profiles_.load(&error) && !error.isEmpty()) addNote(error, QStringLiteral("assistantError"));
    else if (profiles_.profiles().isEmpty()) {
        // A new user starts with the subscriptions they already have: no key, no set-up.
        profiles_.setProfiles(AssistantProfileStore::defaultProfiles());
        profiles_.setActiveId(profiles_.profiles().front().id);
        if (!profiles_.save(&error)) addNote(error, QStringLiteral("assistantError"));
    }
    const QSignalBlocker blocker(profile_);
    profile_->clear();
    for (const auto& profile : profiles_.profiles()) profile_->addItem(ProfileNameForDisplay(profile), profile.id);
    if (profiles_.profiles().isEmpty()) {
        profile_->addItem(tr("No connection"), QString());
        // The session goes before the backend it talks to.
        if (session_) session_->disconnect(this);
        session_.reset();
        backend_.reset();
        renderConversation();
        refreshState();
        return;
    }
    const QString active = profiles_.active() ? profiles_.active()->id : profiles_.profiles().front().id;
    profile_->setCurrentIndex(std::max(0, profile_->findData(active)));
    activateProfile(active);
}

void AssistantDock::activateProfile(const QString& id)
{
    if (session_ && session_->state() != AssistantSession::State::Idle) session_->stop();
    // Keep the conversation; the session goes before the backend it talks to.
    const QVector<ChatMessage> conversation = session_ ? session_->conversation() : QVector<ChatMessage>{};
    if (session_) session_->disconnect(this);
    session_.reset();
    profiles_.setActiveId(id);
    QString error;
    profiles_.save(&error);
    const BackendProfile* profile = profiles_.active();
    if (!profile) {
        backend_.reset();
    } else if (storage_.backendFactory) {
        backend_ = storage_.backendFactory(*profile);
    } else if (profile->kind == BackendKind::ClaudeCli) {
        backend_ = std::make_unique<ClaudeCliBackend>(*profile);
    } else if (profile->kind == BackendKind::CodexCli) {
        backend_ = std::make_unique<CodexCliBackend>(*profile);
    } else {
        const auto credentials = credentials_;
        const QString key = profile->id;
        backend_ = std::make_unique<OpenAiChatBackend>(*profile, [credentials, key] {
            QString secret;
            if (credentials) credentials->read(key, &secret);
            return secret;
        });
    }
    if (backend_) {
        // What a command line agent is doing ("Starting Claude...") while the answer is awaited.
        connect(backend_.get(), &AssistantBackend::statusChanged, this, [this](const QString& text) {
            if (session_ && session_->state() == AssistantSession::State::WaitingModel && !text.isEmpty())
                status_->setText(text);
        });
    }
    resetSession(conversation);
    // The introduction depends on whether a connection exists.
    if (!session_ || session_->conversation().isEmpty()) renderConversation();
    refreshState();
}

void AssistantDock::resetSession(const QVector<ChatMessage>& conversation)
{
    if (session_) session_->disconnect(this);
    session_.reset();
    if (!backend_ || !host_) return;
    session_ = std::make_unique<AssistantSession>(backend_.get(), &host_->tools());
    if (const BackendProfile* profile = profiles_.active()) session_->setMaximumToolRounds(profile->maximumToolRounds);
    session_->setConversation(conversation);
    AssistantSession* session = session_.get();
    connect(session, &AssistantSession::stateChanged, this, &AssistantDock::refreshState);
    connect(session, &AssistantSession::textDelta, this, [this](const QString& text) {
        if (!streaming_) {
            streamingText_.clear();
            streaming_ = static_cast<QLabel*>(addBubble(tr("Assistant"), {}, false)->property("body").value<QObject*>());
        }
        streamingText_ += text;
        streaming_->setText(streamingText_);
        scrollToEnd();
    });
    connect(session, &AssistantSession::messageAdded, this, [this](const ChatMessage& message) {
        if (message.role != ChatMessage::Role::Assistant) return;
        // Only what is not yet in a closed bubble of this answer.
        const QString text = !shownText_.isEmpty() && message.text.startsWith(shownText_)
                                 ? message.text.mid(shownText_.size()) : message.text;
        shownText_.clear();
        if (streaming_) {
            if (text.trimmed().isEmpty()) {
                // Only tool calls: drop the empty bubble.
                if (QWidget* bubble = streaming_->parentWidget()) bubble->deleteLater();
            } else {
                streaming_->setTextFormat(Qt::RichText);
                streaming_->setText(MarkdownHtml(text));
            }
            streaming_ = nullptr;
        } else if (!text.trimmed().isEmpty()) {
            addBubble(tr("Assistant"), text, true);
        }
        scrollToEnd();
    });
    connect(session, &AssistantSession::toolStarted, this, [this](const QString& callId, const QString& name, const QJsonObject&) {
        closeStreamingBubble();
        toolNotes_.insert(callId, addNote(tr("… %1").arg(ToolTitle(name)), QStringLiteral("assistantToolNote")));
    });
    connect(session, &AssistantSession::toolFinished, this, [this](const QString& callId, const QString& name, bool ok, const QString& content) {
        QLabel* note = toolNotes_.take(callId);
        const QString reason = content.section(QLatin1Char('\n'), 0, 0).left(200);
        const QString text = ok ? tr("✓ %1").arg(ToolTitle(name)) : tr("✗ %1: %2").arg(ToolTitle(name), reason);
        if (note) note->setText(text); else addNote(text, QStringLiteral("assistantToolNote"));
        if (QFrame* card = approvalCards_.value(applying_)) {
            if (auto* result = qobject_cast<QLabel*>(card->property("result").value<QObject*>()))
                result->setText(ok ? tr("Applied — Edit > Undo reverts it") : tr("Not applied: %1").arg(reason));
        }
    });
    connect(session, &AssistantSession::approvalRequested, this, &AssistantDock::addApprovalCard);
    connect(session, &AssistantSession::approvalWithdrawn, this, [this](const QString& callId) {
        closeApprovalCard(callId, tr("Withdrawn"));
    });
    connect(session, &AssistantSession::turnFinished, this, [this](AssistantSession::Outcome outcome, const QString& detail) {
        streaming_ = nullptr;
        shownText_.clear();
        if (outcome == AssistantSession::Outcome::Failed)
            addNote(tr("The model did not answer: %1").arg(detail), QStringLiteral("assistantError"));
        else if (outcome == AssistantSession::Outcome::Stopped)
            addNote(tr("Stopped."));
        else if (outcome == AssistantSession::Outcome::RoundLimit)
            addNote(tr("The assistant paused after many steps; ask it to continue if needed."));
        for (auto it = approvalCards_.cbegin(); it != approvalCards_.cend(); ++it)
            if (it.value() && it.value()->property("open").toBool()) closeApprovalCard(it.key(), tr("Withdrawn"));
        saveConversation();
        refreshState();
    });
}

void AssistantDock::refreshState()
{
    const bool connected = backend_ && session_;
    const auto state = session_ ? session_->state() : AssistantSession::State::Idle;
    const bool idle = state == AssistantSession::State::Idle;
    sendStop_->setText(idle ? tr("Send") : tr("Stop"));
    sendStop_->setToolTip(idle ? tr("Enter") : tr("Stop the answer; changes already applied stay (Edit > Undo)."));
    profile_->setEnabled(idle);
    historyButton_->setEnabled(idle);
    new_->setEnabled(idle);
    attach_->setEnabled(idle && connected);
    switch (state) {
    case AssistantSession::State::Idle:
        status_->setText(connected ? QString() : tr("Set up a connection (…) to start."));
        break;
    case AssistantSession::State::WaitingModel: status_->setText(tr("Waiting for the model…")); break;
    case AssistantSession::State::WaitingApproval: status_->setText(tr("Waiting for your decision")); break;
    case AssistantSession::State::RunningTool: status_->setText(tr("Working…")); break;
    }
}

void AssistantDock::send(const QString& rawText)
{
    const QString text = rawText.trimmed();
    if (text.isEmpty()) return;
    if (!session_) { openSettings(); return; }
    if (session_->state() != AssistantSession::State::Idle) return;
    const BackendProfile* profile = profiles_.active();
    if (!profile || !acknowledgeDataUse(*profile)) return;
    session_->setSystemPrompt(host_ ? host_->systemPrompt() : QString());
    addBubble(tr("You"), text, false);
    input_->clear();
    if (!session_->send(text)) addNote(tr("The assistant is busy."), QStringLiteral("assistantError"));
    refreshState();
    scrollToEnd();
}

void AssistantDock::stop()
{
    if (session_) session_->stop();
}

void AssistantDock::newConversation()
{
    if (session_ && session_->state() != AssistantSession::State::Idle) return;
    header_ = {};
    header_.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    header_.projectKey = host_ ? host_->projectKey() : QString();
    resetSession();
    renderConversation();
    refreshState();
}

void AssistantDock::openConversation(const QString& id)
{
    ConversationHeader header;
    QVector<ChatMessage> messages;
    QString error;
    if (!history_.load(id, &header, &messages, &error)) {
        QMessageBox::warning(this, tr("Assistant"), tr("The conversation cannot be opened: %1").arg(error));
        return;
    }
    header_ = header;
    resetSession(messages);
    renderConversation();
    refreshState();
}

void AssistantDock::saveConversation()
{
    if (!session_ || session_->conversation().isEmpty()) return;
    if (header_.title.isEmpty())
        for (const ChatMessage& message : session_->conversation())
            if (message.role == ChatMessage::Role::User) { header_.title = message.text.simplified().left(60); break; }
    header_.updated = QDateTime::currentDateTimeUtc();
    QString error;
    if (!history_.save(header_, session_->conversation(), &error))
        addNote(tr("The conversation was not saved: %1").arg(error), QStringLiteral("assistantError"));
}

void AssistantDock::refreshHistoryMenu()
{
    QMenu* menu = historyButton_->menu();
    menu->clear();
    const auto conversations = history_.list(host_ ? host_->projectKey() : QString());
    for (const ConversationHeader& header : conversations) {
        const QString id = header.id;
        auto* action = menu->addAction(tr("%1  —  %2").arg(header.title.isEmpty() ? tr("(empty)") : header.title,
            QLocale().toString(header.updated.toLocalTime(), QLocale::ShortFormat)), this, [this, id] { openConversation(id); });
        action->setCheckable(true);
        action->setChecked(id == header_.id);
    }
    if (conversations.isEmpty()) menu->addAction(tr("No conversations for this project yet"))->setEnabled(false);
    menu->addSeparator();
    auto* remove = menu->addAction(tr("Delete this conversation"), this, [this] {
        QString error;
        if (!history_.remove(header_.id, &error) && !error.isEmpty())
            QMessageBox::warning(this, tr("Assistant"), error);
        newConversation();
    });
    remove->setEnabled(session_ && !session_->conversation().isEmpty());
}

bool AssistantDock::acknowledgeDataUse(const BackendProfile& profile)
{
    QSettings settings;
    const bool agent = IsCommandLineAgent(profile);
    const QString key = QStringLiteral("assistant/acknowledged/%1/%2")
                            .arg(profile.id, agent ? profile.kind : QUrl(profile.baseUrl).host());
    if (settings.value(key).toBool()) return true;
    const QString model = profile.model.trimmed().isEmpty() ? tr("its default model") : tr("model %1").arg(profile.model);
    const auto answer = QMessageBox::question(this, tr("Assistant"),
        tr("Your messages, and the project data the assistant reads to answer (layer names, values, parameters), "
           "are sent to %1 (%2). Files are not uploaded. Continue?").arg(Destination(profile), model),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (answer != QMessageBox::Yes) return false;
    settings.setValue(key, true);
    return true;
}

void AssistantDock::attachFolder()
{
    if (!host_) return;
    const QString path = QFileDialog::getExistingDirectory(this, tr("Attach a result package folder"));
    if (path.isEmpty()) return;
    const QString ref = host_->addFolderReference(path);
    addNote(tr("Attached folder «%1» (%2). The assistant may ask to open it.").arg(QFileInfo(path).fileName(), ref));
    if (!input_->toPlainText().contains(ref))
        input_->setPlainText((input_->toPlainText() + QStringLiteral(" [%1: %2]").arg(ref, QFileInfo(path).fileName())).trimmed());
}

void AssistantDock::openSettings()
{
    if (session_ && session_->state() != AssistantSession::State::Idle) return;
    ProfilesDialog dialog(profiles_.profiles(), profiles_.activeId(), credentials_.get(), this);
    if (dialog.exec() != QDialog::Accepted) return;
    for (const QString& id : dialog.removed()) {
        QString ignored;
        if (credentials_) credentials_->remove(id, &ignored);
    }
    const auto keys = dialog.keys();
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        QString error;
        if (credentials_ && !credentials_->write(it.key(), it.value(), &error))
            QMessageBox::warning(this, tr("Assistant"), tr("The API key was not stored: %1").arg(error));
    }
    profiles_.setProfiles(dialog.profiles());
    profiles_.setActiveId(dialog.activeId());
    QString error;
    if (!profiles_.save(&error)) QMessageBox::warning(this, tr("Assistant"), tr("The connections were not saved: %1").arg(error));
    loadProfiles();
}

QWidget* AssistantDock::addBubble(const QString& author, const QString& text, bool markdown)
{
    auto* bubble = new QFrame;
    bubble->setObjectName(author == tr("You") ? QStringLiteral("assistantUserMessage") : QStringLiteral("assistantReply"));
    bubble->setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(bubble);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(2);
    auto* title = new QLabel(QStringLiteral("<b>%1</b>").arg(author.toHtmlEscaped()), bubble);
    auto* body = new QLabel(bubble);
    body->setWordWrap(true);
    body->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    body->setOpenExternalLinks(true);
    if (markdown) {
        body->setTextFormat(Qt::RichText);
        body->setText(MarkdownHtml(text));
    } else {
        body->setTextFormat(Qt::PlainText);
        body->setText(text);
    }
    layout->addWidget(title);
    layout->addWidget(body);
    bubble->setProperty("body", QVariant::fromValue<QObject*>(body));
    transcript_->insertWidget(transcript_->count() - 1, bubble);
    return bubble;
}

QLabel* AssistantDock::addNote(const QString& text, const QString& objectName)
{
    auto* note = new QLabel(text);
    note->setObjectName(objectName.isEmpty() ? QStringLiteral("assistantNote") : objectName);
    note->setWordWrap(true);
    note->setTextFormat(Qt::PlainText);
    // Notes are quieter than messages but readable in light and dark themes.
    QPalette palette = note->palette();
    palette.setColor(QPalette::WindowText, objectName == QLatin1String("assistantError")
                                               ? QColor(0xd9, 0x48, 0x3b) : palette.color(QPalette::PlaceholderText));
    note->setPalette(palette);
    QFont font = note->font();
    font.setItalic(objectName != QLatin1String("assistantError"));
    note->setFont(font);
    transcript_->insertWidget(transcript_->count() - 1, note);
    scrollToEnd();
    return note;
}

void AssistantDock::closeStreamingBubble()
{
    if (!streaming_) return;
    if (streamingText_.trimmed().isEmpty()) {
        if (QWidget* bubble = streaming_->parentWidget()) bubble->deleteLater();
    } else {
        streaming_->setTextFormat(Qt::RichText);
        streaming_->setText(MarkdownHtml(streamingText_));
    }
    shownText_ += streamingText_;
    streamingText_.clear();
    streaming_ = nullptr;
}

void AssistantDock::addApprovalCard(const QString& callId, const QString& toolName, const QString& summary)
{
    closeStreamingBubble();
    auto* card = new QFrame;
    card->setObjectName(QStringLiteral("assistantApproval"));
    card->setFrameShape(QFrame::StyledPanel);
    card->setStyleSheet(QStringLiteral("QFrame#assistantApproval { border: 1px solid palette(highlight); border-radius: 4px; }"));
    auto* layout = new QVBoxLayout(card);
    auto* text = new QLabel(tr("<b>Change requested</b> (%1)").arg(ToolTitle(toolName).toHtmlEscaped()), card);
    auto* what = new QLabel(summary, card);
    what->setWordWrap(true);
    what->setTextFormat(Qt::PlainText);
    auto* buttons = new QHBoxLayout;
    auto* apply = new QPushButton(tr("Apply"), card);
    apply->setObjectName(QStringLiteral("assistantApprove"));
    auto* decline = new QPushButton(tr("Decline"), card);
    decline->setObjectName(QStringLiteral("assistantDecline"));
    auto* result = new QLabel(card);
    result->setObjectName(QStringLiteral("assistantApprovalResult"));
    buttons->addWidget(apply);
    buttons->addWidget(decline);
    buttons->addWidget(result, 1);
    layout->addWidget(text);
    layout->addWidget(what);
    layout->addLayout(buttons);
    card->setProperty("open", true);
    card->setProperty("result", QVariant::fromValue<QObject*>(result));
    connect(apply, &QPushButton::clicked, this, [this, callId] {
        closeApprovalCard(callId, tr("Applying…"));
        // The change runs inside approve(); its toolFinished says how it went.
        applying_ = callId;
        if (session_) session_->approve(callId);
        applying_.clear();
    });
    connect(decline, &QPushButton::clicked, this, [this, callId] {
        closeApprovalCard(callId, tr("Declined"));
        if (session_) session_->reject(callId, tr("The user declined this change."));
    });
    approvalCards_.insert(callId, card);
    transcript_->insertWidget(transcript_->count() - 1, card);
    scrollToEnd();
}

void AssistantDock::closeApprovalCard(const QString& callId, const QString& outcome)
{
    QFrame* card = approvalCards_.value(callId);
    if (!card || !card->property("open").toBool()) return;
    card->setProperty("open", false);
    for (QPushButton* button : card->findChildren<QPushButton*>()) button->setEnabled(false);
    if (auto* result = qobject_cast<QLabel*>(card->property("result").value<QObject*>())) result->setText(outcome);
}

void AssistantDock::renderConversation()
{
    while (transcript_->count() > 1) {
        QLayoutItem* item = transcript_->takeAt(0);
        delete item->widget();
        delete item;
    }
    approvalCards_.clear();
    toolNotes_.clear();
    streaming_ = nullptr;
    if (!session_) {
        addNote(tr("Choose a connection with … : Claude Code or Codex with your own subscription (no key), "
                   "or a model server. Then ask about the open project: its layers, values on the map, "
                   "parameters, or to change a palette."));
        return;
    }
    for (const ChatMessage& message : session_->conversation()) {
        if (message.role == ChatMessage::Role::User) addBubble(tr("You"), message.text, false);
        else if (message.role == ChatMessage::Role::Assistant && !message.text.trimmed().isEmpty())
            addBubble(tr("Assistant"), message.text, true);
        else if (message.role == ChatMessage::Role::Assistant)
            for (const ToolCall& call : message.toolCalls) addNote(tr("• %1").arg(ToolTitle(call.name)), QStringLiteral("assistantToolNote"));
    }
    if (session_->conversation().isEmpty())
        addNote(tr("Ask about the open project: its layers, values on the map, parameters, or to change a palette. "
                   "Changes are applied only after you approve them, and Edit > Undo reverts them."));
}

void AssistantDock::scrollToEnd()
{
    QTimer::singleShot(0, this, [this] {
        if (scroll_) scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
    });
}
