// SPDX-License-Identifier: GPL-2.0-or-later
/*
	Runs Keyspan USB serial adapters from user space.

	What to send to the adapters was learned from the Linux driver keyspan.c, by Hugh Blemings, Greg Kroah-Hartman
	and others with the support of InnoSys and Keyspan, and from ezusb.c by Greg Kroah-Hartman.
	The control messages follow keyspan_usa26msg.h and keyspan_usa90msg.h; see LICENSES/InnoSys.txt:
		Copyright (C) 1998-2003 InnoSys Incorporated.  All Rights Reserved
		This file is available under a BSD-style copyright
*/
#include "keyspan.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <termios.h>
#include <unistd.h>
#include <util.h>
#include <libusb.h>

typedef unsigned char u8;

#define KEYSPAN 0x06cd
#define MAX_ADAPTERS 8

/* ---- models ---- */

enum { MSG26, MSG90 };

typedef struct {
	int raw;				// product ID before its firmware is loaded; 0 if it needs none
	int ready;				// product ID when it can be used
	int msg;				// which control messages it understands
	int sockets;
	ks_firmware fw;			// fw.model is its name
} model;

static const model kModels[] = {
	{ 0,      0x0121, MSG90, 1, { "USA-19H",  NULL, NULL } },
	{ 0x0102, 0x0110, MSG26, 2, { "USA-28X",  "usa28x.fw",  "947fbe18c3c83d82baaeb2541c02c2164821abe1b93339bd9cb3f999f9d14ddf" } },
	{ 0x0114, 0x0115, MSG26, 2, { "USA-28XA", "usa28xa.fw", "d6200db6cc3afe528340ed2af42a3b1ccbb46e7ff7d521a9d63b53ab9bc38811" } },
	{ 0x0113, 0,      MSG26, 2, { "USA-28XB", "usa28xb.fw", "d4ab6d0f1c16736f04b06351ad49749d872c01e8f252770215c6ec8355c4a699" } },	// becomes 0x0110
};
#define MODELS (int)(sizeof kModels / sizeof *kModels)

/* ---- adapters ---- */

struct adapter;
typedef struct {
	struct adapter *owner;
	int index;
	int master;				// our end of the pseudo-terminal
	char name[64], device[32], link[1024], sharedLink[1024];
	pthread_t rx, tx;
	volatile int isOpen, baud;
	tcflag_t cflag;
	double busyUntil;		// when the adapter will have sent what we gave it, at the latest
	int flip;				// USA-28X: data goes to two endpoints in turn
	volatile unsigned long received, sent, errors;
	// loopback test
	volatile int testing;	// the tx thread keeps away
	volatile int testBaud, testResult;
} port;

typedef struct adapter {
	libusb_device_handle *usb;
	const model *m;
	int bus; u8 path[8]; int depth;		// where it is plugged in
	volatile int gone, stop;
	pthread_t status;
	port ports[2];
} adapter;

static libusb_context *gUSB;
static adapter *gAdapters[MAX_ADAPTERS];
static pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;	// gAdapters
static char gLinks[900], gSharedLinks[900], gFirmware[900];
static const ks_firmware *volatile gMissing;
static ks_log gLog;

static void say(const char *format, ...) {
	char line[1200];
	va_list a;
	va_start(a, format); vsnprintf(line, sizeof line, format, a); va_end(a);
	if (gLog) gLog(line);
}

static double now(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }

static int isUnplugged(int r) { return r == LIBUSB_ERROR_NO_DEVICE || r == LIBUSB_ERROR_NOT_FOUND || r == LIBUSB_ERROR_IO; }

/* ---- firmware, for the adapters that forget it when unplugged (Cypress EZ-USB) ---- */

static int poke(libusb_device_handle *h, int request, int address, u8 *data, int length) {
	return libusb_control_transfer(h, 0x40, request, address, 0, data, length, 3000);
}

static int holdCPU(libusb_device_handle *h, u8 hold) { return poke(h, 0xA0, 0x7F92, &hold, 1); }

