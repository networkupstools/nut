# Run with Python 3.5+ and a built upsimage.cgi. No UPS is needed.
import sys

if sys.version_info < (3, 5):
    print('SKIP upsimage-voltage-test: Python 3.5 or newer is required')
    sys.exit(0)

import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import unittest
from urllib.parse import urlencode

BINARY = os.path.abspath(sys.argv.pop(1))
default_timeout = 60


def render(display, limits):
    errors, requests = [], []
    with tempfile.TemporaryDirectory(prefix='nut-upsimage-') as directory, socket.socket() as server:
        server.bind(('127.0.0.1', 0))
        server.listen(1)
        server.settimeout(default_timeout)
        target = 'dummy@127.0.0.1:' + str(server.getsockname()[1])
        Path(directory, 'hosts.conf').write_text('MONITOR ' + target + ' "Test UPS"\n')
        Path(directory, 'nutauth.conf').write_text('')
        values = {'input.voltage': '225', 'input.voltage.nominal': '220',
                  'input.transfer.low': str(limits[0]), 'input.transfer.high': str(limits[1]),
                  'output.voltage.nominal': '120'}
        if display.startswith('output.'):
            values[display] = '119'

        def serve():
            try:
                conn, unused = server.accept()
                with conn:
                    conn.settimeout(default_timeout)
                    with conn.makefile('rb') as stream:
                        for raw in stream:
                            command = raw.decode('ascii').strip()
                            if command == 'STARTTLS':
                                reply = 'ERR FEATURE-NOT-SUPPORTED'
                            elif command.startswith('GET VAR dummy '):
                                name = command.split()[3]
                                requests.append(name)
                                reply = ('VAR dummy ' + name + ' "' + values[name] + '"'
                                         if name in values else 'ERR VAR-NOT-SUPPORTED')
                            elif command == 'LOGOUT':
                                conn.sendall(b'OK Goodbye\n')
                                break
                            else:
                                raise AssertionError('Unexpected command: ' + command)
                            conn.sendall((reply + '\n').encode('ascii'))
            except Exception as error:
                errors.append(error)

        worker = threading.Thread(target=serve, daemon=True)
        worker.start()
        env = {k: v for k, v in os.environ.items() if not k.startswith('NUT_')}
        env.update(NUT_CONFPATH=directory, NUT_AUTHCONF_PATH=directory,
                   REQUEST_METHOD='GET', QUERY_STRING=urlencode({'host': target, 'display': display}))
        try:
            result = subprocess.run([BINARY], env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, timeout=default_timeout)
        finally:
            worker.join(timeout=default_timeout + 5)
        assert not worker.is_alive(), 'Mock upsd did not finish'
        assert not errors, errors
        assert result.returncode == 0, result.stderr.decode('utf-8', errors='replace')
        assert display in requests, requests
        header, png = result.stdout.split(b'\n\n', 1)
        assert b'Content-type: image/png' in header, header
        assert png.startswith(b'\x89PNG\r\n\x1a\n'), 'Expected rendered PNG'
        return png, requests


class VoltageGaugeTest(unittest.TestCase):
    def test_output_scale_is_independent_of_input_transfer_limits(self):
        for suffix in ('voltage', 'L1-N.voltage', 'L2-N.voltage', 'L3-N.voltage',
                       'L1-L2.voltage', 'L2-L3.voltage', 'L3-L1.voltage'):
            with self.subTest(display=suffix):
                normal, unused = render('output.' + suffix, (90, 150))
                transformer, requests = render('output.' + suffix, (177, 255))
                self.assertEqual(normal, transformer,
                                 'Input transfer thresholds changed the output gauge')
                self.assertNotIn('input.transfer.low', requests)
                self.assertNotIn('input.transfer.high', requests)

    def test_input_scale_still_uses_input_transfer_limits(self):
        first, requests = render('input.voltage', (177, 255))
        second, unused = render('input.voltage', (200, 240))
        self.assertNotEqual(first, second)
        self.assertIn('input.transfer.low', requests)
        self.assertIn('input.transfer.high', requests)


if __name__ == '__main__':
    unittest.main()
