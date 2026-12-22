// SPDX-License-Identifier: MIT
#pragma once
#include "Terminal.h"
#include "workspaces/WorkspaceLayout.h"
#include <QCoreApplication>

namespace Mattermost {
class LayoutEditor {
    Q_DECLARE_TR_FUNCTIONS(Mattermost::LayoutEditor)
public:
    enum class Result { Continue, Cancel, Save };
    LayoutEditor(const WorkspaceLayout& source, QString profile, QString view, QString server);
    const WorkspaceLayout& draft() const { return layout; }
    Result key(Terminal::Key input, int height);
    void text(const QString& value, bool paste);
    void paint(Terminal::Frame& frame, QSize size, const QString& warning) const;

private:
    enum Column { Profiles, Views, Servers };
    enum Mode { Browse, Add, Rename, Remove };
    WorkspaceLayout layout;
    Column column = Profiles;
    Mode mode = Browse;
    QString profileId, viewId, serverId, name, error;
    const WorkspaceLayout::Profile& profile() const;
    const WorkspaceLayout::View& view() const;
    QStringList ids(Column c) const;
    QString current(Column c) const;
    QString label(Column c, const QString& id) const;
    void select(const QString& id);
    void toggle(bool connection);
    void commitName();
};
}