// The file is a list of records: address (4 bytes), length (2), data; padded to a multiple of 4. The last has length 0.
static int loadFirmware(libusb_device_handle *h, const char *path) {
	u8 *b = malloc(65536);
	FILE *f = fopen(path, "rb");
	size_t n = f && b ? fread(b, 1, 65536, f) : 0;
	int err = n < 100;
	if (f) fclose(f);
	if (!err) err = holdCPU(h, 0) < 0;
	for (int pass = 0; pass < 2 && !err; ++pass) {
		// external memory while the CPU runs, then internal memory while it is held
		if (pass == 1 && holdCPU(h, 1) < 0) { err = 1; break; }
		for (size_t at = 0; at + 6 <= n; ) {
			int address = b[at] << 24 | b[at+1] << 16 | b[at+2] << 8 | b[at+3];
			int length = b[at+4] << 8 | b[at+5];
			if (length == 0) break;
			if (at + 6 + length > n) { err = 1; break; }
			int internal = address <= 0x1B3F;
			if (internal == pass && poke(h, internal ? 0xA0 : 0xA3, address, b + at + 6, length) != length) { err = 1; break; }
			at += (6 + length + 3) & ~3;
		}
	}
	if (!err) err = holdCPU(h, 0) < 0;
	free(b);
	return err ? -1 : 0;
}

/* ---- control messages ---- */

struct msg26 {
	u8 setClocking, baudLo, baudHi, txClocking, rxClocking, setLcr, lcr, setFlow, ctsFlow, xonFlow, xonChar, xoffChar,
		setTriState, triState, setHskoa, hskoa, setPrescaler, prescaler,
		forwardingLength, reportHskia, txAck, loopback,
		txOn, txOff, txFlush, txBreak, rxOn, rxOff, rxFlush, rxForward, returnStatus, resetToggle;
};

struct msg90 {
	u8 setClocking, baudLo, baudHi, setLcr, lcr, setRxMode, rxMode, setTxMode, txMode, setTxFlow, txFlow, setRxFlow, rxFlow,
		sendXoff, sendXon, xonChar, xoffChar, sendChar, txChar, setRts, rts, setDtr, dtr,
		forwardingLength, forwardingTimeout, txAck,
		enabled, txFlush, txBreak, loopback, rxFlush, rxForward, cancelXoff, returnStatus;
};

enum { CHANGE, OPEN, CLOSE };

static u8 lineControl(tcflag_t c) {
	u8 v = (c & CSIZE) == CS5 ? 0 : (c & CSIZE) == CS6 ? 1 : (c & CSIZE) == CS7 ? 2 : 3;
	if (c & CSTOPB) v |= 4;
	if (c & PARENB) v |= (c & PARODD) ? 0x08 : 0x18;
	return v;
}

// lines: whether to raise the handshake outputs
static int setup(port *p, int baud, int mode, int lines, int loopback) {
	adapter *a = p->owner;
	int n = 0, r;
	if (baud < 300) baud = 300;
	// a control message makes the adapter forget what it still has to send
	for (double wait; mode == CHANGE && !a->gone && (wait = p->busyUntil - now()) > 0; ) usleep(wait > 0.02 ? 20000 : 1000);
	if (a->m->msg == MSG90) {
		struct msg90 m = {0};
		int divisor = 14769231 / (baud * 16);
		if (divisor < 1) divisor = 1;
		if (divisor > 0xffff) return -1;
		m.setClocking = 1; m.baudLo = divisor; m.baudHi = divisor >> 8;
		m.setLcr = 1; m.lcr = lineControl(p->cflag);
		m.setRxMode = m.setTxMode = 1; m.rxMode = m.txMode = baud > 57600 ? 2 : 0;	// 2: DMA
		m.setTxFlow = m.setRxFlow = 1; m.txFlow = (p->cflag & CCTS_OFLOW) ? 4 : 0;
		m.xonChar = 17; m.xoffChar = 19;
		m.setRts = m.setDtr = 1; m.rts = m.dtr = lines;
		m.forwardingLength = 16; m.forwardingTimeout = 4;
		m.enabled = mode != CLOSE; m.loopback = loopback; m.rxFlush = mode == OPEN; m.returnStatus = 1;
		r = libusb_bulk_transfer(a->usb, 0x02, (u8 *)&m, sizeof m, &n, 1000);
	} else {
		struct msg26 m = {0};
		// 12 MHz, a prescaler in eighths and a divisor: take the closest
		int clock = baud * 16, prescaler = 0, divisor = 0;
		unsigned best = ~0u;
		for (int i = 8; i < 256; ++i) {
			int c = 96000000 / i, d = c / clock;
			if (d == 0 || d > 0xffff) continue;
			unsigned off = abs(c / d - clock);
			if (off < best) { best = off; prescaler = i; divisor = d; }
		}
		if (prescaler == 0) return -1;
		m.setClocking = m.setPrescaler = 0xff; m.baudLo = divisor; m.baudHi = divisor >> 8; m.prescaler = prescaler;
		m.setLcr = 0xff; m.lcr = lineControl(p->cflag);
		m.setFlow = 0xff; m.ctsFlow = !!(p->cflag & CCTS_OFLOW); m.xonChar = 17; m.xoffChar = 19;
		m.setTriState = m.setHskoa = 0xff; m.triState = mode != CLOSE; m.hskoa = lines;
		m.forwardingLength = 16; m.loopback = loopback;
		if (mode == CLOSE)
			m.txOff = m.rxOff = m.rxFlush = 1;
		else
			m.txOn = 1;
		if (mode == OPEN) {
			m.rxOn = m.rxFlush = 1; m.resetToggle = 0xff;
			p->flip = 0;
		}
		r = libusb_bulk_transfer(a->usb, 0x05 + p->index, (u8 *)&m, sizeof m, &n, 1000);
	}
	if (r && !isUnplugged(r)) say("%s: control message: %s", p->name, libusb_error_name(r));
	return r;
}

