# Quoted replies

Mattermost-Qt implements an inline quoted reply independently from Mattermost thread membership.

## Wire format

A quoted reply is an otherwise normal Mattermost post whose `props` object contains:

```json
{
  "mattermost_qt_reply_to_post_id": "<post-id>"
}
```

`mattermost_qt_reply_to_post_id` is a string containing the exact ID of the post being quoted. The constant is declared in `sources/backend/PostProps.h` as `PostProps::ReplyToPostId`.

The property is the authoritative structured reference. Do not infer the target from rendered text when the property is present.

For interoperability with clients that ignore unknown `props`, new Mattermost-Qt quoted replies also prepend a short Markdown fallback to `message`:

```markdown
> [Replying to Alice](/_redirect/pl/<post-id>)
> A compact excerpt of the quoted post…
>

The user's actual reply text starts here.
```

The excerpt is intentionally compact and flattened to a single Markdown quote line. The `/_redirect/pl/<post-id>` link is a Mattermost post permalink redirect and therefore remains useful in channels, DMs and group DMs without embedding a team-specific path.

Mattermost-Qt recognizes only the exact generated `> [Replying to ...] ... \n>\n\n` prefix as its interoperability fallback. It removes that prefix from the normal message renderer and edit box, then renders the structured quote from `mattermost_qt_reply_to_post_id`. Ordinary user-authored blockquotes are never stripped.

When editing a quoted reply, Mattermost-Qt keeps the existing fallback prefix on the wire while presenting only the user's reply body in the editor.

## Relationship to threads

The reply property is orthogonal to Mattermost's `root_id`:

- `root_id` keeps its native Mattermost meaning: the post belongs to a thread rooted at that post ID.
- `props.mattermost_qt_reply_to_post_id` means only: render this post with an inline quote that references the specified post.

Consequently:

- a quoted reply in a collapsed channel has an empty `root_id`;
- in a desktop channel with inline threads enabled, the explicit Reply action also selects the starter as the native thread destination. The quote references the selected post, which may be a reply. Closing the thread preview leaves a channel-level quote. Closing the quote leaves the thread target intact. Restoring a draft quote alone does not select a destination;
- a quoted reply sent from a thread window keeps that thread's `root_id` and also carries `mattermost_qt_reply_to_post_id`;
- quoted reply handling must never synthesize or replace `root_id` merely to represent the quote.

This separation is required so quoted replies inside existing threads do not accidentally create nested or unrelated thread semantics.

## Client behaviour

When the user chooses **Reply** from a post context menu, the composer stores the target post ID as a dynamic property with the same key. The composer preview is UI-only; the persistent reference is written into post `props` when the message is sent.

Both composer and timeline use the compact `QuotedPostPreview` presentation: muted text, a vertical quote bar and a bounded excerpt. The timeline preview expands to the available post width and starts at two lines (four for embedded permalink previews). When the rendered text exceeds that limit, a **Show more…** link appears below it. Selecting it shows the full formatted quote in place; **Show less** returns to the bounded excerpt. Neither action navigates to the original message.

The expansion is presentation-local, preserves the surrounding channel/thread and the original quote permalink, and does not modify the stored message or the canonical reply reference. The quoted text never owns its own scrolling surface: the virtualized chat row is remeasured through `QuotedPostPreview::dimensionsChanged` → `PostWidget::dimensionsChanged`, then the outer message list scrolls normally. The toggle is absent for quotes that fit within the current width, and reevaluates when the conversation is resized.

The excerpt browser uses `QTextEdit::FixedPixelWidth` to wrap the
displayed document to the preview's available width. But **height measurement
must not read or change that document**: `QTextEdit` may perform an independent
viewport layout during a parent resize (notably on Qt 5.15). As in Psi's
`ChatMessageText::heightForWidth()`, measure a **cached clone** of the formatted
`QTextDocument` at the requested width, using its document layout's full
height; invalidate the clone when the formatted content changes. The clone is
not used for painting or selection. This keeps the **Show more…** decision
independent from stale intermediate viewport geometry, including when the chat
is narrowed and then widened again. Fractional glyph heights on Qt 5 can make
a two-line document one pixel taller than two integer `QFontMetrics::lineSpacing()`
values. The overflow check allows up to one rounding pixel per permitted
line and displays that small remainder at full height, rather than falsely
showing **Show more…** for content that fits the line limit.

When rendering a post, `PostWidget` first looks for `mattermost_qt_reply_to_post_id` in `props`. If the referenced post is already materialized in the channel it is rendered immediately. Otherwise the exact post is loaded through `PostRepository::loadPost()` and the preview is inserted after retrieval.

