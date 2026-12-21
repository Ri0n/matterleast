// SPDX-License-Identifier: MIT
#include "Composer.h"
#include "backend/Account.h"
#include "backend/AccountManager.h"
#include "backend/ConversationsManager.h"
#include "backend/PendingPostService.h"
#include "backend/Storage.h"
#include "backend/types/BackendChannel.h"
#include "backend/types/BackendPost.h"
#include <QTextBoundaryFinder>

namespace Mattermost {
namespace {
bool same(const DraftEntry& a, const DraftEntry& b)
{
    return a.key() == b.key() && a.updateAt == b.updateAt && a.message == b.message
        && a.replyToPostId == b.replyToPostId && a.attachmentPaths == b.attachmentPaths;
}
}

Composer::Composer(AccountManager& registry, Account& account, const QString& channel,
                   const QString& root, bool recovered)
    : manager(registry), owner(&account)
{
    auto& drafts = account.drafts();
    session.bind(drafts, channel, root);
    reload();
    if (recovered) nextDraft();
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, [this] { save(); emit changed(); });
    connect(&drafts, &DraftService::localStateChanged, this, &Composer::changed);
    connect(&drafts, &DraftService::draftsChanged, this, &Composer::reconcile);
    connect(&drafts, &DraftService::draftChanged, this, &Composer::reconcile);
    connect(&drafts, &DraftService::localStoreReady, this, &Composer::reconcile);
}

void Composer::reload()
{
    timer.stop();
    base = session.snapshot();
    buffer = base.message;
    cursor = buffer.size();
    conflict = edited = false;
    ++revision;
}

void Composer::reconcile()
{
    if (busy || session.updating() || !session.active()) return;
    const auto latest = session.snapshot();
    if (same(base, latest)) {
        if (conflict) {
            conflict = false;
            timer.start(250);
            emit changed();
        }
        return;
    }
    if (!edited) reload();
    else {
        timer.stop();
        conflict = true;
        remote = latest;
    }
    emit changed();
}

bool Composer::save(bool keepMine)
{
    timer.stop();
    if (busy || !session.active()) return false;
    if (!keepMine) reconcile();
    if (conflict || !edited) return !conflict;
    auto entry = base;
    entry.message = buffer;
    const QPointer<Composer> guard(this);
    const auto ticket = revision;
    const bool ok = session.update(entry);
    if (!guard || ticket != revision) return false;
    if (!ok) {
        error = tr("Cannot save draft");
        return false;
    }
    const auto latest = session.snapshot();
    if (latest.message != buffer || latest.attachmentPaths != entry.attachmentPaths
        || latest.replyToPostId != entry.replyToPostId) {
        reconcile();
        return false;
    }
    base = latest;
    return true;
}

bool Composer::flush()
{
    if (!save()) return false;
    session.flush();
    return true;
}

void Composer::nextDraft()
{
    if (!owner || !save()) return;
    if (edited) session.flush();
    QStringList keys;
    for (const auto& draft : owner->drafts().drafts())
        if (draft.isRecovered() && draft.channelId == base.channelId && draft.rootId == base.rootId)
            keys.append(draft.key());
    keys.sort();
    const int index = keys.indexOf(session.key()) + 1;
    if (index >= keys.size() || !session.selectDraft(keys[index], true)) session.selectOrdinary();
    reload();
    if (keys.isEmpty()) error = tr("No recovered messages");
}

void Composer::insert(const QString& value)
{
    if (busy || conflict) return;
    error.clear();
    if (buffer.size() + value.size() > 262144) {
        error = tr("Editor limit reached");
        return;
    }
    buffer.insert(cursor, value);
    cursor += value.size();
    ++revision;
    edited = true;
    timer.start(250);
}

