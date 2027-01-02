/**
 * Copyright 2026 Sergei Ilinykh
 *
 * This file is part of MatterLeast.
 */

#pragma once

#include <functional>
#include <QPixmap>
#include <QPushButton>
#include <QString>
#include <QToolButton>

class QEvent;
class QPaintEvent;
class QWidget;

namespace Mattermost {

// Track the interface preference even across styled or reparented containers.
void followInterfaceFont(QWidget* context, std::function<void(const QFont&)> apply);
void trackFormattingToolbar(QWidget* toolbar);
void sizeInterfaceAction(QAbstractButton* button, int icon, QSize control = {});

class ThemeToolButton final : public QToolButton
{
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    QString renderedResource_;
    QColor renderedInk_;
    QIcon renderedIcon_;
};

inline constexpr char ComposerBusyTextProperty[] = "_mmqt_composer_busy_text";
inline constexpr char ComposerMessageLoadingProperty[] = "_mmqt_composer_message_loading";
inline constexpr char ThemeTabCloseProperty[] = "_mmqt_tab_close";
inline constexpr char ThemeIconResourceProperty[] = "_mmqt_theme_icon_resource";
inline constexpr char ThemeIconCountProperty[] = "_mmqt_theme_icon_count";
inline constexpr char ThemeIconSubtextProperty[] = "_mmqt_theme_icon_subtext";
inline constexpr char ThemeIconBusyProperty[] = "_mmqt_theme_icon_busy";
// Opt in to compact toolbar chrome, persistent checked fill and normal enabled foreground.
inline constexpr char ThemeIconToolbarProperty[] = "_mmqt_theme_icon_toolbar";
// Fill the entire checked toolbar button when adjacent actions share an edge.
inline constexpr char ThemeIconFullSelectionProperty[] = "_mmqt_theme_icon_full_selection";

/**
 * Borderless palette-aware action button.
 *
 * A symbolic resource supplied through ThemeIconResourceProperty is tinted from
 * the current application palette every time the theme changes. Compact toolbar
 * buttons may also reuse a symbolic QIcon supplied via setIcon(). Setting
 * ThemeIconBusyProperty replaces the icon in-place with the shared compact
 * spinner. Composer buttons retain their historical object-name behavior, so
 * callers can opt into the generic properties without changing existing UI
 * files.
 */
class ThemeIconButton final : public QPushButton
{
public:
    explicit ThemeIconButton(QWidget* parent = nullptr);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QString symbolicResource() const;
    bool isBusy() const;
    void syncBusyAnimation();
    void invalidateRenderedIcon();

    QString _renderedTint;
    QString _renderedGlyphKey;
    QSize _renderedSize;
    QPixmap _renderedPixmap;
    int _renderedDprMilli = 0;
    bool _busyAnimationAcquired = false;
};

} // namespace Mattermost
