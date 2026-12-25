#!/bin/bash
# psplink's PC side, restarted when it dies: usbhostfs_pc crashes now and then while the PSP resets (libusb handle gone). Ctrl-C ends it.
trap 'exit 0' INT
cd "$(dirname "$0")/../../../build" || exit 1
while :; do ~/pspdev/bin/usbhostfs_pc .; echo "usbhostfs_pc ended ($?), $(date)"; sleep 1; done
