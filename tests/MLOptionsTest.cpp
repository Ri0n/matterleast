#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QUuid>
#include <QUrl>

#include "options/MLOptions.h"
#include "options/ApplicationSettings.h"
#include "notifications/SoundPolicy.h"
#include "Settings.h"
#include "settings-form/SettingsForm.h"

using namespace Mattermost;

namespace {

QString uniqueOptionName(const QString& type)
{
    return QStringLiteral("tests/options/") + type + QLatin1Char('/')
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
}

template<typename T>
void verifyOption(const QString& type,
                  const T& initialValue,
                  const T& changedValue)
{
    const QString key = uniqueOptionName(type);
    auto* option = MLOptions::instance()->optionObject<T>(key, initialValue);
    auto* sameOption = MLOptions::instance()->optionObject<T>(key, changedValue);

    QCOMPARE(sameOption, option);
    QCOMPARE(option->value().template value<T>(), initialValue);

    QSignalSpy changed(option, &MLOptionObject::changed);
    option->setValue(QVariant::fromValue(changedValue));
    QCOMPARE(option->value().template value<T>(), changedValue);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.constFirst().constFirst().template value<T>(), changedValue);

    option->setValue(QVariant::fromValue(changedValue));
    QCOMPARE(changed.count(), 1);
}

} // namespace

class MLOptionsTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // MLOptions uses the application's native persistent-settings scope.
        // The real application sets both values in main.cpp before the first
        // settings access; the standalone test executable must do the same,
        // especially for the Windows registry backend.
        QCoreApplication::setOrganizationName(QStringLiteral("matterleast-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("ml-options-test"));
    }

    void emojiSettingsFollowTheirPurpose()
    {
        for (bool desktop : {false, true}) {
            ApplicationSettingsFeatures features;
            features.desktop = desktop;
            QObject owner;
            const auto fields = createApplicationSettings(&owner, features)->fields();
            QHash<QString, QString> pages;
            for (const auto& value : fields) {
                const auto field = value.toMap();
                pages.insert(field.value("key").toString(), field.value("page").toString());
            }
            QCOMPARE(pages.value(EMOJI_RENDER_CLASSIC), QStringLiteral("appearance"));
            QCOMPARE(pages.value(EMOJI_CONVERT_CLASSIC), QStringLiteral("composer"));
            QCOMPARE(pages.value(EMOJI_DEFAULT_SKIN_TONE), QStringLiteral("composer"));
            QCOMPARE(pages.value(EMOJI_DEFAULT_GENDER), QStringLiteral("composer"));
        }
    }

    void soundSettingsTransaction()
    {
        auto* options = MLOptions::instance();
        const auto previous = options->value<QString>(SoundThemeKey, QStringLiteral("system"));
        options->setValue<QString>(SoundThemeKey, QStringLiteral("system"));
        QObject owner;
        ApplicationSettingsFeatures features;
        features.desktop = true;
        auto* form = createApplicationSettings(&owner, features);
        QVERIFY(form->setValue(SoundThemeKey, QStringLiteral("soft")));
        QCOMPARE(options->value<QString>(SoundThemeKey), QStringLiteral("system"));
        QVERIFY(form->discard());
        QCOMPARE(form->values().value(SoundThemeKey).toString(), QStringLiteral("system"));
        QVERIFY(form->setValue(SoundThemeKey, QStringLiteral("soft")));
        QVERIFY(form->apply());
        QCOMPARE(options->value<QString>(SoundThemeKey), QStringLiteral("soft"));
        options->setValue<QString>(SoundThemeKey, previous);
    }

    void boolOption()
    {
        verifyOption<bool>(QStringLiteral("bool"), false, true);
    }

    void intOption()
    {
        verifyOption<int>(QStringLiteral("int"), 100, 125);
    }

    void doubleOption()
    {
        verifyOption<double>(QStringLiteral("double"), 10.5, 12.75);
    }

    void stringOption()
    {
        verifyOption<QString>(
            QStringLiteral("string"),
            QStringLiteral("first"),
            QStringLiteral("second"));
    }

    void variantOverloads()
    {
        const QString key = uniqueOptionName(QStringLiteral("variant"));
        auto* options = MLOptions::instance();

        options->setValue(key, QVariant(QStringLiteral("stored")));
        QCOMPARE(options->value(key, QVariant(QStringLiteral("default"))).toString(),
                 QStringLiteral("stored"));

        auto* observable = options->optionObject(
            key, QVariant(QStringLiteral("default")));
        QSignalSpy changed(observable, &MLOptionObject::changed);

        options->setValue(key, QVariant(QStringLiteral("updated")));
        QCOMPARE(observable->value().toString(), QStringLiteral("updated"));
        QCOMPARE(changed.count(), 1);
    }

    void declarativeEditingSession()
    {
        using SettingsForm::Form;
        const QVariantList fields{
            QVariantMap{{"key", "hard"}, {"type", "integer"}, {"default", 160},
                        {"minimum", 64}, {"maximum", 1024}},
            QVariantMap{{"key", "target"}, {"type", "integer"}, {"default", 128},
                        {"minimum", 32}, {"maximum", 1024}, {"maximumKey", "hard"}},
            QVariantMap{{"key", "enabled"}, {"type", "boolean"}, {"default", false},
                        {"page", "options"}, {"pageTitle", "Options"}},
            QVariantMap{{"key", "path"}, {"type", "string"}, {"default", QStringLiteral("old")},
                        {"enabledKey", "enabled"}, {"browse", "file"}, {"page", "options"}}
        };
        QVariantMap committed;
        Form form(fields, {}, [&](const QVariantMap& changes) {
            committed = changes;
            return true;
        });
        QCOMPARE(form.pages().size(), 2);
        QVERIFY(!form.enabled("path"));
        QVERIFY(!form.setValue("path", QStringLiteral("new")));
        QVERIFY(form.setValue("enabled", true));
        QVERIFY(form.enabled("path"));
        const auto localFile = QUrl::fromLocalFile(QDir::temp().filePath(QStringLiteral("example")));
        QVERIFY(form.setValue("path", localFile));
        QCOMPARE(form.values().value("path").toString(), localFile.toLocalFile());
        QVERIFY(form.setValue("hard", 80));
        QCOMPARE(form.values().value("target").toInt(), 80);
        QCOMPARE(form.maximum("target"), 80);
        QVERIFY(!form.setValue("hard", 10));
        QVERIFY(committed.isEmpty());
        form.reload();
        QCOMPARE(form.values().value("target").toInt(), 128);
        QVERIFY(form.setValue("hard", 96));
        QVERIFY(form.apply());
        QCOMPARE(committed, (QVariantMap{{"hard", 96}, {"target", 96}}));

        Form immediate(fields, {}, [](const QVariantMap&) { return false; }, true);
        QVERIFY(!immediate.setValue("enabled", true));
        QCOMPARE(immediate.values().value("enabled").toBool(), false);
    }

    void plainValueRoundTrip()
    {
        const QString key = uniqueOptionName(QStringLiteral("plain-byte-array"));
        const QByteArray first("first");
        const QByteArray second("second");
        auto* options = MLOptions::instance();

        QVERIFY(!options->contains(key));
        options->setValue(key, first);
        QVERIFY(options->contains(key));
        QCOMPARE(options->value<QByteArray>(key), first);

        auto* observable = options->optionObject<QByteArray>(key);
        QCOMPARE(observable->value().toByteArray(), first);

        QSignalSpy changed(observable, &MLOptionObject::changed);
        options->setValue(key, second);
        QCOMPARE(observable->value().toByteArray(), second);
        QCOMPARE(options->value<QByteArray>(key), second);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(changed.constFirst().constFirst().toByteArray(), second);
    }
};

QTEST_GUILESS_MAIN(MLOptionsTest)

#include "MLOptionsTest.moc"
