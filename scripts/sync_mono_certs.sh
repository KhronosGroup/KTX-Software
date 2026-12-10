#! /usr/bin/env bash
# Copyright 2015-2020 The Khronos Group Inc.
# SPDX-License-Identifier: Apache-2.0

set -e

# Sync mono's certificate store with the OS's.
#
# Necessary so it has the CA root certificates required for SSL to verify
# the certificates used in connections.
#
# This is a total shit show. Ubuntu 26.04 updated to mono 6.14. This mono's
# certificate store no longer has the required root certificates or
# it has outdated ones. I do not know which. The issue could possibly be
# related to SSL being updated to 3.5. Again unknown. At the same time they
# removed the package, ca-certificates-mono, that contains the tool,
# cert-sync, needed to fix the problem by sync'ing mono's store with the
# OS's.
#
# Download, extract and install the ca-certificates-mono package from the
# old mono web site which has version 6.12. The is done manually, rather than
# adding the repo to apt, so that installs of mono-complete will get the
# latest version.

# Thanks a million to @as-ascii for https://github.com/df0-io/df0/pull/270
# the source of this script.

apt-get update
apt-get install -qq -y ca-certificates

cd /tmp
wget -q "https://download.mono-project.com/repo/ubuntu/pool/main/m/mono/ca-certificates-mono_6.13.0.1204-0nightly6+ubuntu2004b1_all.deb" \
  -O ca-certificates-mono.deb

EXPECTED_SHA256="e7674fd2442c9c8c1b303659ad50eefbd1b27878fcfe8a87242a2d526e3b4092"
ACTUAL_SHA256=$(sha256sum ca-certificates-mono.deb | awk '{print $1}')
if [[ "$ACTUAL_SHA256" != "$EXPECTED_SHA256" ]]; then
    echo "ERROR: SHA256 mismatch for ca-certificates-mono.deb" >&2
    echo "Expected: $EXPECTED_SHA256" >&2
    echo "Actual:   $ACTUAL_SHA256" >&2
    exit 1
fi

rm -rf ca-certificates-mono-extracted
dpkg-deb -x ca-certificates-mono.deb ca-certificates-mono-extracted

# Install cert-sync script and managed executable
install -m 0755 ca-certificates-mono-extracted/usr/bin/cert-sync /usr/local/bin/cert-sync
mkdir -p /usr/lib/mono/4.5
install -m 0644 ca-certificates-mono-extracted/usr/lib/mono/4.5/cert-sync.exe /usr/lib/mono/4.5/cert-sync.exe
install -m 0644 ca-certificates-mono-extracted/usr/lib/mono/4.5/cert-sync.exe.config /usr/lib/mono/4.5/cert-sync.exe.config 2>/dev/null || true

# Populate the machine trust store used by Mono.Btls
cert-sync /etc/ssl/certs/ca-certificates.crt

rm -rf ca-certificates-mono.deb ca-certificates-mono-extracted
