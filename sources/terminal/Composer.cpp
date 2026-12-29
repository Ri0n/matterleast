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
#include <QThread>
#include <QFileInfo>
#include <QDateTime>
#include "widgets/TextCompletionRange.h"
#include "backend/Backend.h"
#include "backend/PostLengthPolicy.h"
#include "backend/PostCreateService.h"
#include "chat-area/QuotedReplyFormat.h"
#include "chat-area/outgoing-post/MentionAutocomplete.h"

namespace Mattermost {
namespace {
bool sameContent(const DraftEntry& a, const DraftEntry& b)
{
    return a.key() == b.key() && a.message == b.message
        && a.replyToPostId == b.replyToPostId && a.attachmentPaths == b.attachmentPaths;
}
}

Composer::Composer(AccountManager& registry, Account& account, const QString& channel,
                   const QString& root, bool recovered)
    : manager(registry), owner(&account)
{
    auto& drafts = account.drafts();
    session.bind(drafts, channel, root);
    if (auto* room = account.storage()->getChannelById(channel))
        completion = new ComposerAutocomplete(account, *room, {}, root, [this] { emit changed(); }, this);
    reload();
    if (recovered) nextDraft();
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, [this] { save(); emit changed(); });
    connect(&drafts, &DraftService::localStateChanged, this, &Composer::changed);
    connect(&drafts, &DraftService::draftsChanged, this, &Composer::reconcile);
    connect(&drafts, &DraftService::draftChanged, this, &Composer::reconcile);
    connect(&drafts, &DraftService::localStoreReady, this, &Composer::reconcile);
}

Composer::~Composer()
{
    if (importing) importing->store(false);
}

void Composer::selectDraft(const QString& key)
{
    if (session.selectDraft(key)) reload();
    else error = tr("Draft unavailable");
}

void Composer::quote(const QString& key)
{
    base.replyToPostId = key;
    edited = true;
    // Preserve the unmodified snapshot for comparison until the quote is installed.
    auto draft = base;
    base = session.snapshot();
    if (session.update(draft)) reload();
}

void Composer::beginEdit(const BackendPost& post)
{
    editId = post.id;
    original = post.message;
    editFiles = PostCreateService::captureEdit(post, {}).fileIds;
    buffer = QuotedReplyFormat::stripFallback(original);
    cursor = buffer.size();
}

void Composer::sendEdit(BackendChannel& room)
{
    const auto* post = room.postIdToPost.value(editId, nullptr);
    if (!post || !post->isOwnPost() || post->message != original || post->channel_id != base.channelId
        || (base.rootId.isEmpty() ? !post->root_id.isEmpty() : post->id != base.rootId && post->root_id != base.rootId)
        || PostCreateService::captureEdit(*post, {}).fileIds != editFiles) {
        error = tr("Original message changed");
        return;
    }
    const auto request = PostCreateService::captureEdit(*post, buffer);
    error = PostLengthPolicy::deliveryError(request.wireMessage, owner->conversations().maxPostSize());
    if (!error.isEmpty()) return;
    busy = true;
    owner->backend()->postCreator().editPost(request, [guard = QPointer<Composer>(this)](BackendPost* result) {
        if (!guard) return;
        guard->busy = false;
        if (result && result->id == guard->editId) emit guard->editApplied();
        else {
            guard->error = tr("Edit failed. Retry or Esc.");
            emit guard->changed();
        }
    });
}

void Composer::complete()
{
    if (!completion) return;
    suggestion = 0;
    const QStringList triggers{"@", "~", ":"};
    const auto range = textCompletionRange(buffer, cursor, triggers);
    trigger.clear();
    if (!range.valid()) return completion->clear();
    trigger = triggers.at(range.ruleIndex);
    completionStart = range.queryStart;
    completionEnd = range.queryEnd;
    completion->setQuery(trigger, range.query);
}

