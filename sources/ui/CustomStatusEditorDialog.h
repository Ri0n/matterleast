#pragma once

#include <functional>

#include <QDialog>
#include <QPointer>
#include <QVector>

#include "backend/types/BackendUserProps.h"

class QComboBox;
class QLabel;
class QDateTimeEdit;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace Mattermost {

class Backend;
class EmojiRegistry;
class EmojiLineEdit;

// A single editor for arbitrary and suggested Mattermost custom statuses.
// Suggestions populate the same form; they never bypass explicit confirmation.
class CustomStatusEditorDialog final : public QDialog
{
    Q_OBJECT
public:
    using RemoveRecent = std::function<void(
        const BackendUserCustomStatus&, std::function<void(bool)>)>;

    CustomStatusEditorDialog(EmojiRegistry& registry, Backend* session,
                             const BackendUserCustomStatus& current,
                             QWidget* parent = nullptr);

    QString statusEmoji() const;
    QString statusText() const;
    QString statusDuration() const;
    QString statusExpiresAt() const;

    void setRecentStatuses(const QVector<BackendUserCustomStatus>& statuses);
    void setRemoveRecentCallback(RemoveRecent callback);

private:
    void applySuggestion(const BackendUserCustomStatus& suggestion);
    QPushButton* createSuggestionButton(const BackendUserCustomStatus& suggestion,
                                        const QString& objectName, QWidget* parent);
    void updateSuggestionVisibility();
    EmojiRegistry& m_registry;
    EmojiLineEdit* m_text = nullptr;
    QComboBox* m_duration = nullptr;
    QDateTimeEdit* m_expiration = nullptr;
    QLabel* m_expirationLabel = nullptr;
    QWidget* m_suggestionSection = nullptr;
    QWidget* m_recentSection = nullptr;
    QVBoxLayout* m_recentRows = nullptr;
    QVector<BackendUserCustomStatus> m_recentStatuses;
    QVector<QPushButton*> m_presets;
    QVector<BackendUserCustomStatus> m_presetStatuses;
    RemoveRecent m_removeRecent;
};

} // namespace Mattermost
