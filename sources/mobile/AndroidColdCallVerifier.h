// SPDX-License-Identifier: MIT
#pragma once

// Entry point for the private Android :call_verifier service process.
// The regular application composition root is never constructed here.
int runAndroidColdCallVerifier(int argc, char** argv);
