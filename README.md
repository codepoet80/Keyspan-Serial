# Keyspan Serial

Runs old Keyspan USB serial adapters on a current Mac. macOS has no driver for them any more; this menu bar app does the job without a system extension, so there is nothing to install or allow, and no restart.

| Adapter | Sockets | State |
|---|---|---|
| USA-19H, USA-19HS | 1 × DB9 | tried with a real USA-19H |
| USA-28X | 2 × Mac mini-DIN-8 | tried with a real one |
| USA-28XA, USA-28XB | 2 × Mac mini-DIN-8 | should work: the same as the USA-28X to Linux. Not tried |

The app is built for Intel and Apple silicon, for macOS 11 or later. Most of the testing was on an Intel Mac. On Apple silicon (a MacBook Pro with M4) the app runs, its adapter test passes, and it has printed on an ImageWriter II; if you use it there with another serial device, please [tell us how it goes](https://github.com/codepoet80/Keyspan-Serial/issues).

It was written to connect an Apple Newton, and has been used with a MessagePad 2100, and with an ImageWriter II through [its own printer driver](https://github.com/codepoet80/Apple-ImageWriter2-ModernMac). Other serial devices should work too, up to the limits below.

<img width="960" height="686" alt="macos-keyspanserial" src="https://github.com/user-attachments/assets/6dbbfb39-95ee-424c-a694-7dd314ec62b3" />

## Use

Download the app from [Releases](https://github.com/codepoet80/Keyspan-Serial/releases). Open the app and plug in the adapter. Each socket gets a port, listed in the menu.

- The ports are links in `~/Library/Application Support/Serial Ports`, such as `Keyspan USA-28X Port 1`.
- The same links are in `/Users/Shared/Serial Ports`, for programs that can't see into your home folder, such as [printer drivers](https://github.com/codepoet80/Apple-ImageWriter2-ModernMac).
- macOS doesn't list them with its own serial ports, so most apps don't show them in their menus. Choose a port in the menu to copy its path, and paste that where the app lets you type one. For example: `screen "$HOME/Library/Application Support/Serial Ports/Keyspan USA-19H" 9600`

**For developers:** to list these ports in your app, add the links in that folder that lead to a character device. The folder isn't meant for Keyspan alone; any program that offers serial ports can put links there.

### Firmware for the USA-28X family

These adapters need their firmware each time they are plugged in. Keyspan allows it to be distributed only as part of Linux and other open source operating systems, so it isn't included here. The app offers to download it once, from the [Linux firmware collection](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/keyspan), and checks that it is the right file.

## Limits

- Apps can't read or set the handshake lines (DTR, RTS, CTS) one by one. The outputs are on while an app has the port open. Hardware (CTS) flow control works on what the Mac sends.
- Apps can't send a break.

## If something goes wrong

The app writes what it does to the system log: `log show --last 10m --predicate 'process=="KeyspanSerial"'`

## Build

`make` builds the app for Intel and Apple silicon; it needs only Xcode's command line tools. `make test` tries the adapters that are plugged in, through their internal loopback. `tests/cable.py` sends data through a cable between the two sockets of a USA-28X. The app itself also has a command line: `KeyspanSerial --list`, `--test` or `--run`.

## Thanks and licence

GPL, version 2 or later: see [LICENSE](LICENSE). What to send to the adapters was learned from the Linux driver by Hugh Blemings, Greg Kroah-Hartman and others, written with the support of InnoSys and Keyspan. USB access is by [libusb](https://libusb.info) (LGPL 2.1). See [LICENSES](LICENSES).

Written with the help of Claude. Not made or supported by Keyspan.