/* ---- data ---- */

static int transmit(port *p, const u8 *data, int length) {
	adapter *a = p->owner;
	int is26 = a->m->msg == MSG26, room = is26 ? 63 : 64, tries = 0;
	for (int at = 0; at < length && !a->stop && !a->gone; ) {
		u8 packet[64];
		int count = length - at < room ? length - at : room, done = 0;
		packet[0] = 0;		// USA-28X: no acknowledgement wanted
		memcpy(packet + is26, data + at, count);
		int r = libusb_bulk_transfer(a->usb, is26 ? 1 + 2 * p->index + p->flip : 1, packet, count + is26, &done, 1000);
		if (r == 0) {
			if (is26) p->flip ^= 1;
			at += count; p->sent += count; tries = 0;
			// measured on a USA-28X: it can hold a little over 230 bytes
			double byte = 11.0 / (p->baud < 300 ? 300 : p->baud), t = now();
			p->busyUntil = (p->busyUntil > t ? p->busyUntil : t) + count * byte;
			if (p->busyUntil > t + 330 * byte) p->busyUntil = t + 330 * byte;
		} else if (r == LIBUSB_ERROR_TIMEOUT) {
			// flow control can hold it up. What was sent of it must not be sent again
			if (!is26) { at += done; p->sent += done; }
			if (!p->isOpen && !p->testing) return -1;
			if (p->testing && ++tries > 2) return -1;
		} else {
			if (isUnplugged(r)) a->gone = 1; else say("%s: send: %s", p->name, libusb_error_name(r));
			return -1;
		}
	}
	return 0;
}

static u8 gTestData[2][4096];		// what came back, by socket: only one test runs at a time
static volatile int gTestCount[2];

static void deliver(port *p, const u8 *data, int length) {
	if (p->testing) {
		int n = gTestCount[p->index];
		for (int i = 0; i < length && n < 4096; ++i) gTestData[p->index][n++] = data[i];
		gTestCount[p->index] = n;
		return;
	}
	if (!p->isOpen) return;		// nobody listens: don't keep it for the next app
	p->received += length;
	for (int at = 0, waits = 0; at < length && !p->owner->stop; ) {
		ssize_t n = write(p->master, data + at, length - at);
		if (n > 0) { at += n; waits = 0; }
		else if (n < 0 && (errno == EAGAIN || errno == EINTR) && p->isOpen && ++waits < 2000) usleep(500);
		else { p->errors += length - at; return; }		// the app isn't reading
	}
}

static void *receiveLoop(void *arg) {
	port *p = arg;
	adapter *a = p->owner;
	int endpoint = p->index ? 0x83 : 0x81;
	while (!a->stop && !a->gone) {
		u8 in[64], out[64];
		int n = 0, count = 0;
		int r = libusb_bulk_transfer(a->usb, endpoint, in, sizeof in, &n, 250);
		if (isUnplugged(r)) { a->gone = 1; break; }
		if (r && r != LIBUSB_ERROR_TIMEOUT) { say("%s: receive: %s", p->name, libusb_error_name(r)); usleep(100000); libusb_clear_halt(a->usb, endpoint); continue; }
		if (n < 1) continue;
		if (a->m->msg == MSG90 && p->baud > 57600) {	// DMA: just data
			memcpy(out, in, n); count = n;
		} else if (!(in[0] & 0x80)) {					// one status byte, then data
			memcpy(out, in + 1, n - 1); count = n - 1;
			if (in[0] & 0x02) ++p->errors;
		} else {										// a status byte before every data byte
			for (int i = 0; i + 1 < n; i += 2) {
				out[count++] = in[i+1];
				if (in[i] & 0x1e) ++p->errors;
			}
		}
		deliver(p, out, count);
	}
	return NULL;
}

