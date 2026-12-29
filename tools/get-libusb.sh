#!/bin/sh
# Fetch the libusb source this app is built with, and check that it is the released one.
set -e
V=1.0.30; SUM=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf
cd "$(dirname "$0")/.."; mkdir -p build
[ -d build/libusb-$V ] && exit 0
curl -sfL -o build/libusb.tar.bz2 https://github.com/libusb/libusb/releases/download/v$V/libusb-$V.tar.bz2
echo "$SUM  build/libusb.tar.bz2" | shasum -a 256 -c -
tar xjf build/libusb.tar.bz2 -C build
