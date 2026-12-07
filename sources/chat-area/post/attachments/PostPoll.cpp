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

#include "PostPoll.h"
#include "ui_PostPoll.h"

#include <QPushButton>
#include <QSizePolicy>

#include "backend/Backend.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPoll.h"
#include "backend/types/BackendPost.h"
#include "chat-area/ChatArea.h"
#include "chat-area/post/PostStructuredProjection.h"

namespace Mattermost {
namespace {

QString pollActionTeamContextId(QWidget* origin, Backend& backend, const BackendPost& post)
{
	if (BackendChannel* actionChannel = backend.getStorage().getChannelById(post.channel_id)) {
		if (actionChannel->team) {
			return actionChannel->team->id;
		}
	}

	for (QWidget* widget = origin; widget; widget = widget->parentWidget()) {
		auto* area = qobject_cast<ChatArea*>(widget);
		if (!area) {
			continue;
		}

        const QString teamId = area->teamContextId();
        if (!teamId.isEmpty()) {
            return teamId;
        }
		break;
	}

	const auto& teams = backend.getStorage().teams;
	return teams.empty() ? QString() : teams.begin()->second.id;
}

void sendPollAction(Backend& backend, QWidget* origin,
                    const BackendPost& post, const QString& actionId)
{
	backend.sendPostAction(post, actionId, pollActionTeamContextId(origin, backend, post));
}

} // namespace

PostPoll::PostPoll(Backend* backend, const BackendPost& post, BackendPoll& poll, QWidget* parent)
:QFrame(parent)
,ui_(new Ui::PostPoll)
,poll_(&poll)
{
	ui_->setupUi(this);

	ui_->titleLabel->setText (poll.title);

	QString text (poll.text.toHtmlEscaped ());
	text.replace("---\n", "");
	text.replace("\n", "<br>");

	//replace stars with bold tags
	QString replacements[2] = { "<b>", "</b>" };
	int replacementIdx = 0;

	int start = 0;
	int pos = text.indexOf("**", start);

	while (pos != -1) {
		text.replace (pos, 2, replacements[(replacementIdx++) % 2]);
		start = pos + 2;
		pos = text.indexOf("**", start);
	}

	ui_->textLabel->setText (text);

	for (const auto& option: poll.options) {
		QPushButton* pushButton = new QPushButton (option.name, this);
		pushButton->setMinimumHeight(30);
		pushButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		pushButton->setToolTip (option.voters);

		if (poll.hasEnded) {
			pushButton->setDisabled (true);
		}

		ui_->verticalLayout->addWidget(pushButton);

		// Keep this vector aligned 1:1 with BackendPoll::options. Poll metadata
		// reports indices in that full option array, which also contains admin
		// actions. Storing only voting buttons here made those indices diverge and
		// caused QList::operator[] assertions on valid metadata.
		optionButtons_.push_back(pushButton);

		const QString actionId = option.actionID;
		connect(pushButton, &QPushButton::released, this,
		        [this, &post, actionId] {
            if (backend_ && poll_ && (isPollVoteAction(*poll_, actionId)
                || isPollManagementActionAllowed(*poll_, actionId)))
                sendPollAction(*backend_, this, post, actionId);
		});

		if (!actionId.isEmpty() && !actionId.startsWith(QStringLiteral("vote"))) {
			QPalette pal = pushButton->palette();
			pal.setColor (QPalette::Button, QColor(Qt::darkGray));
			pushButton->setPalette (pal);
		}

		pushButton->setProperty("pollActionId", actionId);
	}

	// Use this PostPoll as the QObject connection context. The BackendPoll model
	// can outlive a materialized PostWidget, so a context-less lambda capturing
	// this would otherwise run after the poll widget had been evicted.
	connect(&poll, &BackendPoll::onMetadataUpdated, this, &PostPoll::refreshButtons);

	// Request metadata only after the buttons and the lifetime-safe callback are
	// in place. This also removes a needless race with very fast/local responses.
    setSession(backend);
}

void PostPoll::setSession(Backend* session)
{
    if (backend_ == session && session) return;
    backend_ = session;
    refreshButtons();
    if (session && poll_ && !poll_->id.isEmpty())
        session->retrievePollMetadata(*poll_);
}

void PostPoll::refreshButtons()
{
    if (!poll_)
        return;
    for (int i = 0; i < optionButtons_.size(); ++i) {
        auto* button = optionButtons_.at(i);
        const auto action = button->property("pollActionId").toString();
        const bool vote = isPollVoteAction(*poll_, action);
        const bool management = isPollManagementActionAllowed(*poll_, action);
        button->setVisible(poll_->hasEnded || vote || management);
        button->setEnabled(backend_ && (vote || management));
        QFont font = button->font();
        font.setBold(poll_->metadata.ownVoteOptions.contains(static_cast<uint32_t>(i)));
        button->setFont(font);
    }
    ui_->verticalLayout->invalidate();
    updateGeometry();
    if (auto* parent = parentWidget())
        parent->updateGeometry();
}

PostPoll::~PostPoll()
{
    delete ui_;
}

} /* namespace Mattermost */