// The status messages must be read, or the adapter stops sending them
static void *statusLoop(void *arg) {
	adapter *a = arg;
	int endpoint = a->m->msg == MSG90 ? 0x82 : 0x87;
	while (!a->stop && !a->gone) {
		u8 in[64];
		int n = 0, r = libusb_bulk_transfer(a->usb, endpoint, in, sizeof in, &n, 250);
		if (isUnplugged(r)) { a->gone = 1; break; }
		if (r && r != LIBUSB_ERROR_TIMEOUT) usleep(200000);
	}
	return NULL;
}

static int loopbackTest(port *p, int baud) {
	enum { SIZE = 500 };
	u8 data[SIZE];
	int was = p->baud;
	for (int i = 0; i < SIZE; ++i) data[i] = i * 13 + baud / 100;
	p->baud = baud;
	tcflag_t cflag = p->cflag;
	p->cflag = CS8;
	setup(p, baud, CHANGE, 1, 1);
	usleep(150000);
	gTestCount[p->index] = 0;
	int failed = transmit(p, data, SIZE) != 0;
	for (int waited = 0; !failed && gTestCount[p->index] < SIZE && waited < SIZE * 20000 / baud + 500; waited += 5) usleep(5000);
	usleep(20000);
	failed = failed || gTestCount[p->index] != SIZE || memcmp(gTestData[p->index], data, SIZE) != 0;
	p->baud = was;
	p->cflag = cflag;
	setup(p, was, CHANGE, 0, 0);
	return failed;
}

// Watches the pseudo-terminal: whether an app has it open, its settings, and what the app sends
static void *transmitLoop(void *arg) {
	port *p = arg;
	adapter *a = p->owner;
	while (!a->stop && !a->gone) {
		if (p->testBaud) {
			p->testResult = p->isOpen ? -1 : loopbackTest(p, p->testBaud);
			p->testBaud = 0;
			p->testing = 0;
		}
		struct pollfd f = { p->master, POLLIN, 0 };
		int r = poll(&f, 1, 20);
		int open = !(f.revents & POLLHUP);
		if (!open) {
			// macOS reports POLLIN as well: send what the app wrote last, if anything, before calling it closed
			u8 data[1024];
			ssize_t n = read(p->master, data, sizeof data);
			if (n > 0) {
				if (p->isOpen) transmit(p, data, (int)n);
				continue;
			}
			if (p->isOpen) {
				p->isOpen = 0;
				setup(p, p->baud, CHANGE, 0, 0);
				say("%s: closed", p->name);
			}
			usleep(20000);
			continue;
		}
		struct termios t;
		if (!p->isOpen) {
			// macOS starts a new session with echo on, which would send everything back. Apps turn it off;
			// give them a moment, so as not to undo their settings, then do it for those that don't
			for (int i = 0; i < 15 && tcgetattr(p->master, &t) == 0 && (t.c_lflag & (ECHO|ICANON)); ++i) usleep(10000);
			if (tcgetattr(p->master, &t) == 0 && (t.c_lflag & (ECHO|ICANON))) {
				cfmakeraw(&t);
				tcsetattr(p->master, TCSANOW, &t);
			}
		}
		if (tcgetattr(p->master, &t) == 0) {
			int baud = (int)cfgetospeed(&t);
			tcflag_t cflag = t.c_cflag & (CSIZE|CSTOPB|PARENB|PARODD|CCTS_OFLOW);
			if (!p->isOpen || baud != p->baud || cflag != p->cflag) {
				int wasOpen = p->isOpen;
				p->baud = baud; p->cflag = cflag;
				setup(p, baud, CHANGE, 1, 0);
				p->isOpen = 1;
				say("%s: %s at %d baud", p->name, wasOpen ? "now" : "opened", baud);
			}
		}
		if (r > 0 && (f.revents & POLLIN)) {
			u8 data[1024];
			ssize_t n = read(p->master, data, sizeof data);
			if (n > 0) transmit(p, data, (int)n);
		}
	}
	return NULL;
}

/* ---- adapters come and go ---- */

