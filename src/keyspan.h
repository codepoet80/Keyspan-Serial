// SPDX-License-Identifier: GPL-2.0-or-later
// Runs Keyspan USB serial adapters from user space and offers each socket as a pseudo-terminal.
#ifndef KEYSPAN_H
#define KEYSPAN_H
#include <stddef.h>

typedef struct {
	char name[64];			// such as "Keyspan USA-28X Port 1"
	char device[32];		// the pseudo-terminal: /dev/ttysNNN
	int isOpen;				// an app has the port open
	int baud;
	unsigned long received, sent, errors;
} ks_port_info;

typedef struct {
	const char *model;		// such as "USA-28X"
	const char *firmware;	// the file to load, such as "usa28x.fw"
	const char *sha256;
} ks_firmware;

typedef void (*ks_log)(const char *line);

int ks_start(const char *linkFolder, const char *sharedLinkFolder, const char *firmwareFolder, ks_log log);	// 0 if it can run
int ks_scan(void);		// find new adapters, forget those unplugged; call every second or two. Returns the number of sockets
int ks_ports(ks_port_info *list, int max);
const ks_firmware *ks_missing_firmware(void);	// an adapter is waiting for this file, or NULL
int ks_test(int port, int baud);	// send data through the adapter's internal loopback: 0 passed, 1 failed, -1 not possible now
void ks_stop(void);
#endif