void Composer::attach(const QString& source, bool pasted)
{
    if (importing || !owner || !save()) return;
    if (base.attachmentPaths.size() >= PostLengthPolicy::MaxAttachments
        || (!pasted && (!QFileInfo(source).isFile() || !QFileInfo(source).isReadable()))) {
        error = tr("Unreadable file or too many attachments");
        return;
    }
    const auto limits = owner->storage()->attachmentLimits();
    struct Import {
        QString path, error;
        ~Import() { if (!path.isEmpty()) AttachmentUploadService::removeManagedLocalFile(path); }
    };
    const auto result = std::make_shared<Import>();
    importing = std::make_shared<std::atomic_bool>(true);
    importPercent = std::make_shared<std::atomic_int>(-1);
    connect(&importRefresh, &QTimer::timeout, this, &Composer::changed, Qt::UniqueConnection);
    importRefresh.start(120);
    auto* worker = QThread::create([result, source, pasted, limits, running = importing, percent = importPercent] {
        const QFileInfo before(source);
        const auto size = pasted ? 0 : before.size();
        const auto modified = pasted ? QDateTime{} : before.lastModified();
        result->path = pasted ? AttachmentUploadService::storePastedText(source, result->error, limits)
            : AttachmentUploadService::importLocalFile(source, result->error, [running] { return running->load(); }, limits,
                [percent, size](qint64 done) {
                    if (size > 0) percent->store(int(qMin(100.0, 100.0 * done / size)));
                });
        if (!pasted && !result->path.isEmpty()) {
            const QFileInfo after(source);
            if (!after.isFile() || size != after.size() || modified != after.lastModified()) {
                AttachmentUploadService::removeManagedLocalFile(result->path);
                result->path.clear();
                result->error = tr("File changed during import");
            }
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, result, key = session.key()] {
        const bool active = importing && importing->load();
        importRefresh.stop();
        importing.reset();
        if (!active || !owner || !session.active() || session.key() != key) return;
        if (result->path.isEmpty()) error = result->error.isEmpty() ? tr("Import failed") : result->error;
        else if (save()) {
            auto draft = base;
            draft.attachmentPaths.append(result->path);
            if (session.update(draft)) {
                result->path.clear();
                base = session.snapshot();
                edited = true;
            } else error = tr("Could not attach file");
        }
        emit changed();
    });
    worker->start();
}

void Composer::reload()
{
    timer.stop();
    trigger.clear();
    if (completion) completion->clear();
    base = session.snapshot();
    buffer = base.message;
    cursor = buffer.size();
    conflict = edited = false;
    ++revision;
}

void Composer::reconcile()
{
    if (!editId.isEmpty() || busy || session.updating() || !session.active()) return;
    const auto latest = session.snapshot();
    if (sameContent(base, latest)) {
        // A server acknowledgement can advance updateAt without changing the draft.
        // Keep newer, unsaved keystrokes in buffer while adopting the new revision.
        base = latest;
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
    if (!editId.isEmpty()) return true;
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
    if (importing) importing->store(false);
    if (!save()) return false;
    if (editId.isEmpty()) session.flush();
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

void Composer::insert(const QString& value, bool paste)
{
    if (paste && editId.isEmpty() && owner && !busy && !conflict
        && !PostLengthPolicy::deliveryError(buffer + value, owner->conversations().maxPostSize()).isEmpty())
        return attach(value, true);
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
    if (editId.isEmpty()) timer.start(250);
    if (owner && owner->backend() && !manager.isRetiring(owner->backend())) {
        if (auto* room = owner->storage()->getChannelById(base.channelId))
            owner->backend()->publishUserTyping(room->id, base.rootId, room->member_count);
    }
    complete();
}

void Composer::moveLine(bool up)
{
    auto startOf = [this](int at) { return at > 0 ? int(buffer.lastIndexOf('\n', at - 1)) + 1 : 0; };
    const int start = startOf(cursor);
    const int next = buffer.indexOf('\n', cursor);
    if ((up && start == 0) || (!up && next < 0)) return;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, buffer);
    finder.setPosition(start);
    int column = 0;
    while (finder.position() < cursor && finder.toNextBoundary() >= 0) ++column;
    cursor = up ? startOf(start - 1) : next + 1;
    finder.setPosition(cursor);
    while (column-- && cursor < buffer.size() && buffer.at(cursor) != '\n') {
        const int pos = finder.toNextBoundary();
        if (pos < 0) break;
        cursor = pos;
    }
    complete();
}

void Composer::key(Terminal::Key input)
{
    using Key = Terminal::Key;
    if (busy) return;
    error.clear();
    if (conflict) {
        if (input != Key::Back && input != Key::Forward) return;
        const auto latest = session.snapshot();
        if (remote.updateAt != latest.updateAt || !sameContent(remote, latest)) return reconcile();
        if (input == Key::Forward) return reload();
        // The user confirmed this exact competing version. Keep our quote and files too.
        conflict = false;
        save(true);
        return;
    }
    if (input == Key::Submit) return send();
    if (input == Key::Up || input == Key::Down) {
        if (completion && !trigger.isEmpty()) {
            const int count = completion->candidates(trigger).size();
            if (count) {
                suggestion = (suggestion + count + (input == Key::Up ? -1 : 1)) % count;
                return;
            }
        }
        return moveLine(input == Key::Up);
    }
    if (input == Key::Tab) {
        if (completion && !trigger.isEmpty()) {
            const auto options = completion->candidates(trigger);
            if (!options.isEmpty()) {
                const auto token = options.at(qMin(suggestion, int(options.size()) - 1)).insertText;
                buffer.remove(completionStart, completionEnd - completionStart);
                cursor = completionStart;
                insert(trigger == ":" ? token : token + " ");
            }
            return;
        }
        if (editId.isEmpty() && !importing) nextDraft();
        return;
    }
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
    complete();
}

void Composer::send()
{
    if (importing || !save()) return;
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
    if (!editId.isEmpty()) return sendEdit(*room);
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

void Composer::paint(Terminal& terminal, Terminal::Frame& frame, int x, int width, int height, int bottom)
{
    using Style = Terminal::Style;
    using State = DraftService::LocalState;
    const auto state = owner ? owner->drafts().localState() : State::MemoryOnly;
    QString info = timer.isActive() ? tr("Editing") : state == State::Saved ? tr("Saved locally")
        : state == State::Ready ? tr("Ready") : state == State::WaitingForKey ? tr("Waiting for key")
        : state == State::MemoryOnly ? tr("Memory only") : tr("Local save failed");
    if (base.isRecovered()) info.prepend(tr("Delivery unknown! "));
    if (!base.replyToPostId.isEmpty()) info.prepend(tr("Quote "));
    if (!base.attachmentPaths.isEmpty()) info.prepend(tr("%1 files ").arg(base.attachmentPaths.size()));
    if (!editId.isEmpty()) info = tr("Edit message   Esc Cancel");
    QStringList suggestions;
    if (!trigger.isEmpty() && completion) {
        const auto options = completion->candidates(trigger);
        if (!options.isEmpty()) {
            suggestion = qMin(suggestion, int(options.size()) - 1);
            info = tr("Tab %1").arg(options.at(suggestion).displayText);
            for (const auto& option : options) suggestions.append(option.displayText);
        }
    }
    if (importing) {
        info = tr("Importing file   Esc Cancel");
        const int percent = importPercent->load();
        if (percent >= 0) info.prepend(QString::number(percent) + "%  ");
    }
    if (!error.isEmpty()) info = error;
    if (conflict) info = tr("Other draft: ") + remote.message;
    const int top = bottom - height;
    frame.append({x, top, 8, " " + tr("INSERT  "), Style::Keycap});
    frame.append({x + 8, top, width - 8, " " + info, conflict || !error.isEmpty() ? Style::Warning : Style::Title});
    for (int y = top + 1; y < bottom; ++y)
        frame.append({x - 1, y, 1, QStringLiteral("│"), Style::Accent});
    const auto lines = terminal.wrap(QString(buffer).insert(cursor, QChar(0x258f)), width);
    const int row = terminal.wrap(buffer.left(cursor) + QChar(0x258f), width).size() - 1;
    const int popup = qMin(int(suggestions.size()), qMin(4, height - 2));
    const int first = qMax(0, suggestion - popup + 1);
    for (int i = 0; i < popup; ++i) {
        const bool chosen = first + i == suggestion;
        frame.append({x, bottom - popup + i, width, (chosen ? "› " : "  ") + suggestions[first + i],
                      chosen ? Style::Selected : Style::Title});
    }
    const int start = qMax(0, row - height + popup + 2);
    for (int i = start; i < lines.size() && i < start + height - popup - 1; ++i)
        frame.append({x, bottom - height + 1 + i - start, width, lines[i], Style::Normal});
    frame.append({0, terminal.size().height() - 1, terminal.size().width(), conflict
        ? tr(" F7 Keep mine   F8 Load other draft")
        : terminal.size().width() < 64 ? tr(" F4 Send   Enter Newline   Esc Back")
        : tr(" F4/^S Send  Enter Newline  Esc Back  Tab Cycle recovered"), Style::Title});
}
} // namespace Mattermost