static void closeAdapter(adapter *a) {
	a->stop = 1;
	pthread_join(a->status, NULL);
	for (int i = 0; i < a->m->sockets; ++i) {
		port *p = &a->ports[i];
		pthread_join(p->rx, NULL);
		pthread_join(p->tx, NULL);
		unlink(p->link);
		unlink(p->sharedLink);
		close(p->master);
		if (!a->gone) setup(p, 9600, CLOSE, 0, 0);
		say("%s: removed", p->name);
	}
	if (!a->gone) libusb_release_interface(a->usb, 0);
	libusb_close(a->usb);
	free(a);
}

static int nameTaken(const char *name) {
	for (int i = 0; i < MAX_ADAPTERS; ++i)
		for (int j = 0; gAdapters[i] && j < gAdapters[i]->m->sockets; ++j)
			if (strcmp(gAdapters[i]->ports[j].name, name) == 0) return 1;
	return 0;
}

static void makeLink(const char *device, const char *link) {
	struct stat s;
	if (lstat(link, &s) == 0 && S_ISLNK(s.st_mode)) unlink(link);
	if (symlink(device, link)) say("%s: %s", link, strerror(errno));
}

static int openAdapter(int slot, libusb_device *device, const model *m) {
	adapter *a = calloc(1, sizeof *a);
	int r = libusb_open(device, &a->usb), configuration = 0;
	if (r) { say("%s: %s", m->fw.model, libusb_error_name(r)); free(a); return -1; }
	a->m = m;
	a->bus = libusb_get_bus_number(device);
	a->depth = libusb_get_port_numbers(device, a->path, sizeof a->path);
	libusb_get_configuration(a->usb, &configuration);
	if (configuration < 1) r = libusb_set_configuration(a->usb, 1);
	if (!r) r = libusb_claim_interface(a->usb, 0);
	if (r) { say("%s: %s", m->fw.model, libusb_error_name(r)); libusb_close(a->usb); free(a); return -1; }

	// after a restart both sides must begin at DATA0 again: the OPEN message does it for the adapter, this for the Mac
	static const u8 k26[] = { 1, 2, 3, 4, 5, 6, 7, 0x81, 0x83, 0x87, 0 }, k90[] = { 1, 2, 0x81, 0x82, 0 };
	for (const u8 *e = m->msg == MSG90 ? k90 : k26; *e; ++e) libusb_clear_halt(a->usb, *e);

	for (int i = 0; i < m->sockets; ++i) {
		port *p = &a->ports[i];
		int slave;
		p->owner = a; p->index = i; p->baud = 9600; p->cflag = CS8;
		for (int copy = 1; ; ++copy) {
			char which[16] = "", again[16] = "";
			if (m->sockets > 1) snprintf(which, sizeof which, " Port %d", i + 1);
			if (copy > 1) snprintf(again, sizeof again, " (%d)", copy);
			snprintf(p->name, sizeof p->name, "Keyspan %s%s%s", m->fw.model, which, again);
			if (!nameTaken(p->name)) break;
		}
		if (openpty(&p->master, &slave, p->device, NULL, NULL)) {
			say("%s: no pseudo-terminal: %s", p->name, strerror(errno));
			while (--i >= 0) { close(a->ports[i].master); unlink(a->ports[i].link); unlink(a->ports[i].sharedLink); }
			libusb_release_interface(a->usb, 0); libusb_close(a->usb); free(a);
			return -1;
		}
		close(slave);
		fcntl(p->master, F_SETFL, O_NONBLOCK);
		fcntl(p->master, F_SETFD, FD_CLOEXEC);
		snprintf(p->link, sizeof p->link, "%s/%s", gLinks, p->name);
		snprintf(p->sharedLink, sizeof p->sharedLink, "%s/%s", gSharedLinks, p->name);
		makeLink(p->device, p->link);
		makeLink(p->device, p->sharedLink);
	}
	pthread_create(&a->status, NULL, statusLoop, a);
	for (int i = 0; i < m->sockets; ++i) {
		port *p = &a->ports[i];
		setup(p, p->baud, OPEN, 0, 0);
		pthread_create(&p->rx, NULL, receiveLoop, p);
		pthread_create(&p->tx, NULL, transmitLoop, p);
		say("%s: ready, %s", p->name, p->device);
	}
	gAdapters[slot] = a;
	return 0;
}

static int isAt(const adapter *a, libusb_device *device) {
	u8 path[8];
	int depth = libusb_get_port_numbers(device, path, sizeof path);
	return a->bus == libusb_get_bus_number(device) && a->depth == depth && memcmp(a->path, path, depth > 0 ? depth : 0) == 0;
}

