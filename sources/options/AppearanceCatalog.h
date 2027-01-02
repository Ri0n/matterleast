// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonObject>
#include <QMap>
#include <QStringList>
#include <QVariantList>

namespace Mattermost {

// QtCore-only catalog shared by the settings adapter and GUI frontends.
// Entries contain complete, validated palettes; built-in definitions remain
// in AppearancePalette. A built-in ID can be overridden but never deleted.
class AppearanceCatalog
{
public:
    static const QStringList& builtinIds();
    static QString builtinName(const QString& id);
    static bool builtinDark(const QString& id);

    // The JSON key and the palette member share one spelling. The generic
    // accessor lets the QtCore catalog validate keys without depending on QtGui.
    enum class ColorGroup { Interface, Sidebar, Chat };
    template <typename Visitor>
    static void visitColors(Visitor visit)
    {
#define ML_COLOR(group, field, label) visit(ColorGroup::group, #field, label, [](auto& p) -> auto& { return p.field; })
#define ML_CHAT(field, label) visit(ColorGroup::Chat, #field, label, [](auto& p) -> auto& { return p.chat.field; })
        ML_COLOR(Interface, window, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Window"));
        ML_COLOR(Interface, surface, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Surface"));
        ML_COLOR(Interface, header, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header"));
        ML_COLOR(Interface, headerText, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Header text"));
        ML_COLOR(Interface, text, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Text"));
        ML_COLOR(Interface, muted, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Muted text"));
        ML_COLOR(Interface, placeholder, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Placeholder"));
        ML_COLOR(Interface, link, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Link"));
        ML_COLOR(Interface, accent, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent"));
        ML_COLOR(Interface, accentText, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Accent text"));
        ML_COLOR(Interface, divider, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Divider"));
        ML_COLOR(Interface, avatar, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Avatar"));
        ML_COLOR(Sidebar, sidebarBackground, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar background"));
        ML_COLOR(Sidebar, sidebarText, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar text"));
        ML_COLOR(Sidebar, sidebarHeader, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar header"));
        ML_COLOR(Sidebar, sidebarHeaderText, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Sidebar header text"));
        ML_COLOR(Sidebar, unreadChannel, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Unread channel"));
        ML_CHAT(background, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Chat background"));
        ML_CHAT(incoming, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Incoming"));
        ML_CHAT(outgoing, QT_TRANSLATE_NOOP("ColorSchemeEditor", "Outgoing"));
#undef ML_CHAT
#undef ML_COLOR
    }

    template <typename Visitor>
    static void visitAdvanced(Visitor visit)
    {
        visitSharedFeedback(visit);
        visitInteractionColors(visit);
        visitRegionalButtons(visit);
    }

    template <typename Visitor>
    static void visitSharedFeedback(Visitor visit)
    {
        visit("hover", true, [](auto& p) -> auto& { return p.hover; });
        visit("selection", true, [](auto& p) -> auto& { return p.menu; });
        visit("selectedMenuText", false, [](auto& p) -> auto& { return p.menuText; });
        visit("activeButton", true, [](auto& p) -> auto& { return p.button; });
        visit("activeButtonText", false, [](auto& p) -> auto& { return p.buttonText; });
        visit("selectedChatMessage", true, [](auto& p) -> auto& { return p.message; });
        visit("hoveredChatMessage", true, [](auto& p) -> auto& { return p.messageHover; });
    }

    template <typename Visitor>
    static void visitRegionalButtons(Visitor visit)
    {
#define ML_BUTTONS(zone) \
        visit(#zone "ButtonText", false, [](auto& p) -> auto& { return p.zone##Buttons.text; }); \
        visit(#zone "ButtonHover", true, [](auto& p) -> auto& { return p.zone##Buttons.hover; }); \
        visit(#zone "ButtonHoverText", false, [](auto& p) -> auto& { return p.zone##Buttons.hoverText; }); \
        visit(#zone "ButtonActive", true, [](auto& p) -> auto& { return p.zone##Buttons.active; }); \
        visit(#zone "ButtonActiveText", false, [](auto& p) -> auto& { return p.zone##Buttons.activeText; })
        ML_BUTTONS(sidebar);
        ML_BUTTONS(destination);
        ML_BUTTONS(header);
        ML_BUTTONS(chat);
        ML_BUTTONS(composer);
#undef ML_BUTTONS
    }

    template <typename Visitor>
    static void visitInteractionColors(Visitor visit)
    {
        visit("menuMuted", false, [](auto& p) -> auto& { return p.menuMuted; });
        visit("sidebarMuted", false, [](auto& p) -> auto& { return p.sidebarMuted; });
        visit("chatMuted", false, [](auto& p) -> auto& { return p.chatMuted; });
        visit("vimFocus", false, [](auto& p) -> auto& { return p.vimFocus; });
        visit("destinationBackground", false, [](auto& p) -> auto& { return p.destinationBackground; });
        visit("sidebarDivider", false, [](auto& p) -> auto& { return p.sidebarDivider; });
        visit("chatDivider", false, [](auto& p) -> auto& { return p.chatDivider; });
        visit("menuBackground", false, [](auto& p) -> auto& { return p.menuBackground; });
        visit("menuNormalText", false, [](auto& p) -> auto& { return p.menuNormalText; });
        visit("menuHoverText", false, [](auto& p) -> auto& { return p.menuHoverText; });
        visit("sidebarHover", true, [](auto& p) -> auto& { return p.sidebarHover; });
        visit("sidebarHoverText", false, [](auto& p) -> auto& { return p.sidebarHoverText; });
        visit("sidebarSelected", true, [](auto& p) -> auto& { return p.sidebarSelected; });
        visit("sidebarSelectedText", false, [](auto& p) -> auto& { return p.sidebarSelectedText; });
        visit("chatTextSelection", true, [](auto& p) -> auto& { return p.chatTextSelection; });
        visit("chatTextSelectionText", false, [](auto& p) -> auto& { return p.chatTextSelectionText; });
        visit("composerBackground", false, [](auto& p) -> auto& { return p.composerBackground; });
        visit("composerText", false, [](auto& p) -> auto& { return p.composerText; });
        visit("composerPlaceholder", false, [](auto& p) -> auto& { return p.composerPlaceholder; });
        visit("composerTextSelection", true, [](auto& p) -> auto& { return p.composerTextSelection; });
        visit("composerTextSelectionText", false, [](auto& p) -> auto& { return p.composerTextSelectionText; });
        visit("messageText", false, [](auto& p) -> auto& { return p.messageText; });
        visit("messageHoverText", false, [](auto& p) -> auto& { return p.messageHoverText; });
        visit("messageSelectedText", false, [](auto& p) -> auto& { return p.messageSelectedText; });
        visit("buttonNormalText", false, [](auto& p) -> auto& { return p.buttonNormalText; });
        visit("buttonHover", true, [](auto& p) -> auto& { return p.buttonHover; });
        visit("buttonHoverText", false, [](auto& p) -> auto& { return p.buttonHoverText; });
    }

    static bool validEntry(const QJsonObject& entry);
    static bool validId(const QString& id);
    static AppearanceCatalog fromJson(const QString& json);
    static const AppearanceCatalog& current();

    QString toJson() const;
    QStringList ids() const;
    bool contains(const QString& id) const;
    bool dark(const QString& id) const;
    QString name(const QString& id) const;
    QJsonObject entry(const QString& id) const { return entries_.value(id); }
    bool setEntry(const QString& id, const QJsonObject& entry);
    void remove(const QString& id) { entries_.remove(id); }
    QVariantList choices(int darkFilter = -1) const;

private:
    QMap<QString, QJsonObject> entries_;
};

} // namespace Mattermost