Clicking the rendered quote navigates to the referenced post through `ChatArea::goToPost(postId)`, so sparse timeline materialization remains centralized in the normal navigation path.

The older **Reply in thread** action is separate and continues to use Mattermost's native thread mechanism.

## Interoperability

The property is Mattermost-Qt-specific metadata, while the Markdown prefix is the compatibility representation for standard Mattermost clients. Clients that ignore the property still show a conventional blockquote and a clickable post link, followed by the real reply body.

Posts created by early Mattermost-Qt builds that contain `mattermost_qt_reply_to_post_id` but no Markdown fallback still render correctly in Mattermost-Qt, but other clients have no quote representation for those already-stored historical posts.

Do not rename or repurpose this property or the generated fallback grammar without a migration strategy: posts already stored on the server may depend on them for restoring the quote after restart, history reload or cross-client display.

## Permalink embedded post previews

`PostWidget::refreshPermalinkPreviews()` also uses `QuotedPostPreview` for
Mattermost server-supplied `permalink` embeds. If the embedded post metadata
contains files, the preview includes an interactive `PostAttachmentList`
with the normal download/open controls rather than reducing it to an icon.

The permalink message excerpt starts capped at four lines, with the same
Show more/less affordance when needed. Hiding the two
`QTextBrowser` scrollbars does **not** disable internal wheel scrolling: the
excerpt must ignore wheel input so its surrounding chat log can scroll, and its
vertical scroll offset is pinned to zero even when the document reflows or
selection changes. Do not replace this browser with an ordinary `QTextBrowser`
without preserving those protections. The
`QuotedPostPreviewAttachmentLayoutTest` also exercises the long-text wheel
and scroll-offset regression.

The nested attachment list must also let wheel events pass through to the
outer timeline (only for permalink previews). Its interactive file controls
remain clickable; do not make the entire viewport mouse-transparent.

The nested attachment list **must stretch to the available preview width**.
Do not add it to the content layout with `Qt::AlignLeft`: that disables
horizontal expansion and causes a feedback loop where an initial narrow
`QListWidget` viewport generates narrow item size hints, wraps binary file
metadata into one-character columns and clips its action buttons.
`PostAttachmentList` handles width-dependent height updates itself on
viewport resize. A Qt widget regression test
(`QuotedPostPreviewAttachmentLayoutTest`) covers a permalink file card.

### Raw HTML compatibility

Official Mattermost's Markdown formatter uses `marked` with `sanitize: true`
(`mattermost/mattermost/webapp/channels/src/utils/markdown/index.ts`).
Therefore arbitrary raw HTML sent inside a quoted message must not be
interpreted as trusted rich content merely because it is inside a blockquote.
The experimental `alotts/f96f50b` path of enabling unrestricted HTML in
`QTextDocument` was not adopted. If a quote contains an exported HTML wrapper,
strip or escape the wrapper selectively and preserve textual content using a
bounded, explicitly tested conversion; ordinary Markdown remains canonical.

For outgoing ordinary quoted replies, `PendingPostService::enqueueMessage` builds the wire fallback from the resident quote target and stores the explicit reply property together with the immutable outgoing payload. Retrying never recomputes that quote. `PostCreateService::captureEdit` preserves the existing fallback in the edit request before uploads begin. The desktop editor still owns selection and preview widgets; another frontend can submit through the same services.

## Partial text quotes

Partial quotes are ordinary Markdown blocks, independent of the structured single-reply property and thread membership. The selected rendered text is escaped as literal Markdown, preserving line breaks and without the compact preview's length limit. The attribution uses a relative, team-independent `/_redirect/pl/<post-id>` link. Unlike the structured fallback, these blocks remain part of the editable body and are never removed when editing or restoring a draft. Multiple blocks can reference the same or different posts. Both frontends insert at the end of the current editor selection without replacing existing text, with blank lines around the insertion and the caret after the quote. Draft, outbox and submission handling are unchanged.

The server's canonical team-based forward permalink still requests a permission-gated preview. The redirect attribution is navigational only. As an additional client safeguard, the shared Markdown block splitter classifies quote and fenced-code segments before projecting authorized permalink embeds. A quote-only reference does not create a separate preview; a matching ordinary reference outside the quote retains it. Fenced examples cannot convert a quote-only reference into an ordinary one. This is a block-level policy, not a complete CommonMark inline-link parser. It does not authorize or fetch additional posts.
