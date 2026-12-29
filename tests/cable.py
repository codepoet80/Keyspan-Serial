#!/usr/bin/env python3
"""Test two ports with a serial cable between them, while Keyspan Serial runs.
cable.py [SECONDS TO WAIT FOR THE CABLE [NAME OF PORT, NAME OF PORT]]; by default the two sockets of a USA-28X."""
import glob, os, select, sys, termios, threading, time, tty
D = os.path.expanduser('~/Library/Application Support/Serial Ports/')
P = [D + name for name in sys.argv[2:4]] or sorted(glob.glob(D + 'Keyspan USA-28*Port*'))
if len(P) != 2: sys.exit('need two ports, found: %s' % P)
failed = 0

def opened(path, baud, bits=termios.CS8, parity=0, raw=True):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    if raw: tty.setraw(fd)
    a = termios.tcgetattr(fd)
    a[2] = a[2] & ~(termios.CSIZE | termios.PARENB | termios.PARODD | termios.CSTOPB) | bits | parity
    a[4] = a[5] = getattr(termios, 'B%d' % baud)
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd

def send(fd, data):
    at = 0
    while at < len(data):
        select.select([], [fd], [], 5)
        try: at += os.write(fd, data[at:at+512])
        except BlockingIOError: pass

def receive(fd, count, seconds):
    got = b''; end = time.time() + seconds
    while len(got) < count and time.time() < end:
        if select.select([fd], [], [], .1)[0]: got += os.read(fd, 4096)
    if select.select([fd], [], [], .15)[0]: got += os.read(fd, 4096)
    return got

def check(what, ok, extra=''):
    global failed
    failed += not ok
    print('%-52s %s %s' % (what, 'ok' if ok else 'FAILED', extra), flush=True)

def both(a, b, count, baud, mask=255):
    """Send both ways at once."""
    x = [bytes((i * 7 + i // 251 + k) & mask for i in range(count)) for k in (0, 99)]; out = [None, None]; t = time.time()
    limit = count * 10 / baud * 1.5 + 3
    T = [threading.Thread(target=send, args=(a, x[0])), threading.Thread(target=send, args=(b, x[1]))]
    def r(i, fd): out[i] = receive(fd, count, limit)
    T += [threading.Thread(target=r, args=(0, b)), threading.Thread(target=r, args=(1, a))]
    [t_.start() for t_ in T]; [t_.join() for t_ in T]
    return out[0] == x[0] and out[1] == x[1], '%d and %d of %d, %.1f s (line time %.1f)' % (len(out[0]), len(out[1]), count, time.time() - t, count * 10 / baud)

# wait for the cable
a, b = opened(P[0], 9600), opened(P[1], 9600)
for i in range(int(sys.argv[1]) if len(sys.argv) > 1 else 3):
    send(a, b'?')
    if receive(b, 1, .7): break
else: sys.exit('nothing gets from port 1 to port 2: is the cable in both sockets?')
os.close(a); os.close(b); time.sleep(.3)

for baud, count in ((1200, 300), (9600, 2000), (19200, 4000), (38400, 20000), (57600, 30000), (115200, 30000)):
    a, b = opened(P[0], baud), opened(P[1], baud); time.sleep(.3)
    ok, extra = both(a, b, count, baud); check('%d baud, both ways at once' % baud, ok, extra); os.close(a); os.close(b); time.sleep(.2)

a, b = opened(P[0], 9600, termios.CS7, termios.PARENB), opened(P[1], 9600, termios.CS7, termios.PARENB); time.sleep(.3)
ok, extra = both(a, b, 500, 9600, 127); check('7 bits, even parity', ok, extra); os.close(a); os.close(b); time.sleep(.2)

a, b = opened(P[0], 38400), opened(P[1], 38400); time.sleep(.3)
send(a, b'left over'); time.sleep(.2); os.close(b); time.sleep(.2); send(a, b'nobody listens'); time.sleep(.3)
b = opened(P[1], 38400); time.sleep(.3); check('old data is not kept for the next app', receive(b, 1, .3) == b''); os.close(b); time.sleep(.2)

b = opened(P[1], 9600, raw=False); a2 = termios.tcgetattr(a); a2[4] = a2[5] = termios.B9600; termios.tcsetattr(a, termios.TCSANOW, a2); time.sleep(.5)
send(a, b'hello\r'); check('no echo to an app that leaves it on', receive(a, 1, .5) == b'' and receive(b, 6, 1) == b'hello\r'); os.close(b)
b = opened(P[1], 9600); a2[4] = a2[5] = termios.B9600; time.sleep(.3); os.set_blocking(a, True); send(a, b'z' * 900); os.close(a); check('what is sent just before closing arrives', receive(b, 900, 3) == b'z' * 900)
a = opened(P[0], 9600); time.sleep(.3); os.set_blocking(a, True); send(a, b'y' * 900); termios.tcdrain(a)
a2 = termios.tcgetattr(a); a2[4] = a2[5] = termios.B19200; termios.tcsetattr(a, termios.TCSANOW, a2); check('what is sent just before a change of speed arrives', receive(b, 900, 3) == b'y' * 900)
os.close(a); os.close(b); a = opened(P[0], 9600); time.sleep(.3)
for i in range(10):
    b = opened(P[1], 9600); time.sleep(.12); send(a, b'%d' % i); r = receive(b, 1, 1); os.close(b); time.sleep(.08)
    if r != b'%d' % i: break
check('ten quick opens and closes', r == b'9', r); os.close(a)
print('%d failed' % failed); sys.exit(failed > 0)
