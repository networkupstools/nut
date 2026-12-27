#!/usr/bin/env python
# Copyright (C) 2026 Network UPS Tools project
# SPDX-License-Identifier: GPL-2.0-or-later

"""Check server-owned shutdown state on the private upsd started by nit.sh.

Requires only the Python 2.6+ or Python 3 standard library.
"""

from contextlib import closing
import os
import socket
import sys


def check_offline_fsd(port, ups):
    password = os.environ['TESTPASS_UPSMON_PRIMARY']
    with closing(socket.create_connection(('localhost', int(port)), 5)) as conn:
        with closing(conn.makefile('rb')) as replies:
            def command(text):
                conn.sendall((text + '\n').encode('ascii'))
                return replies.readline(1024).decode('ascii').rstrip('\r\n')

            for request in ('USERNAME ' + ups, 'PASSWORD ' + password, 'LOGIN ' + ups):
                if command(request).split()[:1] != ['OK']:
                    raise RuntimeError('Could not log in to the private UPS')
            if command('GET VAR ' + ups + ' ups.status') != 'ERR DRIVER-NOT-CONNECTED':
                raise RuntimeError('Expected a disconnected driver before FSD')
            if command('FSD ' + ups) != 'OK FSD-SET':
                raise RuntimeError('Private server did not accept FSD')
            observed = (command('GET NUMLOGINS ' + ups), command('GET VAR ' + ups + ' ups.status'))
            expected = ('NUMLOGINS ' + ups + ' 1', 'VAR ' + ups + ' ups.status "FSD"')
            if observed != expected:
                raise RuntimeError('Expected %r, received %r' % (expected, observed))
            for request in ('GET VAR ' + ups + ' battery.charge', 'LIST VAR ' + ups):
                if command(request) != 'ERR DRIVER-NOT-CONNECTED':
                    raise RuntimeError('Driver readings must still be unavailable for ' + request)


if __name__ == '__main__':
    check_offline_fsd(*sys.argv[1:])
