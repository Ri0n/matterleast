#include "EmojiLineEdit.h"
#include "backend/Backend.h"
#include "choose-emoji-dialog/ChooseEmojiDialog.h"
#include "ui/HoverEmoji.h"
#include "ui/UserStatusEmoji.h"

#include <QAction>
#include <QKeyEvent>
#include <QPainter>
#include <QProxyStyle>
#include <QToolButton>

namespace Mattermost {
namespace {
// QLineEdit's side action is a QToolButton whose geometry is derived from
// PM_LineEditIconSize. Keep that metric local to the input so the icon
// can be legible without manually moving an internal Qt child widget.
class EmojiLineEditStyle final : public QProxyStyle
{
public:
    int pixelMetric(PixelMetric metric, const QStyleOption* option,
                    const QWidget* widget) const override
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (metric == QStyle::PM_LineEditIconSize)
            return 30;
#else
        // Qt 5 uses PM_SmallIconSize for QLineEdit side actions.
        if (metric == QStyle::PM_SmallIconSize)
            return 30;
#endif
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

// QLineEdit owns the clickable leading QAction; the separator is drawn
// together with its icon, avoiding hard-coded overlay widget geometry.
QIcon emojiActionIcon(const QPixmap& emoji, const QPalette& palette)
{
    QPixmap image(32, 32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    if (!emoji.isNull()) {
        painter.drawPixmap(1, 2, emoji);
    } else {
        // Empty or not-yet-resolved emoji: keep the picker accessible with
        // a neutral, non-wire-value placeholder.
        const QColor muted = palette.color(QPalette::Disabled, QPalette::Text);
        painter.setPen(QPen(muted, 1.4));
        painter.drawEllipse(QRectF(3, 4, 25, 25));
        painter.drawLine(QPointF(10, 16), QPointF(21, 16));
        painter.drawLine(QPointF(15.5, 10.5), QPointF(15.5, 21.5));
    }
    painter.setPen(QPen(palette.color(QPalette::Mid), 1.0));
    painter.drawLine(QPointF(30, 3), QPointF(30, 29));
    return QIcon(image);
}

} // namespace

EmojiLineEdit::EmojiLineEdit(EmojiRegistry& registry, Backend* session, const QString& prefix, QWidget* parent)
    : QLineEdit(parent), m_registry(registry), m_session(session)
{
    auto* emojiStyle = new EmojiLineEditStyle;
    emojiStyle->setParent(this);
    setStyle(emojiStyle);
    setMinimumHeight(42);
    m_emojiAction = addAction(QIcon(), QLineEdit::LeadingPosition);
    m_emojiAction->setObjectName(prefix + QStringLiteral("EmojiAction"));
    for (auto* button : findChildren<QToolButton*>()) {
        if (button->defaultAction() == m_emojiAction) {
            m_button = button;
            button->setObjectName(prefix + QStringLiteral("EmojiButton"));
            button->setCursor(Qt::PointingHandCursor);
            break;
        }
    }
    connect(m_emojiAction, &QAction::triggered, this, [this] {
        QPointer<EmojiLineEdit> guard(this);
        ChooseEmojiDialog::showFor(m_registry, m_session.data(), *this, [guard](const Emoji& emoji) {
            if (guard && guard->isEnabled())
                guard->setEmoji(emoji.name);
        });
    });
    connect(&m_registry, &EmojiRegistry::customEmojiAdded, this, [this](const QString& name) {
        if (name == m_selectedEmoji)
            updateEmojiAction();
    });
    updateEmojiAction();
}

void EmojiLineEdit::setEmoji(const QString& name)
{
    const QString normalized = name.trimmed();
    if (m_selectedEmoji == normalized)
        return;
    m_selectedEmoji = normalized;
    updateEmojiAction();
    emit emojiChanged();
}

void EmojiLineEdit::updateEmojiAction()
{
    if (!m_emojiAction)
        return;
    QString source;
    const auto still = UserStatusEmoji::pixmap(m_registry, m_selectedEmoji, 27,
                                              font(), &source);
    m_emojiAction->setIcon(emojiActionIcon(still, palette()));
    if (m_button) {
        HoverEmoji::bind(m_button, source, still.size(), [this, still](const QPixmap& frame) {
            const auto image = frame.isNull() ? still : HoverEmojiPlayback::centered(frame, still.size());
            m_emojiAction->setIcon(emojiActionIcon(image, palette()));
        }, {}, true);
    }
    m_emojiAction->setToolTip(m_selectedEmoji.isEmpty()
        ? tr("Choose an emoji")
        : tr("Change emoji: %1 (Backspace at the start removes it)").arg(m_selectedEmoji));
}

void EmojiLineEdit::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Backspace && cursorPosition() == 0
        && !hasSelectedText() && !m_selectedEmoji.isEmpty()) {
        setEmoji({});
        return;
    }
    QLineEdit::keyPressEvent(event);
}

void EmojiLineEdit::changeEvent(QEvent* event)
{
    QLineEdit::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)
        updateEmojiAction();
}

} // namespace Mattermost
