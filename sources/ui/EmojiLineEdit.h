#pragma once

#include <QLineEdit>
#include <QPointer>

class QAction;
class QToolButton;

namespace Mattermost {
class Backend;
class EmojiRegistry;

class EmojiLineEdit final : public QLineEdit
{
    Q_OBJECT
public:
    EmojiLineEdit(EmojiRegistry& registry, Backend* session, const QString& prefix, QWidget* parent);
    QString emoji() const { return m_selectedEmoji; }
    void setEmoji(const QString& name);

signals:
    void emojiChanged();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void updateEmojiAction();
    EmojiRegistry& m_registry;
    QPointer<Backend> m_session;
    QString m_selectedEmoji;
    QAction* m_emojiAction = nullptr;
    QToolButton* m_button = nullptr;
};
} // namespace Mattermost
