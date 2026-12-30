# MatterLeast Launchpad PPA

Publish signed Debian sources to the official application archive
[ppa:rion4ik/matterleast](https://launchpad.net/~rion4ik/+archive/ubuntu/matterleast).
Launchpad builds amd64 and arm64 for Jammy, Noble, Resolute and Stonking.
Ubuntu 26.10 is tested only on manual/release PPA runs, not regular PR CI.
The release assets and the existing CPack pipelines are unchanged.

The source package retains the verified GitHub release archive byte for
byte (GitHub asset SHA-256) and includes a separate pristine orig-qite
component from the exact Qite commit pinned in the released CMake file.
Releases with screen capture also bundle a pristine orig-psimedia component
from the exact capture commit in the released Calls CMake file, identical
across all Ubuntu series. Both dependencies are supplied to CMake offline.
The Debian build uses native Qt, system QCA2, QtKeychain and Hunspell.
CMake is offline; Qt5 is used on Jammy, Qt6 elsewhere. QCA3 can be enabled
later with explicit build/runtime dependencies and matching library PPA
coverage for each Ubuntu series. Currently installing the library PPA
is not necessary. Debhelper splits the runtime and plugin SDK, and
handles automatic debug symbols according to Launchpad archive settings.
Releases containing the Linux Active Directory provider also build
`matterleast-ad-openldap` for all four series, including Jammy.
Install it with `sudo apt install matterleast-ad-openldap`. It requires
the matching client and the MIT GSSAPI SASL module. Users obtain Kerberos
tickets through their system login or `kinit` (from `krb5-user`).

For releases with Calls (v3.1 onward), Noble, Resolute and Stonking also
build the optional `matterleast-calls-gstreamer` package for each supported
architecture; Jammy lacks GStreamer 1.24 and stays without it. Calls depends
on the exact matching Debian revision of the client and the system GStreamer
libraries and registry plugins. The client only suggests optional plugins, so upgrading
without the plugin never installs Calls automatically.
PR CI builds both the verified v3.2 archive (without AD) and the checked-out
PR merge commit (AD required) on each LTS runner. The latter uses a synthetic
version (3.1.999) above the SDK package split and below v3.2. It never uploads a source artifact. Both paths rebuild from the
generated .dsc and check installed packages, loader dependencies, the SDK
and GUI startup. Only release archives are eligible for signing.

## Configure and publish

Create environment `ppa-publish` in Ri0n/matterleast; allow master only.
Set environment variable `PPA_GPG_FINGERPRINT` to the authorized upload
key's full fingerprint and secrets `PPA_GPG_PRIVATE_KEY` and
`PPA_GPG_PASSPHRASE` (if protected). Use the existing authorized dedicated
PPA key or a separate authorized key. No signing keys in PRs or artifacts.
The destination is fixed to the MatterLeast archive.

After review and merge, dispatch the already published release:

```sh
gh workflow run ppa-source.yml -R Ri0n/matterleast --ref master -f tag=v3.1 -f publish=true
```

Without publish=true a manual run only produces verified unsigned source
artifacts. Normal successful release-branch Release workflows trigger
publication on master. A higher Debian revision is required for intentional
repackaging; never overwrite a published version or release asset.

Signing jobs submit once, skip versions already accepted by Launchpad,
and do not wait for binaries. The independent read-only monitor runs every
15 minutes and checks the latest release's source/build/binary status in
each series. Runtime, SDK, AD and Calls (where supported) must be Published
for both architectures. The monitor identifies missing binaries explicitly.
Pending is not failure; actual build failures are errors. The monitor
does not retry missing uploads or recompile packages. Inspect Launchpad
acceptance/rejection before manually retrying an interrupted or missing
submission. No dependency-chain queue is needed with the system QCA2
packages. If automatic release dispatch is missed, use manual dispatch.

Once publication is verified:

```sh
sudo add-apt-repository ppa:rion4ik/matterleast
sudo apt update
sudo apt install matterleast
# Optional on Ubuntu 24.04 and newer:
sudo apt install matterleast-calls-gstreamer
```

To add Calls to the already published 3.2 release, after merging the
packaging change dispatch a new Debian revision rather than replacing the
tag or its release assets:

```sh
gh workflow run ppa-source.yml -R Ri0n/matterleast --ref master -f tag=v3.2 -f revision=2 -f publish=true
```

Use a higher revision if revision 2 has already been accepted.


On amd64v3 Ubuntu systems, if APT cannot see the PPA's baseline amd64
packages, set `Architectures: amd64` in its deb822 stanza only.

### Translation catalogs and older releases

The current Debian recipe installs compiled application QM catalogs for source
archives containing `cmake/MatterLeastTranslations.cmake`. Older immutable
release archives (including v3.1) have no such install rule: source preparation
omits the corresponding install entry and LinguistTools build dependency for
those archives. This preserves repackaging of existing releases without changing
their upstream source or the published orig tarball.
