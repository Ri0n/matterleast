#pragma once
#include <QWidget>
#include <QVector>
#include <functional>

class QMenu;
namespace Mattermost {
class MLOptionObject;
namespace ContextMenus {
namespace Id {
inline constexpr char Reaction[] = "reaction";
inline constexpr char OpenThread[] = "openThread";
inline constexpr char Reply[] = "reply";
inline constexpr char Follow[] = "follow";
inline constexpr char Save[] = "save";
inline constexpr char More[] = "more";
inline constexpr char CopyLink[] = "copyLink";
inline constexpr char Selection[] = "selection";
inline constexpr char Quote[] = "quote";
inline constexpr char Image[] = "image";
inline constexpr char SaveImage[] = "saveImage";
inline constexpr char Attachment[] = "attachment";
inline constexpr char All[] = "all";
inline constexpr char OpenCurrentTab[] = "openCurrentTab";
inline constexpr char OpenTab[] = "openTab";
inline constexpr char OpenCombo[] = "openCombo";
inline constexpr char Edit[] = "edit";
inline constexpr char Delete[] = "delete";
inline constexpr char Forward[] = "forward";
inline constexpr char MessageLink[] = "messageLink";
inline constexpr char Pin[] = "pin";
inline constexpr char Unread[] = "unread";
inline constexpr char Reminder[] = "reminder";
inline constexpr char Copy[] = "copy";
inline constexpr char Cancel[] = "cancel";
inline constexpr char Profile[] = "profile";
}

enum Group { Hover = 1, Message = 2, Channel = 4, Thread = 8, Direct = 16 };
MLOptionObject* preferences();
int hoverPosition(const char* id);
bool threadComboUsesNewTab();
void install(QMenu& menu, Group group, std::function<Group()> resolve = {});

class Page final : public QWidget {
public:
    explicit Page(QWidget* parent);
    bool validate();
    void apply();
private:
    struct Row;
    QVector<Row*> rows;
    void arrange(Group group);
};
}
}
