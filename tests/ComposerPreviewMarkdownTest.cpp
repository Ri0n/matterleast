#include <QtTest>

#include "chat-area/outgoing-post/ComposerPreviewMarkdown.h"

using namespace Mattermost;

class ComposerPreviewMarkdownTest : public QObject
{
    Q_OBJECT

private slots:
    void inlineImagesResolveToLocalFiles()
    {
        const OutgoingAttachmentItem item {
            QStringLiteral("aabbccdd-1234-1234-1234-112233445566"),
            QStringLiteral("/tmp/diagram.png")
        };
        const QString markdown = QStringLiteral("See ![diagram](")
            + LocalAttachmentMarkdown::uri(item.id, 0)
            + QStringLiteral(") and **bold**");
        const auto prepared = ComposerPreviewMarkdown::prepare(markdown, {item});
        QCOMPARE(prepared.markdown,
                 QStringLiteral("See ![diagram](/api/v4/files/")
                     + item.id + QStringLiteral(") and **bold**"));
        QCOMPARE(prepared.imagePaths.value(item.id), item.path);
        QCOMPARE(prepared.markdown.count(QStringLiteral("![")), 1);
    }

    void restoredInlineReferencesUseNewUploadIdsAndOriginalOrder()
    {
        const OutgoingAttachmentItem first{QStringLiteral("aabb-1234"), QStringLiteral("/tmp/a.png")};
        const OutgoingAttachmentItem second{QStringLiteral("bbcc-1234"), QStringLiteral("/tmp/b.png")};
        const QString stored = LocalAttachmentMarkdown::image(QStringLiteral("second"),
                QStringLiteral("dead-1234"), 1) + QLatin1Char('\n')
            + LocalAttachmentMarkdown::image(QStringLiteral("first"), QStringLiteral("beef-1234"), 0);
        const auto rebound = LocalAttachmentMarkdown::rebindForEditor(stored, {first.id, second.id});
        const auto prepared = ComposerPreviewMarkdown::prepare(rebound, {first, second});
        QCOMPARE(prepared.imagePaths.value(first.id), first.path);
        QCOMPARE(prepared.imagePaths.value(second.id), second.path);
        QVERIFY(prepared.markdown.startsWith(QStringLiteral("![second](/api/v4/files/bbcc-1234)")));
        QString wire, error;
        QVERIFY(LocalAttachmentMarkdown::resolveForDelivery(rebound,
            {QStringLiteral("file-a"), QStringLiteral("file-b")}, wire, error));
        QCOMPARE(wire, QStringLiteral("![second](/api/v4/files/file-b)\n![first](/api/v4/files/file-a)"));
        QVERIFY(!LocalAttachmentMarkdown::resolveForDelivery(rebound, {QStringLiteral("file-a")}, wire, error));
    }

    void pastedClipboardImagesAppearWithoutInlineMarkdown()
    {
        const OutgoingAttachmentItem image {
            QStringLiteral("bbccddaa-1234-1234-1234-112233445566"),
            QStringLiteral("/tmp/mattermost-qt-clipboard/clipboard-image.png")
        };
        const OutgoingAttachmentItem document {
            QStringLiteral("ccddeeff-1234-1234-1234-112233445566"),
            QStringLiteral("/tmp/document.pdf")
        };
        const auto prepared = ComposerPreviewMarkdown::prepare(
            QStringLiteral("Hello"), {image, document});
        QCOMPARE(prepared.markdown,
                 QStringLiteral("Hello\n\n![clipboard-image.png](/api/v4/files/")
                     + image.id + QStringLiteral(")"));
        QCOMPARE(prepared.imagePaths.size(), 1);
        QVERIFY(!prepared.imagePaths.contains(document.id));
    }

    void removedAttachmentsCannotBeResolved()
    {
        const QString orphan = LocalAttachmentMarkdown::image(
            QStringLiteral("missing"), QStringLiteral("abbc-1234"), 0);
        const auto prepared = ComposerPreviewMarkdown::prepare(orphan, {});
        QCOMPARE(prepared.markdown, orphan);
        QVERIFY(prepared.imagePaths.isEmpty());
    }
};

QTEST_MAIN(ComposerPreviewMarkdownTest)
#include "ComposerPreviewMarkdownTest.moc"
