// SPDX-License-Identifier: MIT
#include "terminal/LayoutEditor.h"
#include <QTest>

using namespace Mattermost;
using Key = Terminal::Key;

class LayoutEditorTest final : public QObject {
    Q_OBJECT
    static WorkspaceLayout fixture()
    {
        WorkspaceLayout result;
        result.accounts.append(WorkspaceLayout::Account{"a", "First"});
        result.accounts.append(WorkspaceLayout::Account{"b", "Second"});
        result.addProfile("Home", "a");
        result.activeViewId = result.views.first().id;
        return result;
    }

private slots:
    void membershipAndOrder()
    {
        const auto source = fixture();
        LayoutEditor edit(source, {}, {}, {});
        edit.key(Key::Tab, 24);
        edit.key(Key::Tab, 24);
        edit.key(Key::Down, 24);
        edit.text(" ", false);
        edit.text("K", false);
        QCOMPARE(edit.draft().views.first().accountIds, (QStringList{"b", "a"}));
        edit.text(" ", false);
        QVERIFY(edit.draft().profiles.first().accountIds.contains("b"));
        edit.text("p", false);
        QVERIFY(!edit.draft().profiles.first().accountIds.contains("b"));
        edit.key(Key::Home, 24);
        edit.text("p", false);
        QVERIFY(!edit.draft().validateEdit());
        edit.text(" ", false);
        QVERIFY(edit.draft().validateEdit());
        QVERIFY(edit.key(Key::Escape, 24) == LayoutEditor::Result::Cancel);
        QCOMPARE(source.views.first().accountIds, QStringList{"a"});
    }

    void stagedChanges()
    {
        const auto source = fixture();
        LayoutEditor edit(source, {}, {}, {});
        edit.text("a", false);
        edit.text("Jdk L", true);
        edit.key(Key::Enter, 24);
        edit.text("K", false);
        QCOMPARE(edit.draft().profiles.first().name, QStringLiteral("Jdk L"));
        edit.key(Key::Tab, 24);
        edit.text("a", false);
        edit.text("Other", false);
        edit.key(Key::Enter, 24);
        edit.text("K", false);
        QCOMPARE(edit.draft().views.at(1).name, QStringLiteral("Other"));
        edit.text("d", false);
        edit.text("y", true);
        QCOMPARE(edit.draft().views.size(), 3);
        edit.text("y", false);
        QCOMPARE(edit.draft().views.size(), 2);
        edit.key(Key::Left, 24);
        edit.text("d", false);
        edit.text("y", false);
        QCOMPARE(edit.draft().profiles.size(), 1);
        edit.text("r", false);
        edit.text("New", false);
        QVERIFY(edit.key(Key::Submit, 24) == LayoutEditor::Result::Save);
        QCOMPARE(edit.draft().profiles.first().name, QStringLiteral("New"));
        QVERIFY(edit.draft().validateEdit());
        QCOMPARE(source.profiles.first().name, QStringLiteral("Home"));
    }

    void responsive()
    {
        LayoutEditor edit(fixture(), {}, {}, {});
        for (int width : {40, 89, 90, 160}) {
            for (int c = 0; c < 3; ++c) {
                Terminal::Frame frame;
                edit.paint(frame, QSize(width, 10), {});
                int headers = 0;
                for (const auto& span : frame) {
                    QVERIFY(span.x >= 0 && span.x + span.columns <= width);
                    QVERIFY(span.y >= 0 && span.y < 10);
                    if (span.y == 1) ++headers;
                }
                QCOMPARE(headers, width < 90 ? 1 : 3);
                edit.key(Key::Tab, 10);
            }
        }
    }
};
QTEST_GUILESS_MAIN(LayoutEditorTest)
#include "LayoutEditorTest.moc"
