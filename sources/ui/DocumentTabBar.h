// SPDX-License-Identifier: MIT
#pragma once

#include <QTabBar>

namespace Mattermost {

class DocumentTabBar : public QTabBar
{
public:
    enum class Area { Navigation, Sidebar };
    DocumentTabBar(Area area, QWidget* parent);
    QSize sizeHint() const override;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
protected:
    void initStyleOption(QStyleOptionTab* option, int index) const override;
#endif

private:
    const Area area_;
};

} // namespace Mattermost
