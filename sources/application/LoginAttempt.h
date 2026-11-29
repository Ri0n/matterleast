/**
 * Copyright 2021, 2022 Lyubomir Filipov
 *
 * This file is part of Mattermost-QT.
 *
 * Mattermost-QT is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * Mattermost-QT is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with Mattermost-QT. if not, see https://www.gnu.org/licenses/.
 */

#pragma once

#include <QObject>
#include <QPointer>
#include "backend/types/BackendLoginData.h"

namespace Mattermost {

class Backend;

// One interactive credential attempt on an AccountManager-owned candidate.
// Authentication, session identity and persistence remain in Backend and
// AccountManager; the frontend never receives an authentication token.
class LoginAttempt final : public QObject
{
    Q_OBJECT
public:
    enum class CredentialError { None, InvalidServer, MissingCredentials };
    Q_ENUM(CredentialError)

    explicit LoginAttempt(Backend& candidate, QObject* parent = nullptr);
    ~LoginAttempt() override;

    static CredentialError validate(const BackendLoginData& credentials);
    bool inProgress() const { return _state == State::InProgress; }
    bool start(const BackendLoginData& credentials);
    void cancel();

signals:
    void started();
    void authenticated(const QString& loginName);
    void failed();
    void networkError(uint32_t number, const QString& text);
    void httpError(uint32_t number, const QString& text);

private:
    enum class State { Idle, InProgress, Succeeded };
    QPointer<Backend> _candidate;
    State _state = State::Idle;
};

} // namespace Mattermost
