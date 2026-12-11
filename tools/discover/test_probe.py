#!/usr/bin/env python3
"""Real loopback TLS exercise for maintainer-side route checks."""
import hashlib
import http.server
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import threading

from test_release import tls


with tempfile.TemporaryDirectory(prefix='score-probe-review-') as t:
    root = Path(t)
    payload = b'licensed fixture\n'
    sha = hashlib.sha256(payload).hexdigest()
    requests = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args): pass
        def do_HEAD(self): self.serve(False)
        def do_GET(self): self.serve(True)
        def serve(self, get):
            requests.append((self.command, self.path))
            code = {'/gated': 403, '/gone': 410, '/limit': 429, '/redirect': 302}.get(self.path, 200)
            self.send_response(code)
            if code == 429: self.send_header('Retry-After', '120')
            if code == 302: self.send_header('Location', '/not-allowed')
            self.send_header('Content-Length', str(len(payload) if code == 200 else 0)); self.end_headers()
            if get and code == 200: self.wfile.write(payload)

    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        cert = tls(root, server)
        thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
        try:
            base = f'https://127.0.0.1:{server.server_port}'
            catalog, state = root / 'catalog.json', root / 'review.sqlite'
            cmd = [sys.executable, str(Path(__file__).with_name('probe.py')), str(catalog), str(state),
                   '--ca', str(cert), '--origin', base]
            def check(routes, *args):
                rows = [{'url': base + '/' + s, 'size': len(payload), 'sha256': '0'*64 if s == 'wrong' else sha}
                        for s in routes]
                rows.append({'url': 'https://not-approved.invalid/file', 'size': 1, 'sha256': '0'*64})
                catalog.write_text(json.dumps({'schema': 1, 'items': [{'members': rows}]}))
                p = subprocess.run([*cmd, *args], check=True, text=True, capture_output=True, timeout=10)
                return [json.loads(line)['status'] for line in p.stdout.splitlines()]
            assert check(['ok']) == ['reachable-unverified'] and requests[-1] == ('HEAD', '/ok')
            assert check(['ok'], '--verify-bytes') == ['bytes-verified'] and requests[-1] == ('GET', '/ok')
            assert check(['ok', 'wrong'], '--verify-bytes', '--limit', '1') == ['digest-mismatch']
            assert check(['gated', 'gone', 'redirect']) == ['access-restricted', 'gone', 'redirect-needs-review']
            assert all(p != '/not-allowed' for _, p in requests)
            assert check(['limit', 'ok']) == ['rate-limited']
            assert check(['ok']) == []
            with sqlite3.connect(state) as db:
                assert db.execute("SELECT verified FROM probes WHERE url=?", (base+'/ok',)).fetchone()[0]
            print('PASS: HEAD is not verified; GET hashes bytes, changed routes first, access/gone/redirect/429 distinct, origin cooldown persists.')
        finally:
            server.shutdown(); thread.join()
