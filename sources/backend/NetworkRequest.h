/**
 * @file NetworkRequest.h
 * @brief
 * @author Lyubomir Filipov
 * @date Jan 23, 2022
 *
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

#include <QNetworkRequest>
#include <QString>

QT_BEGIN_NAMESPACE
class QHttpMultiPart;
QT_END_NAMESPACE

namespace Mattermost {

class NetworkSessionContext;

class NetworkRequest: public QNetworkRequest {
public:
    // Explicit HTTP identity for an independently authenticated session.
    NetworkRequest(const NetworkSessionContext& context, const QString& url,
                   bool useCache = false);
    NetworkRequest(const NetworkSessionContext& context,
                   const QString& urlRoot, const QString& url,
                   bool useCache = false);
	virtual ~NetworkRequest ();

    void setFormDataBoundary(QHttpMultiPart& body);

	//urls used
	static const QString mattermostMain;
	static const QString matterpoll;
};

} /* namespace Mattermost */
