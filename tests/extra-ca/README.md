The certificates and leaf private key in this directory are synthetic loopback TLS test fixtures only. The CA signing key was discarded. Never use these certificates or key for deployment. The test leaf is valid for localhost only (2020–2045).

On macOS, BundledCaTest also compares Security.framework's basic and SSL trust
policies (via `security verify-cert`) with a Qt HTTPS request using only the
explicit fixture root. It checks the existing fixture and generates two
short-lived/long-lived leaf certificates (90 and 9125 days) with the same
temporary CA, key and extensions. The generated private keys are never
committed or installed in a system keychain. These diagnostic results are
logged independently of the existing HTTPS/WSS trust and hostname assertions.
