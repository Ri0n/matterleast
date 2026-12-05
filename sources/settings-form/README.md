# SettingsForm (MIT)

Portable QtCore editing-session model plus independent Widgets and Qt Quick renderers.
No application storage, GUI theme, plugin API or settings key dependency.

Construct Form with a list of QVariantMap descriptors, a read callback and a
commit callback accepting the changed values as a batch. The caller owns storage,
lifetime, transaction semantics and error reporting. Call reload on opening,
apply on confirmation; immediate mode calls the same commit callback on each edit
and restores rejected changes. Read may be omitted for a descriptor's initial value.

Fields: key, title, type (boolean, integer, choice, string), default; optional
value, description, objectName, page, pageTitle, group. The form exposes the
ordered distinct pages, and Quick can filter by page. enabledKey optionally
requires another boolean field to be true. String fields may specify browse:
"file" or "directory" to show a native picker (local paths only). Integer fields use
minimum, maximum, optional step and suffix. maximumKey optionally constrains a
field to another integer field (single-level bound, whose own minimum must not
be below the dependent minimum). Choices are a list of maps with title and typed
value. Keys must be unique; descriptors are trusted application metadata.

Build settings-form against Qt Core, compile WidgetsRenderer.cpp with Qt Widgets
if needed, or package SettingsFormView.qml in a Qt 6 Quick module. Renderers
consume the same Form and have no persistence responsibilities.
