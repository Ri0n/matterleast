// SPDX-License-Identifier: MIT
#include "UserProfileModel.h"

#include <QDateTime>
#include <QTimeZone>
#include <QLocale>
#include "backend/Account.h"
#include "backend/Backend.h"
#include "backend/Storage.h"
#include "backend/UserProfileService.h"
#include "backend/CustomStatusPresets.h"
#include "backend/CustomStatusValidation.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendUser.h"
#include "backend/types/UserCustomStatus.h"

namespace Mattermost {

UserProfileModel::UserProfileModel(QObject* parent) : QObject(parent) {}

Account* UserProfileModel::account() const { return _owner.data(); }

const BackendUser* UserProfileModel::user() const
{
    return _owner && !_userId.isEmpty() ? _owner->storage()->getUserById(_userId) : nullptr;
}

bool UserProfileModel::online() const
{
    return _owner && _session && _owner->backend() == _session.data()
        && _owner->state() == AccountConnectionState::Connected && !_session->networkSession().retired();
}

bool UserProfileModel::canOpenConversation() const
{
    const auto* profile = user();
    if (!profile || profile->delete_at)
        return false;
    const auto* channel = _owner->storage()->getDirectChannelByUserId(_userId);
    return (channel && !channel->delete_at && !_owner->storage()->channelMembershipUnconfirmed(channel->id))
        || online();
}

void UserProfileModel::refresh()
{
    ++_revision;
    emit changed();
}

void UserProfileModel::clear()
{
    ++_generation;
    cancelConversation();
    if (_owner)
        disconnect(_owner.data(), nullptr, this, nullptr);
    if (_observed)
        disconnect(_observed.data(), nullptr, this, nullptr);
    delete _sessionContext;
    _sessionContext = nullptr;
    _owner.clear();
    _session.clear();
    _observed.clear();
    _userId.clear();
    _attributes.clear();
    refresh();
}

void UserProfileModel::open(Account& owner, const QString& userId)
{
    clear();
    if (userId.isEmpty())
        return;
    _owner = &owner;
    _userId = userId;
    connect(&owner, &Account::retainedDataClearing, this, &UserProfileModel::clear);
    connect(&owner, &QObject::destroyed, this, &UserProfileModel::clear);
    connect(&owner, &Account::sessionChanged, this, [this](Backend*) { bindSession(); });
    connect(&owner, &Account::stateChanged, this, [this] {
        if (!online())
            cancelConversation();
        refresh();
    });
    observeUser();
    bindSession();
}

void UserProfileModel::observeUser()
{
    auto* stored = _owner ? _owner->storage()->getUserById(_userId) : nullptr;
    if (_observed.data() != stored) {
        if (_observed)
            disconnect(_observed.data(), nullptr, this, nullptr);
        _observed = stored;
        if (stored) {
            connect(stored, &BackendUser::onStatusChanged, this, &UserProfileModel::refresh);
            connect(stored, &BackendUser::onCustomStatusChanged, this, &UserProfileModel::refresh);
            connect(stored, &BackendUser::onAvatarChanged, this, &UserProfileModel::refresh);
            const auto id = _userId;
            const QPointer<Account> owner(_owner);
            connect(stored, &QObject::destroyed, this, [this, owner, id] {
                if (owner && _owner == owner && _userId == id)
                    observeUser();
            }, Qt::QueuedConnection);
        }
    }
    refresh();
}

void UserProfileModel::bindSession()
{
    ++_generation;
    cancelConversation();
    delete _sessionContext;
    _sessionContext = nullptr;
    _session = _owner ? _owner->backend() : nullptr;
    _attributes.clear();
    refresh();
    if (!_session || _session->networkSession().retired())
        return;
    _sessionContext = new QObject(this);
    auto* context = _sessionContext;
    const QPointer<UserProfileModel> guard(this);
    const QPointer<QObject> contextGuard(context);
    const QPointer<Backend> session(_session);
    connect(session.data(), &Backend::sessionEnding, context, [this] {
        ++_generation;
        cancelConversation();
        _session.clear();
        _attributes.clear();
        refresh();
    });
    connect(session.data(), &QObject::destroyed, context, [this] {
        ++_generation;
        cancelConversation();
        _session.clear();
        _attributes.clear();
        refresh();
    });
    auto& service = UserProfileService::instance(*session);
    connect(&service, &UserProfileService::profileResolved, context,
        [this](const QString& id) { if (id == _userId && online()) observeUser(); });
    const auto id = _userId;
    service.retrieveProfileAttributes(id, [guard, contextGuard, session, id](QVariantList rows) {
        if (!guard || !contextGuard || !session || guard->_session != session || guard->_userId != id)
            return;
        guard->_attributes = std::move(rows);
        guard->refresh();
    });
    service.ensureUser(id, [guard, contextGuard, session, id](const BackendUser*) {
        if (!guard || !contextGuard || !session || guard->_session != session || guard->_userId != id)
            return;
        guard->observeUser();
        if (guard && contextGuard && session && guard->_session == session)
            UserProfileService::instance(*session).ensureStatuses({id});
    });
}

QString UserProfileModel::localTime() const
{
    const auto* profile = user();
    if (!profile)
        return {};
    const auto& timezone = profile->timezone;
    const auto zoneId = timezone.useAutomaticTimezone ? timezone.automaticTimezone : timezone.manualTimezone;
    const QTimeZone zone(zoneId.toUtf8());
    if (!zone.isValid())
        return {};
    const auto now = QDateTime::currentDateTimeUtc().toTimeZone(zone);
    const int offset = now.offsetFromUtc();
    const int minutes = qAbs(offset) / 60;
    const auto utc = QStringLiteral("UTC%1%2:%3").arg(offset < 0 ? QLatin1Char('-') : QLatin1Char('+'))
        .arg(minutes / 60, 2, 10, QLatin1Char('0')).arg(minutes % 60, 2, 10, QLatin1Char('0'));
    return QLocale().toString(now.time(), QLocale::ShortFormat) + QStringLiteral(" (") + utc + QLatin1Char(')');
}

QVariantMap UserProfileModel::details() const
{
    const auto* profile = user();
    if (!profile)
        return {};
    const auto& custom = profile->props.customStatus;
    const bool expired = UserCustomStatus::isExpired(*profile);
    return {{"id", profile->id}, {"name", profile->getDisplayName()},
        {"username", profile->username}, {"nickname", profile->nickname},
        {"position", profile->position}, {"email", profile->email},
        {"attributes", _attributes},
        {"presence", profile->status}, {"emoji", UserCustomStatus::name(*profile)},
        {"statusText", UserCustomStatus::text(*profile)},
        {"duration", expired ? QString() : custom.duration},
        {"expiry", expired ? QString() : custom.expiresAt},
        {"own", _owner->storage()->loginUser == profile},
        {"canOpenConversation", canOpenConversation()}, {"online", online()}};
}

Backend* UserProfileModel::ownSession() const
{
    const auto* profile = user();
    return online() && profile && _owner->storage()->loginUser == profile ? _session.data() : nullptr;
}

UserProfileModel::Result UserProfileModel::completion(const QString& request)
{
    const QPointer<UserProfileModel> guard(this);
    const auto generation = _generation;
    const auto accountId = _owner ? _owner->id() : QString();
    const auto id = _userId;
    return [guard, generation, accountId, id, request](bool success, const QString& error) {
        if (guard && guard->_generation == generation && guard->ownSession())
            emit guard->actionFinished(accountId, id, request, success, error);
    };
}

void UserProfileModel::fail(const QString& request, const QString& reason)
{
    const auto accountId = _owner ? _owner->id() : QString();
    const auto userId = _userId;
    emit actionFinished(accountId, userId, request, false, reason);
}

void UserProfileModel::setAvailability(const QString& request, const QString& availability)
{
    if (auto* session = ownSession())
        session->setOwnAvailability(availability, completion(request));
    else
        fail(request, tr("Profile is no longer available."));
}

void UserProfileModel::applyCustomStatus(Backend& session, const BackendUserCustomStatus& status, Result done)
{
    if (!hasCustomStatusContent(status.emoji, status.text)) {
        session.clearOwnCustomStatus(std::move(done));
        return;
    }
    if (status.duration == QLatin1String("date_and_time")) {
        const auto date = QDateTime::fromString(status.expiresAt, Qt::ISODate);
        if (!date.isValid() || date <= QDateTime::currentDateTimeUtc()) {
            if (done) done(false, tr("Choose a future date and time."));
            return;
        }
    }
    session.setOwnCustomStatus(status.emoji, status.text, status.duration, status.expiresAt, std::move(done));
}

void UserProfileModel::setCustomStatus(const QString& request, const QString& emoji, const QString& text,
                                      const QString& duration, const QString& expiry)
{
    if (auto* session = ownSession())
        applyCustomStatus(*session, {emoji, text, duration, expiry}, completion(request));
    else
        fail(request, tr("Profile is no longer available."));
}

void UserProfileModel::requestRecentStatuses(const QString& request)
{
    auto* session = ownSession();
    if (!session)
        return;
    const QPointer<UserProfileModel> guard(this);
    const auto generation = _generation;
    session->retrieveRecentCustomStatuses([guard, generation, request](QVector<BackendUserCustomStatus> statuses) {
        if (!guard || guard->_generation != generation || !guard->ownSession())
            return;
        QVariantList rows;
        for (const auto& status : statuses)
            rows.append(QVariantMap{{"emoji", status.emoji}, {"text", status.text},
                                    {"duration", status.duration}, {"expiry", status.expiresAt}});
        emit guard->recentStatusesReceived(guard->_owner->id(), guard->_userId, request, rows);
    });
}

void UserProfileModel::removeRecentStatus(const QString& request, const QVariantMap& row)
{
    if (auto* session = ownSession()) {
        session->removeRecentCustomStatus({row.value("emoji").toString(), row.value("text").toString(),
            row.value("duration").toString(), row.value("expiry").toString()}, completion(request));
    } else {
        fail(request, tr("Profile is no longer available."));
    }
}

QVariantList UserProfileModel::customStatusSuggestions(const QVariantList& recent) const
{
    QVector<BackendUserCustomStatus> statuses;
    for (const auto& item : recent) {
        BackendUserCustomStatus status;
        status.text = item.toMap().value("text").toString();
        statuses.append(status);
    }
    QVariantList result;
    for (const auto& preset : customStatusPresets()) {
        const auto& status = preset.status;
        if (!isRecentCustomStatusPreset(status, statuses))
            result.append(QVariantMap{{"emoji", status.emoji}, {"text", status.text}, {"duration", status.duration}});
    }
    return result;
}

QString UserProfileModel::profileExpiry(const QString& localDateTime) const
{
    const auto parsed = QDateTime::fromString(localDateTime, QStringLiteral("yyyy-MM-dd HH:mm"));
    if (!parsed.isValid() || parsed.toString(QStringLiteral("yyyy-MM-dd HH:mm")) != localDateTime
        || parsed <= QDateTime::currentDateTime())
        return {};
    return parsed.toUTC().toString(Qt::ISODateWithMs);
}

void UserProfileModel::cancelConversation()
{
    ++_conversationGeneration;
    if (_conversationPending) {
        _conversationPending = false;
        refresh();
    }
}

void UserProfileModel::finishConversation(const QString& request, const QString& channel)
{
    // Copy semantic IDs: a successful action may close the popup synchronously.
    const auto accountId = _owner->id();
    const auto userId = _userId;
    const auto destination = channel;
    const QPointer<UserProfileModel> guard(this);
    _conversationPending = false;
    refresh();
    if (!guard)
        return;
    emit actionFinished(accountId, userId, request, true, {});
    if (guard)
        emit guard->conversationReady(accountId, destination);
}

void UserProfileModel::requestConversation(const QString& request)
{
    if (_conversationPending)
        return;
    if (request.isEmpty() || !canOpenConversation()) {
        fail(request, tr("Conversation is not available."));
        return;
    }
    const auto generation = ++_conversationGeneration;
    if (auto* channel = _owner->storage()->getDirectChannelByUserId(_userId)) {
        if (!channel->delete_at && !_owner->storage()->channelMembershipUnconfirmed(channel->id)) {
            finishConversation(request, channel->id);
            return;
        }
    }
    const QPointer<UserProfileModel> guard(this);
    _conversationPending = true;
    refresh();
    if (!guard || !_conversationPending || _conversationGeneration != generation || !online() || !user())
        return;
    _session->createDirectChannelDetailed(*user(),
        [guard, generation, request](BackendChannel* channel, const QString& error) {
            if (!guard || guard->_conversationGeneration != generation || !guard->online())
                return;
            if (channel)
                guard->finishConversation(request, channel->id);
            else {
                guard->_conversationPending = false;
                guard->refresh();
                if (guard)
                    guard->fail(request, error.isEmpty() ? tr("Could not open conversation.") : error);
            }
        });
}
}
