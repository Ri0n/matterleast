# Bundled CA loopback fixtures

These certificates are synthetic and never installed into a system trust store.
A host test build requires the OpenSSL command-line executable (not an OpenSSL
runtime dependency of MatterLeast). CMake generates a long-lived test-only CA
and embeds its public PEM, duplicated PEM bundle and DER forms into the test
executables. The CA key is confined to the build directory and is never
embedded or used by the application. The invalid-bundle test mixes the same
public CA with a malformed file.

Every execution of BundledCaTest creates a temporary key and a fresh 90-day
localhost certificate signed by that CA. This avoids a calendar-dependent
checked-in leaf and satisfies the macOS TLS lifetime policy: the original
25-year leaf was accepted by basic native trust evaluation but rejected for SSL;
a matched 90-day leaf passed both native SSL and Qt HTTPS. HTTPS and WSS still
verify the hostname and full chain, reject the connection before the CA is
installed, and reject the wrong hostname afterwards.
