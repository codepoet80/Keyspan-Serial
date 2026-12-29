#!/usr/bin/env python3
"""Keep a port open while its adapter is unplugged, then plugged in again. unplug.py NAME"""
import os, select, sys, time, tty
path = os.path.expanduser('~/Library/Application Support/Serial Ports/') + sys.argv[1]
fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK); tty.setraw(fd)
print('holding', sys.argv[1], '- unplug it', flush=True)
while os.path.lexists(path): time.sleep(.1)
t = time.time(); told = False
while time.time() - t < 3 and not told:
    if select.select([fd], [], [], .2)[0]:
        try: told = os.read(fd, 100) == b''
        except OSError: told = True
print('link removed; the app that had it open was told:', told, flush=True); os.close(fd)
while not os.path.lexists(path): time.sleep(.1)
time.sleep(1); fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK); os.close(fd); print('back, and opens again', flush=True)