void Composer::key(Terminal::Key input)
{
    using Key = Terminal::Key;
    if (busy) return;
    error.clear();
    if (conflict) {
        if (input != Key::Back && input != Key::Forward) return;
        if (!same(remote, session.snapshot())) return reconcile();
        if (input == Key::Forward) return reload();
        // The user confirmed this exact competing version. Keep our quote and files too.
        conflict = false;
        save(true);
        return;
    }
    if (input == Key::Submit) return send();
    if (input == Key::Tab) return nextDraft();
    if (input == Key::Enter) return insert("\n");
    if (input == Key::Home) cursor = 0;
    if (input == Key::End) cursor = buffer.size();
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, buffer);
    boundary.setPosition(cursor);
    if (input == Key::Left || input == Key::Backspace) {
        const int prev = boundary.toPreviousBoundary();
        if (prev < 0) return;
        if (input == Key::Backspace) {
            buffer.remove(prev, cursor - prev);
            cursor = prev;
            insert({});
        } else cursor = prev;
    } else if (input == Key::Right) {
        const int next = boundary.toNextBoundary();
        if (next >= 0) cursor = next;
    }
}

void Composer::send()
{
    if (!save()) return;
    if (!owner || manager.account(owner->id()) != owner.data()
        || owner->state() != AccountConnectionState::Connected || !owner->backend()
        || manager.isRetiring(owner->backend()) || !owner->storage()) {
        error = tr("Offline, draft retained");
        return;
    }
    auto* store = owner->storage();
    auto* room = store->getChannelById(base.channelId);
    if (!room || room->delete_at || &room->storage != store || store->channelMembershipUnconfirmed(base.channelId)) {
        error = tr("Channel unavailable");
        return;
    }
    if (!base.rootId.isEmpty()) {
        const auto* root = room->postIdToPost.value(base.rootId, nullptr);
        if (!root || root->isDeleted || root->hidden || !root->root_id.isEmpty() || root->channel_id != room->id) {
            error = tr("Thread unavailable");
            return;
        }
    }
    error = ComposerDraftSession::deliveryError(*room, base.message, base.replyToPostId,
                                                owner->conversations().maxPostSize());
    if (!error.isEmpty()) return;
    QList<PendingAttachment> files;
    for (const auto& path : base.attachmentPaths) files.append(PendingAttachment{{}, path, {}});
    auto& box = owner->outbox();
    const auto id = box.newPendingPostId();
    if (id.isEmpty()) {
        error = tr("Session unavailable");
        return;
    }
    const auto ticket = revision;
    const QPointer<Composer> guard(this);
    busy = true;
    const auto result = session.submit(box, *room, base, files, id);
    if (!guard) return;
    busy = false;
    if (ticket != revision) return;
    if (!result.accepted()) {
        error = result.error;
        return;
    }
    reload();
    emit queued();
}

void Composer::paint(Terminal& terminal, Terminal::Frame& frame, int x, int width, int height)
{
    using Style = Terminal::Style;
    using State = DraftService::LocalState;
    const int bottom = terminal.size().height() - 2;
    const auto state = owner ? owner->drafts().localState() : State::MemoryOnly;
    QString info = timer.isActive() ? tr("Editing") : state == State::Saved ? tr("Saved locally")
        : state == State::Ready ? tr("Ready") : state == State::WaitingForKey ? tr("Waiting for key")
        : state == State::MemoryOnly ? tr("Memory only") : tr("Local save failed");
    if (base.isRecovered()) info.prepend(tr("Delivery unknown! "));
    if (!base.replyToPostId.isEmpty()) info.prepend(tr("Quote "));
    if (!base.attachmentPaths.isEmpty()) info.prepend(tr("%1 files ").arg(base.attachmentPaths.size()));
    if (!error.isEmpty()) info = error;
    if (conflict) info = tr("Other draft: ") + remote.message;
    frame.append({x, bottom - height, width, tr("INSERT  ") + info, Style::Warning});
    const auto lines = terminal.wrap(QString(buffer).insert(cursor, QChar(0x258f)), width);
    const int row = terminal.wrap(buffer.left(cursor) + QChar(0x258f), width).size() - 1;
    const int start = qMax(0, row - height + 2);
    for (int i = start; i < lines.size() && i < start + height - 1; ++i)
        frame.append({x, bottom - height + 1 + i - start, width, lines[i], Style::Normal});
    frame.append({0, bottom + 1, terminal.size().width(), conflict
        ? tr(" F7 Keep mine   F8 Load other draft")
        : tr(" F4/^S Send  Enter Newline  Esc Back  Tab Cycle recovered"), Style::Title});
}
} // namespace Mattermost
