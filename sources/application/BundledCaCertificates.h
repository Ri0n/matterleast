// SPDX-License-Identifier: MIT
#pragma once

namespace Mattermost {

// Call once before creating network transports in each Qt client process.
// Invalid resources leave the existing trust configuration unchanged.
bool installBundledCaCertificates();

} // namespace Mattermost
