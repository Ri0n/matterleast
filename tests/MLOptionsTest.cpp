#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QUuid>
#include <QUrl>
#include <QScopeGuard>

#include "options/MLOptions.h"
#include "options/ApplicationSettings.h"
#include "notifications/SoundTheme.h"
#include "options/AppearanceCatalog.h"
#include "options/AppearanceScheme.h"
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

    void unreadConversationThreadSettingIsShared()
    {
        auto* options = MLOptions::instance();
        auto* option = options->optionObject<bool>(OPEN_UNREAD_CONVERSATION_THREAD,
                                                   OPEN_UNREAD_CONVERSATION_THREAD_DEFAULT);
        const auto previous = option->value();
        const auto restore = qScopeGuard([&] { option->setValue(previous); });
        for (bool desktop : {false, true}) {
            option->setValue(true);
            QObject owner;
            ApplicationSettingsFeatures features;
            features.desktop = desktop;
            auto* form = createApplicationSettings(&owner, features);
            const QString key = QString::fromLatin1(OPEN_UNREAD_CONVERSATION_THREAD);
            QVERIFY(form->values().contains(key));
            QCOMPARE(form->values().value(key).toBool(), true);
            QVERIFY(form->setValue(key, false));
            QCOMPARE(option->value().toBool(), true);
            QVERIFY(form->apply());
            QCOMPARE(option->value().toBool(), false);
            QCOMPARE(createApplicationSettings(&owner, features)->values().value(key).toBool(), false);
        }
    }

    void soundSettingsTransaction()
    {
        const auto key = soundModeKey(SoundEvent::Sent);
        auto* options = MLOptions::instance();
        const auto previous = options->value<QString>(key, QStringLiteral("off"));
        options->setValue<QString>(key, QStringLiteral("off"));
        QObject owner;
        ApplicationSettingsFeatures features;
        features.desktop = true;
        auto* form = createApplicationSettings(&owner, features);
        QVERIFY(form->setValue(key, QStringLiteral("theme")));
        QCOMPARE(options->value<QString>(key), QStringLiteral("off"));
        QVERIFY(form->discard());
        QCOMPARE(form->values().value(key).toString(), QStringLiteral("off"));
        QVERIFY(form->setValue(key, QStringLiteral("theme")));
        QVERIFY(form->apply());
        QCOMPARE(options->value<QString>(key), QStringLiteral("theme"));
        options->setValue<QString>(key, previous);
    }

    void customSchemeCatalogAndSettingsTransaction()
    {
        const QJsonObject colors{{"window", "#112233"}, {"surface", "#112233"},
            {"header", "#112233"}, {"headerText", "#ffffff"}, {"text", "#ffffff"},
            {"muted", "#999999"}, {"placeholder", "#888888"}, {"link", "#ffffff"},
            {"accent", "#224466"}, {"accentText", "#ffffff"}, {"divider", "#888888"},
            {"avatar", "#888888"}};
        const QJsonObject entry{{"name", "Test scheme"}, {"dark", true}, {"colors", colors},
            {"chat", QJsonObject{{"background", "#112233"}, {"incoming", "#223344"},
                {"outgoing", "#334455"}, {"patternOpacity", 0.12}}}};
        AppearanceCatalog catalog;
        const QString id = QStringLiteral("custom-test");
        QVERIFY(!catalog.setEntry(QStringLiteral("default"), entry));
        QVERIFY(catalog.setEntry(id, entry));
        QVERIFY(catalog.setEntry(QStringLiteral("nordic"), entry));
        const auto restored = AppearanceCatalog::fromJson(catalog.toJson());
        QCOMPARE(restored.entry(id), entry);
        QCOMPARE(restored.name(id), QStringLiteral("Test scheme"));
        QVERIFY(restored.dark(id));
        QVERIFY(restored.ids().contains(QStringLiteral("nordic")));
        auto bad = entry;
        bad.insert("chat", QJsonObject{});
        QVERIFY(!catalog.setEntry(id, bad));
        QCOMPARE(catalog.entry(id), entry);
        QVERIFY(!catalog.setEntry(QStringLiteral("custom-invalid\n"), entry));
        auto invalidColor = colors;
        invalidColor.insert("window", "#112233\n");
        bad = entry;
        bad.insert("colors", invalidColor);
        QVERIFY(!catalog.setEntry(id, bad));

        auto* options = MLOptions::instance();
        const auto oldCatalog = options->value<QString>(APPEARANCE_CUSTOM_SCHEMES);
        const auto oldScheme = options->value<QString>(APPEARANCE_SYSTEM_DARK_SCHEME, QStringLiteral("default"));
        const auto oldMode = options->value<QString>(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        options->setValue(APPEARANCE_DESKTOP_MODE, QStringLiteral("default"));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, QString());
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, QStringLiteral(""));
        ApplicationSettingsFeatures features;
        features.desktop = true;
        QObject owner;
        auto* form = createApplicationSettings(&owner, features);
        QVERIFY(form->updateChoices(applicationSchemeChoices(catalog, true),
            {{APPEARANCE_CUSTOM_SCHEMES, catalog.toJson()}}));
        QVERIFY(form->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, id));
        QCOMPARE(options->value<QString>(APPEARANCE_SYSTEM_DARK_SCHEME), id);
        QVERIFY(AppearanceCatalog::current().contains(id));
        QVERIFY(form->discard());
        QVERIFY(options->value<QString>(APPEARANCE_SYSTEM_DARK_SCHEME).isEmpty());
        QVERIFY(!AppearanceCatalog::current().contains(id));
        QVERIFY(!form->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, id));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, oldCatalog);
        options->setValue(APPEARANCE_SYSTEM_DARK_SCHEME, oldScheme);
        options->setValue(APPEARANCE_DESKTOP_MODE, oldMode);

        // A user can reclassify the editable Light scheme. The forced fallback
        // must still be light, not the overridden dark palette.
        QVERIFY(catalog.setEntry(QStringLiteral("light"), entry));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, catalog.toJson());
        const auto fallback = AppearanceScheme::desktopEffectiveScheme(QStringLiteral("light"), {}, {}, true);
        QCOMPARE(fallback, QStringLiteral("builtin-light"));
        QVERIFY(AppearanceScheme::isManualScheme(fallback));
        QVERIFY(!AppearanceScheme::isDarkScheme(fallback));
        options->setValue(APPEARANCE_CUSTOM_SCHEMES, oldCatalog);
    }

    void desktopAppearanceModeSelectsOnlyItsMappedPalette()
    {
        using namespace AppearanceScheme;
        const QString light = QStringLiteral("lavender");
        const QString dark = QStringLiteral("twilight");
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("default"), light, dark, false), light);
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("default"), light, dark, true), dark);
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("light"), light, dark, true), light);
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("dark"), light, dark, false), dark);
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("dark"), light, QStringLiteral("default"), false),
                 QStringLiteral("dark"));
        QCOMPARE(desktopEffectiveScheme(QStringLiteral("light"), dark, light, false), QStringLiteral("light"));
        for (const bool nativeDark : {false, true}) {
            QCOMPARE(desktopEffectiveScheme(QStringLiteral("default"), {}, {}, nativeDark), QStringLiteral("default"));
            QCOMPARE(desktopEffectiveScheme(QStringLiteral("light"), {}, {}, nativeDark), QStringLiteral("light"));
            QCOMPARE(desktopEffectiveScheme(QStringLiteral("dark"), {}, {}, nativeDark), QStringLiteral("dark"));
            QCOMPARE(desktopEffectiveScheme(QStringLiteral("dark"), light, QStringLiteral("missing"), nativeDark), QStringLiteral("dark"));
        }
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
