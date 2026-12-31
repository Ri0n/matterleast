# Settings form (MIT)

The portable QtCore target owns an editing session, not the persistent store.
The host supplies field descriptors, a read callback and a commit callback.
The Widgets renderer and Quick SettingsFormView consume the same descriptors.
Copy the MIT license notice from LICENSES/MIT.txt when redistributing this module.

- Required: key, title, type, default. Optional: page, pageTitle, group,
  description, objectName, tab, tabTitle (optional native Widgets subtabs,
  ordered by first occurrence; Quick keeps fields in descriptor order).
- Types: boolean, integer (minimum, maximum, step, suffix, maximumKey; optional
  Widgets presentation: slider with a live value label),
  choice (choices containing title/value), string (browse: file/directory; optional Widgets readOnly and placeholder),
  font (QFont serialized string), fontFamily (family string, optional monospaced).
- enabledKey references a field (boolean by default, or enabledValue/enabledValues); chained dependencies must all be enabled. A preview field invokes the host commit
  callback as it changes. Other edits remain staged until apply(); discard()
  restores previewed values to the session snapshot and drops staged values.
  Call discard before closing or reloading an unaccepted session. In immediate
  mode every accepted edit commits and becomes the new snapshot.
- Return false on a rejected commit; the host must avoid partial writes on
  rejection. The form cannot impose transaction semantics on external storage.
- QtCore alone is sufficient for Form and headless tests. The Widgets renderer
  uses Qt Widgets; the Quick renderer uses Qt Quick Controls and Dialogs.
  For font fields supply a FontCodec object (optional QtGui header with moc)
  to SettingsFormView. The application owns its font consumers.
- The form has no application, account, MLOptions, QML engine or plugin API
  dependency. Keep application descriptors/adapters outside this directory.

The Widgets renderer uses native group boxes for named sections on multi-field
pages. A page with only one field is left unframed. Groups share the page or tab's
natural label width and standalone integer editor width; ungrouped sections
use the same horizontal inset. Layout invalidation updates those metrics after
font/style changes, and a final stretch keeps sections at the top. The Quick
renderer continues to use the same field descriptors without Widgets styling.

Wide choice, string and composite font editors share a font-relative width cap and a trailing stretch. Font rows reserve aligned size/slider columns; the slider prefers 18 digit advances and shrinks with the available editor width, without establishing a minimum page width. Family-only rows align with the family column when the page contains full font editors. Standalone numbers remain compact.


### Paired numeric rows

Use `presentation: pairedCheck` on an integer field in a dedicated group.
Supply three translated `headings` for the number, checkbox and category.
Set `checkKey` to the key of a hidden boolean field in the same form.
Quick shows the checkbox beside the spin box. The checkbox and
integer remain independently editable. Use `enabledKey` only for an actual
dependency. Each key participates independently in Apply and Discard.

The form exposes visual positions in `pairedRows`. Checked rows precede
unchecked rows with one separator between nonempty groups. Both groups sort
by descending integer value. For ties, an optional hidden string named by
`orderKey` stores comma-separated field keys in editor order. Unlisted fields
follow in descriptor order, including on first use. Call
`sortPairedRows()` after a checkbox change or when numeric editing finishes.
Keeping the descriptors in place preserves each editor and its focus.

Widgets presents a dedicated paired section as a single ranked list. All
rank fields share a range starting at 1 with room for one rank per field.
Their `dividerKey` names a hidden integer, default -1 for the old checked
boundary. Nonnegative values mark gaps after groups starting at bit 0
(up to 30 categories). The value 0 explicitly removes every line. A block is a run of equal checked state and rank in
`pairedRows`. One drag stages all affected fields through `setValues` and
sorts once. Reopening a list never normalizes gaps in the saved ranks.

The ranked editor and channel tree use the Widgets helpers in
`ui/ReorderVisuals.h` and `ui/ReorderScroll.h`. Capture the visible source
before suppressing it. The delegate applies animated gaps to its size hint
and excludes them from painting. Hit testing uses pre-drag content coordinates
plus the scroll delta, so moving rows cannot change the target on their own.
Only a valid release changes the form. Escape, hiding the tab and releasing
outside the view discard the preview and restore the source.
