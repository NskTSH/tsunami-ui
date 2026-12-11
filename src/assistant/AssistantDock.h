#pragma once

#include "assistant/AssistantSession.h"
#include "assistant/AssistantStores.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <memory>

class QComboBox;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;
class WorkspaceAssistantHost;

// The assistant panel of a window: the conversation, the message editor,
// approval cards for changes, the connection (profile) and the history of
// this project's conversations. Everything runs without blocking the window.
class AssistantDock final : public QWidget
{
    Q_OBJECT

public:
    // Stores default to the user's AppLocalData; tests pass their own.
    struct Storage
    {
        QString profilesPath;
        QString historyDirectory;
        std::shared_ptr<assistant::CredentialStore> credentials;
        // Tests: replaces the network backend of every profile.
        std::function<std::unique_ptr<assistant::AssistantBackend>(const assistant::BackendProfile&)> backendFactory;
    };

    explicit AssistantDock(WorkspaceAssistantHost* host, Storage storage = {}, QWidget* parent = nullptr);
    ~AssistantDock() override;

    // The session of the current conversation (exposed for tests).
    assistant::AssistantSession* session() const { return session_.get(); }
    void send(const QString& text);
    void stop();
    void newConversation();
    void openSettings();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    void loadProfiles();
    void activateProfile(const QString& id);
    void resetSession(const QVector<assistant::ChatMessage>& conversation = {});
    void refreshState();
    void refreshHistoryMenu();
    void openConversation(const QString& id);
    void saveConversation();
    bool acknowledgeDataUse(const assistant::BackendProfile& profile);
    void attachFolder();

    // Transcript
    QWidget* addBubble(const QString& author, const QString& text, bool markdown);
    QLabel* addNote(const QString& text, const QString& objectName = {});
    void addApprovalCard(const QString& callId, const QString& toolName, const QString& summary);
    void closeApprovalCard(const QString& callId, const QString& outcome);
    void renderConversation();
    void scrollToEnd();
    // An agent's answer continues after a tool card: the text so far stays above it.
    void closeStreamingBubble();

    QPointer<WorkspaceAssistantHost> host_;
    Storage storage_;
    assistant::AssistantProfileStore profiles_;
    assistant::AssistantConversationStore history_;
    std::shared_ptr<assistant::CredentialStore> credentials_;
    std::unique_ptr<assistant::AssistantBackend> backend_;
    std::unique_ptr<assistant::AssistantSession> session_;
    assistant::ConversationHeader header_;
    QHash<QString, QFrame*> approvalCards_;
    QString applying_;   // the card whose change is being applied

    QComboBox* profile_ = nullptr;
    QToolButton* settings_ = nullptr;
    QToolButton* historyButton_ = nullptr;
    QToolButton* new_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QVBoxLayout* transcript_ = nullptr;
    QLabel* streaming_ = nullptr;
    QString streamingText_;
    QString shownText_;   // this answer's text already in closed bubbles
    QHash<QString, QLabel*> toolNotes_;
    QPlainTextEdit* input_ = nullptr;
    QToolButton* attach_ = nullptr;
    QPushButton* sendStop_ = nullptr;
    QLabel* status_ = nullptr;
};
