# Launchpad publication

- [x] Inspect published v3.1 source archive digest and existing CPack dependencies.
- [x] Prepare offline source packages with pinned Qite component, native Qt/QCA2 and separate runtime/SDK.
- [x] Add protected signing, non-blocking publication and scheduled status checks.
- [ ] Verify PR source and binary smoke tests.
- [ ] Configure master-only signing environment and publish v3.1 for all four Ubuntu series.
- [ ] Verify actual amd64/arm64 binary publication and installed APT packages; add public README instructions.
- [ ] Verify next release's automatic workflow trigger.
- [ ] Complete per-file copyright audit for distribution submission.
- [x] Initial Jammy and Noble source/binary/install/SDK/GUI smoke tests passed; Resolute produced both binary packages, but its layout audit requires an explicitly typed CMake cache PATH. Set CMAKE_INSTALL_LIBDIR:PATH and rerun.
