// SPDX-License-Identifier: MIT
#pragma once

#include <QString>

namespace Mattermost {

// Exact @username in the original Markdown, not in display-name-expanded
// text, links, email addresses or code. Only meaningful alongside a
// server-confirmed mention. Unknown provenance falls back to Mention.
bool containsPersonalMention(const QString& message, const QString& username);

} // namespace Mattermost
