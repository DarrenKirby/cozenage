#!/usr/bin/env bash

if [[ $1 == "" ]]; then
    echo "$0: You need to pass a version string"
    exit 1
fi

[[ $1 =~ ^[0-9]{1,2}\.[0-9]{1,2}\.[0-9]{1,2}$ ]] || echo "$0: Invalid version number" && exit 1

VERSION=${1}
NVERSION="cozenage-${VERSION}"

echo "Creating archives..."
git archive --format=tar.gz --prefix="${NVERSION}"/ -o "${NVERSION}".tar.gz v"${VERSION}" || exit 1
git archive --format=zip --prefix="${NVERSION}"/ -o "${NVERSION}".zip v"${VERSION}" || exit 1
git archive v"${VERSION}" --format=tar --prefix="${NVERSION}"/ | xz -9e > "${NVERSION}".tar.xz || exit 1
echo "Done."

