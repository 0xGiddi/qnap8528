#!/bin/sh
# Build the qnap8528-dkms .deb from this checkout.
#
# dpkg-buildpackage wants debian/ at the top of the source tree, so this
# copies src/ and dkms.conf to a temporary folder, puts packaging/debian
# there as debian/ and builds from that. Nothing is written to the repo
# except the output folder.
#
# Usage: packaging/debian/build.sh [OUTDIR]   (default: dist)
# Needs: Debian or Ubuntu with build-essential, debhelper and dh-dkms.
# Environment: REVISION (Debian revision, default 1), TAG (if set, the
# build fails unless it is v<PACKAGE_VERSION>).
set -eu

here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
out=${1:-dist}
mkdir -p "$out"
out=$(cd "$out" && pwd)

version=$(sed -n 's/^PACKAGE_VERSION=//p' "$repo/dkms.conf")
[ -n "$version" ] || { echo "no PACKAGE_VERSION in dkms.conf" >&2; exit 1; }
if [ -n "${TAG:-}" ] && [ "$TAG" != "v$version" ]; then
    echo "tag $TAG does not match PACKAGE_VERSION=$version in dkms.conf" >&2
    exit 1
fi
revision=${REVISION:-1}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tree="$work/qnap8528-dkms-$version"
mkdir -p "$tree"

# Only the files git tracks, so local build output in src/ stays out.
if git -C "$repo" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git -C "$repo" ls-files -z src dkms.conf |
        (cd "$repo" && xargs -0 tar -cf -) | tar -xf - -C "$tree"
    commit=$(git -C "$repo" rev-parse --short HEAD)
else
    cp -R "$repo/src" "$repo/dkms.conf" "$tree/"
    commit=""
fi
cp -R "$here" "$tree/debian"
rm -f "$tree/debian/build.sh" "$tree/debian/test-install.sh"

maintainer=$(sed -n 's/^Maintainer: //p' "$here/control")
cat > "$tree/debian/changelog" <<EOF
qnap8528-dkms ($version-$revision) unstable; urgency=medium

  * qnap8528 $version${commit:+ (commit $commit)}.

 -- $maintainer  $(date -R)
EOF

(cd "$tree" && dpkg-buildpackage -us -uc -b) >"$work/build.log" 2>&1 || {
    cat "$work/build.log" >&2
    exit 1
}
mv "$work"/*.deb "$out/"
echo "built $out/qnap8528-dkms_${version}-${revision}_all.deb"