int ks_scan(void) {
	int sockets = 0;
	const ks_firmware *missing = NULL;
	pthread_mutex_lock(&gLock);
	for (int i = 0; i < MAX_ADAPTERS; ++i)
		if (gAdapters[i] && gAdapters[i]->gone) {
			adapter *a = gAdapters[i];
			gAdapters[i] = NULL;
			closeAdapter(a);
		}
	libusb_device **list;
	ssize_t count = libusb_get_device_list(gUSB, &list);
	for (ssize_t d = 0; d < count; ++d) {
		struct libusb_device_descriptor info;
		if (libusb_get_device_descriptor(list[d], &info) || info.idVendor != KEYSPAN) continue;
		for (const model *m = kModels; m < kModels + MODELS; ++m) {
			if (m->raw && info.idProduct == m->raw) {
				char path[1024];
				libusb_device_handle *h;
				snprintf(path, sizeof path, "%s/%s", gFirmware, m->fw.firmware);
				if (access(path, R_OK)) { missing = &m->fw; break; }
				if (libusb_open(list[d], &h) == 0) {
					// it disconnects, and comes back with its other product ID in time for a later scan
					say("Keyspan %s: firmware %s", m->fw.model, loadFirmware(h, path) ? "NOT loaded" : "loaded");
					libusb_close(h);
				}
				break;
			}
			if (m->ready && info.idProduct == m->ready) {
				int slot = -1, known = 0;
				for (int i = 0; i < MAX_ADAPTERS; ++i) {
					if (gAdapters[i] == NULL) slot = slot < 0 ? i : slot;
					else if (isAt(gAdapters[i], list[d])) known = 1;
				}
				if (!known && slot >= 0) openAdapter(slot, list[d], m);
				break;
			}
		}
	}
	if (count >= 0) libusb_free_device_list(list, 1);
	for (int i = 0; i < MAX_ADAPTERS; ++i) if (gAdapters[i]) sockets += gAdapters[i]->m->sockets;
	gMissing = missing;
	pthread_mutex_unlock(&gLock);
	return sockets;
}

const ks_firmware *ks_missing_firmware(void) { return gMissing; }

static port *portAt(int index) {	// with gLock held
	for (int i = 0; i < MAX_ADAPTERS; ++i)
		if (gAdapters[i]) {
			if (index < gAdapters[i]->m->sockets) return &gAdapters[i]->ports[index];
			index -= gAdapters[i]->m->sockets;
		}
	return NULL;
}

int ks_ports(ks_port_info *list, int max) {
	int n = 0;
	port *p;
	pthread_mutex_lock(&gLock);
	for ( ; n < max && (p = portAt(n)); ++n) {
		snprintf(list[n].name, sizeof list[n].name, "%s", p->name);
		snprintf(list[n].device, sizeof list[n].device, "%s", p->device);
		list[n].isOpen = p->isOpen; list[n].baud = p->baud;
		list[n].received = p->received; list[n].sent = p->sent; list[n].errors = p->errors;
	}
	pthread_mutex_unlock(&gLock);
	return n;
}

int ks_test(int index, int baud) {
	int result = -1;
	pthread_mutex_lock(&gLock);
	port *p = portAt(index);
	if (p && !p->isOpen && !p->owner->gone) {
		p->testing = 1;
		p->testBaud = baud;
		while (p->testBaud && !p->owner->gone) usleep(10000);
		result = p->owner->gone ? 1 : p->testResult;
	}
	pthread_mutex_unlock(&gLock);
	return result;
}

int ks_start(const char *linkFolder, const char *sharedLinkFolder, const char *firmwareFolder, ks_log log) {
	gLog = log;
	snprintf(gLinks, sizeof gLinks, "%s", linkFolder);
	snprintf(gSharedLinks, sizeof gSharedLinks, "%s", sharedLinkFolder);
	snprintf(gFirmware, sizeof gFirmware, "%s", firmwareFolder);
	return libusb_init(&gUSB);
}

void ks_stop(void) {
	pthread_mutex_lock(&gLock);
	for (int i = 0; i < MAX_ADAPTERS; ++i)
		if (gAdapters[i]) {
			closeAdapter(gAdapters[i]);
			gAdapters[i] = NULL;
		}
	pthread_mutex_unlock(&gLock);
	if (gUSB) libusb_exit(gUSB);
	gUSB = NULL;
}
